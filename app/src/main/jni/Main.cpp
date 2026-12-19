#include <atomic>
#include <list>
#include <vector>
#include <cstring>
#include <pthread.h>
#include <thread>
#include <string>
#include <jni.h>
#include <unistd.h>
#include <fstream>
#include <iostream>
#include <dlfcn.h>
#include "Includes/Logger.h"
#include "Includes/obfuscate.h"
#include "Includes/Utils.hpp"
#include "Menu/Menu.hpp"
#include "Menu/Jni.hpp"
#include "Includes/Macros.h"
#include "dobby.h"

int scoreMul = 1, coinsMul = 1;

jobjectArray GetFeatureList(JNIEnv *env, jobject context) {
    jobjectArray ret;

    const char *features[] = {
            OBFUSCATE("0_Toggle_No Item Delay"),
            OBFUSCATE("1_Toggle_No Cast Time"),
            OBFUSCATE("2_Toggle_No Skill Delay"),
            OBFUSCATE("3_Toggle_No Skill Motion"),
            OBFUSCATE("4_Toggle_Skip UpdateActionDelays"),
            OBFUSCATE("5_Toggle_ResetSkillDelay (DobbyHook)")
    };

    int Total_Feature = (sizeof features / sizeof features[0]);
    ret = (jobjectArray)
            env->NewObjectArray(Total_Feature, env->FindClass(OBFUSCATE("java/lang/String")),
                                env->NewStringUTF(""));

    for (int i = 0; i < Total_Feature; i++)
        env->SetObjectArrayElement(ret, i, env->NewStringUTF(features[i]));

    return (ret);
}

bool btnPressed = false;

// Target main lib here
#define targetLibName OBFUSCATE("libil2cpp.so")

// RVA: 0x21B44DC Offset: 0x21B04DC VA: 0x21B44DC
// public void ResetSkillDelay() { }
std::atomic<bool> g_resetSkillDelayOnCast{false};
std::atomic<bool> g_resetDelayHookInstalled{false};
void (*orig_ResetSkillDelay)(void *instance) = nullptr;

// RVA: 0x21A2AB4 Offset: 0x219EAB4 VA: 0x21A2AB4
// public void SkillUseAnimation() { }
void (*orig_SkillUseAnimation)(void *instance) = nullptr;

void hook_SkillUseAnimation(void *instance) {
    if (orig_SkillUseAnimation != nullptr) {
        orig_SkillUseAnimation(instance);
    }
    if (g_resetSkillDelayOnCast.load(std::memory_order_acquire) && orig_ResetSkillDelay != nullptr) {
        orig_ResetSkillDelay(instance);
    }
}

bool isSetItemDelayEnabled = false;
void (*orig_setItemDelay)(void *instance, int type) = nullptr;
void hook_setItemDelay(void *instance, int type) {
    if (isSetItemDelayEnabled) {
        return;
    }
    if (orig_setItemDelay != nullptr) {
        orig_setItemDelay(instance, type);
    }
}

bool isNoCastTimeEnabled = false;
// RVA: 0x249394C Offset: 0x248F94C VA: 0x249394C
// public int getCastTime(Skill skill, int useSspd) { }
int (*orig_getCastTime)(void *instance, void *skill, int useSspd) = nullptr;
int hook_getCastTime(void *instance, void *skill, int useSspd) {
    if (isNoCastTimeEnabled) {
        return 0;
    }
    if (orig_getCastTime != nullptr) {
        return orig_getCastTime(instance, skill, useSspd);
    }
    return 0;
}

static void install_reset_delay_hooks_once() {
#if defined(__aarch64__)
    if (g_resetDelayHookInstalled.load(std::memory_order_acquire)) {
        return;
    }
    void *resetAddr = (void *)getAbsoluteAddress(targetLibName, OBFUSCATE("0x21B44DC"));
    void *animAddr = (void *)getAbsoluteAddress(targetLibName, OBFUSCATE("0x21A2AB4"));
    if (resetAddr != nullptr && animAddr != nullptr) {
        int r1 = DobbyHook(resetAddr, nullptr, (void **)&orig_ResetSkillDelay);
        int r2 = DobbyHook(animAddr, (void *)hook_SkillUseAnimation, (void **)&orig_SkillUseAnimation);
        LOGI(OBFUSCATE("DobbyHook ResetSkillDelay r1=%d r2=%d"), r1, r2);
        if (r1 == 0 && r2 == 0) {
            g_resetDelayHookInstalled.store(true, std::memory_order_release);
        }
    }
#endif
}

void Changes(JNIEnv *env, jclass clazz, jobject obj, jint featNum, jstring featName, jint value, jlong Lvalue, jboolean boolean, jstring text) {
    switch (featNum) {
        case 0:
            isSetItemDelayEnabled = boolean;
            // Offset dari dump: public void setItemDelay(int type) -> Offset: 0x21A8938 (RVA: 0x21AC938)
            PATCH_SWITCH(targetLibName, "0x21AC938", "C0 03 5F D6", boolean);
            break;
        case 1:
            isNoCastTimeEnabled = boolean;
            // RVA: 0x249394C Offset: 0x248F94C VA: 0x249394C
            // ARM64: mov w0, #0; ret
            PATCH_SWITCH(targetLibName, "0x249394C", "00 00 80 52 C0 03 5F D6", boolean);
            break;
        case 2:
            // RVA: 0x24950F4 Offset: 0x24910F4 VA: 0x24950F4
            // ARM64: mov w0, #0; ret
            PATCH_SWITCH(targetLibName, "0x24950F4", "00 00 80 52 C0 03 5F D6", boolean);
            break;
        case 3:
            // RVA: 0x24B5150 Offset: 0x24B1150 VA: 0x24B5150
            // public int getSkillMotion(int skillID) -> mov w0, #0; ret
            PATCH_SWITCH(targetLibName, "0x24B5150", "00 00 80 52 C0 03 5F D6", boolean);
            break;
        case 4:
            // Utama: PATCH_SWITCH pada UpdateActionDelays (0x21A1784) -> ret
            PATCH_SWITCH(targetLibName, "0x21A1784", "C0 03 5F D6", boolean);
            break;
        case 5:
            // Alternatif: panggil ResetSkillDelay (0x21B44DC) saat SkillUseAnimation jalan
            if (boolean && isLibraryLoaded(targetLibName)) {
                install_reset_delay_hooks_once();
            }
            g_resetSkillDelayOnCast.store(boolean, std::memory_order_release);
            break;
        default:
            break;
    }
}

void hack_thread() {
    while (!isLibraryLoaded(targetLibName)) {
        sleep(1);
    }

    LOGI(OBFUSCATE("Done"));
}

__attribute__((constructor))
void lib_main() {
    std::thread(hack_thread).detach();
}

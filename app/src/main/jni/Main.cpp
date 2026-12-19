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
            OBFUSCATE("3_Toggle_Skip SkillAnimation (PATCH_SWITCH)"),
            OBFUSCATE("4_Toggle_Skip SkillAnimation (DobbyHook)")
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

// RVA: 0x21CEBBC Offset: 0x21CABBC VA: 0x21CEBBC
// public void SkillAnimation(int skillID, Object3D target, int skillLv) { }
std::atomic<bool> g_skipSkillAnimDobby{false};
std::atomic<bool> g_skillAnimDobbyInstalled{false};
void (*orig_SkillAnimation)(void *instance, int skillID, void *target, int skillLv) = nullptr;

void hook_SkillAnimation(void *instance, int skillID, void *target, int skillLv) {
    if (g_skipSkillAnimDobby.load(std::memory_order_acquire)) {
        return;
    }
    if (orig_SkillAnimation != nullptr) {
        orig_SkillAnimation(instance, skillID, target, skillLv);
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

static void install_skill_anim_dobby_once() {
#if defined(__aarch64__)
    if (g_skillAnimDobbyInstalled.load(std::memory_order_acquire)) {
        return;
    }
    void *addr = (void *)getAbsoluteAddress(targetLibName, OBFUSCATE("0x21CEBBC"));
    if (addr != nullptr) {
        int ret = DobbyHook(addr, (void *)hook_SkillAnimation, (void **)&orig_SkillAnimation);
        if (ret == 0) {
            g_skillAnimDobbyInstalled.store(true, std::memory_order_release);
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
            // Utama: ARM64 ret (C0 03 5F D6) pada SkillAnimation (0x21CEBBC)
            PATCH_SWITCH(targetLibName, "0x21CEBBC", "C0 03 5F D6", boolean);
            break;
        case 4:
            // Alternatif: DobbyHook lazy-install agar tidak bentrok dengan PATCH_SWITCH di case 3
            if (boolean && isLibraryLoaded(targetLibName)) {
                install_skill_anim_dobby_once();
            }
            g_skipSkillAnimDobby.store(boolean, std::memory_order_release);
            break;
        default:
            break;
    }
}

void hack_thread() {
    while (!isLibraryLoaded(targetLibName)) {
        sleep(1);
    }

#if defined(__aarch64__)
    // DobbyHook untuk 0x21CEBBC sengaja tidak dipasang otomatis saat startup
    // agar PATCH_SWITCH (case 3) tetap menjadi jalur utama; aktifkan case 4 bila butuh alternatif.
#elif defined(__arm__)
    // Put your code here if you want the code to be compiled for armv7 only
#endif

    LOGI(OBFUSCATE("Done"));
}

__attribute__((constructor))
void lib_main() {
    std::thread(hack_thread).detach();
}

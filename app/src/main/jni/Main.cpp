#include <atomic>
#include <chrono>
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
            OBFUSCATE("3_Toggle_SkillUseAnim 80ms Pulse")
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

std::atomic<bool> g_skillUsePulseEnabled{false};
std::atomic<bool> g_traceSkillUseAnim{false};

// Pola ~80ms: aktif 80ms, lalu beri jeda singkat (re-apply) agar tidak mengunci permanen
constexpr int64_t kPulseActiveMs = 80;
constexpr int64_t kPulseCycleMs  = 160; // 80ms skip/override + 80ms lepas ke orig

std::atomic<int64_t> g_pulseAnchorMs{0};

static int64_t now_steady_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

static bool should_pulse_skip_skill_use_anim() {
    if (!g_skillUsePulseEnabled.load(std::memory_order_acquire)) {
        return false;
    }

    int64_t now = now_steady_ms();
    int64_t anchor = g_pulseAnchorMs.load(std::memory_order_acquire);
    if (anchor == 0) {
        g_pulseAnchorMs.store(now, std::memory_order_release);
        return true;
    }

    int64_t elapsed = now - anchor;
    if (elapsed < 0) {
        g_pulseAnchorMs.store(now, std::memory_order_release);
        return true;
    }

    if (elapsed >= kPulseCycleMs) {
        int64_t next_anchor = now;
        g_pulseAnchorMs.store(next_anchor, std::memory_order_release);
        return true;
    }

    return elapsed < kPulseActiveMs;
}

// RVA: 0x21A2AB4 Offset: 0x219EAB4 VA: 0x21A2AB4
// public void SkillUseAnimation() { }
void (*orig_SkillUseAnimation)(void *instance) = nullptr;

void hook_SkillUseAnimation(void *instance) {
    bool skip = should_pulse_skip_skill_use_anim();
    if (g_traceSkillUseAnim.load(std::memory_order_acquire)) {
        LOGI(OBFUSCATE("SkillUseAnimation inst=%p pulse_skip=%d"), instance, skip ? 1 : 0);
    }

    if (skip) {
        return;
    }

    if (orig_SkillUseAnimation != nullptr) {
        orig_SkillUseAnimation(instance);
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
        case 3: {
            g_skillUsePulseEnabled.store(boolean, std::memory_order_release);
            g_traceSkillUseAnim.store(boolean, std::memory_order_release);
            g_pulseAnchorMs.store(boolean ? now_steady_ms() : 0, std::memory_order_release);
            break;
        }
        default:
            break;
    }
}

void hack_thread() {
    while (!isLibraryLoaded(targetLibName)) {
        sleep(1);
    }

#if defined(__aarch64__)
    void *skillUseAnimAddr = (void *)getAbsoluteAddress(targetLibName, OBFUSCATE("0x21A2AB4"));
    if (skillUseAnimAddr != nullptr) {
        int retUseAnim = DobbyHook(skillUseAnimAddr, (void *)hook_SkillUseAnimation, (void **)&orig_SkillUseAnimation);
        LOGI(OBFUSCATE("DobbyHook SkillUseAnimation ret=%d orig=%p"), retUseAnim, orig_SkillUseAnimation);
    }
#elif defined(__arm__)
    // Put your code here if you want the code to be compiled for armv7 only
#endif

    LOGI(OBFUSCATE("Done"));
}

__attribute__((constructor))
void lib_main() {
    std::thread(hack_thread).detach();
}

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
            OBFUSCATE("3_Toggle_Cast Return Burst (2.5s)")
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

std::atomic<bool> g_returnBurstEnabled{false};
std::atomic<bool> g_traceSkillPipeline{false};
std::atomic<int64_t> g_castBurstUntilMs{0};
std::atomic<int64_t> g_usingBurstUntilMs{0};

constexpr int64_t kBurstDurationMs = 2500; // Durasi return sebelum balik normal

static int64_t now_steady_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

static bool consume_burst_window(std::atomic<int64_t> &until_ms) {
    if (!g_returnBurstEnabled.load(std::memory_order_acquire)) {
        return false;
    }
    int64_t now = now_steady_ms();
    int64_t deadline = until_ms.load(std::memory_order_acquire);
    if (deadline == 0) {
        // Mulai jendela saat pertama kali terpanggil setelah toggle ON
        until_ms.store(now + kBurstDurationMs, std::memory_order_release);
        return true;
    }
    if (now <= deadline) {
        return true;
    }
    // Sudah lewat beberapa detik -> reset agar balik normal
    until_ms.store(-1, std::memory_order_release);
    return false;
}

// RVA: 0x21A8628 Offset: 0x21A4628 VA: 0x21A8628
// private void SkillCastAnimation(Skill skl, int targetID) { }
void (*orig_SkillCastAnimation)(void *instance, void *skl, int targetID) = nullptr;

// RVA: 0x21AF974 Offset: 0x21AB974 VA: 0x21AF974
// private void setUsingSkill(Skill skl, int sklLv, int targetID) { }
void (*orig_setUsingSkill)(void *instance, void *skl, int sklLv, int targetID) = nullptr;

void hook_SkillCastAnimation(void *instance, void *skl, int targetID) {
    bool skip = consume_burst_window(g_castBurstUntilMs);
    if (g_traceSkillPipeline.load(std::memory_order_acquire)) {
        LOGI(OBFUSCATE("SkillCastAnimation inst=%p skl=%p target=%d skip=%d"),
             instance, skl, targetID, skip ? 1 : 0);
    }
    if (skip) {
        return;
    }
    if (orig_SkillCastAnimation != nullptr) {
        orig_SkillCastAnimation(instance, skl, targetID);
    }
}

void hook_setUsingSkill(void *instance, void *skl, int sklLv, int targetID) {
    bool skip = consume_burst_window(g_usingBurstUntilMs);
    if (g_traceSkillPipeline.load(std::memory_order_acquire)) {
        LOGI(OBFUSCATE("setUsingSkill inst=%p skl=%p lv=%d target=%d skip=%d"),
             instance, skl, sklLv, targetID, skip ? 1 : 0);
    }
    if (skip) {
        return;
    }
    if (orig_setUsingSkill != nullptr) {
        orig_setUsingSkill(instance, skl, sklLv, targetID);
    }
}

bool isSetItemDelayEnabled = false;
void (*orig_setItemDelay)(void *instance, int type) = nullptr;
void hook_setItemDelay(void *instance, int type) {
    if (isSetItemDelayEnabled) {
        return; // Skip delay call when toggle is ON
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
        return 0; // Instant cast when toggle is ON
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
            g_returnBurstEnabled.store(boolean, std::memory_order_release);
            g_traceSkillPipeline.store(boolean, std::memory_order_release);
            if (boolean) {
                // Arm ulang jendela setiap kali toggle dinyalakan
                g_castBurstUntilMs.store(0, std::memory_order_release);
                g_usingBurstUntilMs.store(0, std::memory_order_release);
            } else {
                g_castBurstUntilMs.store(-1, std::memory_order_release);
                g_usingBurstUntilMs.store(-1, std::memory_order_release);
            }
            break;
        }
        default:
            break;
    }
}

void hack_thread() {
    while (!isLibraryLoaded(targetLibName)) {
        sleep(1); // Wait for target lib be loaded.
    }

#if defined(__aarch64__)
    void *skillCastAnimAddr = (void *)getAbsoluteAddress(targetLibName, OBFUSCATE("0x21A8628"));
    if (skillCastAnimAddr != nullptr) {
        int retCast = DobbyHook(skillCastAnimAddr, (void *)hook_SkillCastAnimation, (void **)&orig_SkillCastAnimation);
        LOGI(OBFUSCATE("DobbyHook skillCastAnim ret=%d orig=%p"), retCast, orig_SkillCastAnimation);
    }

    void *setUsingSkillAddr = (void *)getAbsoluteAddress(targetLibName, OBFUSCATE("0x21AF974"));
    if (setUsingSkillAddr != nullptr) {
        int retUsing = DobbyHook(setUsingSkillAddr, (void *)hook_setUsingSkill, (void **)&orig_setUsingSkill);
        LOGI(OBFUSCATE("DobbyHook setUsingSkill ret=%d orig=%p"), retUsing, orig_setUsingSkill);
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

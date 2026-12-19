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

// Do not change or translate the first text unless you know what you are doing
// Assigning feature numbers is optional. Without it, it will automatically count for you, starting from 0
// Assigned feature numbers can be like any numbers 1,3,200,10... instead in order 0,1,2,3,4,5...
// ButtonLink, Category, RichTextView and RichWebView is not counted. They can't have feature number assigned
// Toggle, ButtonOnOff and Checkbox can be switched on by default, if you add True_. Example: CheckBox_True_The Check Box
// To learn HTML, go to this page: https://www.w3schools.com/

jobjectArray GetFeatureList(JNIEnv *env, jobject context) {
    jobjectArray ret;

    const char *features[] = {
            OBFUSCATE("0_Toggle_No Item Delay"),
            OBFUSCATE("1_Toggle_No Cast Time"),
            OBFUSCATE("2_Toggle_No Skill Delay"),
            OBFUSCATE("3_SeekBar_Anim Speed_10_30"),
            OBFUSCATE("4_Toggle_Scale setAnimTime"),
            OBFUSCATE("5_Toggle_Scale M3G setSpeed (Cast Window)"),
            OBFUSCATE("6_Toggle_Log Cast Pipeline")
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

std::atomic<float> g_animSpeedMultiplier{1.0f};
std::atomic<bool> g_traceSkillPipeline{false};
std::atomic<bool> g_scaleAnimTime{false};
std::atomic<bool> g_scaleM3gSpeed{false};
std::atomic<bool> g_castWindowActive{false};
std::atomic<uint64_t> g_castWindowUntilMs{0};

static uint64_t now_ms() {
    struct timespec ts {};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (static_cast<uint64_t>(ts.tv_sec) * 1000ULL) + (static_cast<uint64_t>(ts.tv_nsec) / 1000000ULL);
}

// RVA: 0x21A8628 Offset: 0x21A4628 VA: 0x21A8628
// private void SkillCastAnimation(Skill skl, int targetID) { }
void (*orig_SkillCastAnimation)(void *instance, void *skl, int targetID) = nullptr;

// RVA: 0x21AF974 Offset: 0x21AB974 VA: 0x21AF974
// private void setUsingSkill(Skill skl, int sklLv, int targetID) { }
void (*orig_setUsingSkill)(void *instance, void *skl, int sklLv, int targetID) = nullptr;

// RVA: 0x219DCC4
// public void setAnimTime(float time) { }
void (*orig_setAnimTime)(void *instance, float time) = nullptr;

// RVA: 0x2026984 Offset: 0x2022984 VA: 0x2026984
// public void setSpeed(float speed, int worldTime) { }
void (*orig_setSpeed)(void *instance, float speed, int worldTime) = nullptr;

void hook_SkillCastAnimation(void *instance, void *skl, int targetID) {
    g_castWindowActive.store(true, std::memory_order_release);
    g_castWindowUntilMs.store(now_ms() + 1500ULL, std::memory_order_release);

    if (g_traceSkillPipeline.load(std::memory_order_acquire)) {
        LOGI(OBFUSCATE("SkillCastAnimation inst=%p skl=%p target=%d speed=%.2f"),
             instance, skl, targetID, g_animSpeedMultiplier.load(std::memory_order_acquire));
    }
    if (orig_SkillCastAnimation != nullptr) {
        orig_SkillCastAnimation(instance, skl, targetID);
    }
}

void hook_setUsingSkill(void *instance, void *skl, int sklLv, int targetID) {
    if (g_traceSkillPipeline.load(std::memory_order_acquire)) {
        LOGI(OBFUSCATE("setUsingSkill inst=%p skl=%p lv=%d target=%d speed=%.2f"),
             instance, skl, sklLv, targetID, g_animSpeedMultiplier.load(std::memory_order_acquire));
    }
    if (orig_setUsingSkill != nullptr) {
        orig_setUsingSkill(instance, skl, sklLv, targetID);
    }
}

void hook_setAnimTime(void *instance, float time) {
    float mult = g_animSpeedMultiplier.load(std::memory_order_acquire);
    float outTime = g_scaleAnimTime.load(std::memory_order_acquire) ? (time * mult) : time;

    if (g_traceSkillPipeline.load(std::memory_order_acquire)) {
        LOGI(OBFUSCATE("setAnimTime inst=%p in=%.3f out=%.3f"), instance, time, outTime);
    }
    if (orig_setAnimTime != nullptr) {
        orig_setAnimTime(instance, outTime);
    }
}

void hook_setSpeed(void *instance, float speed, int worldTime) {
    bool inWindow = g_castWindowActive.load(std::memory_order_acquire) && (now_ms() <= g_castWindowUntilMs.load(std::memory_order_acquire));
    if (!inWindow) {
        g_castWindowActive.store(false, std::memory_order_release);
    }

    float mult = g_animSpeedMultiplier.load(std::memory_order_acquire);
    float outSpeed = (g_scaleM3gSpeed.load(std::memory_order_acquire) && inWindow) ? (speed * mult) : speed;

    if (g_traceSkillPipeline.load(std::memory_order_acquire) && inWindow) {
        LOGI(OBFUSCATE("setSpeed inst=%p win=1 in=%.3f out=%.3f wt=%d"), instance, speed, outSpeed, worldTime);
    }
    if (orig_setSpeed != nullptr) {
        orig_setSpeed(instance, outSpeed, worldTime);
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
            // public int getCastTime(Skill skill, int useSspd) { }
            // ARM64: mov w0, #0; ret
            PATCH_SWITCH(targetLibName, "0x249394C", "00 00 80 52 C0 03 5F D6", boolean);
            break;
        case 2:
            // RVA: 0x24950F4 Offset: 0x24910F4 VA: 0x24950F4
            // public int getDelayTime(Skill skill, int useSspd) { }
            // ARM64: mov w0, #0; ret
            PATCH_SWITCH(targetLibName, "0x24950F4", "00 00 80 52 C0 03 5F D6", boolean);
            break;
        case 3: {
            int clamped = value < 10 ? 10 : (value > 30 ? 30 : value);
            g_animSpeedMultiplier.store(clamped / 10.0f, std::memory_order_release);
            break;
        }
        case 4:
            g_scaleAnimTime.store(boolean, std::memory_order_release);
            break;
        case 5:
            g_scaleM3gSpeed.store(boolean, std::memory_order_release);
            break;
        case 6:
            g_traceSkillPipeline.store(boolean, std::memory_order_release);
            break;
        default:
            break;
    }
}

// we will run our hacks in a new thread so our while loop doesn't block process main thread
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

    void *setAnimTimeAddr = (void *)getAbsoluteAddress(targetLibName, OBFUSCATE("0x219DCC4"));
    if (setAnimTimeAddr != nullptr) {
        int retAnim = DobbyHook(setAnimTimeAddr, (void *)hook_setAnimTime, (void **)&orig_setAnimTime);
        LOGI(OBFUSCATE("DobbyHook setAnimTime ret=%d orig=%p"), retAnim, orig_setAnimTime);
    }

    void *setSpeedAddr = (void *)getAbsoluteAddress(targetLibName, OBFUSCATE("0x2026984"));
    if (setSpeedAddr != nullptr) {
        int retSpeed = DobbyHook(setSpeedAddr, (void *)hook_setSpeed, (void **)&orig_setSpeed);
        LOGI(OBFUSCATE("DobbyHook setSpeed ret=%d orig=%p"), retSpeed, orig_setSpeed);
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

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
            OBFUSCATE("3_Toggle_Log setTotal (orig time)"),
            OBFUSCATE("4_Toggle_Scale setTotal 0.5x (DobbyHook)"),
            OBFUSCATE("5_Toggle_Patch setTotal (PATCH_SWITCH)")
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

// RVA: 0x21c3988
// public void setTotal(float time) { }
std::atomic<bool> g_logSetTotal{false};
std::atomic<bool> g_scaleSetTotal{false};
std::atomic<float> g_setTotalFactor{0.5f};
std::atomic<bool> g_setTotalDobbyInstalled{false};
void (*orig_setTotal)(void *instance, float time) = nullptr;

void hook_setTotal(void *instance, float time) {
    if (g_logSetTotal.load(std::memory_order_acquire)) {
        LOGI(OBFUSCATE("setTotal orig inst=%p time=%.4f"), instance, time);
    }

    float outTime = time;
    if (g_scaleSetTotal.load(std::memory_order_acquire) && time > 0.0f) {
        outTime = time * g_setTotalFactor.load(std::memory_order_acquire);
        if (outTime < 0.01f) {
            outTime = 0.01f;
        }
        if (g_logSetTotal.load(std::memory_order_acquire)) {
            LOGI(OBFUSCATE("setTotal out inst=%p time=%.4f"), instance, outTime);
        }
    }

    if (orig_setTotal != nullptr) {
        orig_setTotal(instance, outTime);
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

static void install_set_total_dobby_once() {
#if defined(__aarch64__)
    if (g_setTotalDobbyInstalled.load(std::memory_order_acquire)) {
        return;
    }
    void *addr = (void *)getAbsoluteAddress(targetLibName, OBFUSCATE("0x21c3988"));
    if (addr != nullptr) {
        int ret = DobbyHook(addr, (void *)hook_setTotal, (void **)&orig_setTotal);
        LOGI(OBFUSCATE("DobbyHook setTotal ret=%d orig=%p"), ret, orig_setTotal);
        if (ret == 0) {
            g_setTotalDobbyInstalled.store(true, std::memory_order_release);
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
            g_logSetTotal.store(boolean, std::memory_order_release);
            if (boolean && isLibraryLoaded(targetLibName)) {
                install_set_total_dobby_once();
            }
            break;
        case 4:
            // Alternatif: DobbyHook dengan override bertahap 0.5x + clamp 0.01f
            if (boolean && isLibraryLoaded(targetLibName)) {
                install_set_total_dobby_once();
            }
            g_scaleSetTotal.store(boolean, std::memory_order_release);
            break;
        case 5:
            // Utama: PATCH_SWITCH langsung pada 0x21c3988 (ret)
            // Jangan aktifkan bersamaan dengan toggle #3 / #4 agar tidak double-hook
            PATCH_SWITCH(targetLibName, "0x21c3988", "C0 03 5F D6", boolean);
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
    // Sengaja tidak pasang DobbyHook otomatis saat startup agar PATCH_SWITCH (#5)
    // tetap jadi jalur utama; aktifkan #3/#4 untuk log & override 0.5x.
#elif defined(__arm__)
    // Put your code here if you want the code to be compiled for armv7 only
#endif

    LOGI(OBFUSCATE("Done"));
}

__attribute__((constructor))
void lib_main() {
    std::thread(hack_thread).detach();
}

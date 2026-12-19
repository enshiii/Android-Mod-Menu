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
            OBFUSCATE("5_Toggle_Motion Speed")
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

//Target main lib here
#define targetLibName OBFUSCATE("libil2cpp.so")

// RVA: 0x280F50C Offset: 0x280B50C VA: 0x280F50C
// private void Script_COM_MOTIONSPEED(ref ScriptRunContext ctx) { }
std::atomic<bool> g_logMotionSpeed{false};
void (*orig_Script_COM_MOTIONSPEED)(void *instance, void *ctx) = nullptr;
void hook_Script_COM_MOTIONSPEED(void *instance, void *ctx) {
    if (g_logMotionSpeed.load(std::memory_order_acquire)) {
        LOGI(OBFUSCATE("Script_COM_MOTIONSPEED hit inst=%p ctx=%p"), instance, ctx);
    }
    if (orig_Script_COM_MOTIONSPEED != nullptr) {
        orig_Script_COM_MOTIONSPEED(instance, ctx);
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
       case 3:
            g_logMotionSpeed.store(boolean != 0, std::memory_order_release);
            break;
        

        
        default:
            break;
    }
}

//CharacterPlayer

// we will run our hacks in a new thread so our while loop doesn't block process main thread
void hack_thread() {
    // This loop should be always enabled in unity game
    // because libil2cpp.so is not loaded into memory immediately.
    while (!isLibraryLoaded(targetLibName)) {
        sleep(1); // Wait for target lib be loaded.
    }

#if defined(__aarch64__)
    // Opsional DobbyHook untuk setItemDelay (Offset: 0x21A8938).
    // Jika PATCH_SWITCH di case 0 sudah cukup, Anda bisa mengomentari blok DobbyHook di bawah ini
    // agar tidak double-hook pada alamat yang sama
    void *motionSpeedAddr = (void *)getAbsoluteAddress(targetLibName, OBFUSCATE("0x280F50C"));
    LOGI(OBFUSCATE("motionSpeedAddr: %p"), motionSpeedAddr);
    if (motionSpeedAddr != nullptr) {
        int hookRet = DobbyHook(motionSpeedAddr, (void *)hook_Script_COM_MOTIONSPEED, (void **)&orig_Script_COM_MOTIONSPEED);
        LOGI(OBFUSCATE("DobbyHook motionSpeed ret=%d orig=%p"), hookRet, orig_Script_COM_MOTIONSPEED);
    }
    
    //Il2Cpp: Use RVA offset


#elif defined(__arm__)
    //Put your code here if you want the code to be compiled for armv7 only
#endif

    LOGI(OBFUSCATE("Done"));
}

__attribute__((constructor))
void lib_main() {
    std::thread(hack_thread).detach();
}

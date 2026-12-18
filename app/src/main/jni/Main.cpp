#include <pthread.h>
#include <unistd.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <jni.h>
#include <android/log.h>

#include "Includes/Logger.h"
#include "Includes/obfuscate.h"
#include "Includes/Utils.h"
#include "KittyMemory/MemoryPatch.h"

#ifndef LOG_TAG
#define LOG_TAG OBFUSCATE("IrunaMod")
#endif
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

namespace {

struct Patches {
    MemoryPatch itemDelayPatch;
} gPatches;

constexpr const char *kTargetLibName = "libil2cpp.so";
// ARM64: RET (C0035FD6) untuk bypass awal void setItemDelay(int type)
constexpr const char *kItemDelayHexArm64 = "C0035FD6";

uintptr_t g_il2cppBase = 0;
bool g_itemDelayEnabled = false;
pthread_mutex_t g_patchMutex = PTHREAD_MUTEX_INITIALIZER;

uintptr_t get_lib_base(const char *libName) {
    FILE *fp = fopen(OBFUSCATE("/proc/self/maps"), "r");
    if (!fp) {
        return 0;
    }

    char line[512];
    uintptr_t addr = 0;
    while (fgets(line, sizeof(line), fp)) {
        if (strstr(line, libName)) {
            addr = static_cast<uintptr_t>(strtoull(line, nullptr, 16));
            break;
        }
    }
    fclose(fp);
    return addr;
}

bool ensure_item_delay_patch_created() {
    if (g_il2cppBase == 0) {
        return false;
    }
    if (gPatches.itemDelayPatch.isValid()) {
        return true;
    }

    // Pakai Offset 0x21A8938 (bila di game ternyata pakai RVA, ganti ke "0x21AC938")
    uintptr_t itemDelayOffset = str2Offset(OBFUSCATE("0x21A8938"));
    gPatches.itemDelayPatch = MemoryPatch::createWithHex(
        g_il2cppBase + itemDelayOffset,
        std::string(OBFUSCATE("C0035FD6"))
    );

    bool valid = gPatches.itemDelayPatch.isValid();
    LOGI(OBFUSCATE("itemDelayPatch valid: %s (base=0x%lx, offset=0x%lx)"),
         valid ? "YES" : "NO",
         static_cast<unsigned long>(g_il2cppBase),
         static_cast<unsigned long>(itemDelayOffset));
    return valid;
}

void apply_item_delay_state(bool enable) {
    pthread_mutex_lock(&g_patchMutex);
    g_itemDelayEnabled = enable;

    if (g_il2cppBase == 0) {
        LOGI(OBFUSCATE("libil2cpp.so belum siap; state ItemDelay=%s disimpan"),
             enable ? "ON" : "OFF");
        pthread_mutex_unlock(&g_patchMutex);
        return;
    }

    if (!ensure_item_delay_patch_created()) {
        LOGE(OBFUSCATE("Gagal membuat MemoryPatch itemDelayPatch"));
        pthread_mutex_unlock(&g_patchMutex);
        return;
    }

    if (enable) {
        bool ok = gPatches.itemDelayPatch.Modify();
        LOGI(OBFUSCATE("ItemDelay PATCH ON: %s"), ok ? "OK" : "FAIL");
    } else {
        bool ok = gPatches.itemDelayPatch.Restore();
        LOGI(OBFUSCATE("ItemDelay PATCH OFF: %s"), ok ? "OK" : "FAIL");
    }

    pthread_mutex_unlock(&g_patchMutex);
}

void *hack_thread(void *) {
    while (g_il2cppBase == 0) {
        g_il2cppBase = get_lib_base(OBFUSCATE("libil2cpp.so"));
        sleep(1);
    }

    LOGI(OBFUSCATE("libil2cpp.so base: 0x%lx"), static_cast<unsigned long>(g_il2cppBase));

    pthread_mutex_lock(&g_patchMutex);
    bool pendingEnable = g_itemDelayEnabled;
    if (pendingEnable) {
        ensure_item_delay_patch_created();
        bool ok = gPatches.itemDelayPatch.Modify();
        LOGI(OBFUSCATE("ItemDelay pending PATCH ON: %s"), ok ? "OK" : "FAIL");
    }
    pthread_mutex_unlock(&g_patchMutex);

    return nullptr;
}

} // namespace

extern "C" {

JNIEXPORT jobjectArray JNICALL
Java_com_android_support_Menu_GetFeatureList(JNIEnv *env, jobject) {
    const char *features[] = {
        OBFUSCATE("Toggle_No Item Delay")
    };
    int total = static_cast<int>(sizeof(features) / sizeof(features[0]));

    jobjectArray ret = env->NewObjectArray(
        total,
        env->FindClass(OBFUSCATE("java/lang/String")),
        env->NewStringUTF("")
    );

    for (int i = 0; i < total; ++i) {
        env->SetObjectArrayElement(ret, i, env->NewStringUTF(features[i]));
    }
    return ret;
}

JNIEXPORT void JNICALL
Java_com_android_support_Menu_Changes(JNIEnv *, jobject, jint feature, jboolean value) {
    switch (feature) {
        case 0:
            apply_item_delay_state(value == JNI_TRUE);
            break;
        default:
            break;
    }
}

JNIEXPORT jstring JNICALL
Java_com_android_support_Menu_Icon(JNIEnv *env, jobject) {
    return env->NewStringUTF(OBFUSCATE(""));
}

JNIEXPORT jstring JNICALL
Java_com_android_support_Menu_IconWebViewData(JNIEnv *env, jobject) {
    return env->NewStringUTF(OBFUSCATE(""));
}

JNIEXPORT jobjectArray JNICALL
Java_com_android_support_Menu_SettingsList(JNIEnv *env, jobject) {
    const char *settings[] = {
        OBFUSCATE("Category_Iruna")
    };
    int total = static_cast<int>(sizeof(settings) / sizeof(settings[0]));

    jobjectArray ret = env->NewObjectArray(
        total,
        env->FindClass(OBFUSCATE("java/lang/String")),
        env->NewStringUTF("")
    );

    for (int i = 0; i < total; ++i) {
        env->SetObjectArrayElement(ret, i, env->NewStringUTF(settings[i]));
    }
    return ret;
}

JNIEXPORT jboolean JNICALL
Java_com_android_support_Menu_IsGameLibLoaded(JNIEnv *, jobject) {
    return (g_il2cppBase != 0) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_android_support_Menu_Init(JNIEnv *env, jobject thiz, jobject ctx, jobject title, jobject subtitle) {
    (void)env;
    (void)thiz;
    (void)ctx;
    (void)title;
    (void)subtitle;
}

} // extern "C"

__attribute__((constructor))
void lib_main() {
    pthread_t ptid;
    pthread_create(&ptid, nullptr, hack_thread, nullptr);
}

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM *vm, void *reserved) {
    (void)reserved;
    JNIEnv *env = nullptr;
    if (vm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6) != JNI_OK) {
        return JNI_ERR;
    }
    return JNI_VERSION_1_6;
}

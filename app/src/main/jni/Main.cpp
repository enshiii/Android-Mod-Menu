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
#include <cstdint>
#include <climits>
#include <time.h>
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
            OBFUSCATE("4_Toggle_Walkthrough Wall"),
            OBFUSCATE("5_SeekBar_Multi Atk (HIGH RISK)_1_100"),
            OBFUSCATE("6_SeekBar_Multi Skill (HIGH RISK)_1_5"),
            OBFUSCATE("7_SeekBar_Move speed_1_10"),
            OBFUSCATE("8_Button_Wind Ark(use tp town first)"),
            OBFUSCATE("9_Button_Wind Ark Boss"),
            OBFUSCATE("10_Toggle_Skip Event Boss"),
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

#define targetLibName OBFUSCATE("libil2cpp.so")

constexpr uintptr_t PLAYER_IS_FLY_OFFSET = 0xB4;
constexpr uintptr_t PLAYER_GM_SPEED_OFFSET = 0x258;

constexpr int32_t TARGET_WARP8_AREA_ID = 80000;
constexpr int32_t TARGET_WARP8_X       = 5000;
constexpr int32_t TARGET_WARP8_Z       = 5000;

constexpr int32_t TARGET_WARP9_AREA_ID = 80010;
constexpr int32_t TARGET_WARP9_X       = 5000;
constexpr int32_t TARGET_WARP9_Z       = 5000;

constexpr uint64_t AUTO_SKIP_MAX_AGE_MS = 1500;

std::atomic<bool> g_playerIsFly{false};
std::atomic<float> g_playerGmSpeed{1.0f};
std::atomic<bool> g_gmSpeedOverrideEnabled{false};
std::atomic<uintptr_t> g_lastPlayerInstance{0};
std::atomic<uintptr_t> g_lastWarpInstance{0};

std::atomic<bool> g_skipEventBoss{false};
std::atomic<uintptr_t> g_lastScriptMenuInstance{0};
std::atomic<uintptr_t> g_lastScriptRunnerInstance{0};
std::atomic<uintptr_t> g_lastScriptCtx{0};
std::atomic<uint64_t> g_lastScriptCtxMs{0};
std::atomic<uintptr_t> g_lastAutoSkippedCtx{0};
std::atomic<bool> g_autoSkipBusy{false};

void *(*orig_Player_get_Instance)() = nullptr;
void (*orig_Player_Move)(void *instance) = nullptr;
void (*orig_setWarp)(void *instance, int areaID, int warpX, int warpZ) = nullptr;
void (*orig_setScriptSkip)(void *instance, bool skip) = nullptr;
void (*orig_TestSkip)(void *instance) = nullptr;
bool (*orig_checkScriptSkip)(void *instance) = nullptr;
bool (*orig_GetSkipFlg)(void *instance) = nullptr;
void (*orig_skipStartSet)(void *instance) = nullptr;
void (*orig_Script_COM_SKIP_MODE)(void *instance, void *ctx) = nullptr;

static uint64_t monotonic_now_ms() {
    struct timespec ts {};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000ULL + static_cast<uint64_t>(ts.tv_nsec) / 1000000ULL;
}

static bool is_valid_ptr(void *instance, uintptr_t &outAddr) {
#if defined(__aarch64__)
    if (instance == nullptr) {
        return false;
    }
    uintptr_t addr = reinterpret_cast<uintptr_t>(instance);
    if (addr < 0x10000ULL || addr >= 0x0000800000000000ULL || (addr & 0x7ULL) != 0) {
        return false;
    }
    outAddr = addr;
    return true;
#else
    (void)instance;
    (void)outAddr;
    return false;
#endif
}

static bool apply_player_is_fly(void *instance, bool enable) {
    uintptr_t addr = 0;
    if (!is_valid_ptr(instance, addr)) {
        return false;
    }
    auto *isFlyPtr = reinterpret_cast<uint8_t *>(addr + PLAYER_IS_FLY_OFFSET);
    *isFlyPtr = enable ? 1 : 0;
    return true;
}

static bool apply_player_gm_speed(void *instance, float speed) {
    uintptr_t addr = 0;
    if (!is_valid_ptr(instance, addr)) {
        return false;
    }
    auto *gmSpeedPtr = reinterpret_cast<float *>(addr + PLAYER_GM_SPEED_OFFSET);
    *gmSpeedPtr = speed;
    return true;
}

void *hook_Player_get_Instance() {
    if (orig_Player_get_Instance != nullptr) {
        void *player = orig_Player_get_Instance();
        uintptr_t addr = 0;
        if (is_valid_ptr(player, addr)) {
            g_lastPlayerInstance.store(addr, std::memory_order_release);
        }
        return player;
    }
    return nullptr;
}

static void *resolve_player_instance() {
#if defined(__aarch64__)
    if (orig_Player_get_Instance != nullptr) {
        void *player = orig_Player_get_Instance();
        uintptr_t addr = 0;
        if (is_valid_ptr(player, addr)) {
            g_lastPlayerInstance.store(addr, std::memory_order_release);
            return player;
        }
    }
    uintptr_t lastInst = g_lastPlayerInstance.load(std::memory_order_acquire);
    if (lastInst >= 0x10000ULL) {
        return reinterpret_cast<void *>(lastInst);
    }
    return nullptr;
#else
    return nullptr;
#endif
}

static void sync_player_fields(void *instance) {
    uintptr_t addr = 0;
    if (!is_valid_ptr(instance, addr)) {
        return;
    }
    g_lastPlayerInstance.store(addr, std::memory_order_release);
    apply_player_is_fly(instance, g_playerIsFly.load(std::memory_order_acquire));
    if (g_gmSpeedOverrideEnabled.load(std::memory_order_acquire)) {
        apply_player_gm_speed(instance, g_playerGmSpeed.load(std::memory_order_acquire));
    }
}

void hook_Player_Move(void *instance) {
    sync_player_fields(instance);
    if (orig_Player_Move != nullptr) {
        orig_Player_Move(instance);
    }
}

void hook_setWarp(void *instance, int areaID, int warpX, int warpZ) {
    uintptr_t addr = 0;
    if (is_valid_ptr(instance, addr)) {
        g_lastWarpInstance.store(addr, std::memory_order_release);
    }
    if (orig_setWarp != nullptr) {
        orig_setWarp(instance, areaID, warpX, warpZ);
    }
}

static bool call_set_warp(int32_t areaID, int32_t warpX, int32_t warpZ) {
#if defined(__aarch64__)
    if (orig_setWarp == nullptr) {
        LOGI(OBFUSCATE("setWarp skipped: orig_setWarp is null"));
        return false;
    }

    uintptr_t warpInst = g_lastWarpInstance.load(std::memory_order_acquire);
    void *targetInst = (warpInst >= 0x10000ULL) ? reinterpret_cast<void *>(warpInst) : resolve_player_instance();
    if (targetInst == nullptr) {
        LOGI(OBFUSCATE("setWarp skipped: no valid instance"));
        return false;
    }

    orig_setWarp(targetInst, areaID, warpX, warpZ);
    LOGI(OBFUSCATE("setWarp called inst=0x%llx areaID=%d warpX=%d warpZ=%d"),
         static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(targetInst)),
         areaID, warpX, warpZ);
    return true;
#else
    (void)areaID;
    (void)warpX;
    (void)warpZ;
    return false;
#endif
}

void hook_setScriptSkip(void *instance, bool skip) {
    uintptr_t addr = 0;
    if (is_valid_ptr(instance, addr)) {
        g_lastScriptMenuInstance.store(addr, std::memory_order_release);
    }
    if (orig_setScriptSkip != nullptr) {
        orig_setScriptSkip(instance, skip);
    }
}

void hook_TestSkip(void *instance) {
    uintptr_t addr = 0;
    if (is_valid_ptr(instance, addr)) {
        g_lastScriptMenuInstance.store(addr, std::memory_order_release);
    }
    if (orig_TestSkip != nullptr) {
        orig_TestSkip(instance);
    }
}

bool hook_checkScriptSkip(void *instance) {
    uintptr_t addr = 0;
    if (is_valid_ptr(instance, addr)) {
        g_lastScriptMenuInstance.store(addr, std::memory_order_release);
    }
    return orig_checkScriptSkip ? orig_checkScriptSkip(instance) : false;
}

bool hook_GetSkipFlg(void *instance) {
    uintptr_t addr = 0;
    if (is_valid_ptr(instance, addr)) {
        g_lastScriptMenuInstance.store(addr, std::memory_order_release);
    }
    return orig_GetSkipFlg ? orig_GetSkipFlg(instance) : false;
}

void hook_Script_COM_SKIP_MODE(void *instance, void *ctx) {
    uintptr_t instAddr = 0;
    uintptr_t ctxAddr = 0;
    if (is_valid_ptr(instance, instAddr)) {
        g_lastScriptRunnerInstance.store(instAddr, std::memory_order_release);
    }
    if (is_valid_ptr(ctx, ctxAddr)) {
        g_lastScriptCtx.store(ctxAddr, std::memory_order_release);
        g_lastScriptCtxMs.store(monotonic_now_ms(), std::memory_order_release);
    }

    if (g_skipEventBoss.load(std::memory_order_acquire)) {
        LOGI(OBFUSCATE("SkipLog Script_COM_SKIP_MODE inst=0x%llx ctx=0x%llx"),
             static_cast<unsigned long long>(instAddr),
             static_cast<unsigned long long>(ctxAddr));
    }
    if (orig_Script_COM_SKIP_MODE != nullptr) {
        orig_Script_COM_SKIP_MODE(instance, ctx);
    }
}

void hook_skipStartSet(void *instance) {
    static thread_local bool inSkipTrigger = false;

    uintptr_t instAddr = 0;
    bool validInst = is_valid_ptr(instance, instAddr);

    if (g_skipEventBoss.load(std::memory_order_acquire) && !inSkipTrigger && orig_Script_COM_SKIP_MODE != nullptr) {
        uintptr_t runnerInst = g_lastScriptRunnerInstance.load(std::memory_order_acquire);
        uintptr_t ctxAddr = g_lastScriptCtx.load(std::memory_order_acquire);
        uint64_t ctxMs = g_lastScriptCtxMs.load(std::memory_order_acquire);
        uint64_t nowMs = monotonic_now_ms();
        uintptr_t lastDoneCtx = g_lastAutoSkippedCtx.load(std::memory_order_acquire);

        bool freshCtx = (ctxMs > 0) && (nowMs >= ctxMs) && ((nowMs - ctxMs) <= AUTO_SKIP_MAX_AGE_MS);
        uintptr_t dummyRunner = 0;
        uintptr_t dummyCtx = 0;
        bool expected = false;

        if (validInst && freshCtx &&
            is_valid_ptr(reinterpret_cast<void *>(runnerInst), dummyRunner) &&
            is_valid_ptr(reinterpret_cast<void *>(ctxAddr), dummyCtx) &&
            ctxAddr != lastDoneCtx &&
            g_autoSkipBusy.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
            inSkipTrigger = true;
            g_lastAutoSkippedCtx.store(ctxAddr, std::memory_order_release);
            LOGI(OBFUSCATE("AutoSkip trigger inst=0x%llx ctx=0x%llx"),
                 static_cast<unsigned long long>(dummyRunner),
                 static_cast<unsigned long long>(dummyCtx));
            orig_Script_COM_SKIP_MODE(reinterpret_cast<void *>(dummyRunner),
                                      reinterpret_cast<void *>(dummyCtx));
            inSkipTrigger = false;
            g_autoSkipBusy.store(false, std::memory_order_release);
        }
    }

    if (orig_skipStartSet != nullptr) {
        orig_skipStartSet(instance);
    }
}

std::atomic<int> g_monsterAttackRepeat{1};
void (*orig_MonsterToAttack)(void *instance, int monsterID, int skillID) = nullptr;

void hook_MonsterToAttack(void *instance, int monsterID, int skillID) {
    static thread_local bool inCall = false;

    if (orig_MonsterToAttack == nullptr) {
        return;
    }

    if (inCall) {
        orig_MonsterToAttack(instance, monsterID, skillID);
        return;
    }

    int repeatCount = g_monsterAttackRepeat.load(std::memory_order_acquire);
    if (repeatCount < 1) {
        repeatCount = 1;
    } else if (repeatCount > 100) {
        repeatCount = 100;
    }

    inCall = true;
    for (int i = 0; i < repeatCount; ++i) {
        orig_MonsterToAttack(instance, monsterID, skillID);
    }
    inCall = false;
}

std::atomic<int> g_skillUseRepeat{1};
void (*orig_SkillUse)(void *instance, int16_t skillID, int8_t skillLv, int32_t targetUUID, int8_t targetKind) = nullptr;

void hook_SkillUse(void *instance, int16_t skillID, int8_t skillLv, int32_t targetUUID, int8_t targetKind) {
    static thread_local bool inCall = false;

    if (orig_SkillUse == nullptr) {
        return;
    }

    if (inCall) {
        orig_SkillUse(instance, skillID, skillLv, targetUUID, targetKind);
        return;
    }

    int repeatCount = g_skillUseRepeat.load(std::memory_order_acquire);
    if (repeatCount < 1) {
        repeatCount = 1;
    } else if (repeatCount > 5) {
        repeatCount = 5;
    }

    inCall = true;
    for (int i = 0; i < repeatCount; ++i) {
        orig_SkillUse(instance, skillID, skillLv, targetUUID, targetKind);
    }
    inCall = false;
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
            PATCH_SWITCH(targetLibName, "0x21AC938", "C0 03 5F D6", boolean);
            break;
        case 1:
            isNoCastTimeEnabled = boolean;
            PATCH_SWITCH(targetLibName, "0x249394C", "00 00 80 52 C0 03 5F D6", boolean);
            break;
        case 2:
            PATCH_SWITCH(targetLibName, "0x24950F4", "00 00 80 52 C0 03 5F D6", boolean);
            break;
        case 3:
            PATCH_SWITCH(targetLibName, "0x24B5150", "00 00 80 52 C0 03 5F D6", boolean);
            break;
        case 4: {
            g_playerIsFly.store(boolean, std::memory_order_release);
            void *player = resolve_player_instance();
            if (player != nullptr) {
                apply_player_is_fly(player, boolean);
            }
            LOGI(OBFUSCATE("Walkthrough Wall (isFly) en=%d player=0x%llx"),
                 boolean ? 1 : 0,
                 static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(player)));
            break;
        }
        case 5: {
            int v = value;
            if (v < 1) v = 1;
            if (v > 100) v = 100;
            g_monsterAttackRepeat.store(v, std::memory_order_release);
            break;
        }
        case 6: {
            int v = value;
            if (v < 1) v = 1;
            if (v > 5) v = 5;
            g_skillUseRepeat.store(v, std::memory_order_release);
            break;
        }
        case 7: {
            int v = value;
            if (v < 1) v = 1;
            if (v > 10) v = 10;
            float speed = static_cast<float>(v);
            g_playerGmSpeed.store(speed, std::memory_order_release);
            g_gmSpeedOverrideEnabled.store(v > 1, std::memory_order_release);
            void *player = resolve_player_instance();
            if (player != nullptr) {
                apply_player_gm_speed(player, speed);
            }
            LOGI(OBFUSCATE("GM Speed (m_gmSpeed) val=%d player=0x%llx"),
                 v,
                 static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(player)));
            break;
        }
        case 8: {
            call_set_warp(TARGET_WARP8_AREA_ID, TARGET_WARP8_X, TARGET_WARP8_Z);
            break;
        }
        case 9: {
            call_set_warp(TARGET_WARP9_AREA_ID, TARGET_WARP9_X, TARGET_WARP9_Z);
            break;
        }
        case 10: {
            g_skipEventBoss.store(boolean, std::memory_order_release);
            if (!boolean) {
                g_lastAutoSkippedCtx.store(0, std::memory_order_release);
            }
            uintptr_t menuInst = g_lastScriptMenuInstance.load(std::memory_order_acquire);
            LOGI(OBFUSCATE("Skip Event Boss en=%d menuInst=0x%llx"),
                 boolean ? 1 : 0,
                 static_cast<unsigned long long>(menuInst));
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
    void *playerGetInstanceAddr = (void *)getAbsoluteAddress(targetLibName, OBFUSCATE("0x21B6B58"));
    if (playerGetInstanceAddr != nullptr) {
        int retGetInst = DobbyHook(playerGetInstanceAddr, (void *)hook_Player_get_Instance, (void **)&orig_Player_get_Instance);
        LOGI(OBFUSCATE("DobbyHook Player_get_Instance ret=%d orig=0x%llx"),
             retGetInst,
             static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(orig_Player_get_Instance)));
    }

    void *playerMoveAddr = (void *)getAbsoluteAddress(targetLibName, OBFUSCATE("0x21CD930"));
    if (playerMoveAddr != nullptr) {
        int retMove = DobbyHook(playerMoveAddr, (void *)hook_Player_Move, (void **)&orig_Player_Move);
        LOGI(OBFUSCATE("DobbyHook Player_Move ret=%d orig=0x%llx"),
             retMove,
             static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(orig_Player_Move)));
    }

    void *setWarpAddr = (void *)getAbsoluteAddress(targetLibName, OBFUSCATE("0x28D42C4"));
    if (setWarpAddr != nullptr) {
        int retWarp = DobbyHook(setWarpAddr, (void *)hook_setWarp, (void **)&orig_setWarp);
        LOGI(OBFUSCATE("DobbyHook setWarp ret=%d orig=0x%llx"),
             retWarp,
             static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(orig_setWarp)));
    }

    void *setScriptSkipAddr = (void *)getAbsoluteAddress(targetLibName, OBFUSCATE("0x28D4108"));
    if (setScriptSkipAddr != nullptr) {
        int ret = DobbyHook(setScriptSkipAddr, (void *)hook_setScriptSkip, (void **)&orig_setScriptSkip);
        LOGI(OBFUSCATE("DobbyHook setScriptSkip ret=%d orig=0x%llx"),
             ret,
             static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(orig_setScriptSkip)));
    }

    void *testSkipAddr = (void *)getAbsoluteAddress(targetLibName, OBFUSCATE("0x28D421C"));
    if (testSkipAddr != nullptr) {
        int ret = DobbyHook(testSkipAddr, (void *)hook_TestSkip, (void **)&orig_TestSkip);
        LOGI(OBFUSCATE("DobbyHook TestSkip ret=%d orig=0x%llx"),
             ret,
             static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(orig_TestSkip)));
    }

    void *checkScriptSkipAddr = (void *)getAbsoluteAddress(targetLibName, OBFUSCATE("0x28D59D4"));
    if (checkScriptSkipAddr != nullptr) {
        int ret = DobbyHook(checkScriptSkipAddr, (void *)hook_checkScriptSkip, (void **)&orig_checkScriptSkip);
        LOGI(OBFUSCATE("DobbyHook checkScriptSkip ret=%d orig=0x%llx"),
             ret,
             static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(orig_checkScriptSkip)));
    }

    void *getSkipFlgAddr = (void *)getAbsoluteAddress(targetLibName, OBFUSCATE("0x28D6400"));
    if (getSkipFlgAddr != nullptr) {
        int ret = DobbyHook(getSkipFlgAddr, (void *)hook_GetSkipFlg, (void **)&orig_GetSkipFlg);
        LOGI(OBFUSCATE("DobbyHook GetSkipFlg ret=%d orig=0x%llx"),
             ret,
             static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(orig_GetSkipFlg)));
    }

    void *skipStartSetAddr = (void *)getAbsoluteAddress(targetLibName, OBFUSCATE("0x2818530"));
    if (skipStartSetAddr != nullptr) {
        int ret = DobbyHook(skipStartSetAddr, (void *)hook_skipStartSet, (void **)&orig_skipStartSet);
        LOGI(OBFUSCATE("DobbyHook skipStartSet ret=%d orig=0x%llx"),
             ret,
             static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(orig_skipStartSet)));
    }

    void *scriptSkipModeAddr = (void *)getAbsoluteAddress(targetLibName, OBFUSCATE("0x27EEE54"));
    if (scriptSkipModeAddr != nullptr) {
        int ret = DobbyHook(scriptSkipModeAddr, (void *)hook_Script_COM_SKIP_MODE, (void **)&orig_Script_COM_SKIP_MODE);
        LOGI(OBFUSCATE("DobbyHook Script_COM_SKIP_MODE ret=%d orig=0x%llx"),
             ret,
             static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(orig_Script_COM_SKIP_MODE)));
    }

    void *monsterAttackAddr = (void *)getAbsoluteAddress(targetLibName, OBFUSCATE("0x208CB84"));
    if (monsterAttackAddr != nullptr) {
        int ret = DobbyHook(monsterAttackAddr, (void *)hook_MonsterToAttack, (void **)&orig_MonsterToAttack);
        LOGI(OBFUSCATE("DobbyHook MonsterToAttack ret=%d orig=0x%llx"),
             ret,
             static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(orig_MonsterToAttack)));
    }

    void *skillUseAddr = (void *)getAbsoluteAddress(targetLibName, OBFUSCATE("0x208CBFC"));
    if (skillUseAddr != nullptr) {
        int ret = DobbyHook(skillUseAddr, (void *)hook_SkillUse, (void **)&orig_SkillUse);
        LOGI(OBFUSCATE("DobbyHook SkillUse ret=%d orig=0x%llx"),
             ret,
             static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(orig_SkillUse)));
    }
#elif defined(__arm__)
#endif

    LOGI(OBFUSCATE("Done"));
}

__attribute__((constructor))
void lib_main() {
    std::thread(hack_thread).detach();
}

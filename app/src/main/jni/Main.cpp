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
            OBFUSCATE("7_SeekBar_GM Speed_1_10"),
            OBFUSCATE("8_Toggle_Log Map Info"),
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

// com.asobimo.iruna.Model.Player -> public bool isFly; // 0xB4
constexpr uintptr_t PLAYER_IS_FLY_OFFSET = 0xB4;
// com.asobimo.iruna.Model.Player -> public float m_gmSpeed; // 0x258
constexpr uintptr_t PLAYER_GM_SPEED_OFFSET = 0x258;

std::atomic<bool> g_playerIsFly{false};
std::atomic<float> g_playerGmSpeed{1.0f};
std::atomic<bool> g_gmSpeedOverrideEnabled{false};
std::atomic<uintptr_t> g_lastPlayerInstance{0};
std::atomic<uintptr_t> g_lastMapInstance{0};

std::atomic<bool> g_logMapChanges{false};
std::atomic<int32_t> g_lastWarpX{INT32_MIN};
std::atomic<int32_t> g_lastWarpZ{INT32_MIN};

// RVA: 0x21B6B58 Offset: 0x21B2B58 VA: 0x21B6B58
// public static Player get_Instance() { }
void *(*orig_Player_get_Instance)() = nullptr;

// RVA: 0x21CD930 Offset: 0x21C9930 VA: 0x21CD930
// public void Move() { }
void (*orig_Player_Move)(void *instance) = nullptr;

// RVA: 0x2814BC8 Offset: 0x2810BC8 VA: 0x2814BC8
// public int CheckWarp(int x, int y) { }
int (*orig_CheckWarp)(void *instance, int x, int y) = nullptr;

// RVA: 0x28152E4 Offset: 0x28112E4 VA: 0x28152E4
// private void mapInfoLoad(string zipFolderPath, string filePath) { }
void (*orig_mapInfoLoad)(void *instance, void *zipFolderPath, void *filePath) = nullptr;

static bool is_valid_player_ptr(void *instance, uintptr_t &outAddr) {
#if defined(__aarch64__)
    if (instance == nullptr) {
        return false;
    }
    uintptr_t addr = reinterpret_cast<uintptr_t>(instance);
    if (addr < 0x10000) {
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
    if (!is_valid_player_ptr(instance, addr)) {
        return false;
    }
    auto *isFlyPtr = reinterpret_cast<uint8_t *>(addr + PLAYER_IS_FLY_OFFSET);
    *isFlyPtr = enable ? 1 : 0;
    return true;
}

static bool apply_player_gm_speed(void *instance, float speed) {
    uintptr_t addr = 0;
    if (!is_valid_player_ptr(instance, addr)) {
        return false;
    }
    auto *gmSpeedPtr = reinterpret_cast<float *>(addr + PLAYER_GM_SPEED_OFFSET);
    *gmSpeedPtr = speed;
    return true;
}

static void *resolve_player_instance() {
#if defined(__aarch64__)
    if (orig_Player_get_Instance != nullptr) {
        void *player = orig_Player_get_Instance();
        uintptr_t addr = 0;
        if (is_valid_player_ptr(player, addr)) {
            g_lastPlayerInstance.store(addr, std::memory_order_release);
            return player;
        }
    }
    uintptr_t lastInst = g_lastPlayerInstance.load(std::memory_order_acquire);
    if (lastInst >= 0x10000) {
        return reinterpret_cast<void *>(lastInst);
    }
    return nullptr;
#else
    return nullptr;
#endif
}

static void sync_player_fields(void *instance) {
    uintptr_t addr = 0;
    if (!is_valid_player_ptr(instance, addr)) {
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

int hook_CheckWarp(void *instance, int x, int y) {
    uintptr_t addr = 0;
    if (is_valid_player_ptr(instance, addr)) {
        g_lastMapInstance.store(addr, std::memory_order_release);
    }
    int ret = orig_CheckWarp ? orig_CheckWarp(instance, x, y) : 0;
    if (g_logMapChanges.load(std::memory_order_acquire)) {
        int prevX = g_lastWarpX.load(std::memory_order_acquire);
        int prevZ = g_lastWarpZ.load(std::memory_order_acquire);
        if (x != prevX || y != prevZ) {
            g_lastWarpX.store(x, std::memory_order_release);
            g_lastWarpZ.store(y, std::memory_order_release);
            LOGI(OBFUSCATE("MapInfo CheckWarp inst=%p warpX=%d warpZ=%d ret=%d"),
                 instance, x, y, ret);
        }
    }
    return ret;
}

void hook_mapInfoLoad(void *instance, void *zipFolderPath, void *filePath) {
    uintptr_t addr = 0;
    if (is_valid_player_ptr(instance, addr)) {
        g_lastMapInstance.store(addr, std::memory_order_release);
    }
    if (g_logMapChanges.load(std::memory_order_acquire)) {
        LOGI(OBFUSCATE("MapInfo mapInfoLoad inst=%p zip=%p file=%p"),
             instance, zipFolderPath, filePath);
    }
    if (orig_mapInfoLoad != nullptr) {
        orig_mapInfoLoad(instance, zipFolderPath, filePath);
    }
}

// RVA: 0x208CB84 Offset: 0x2088B84 VA: 0x208CB84
// public void MonsterToAttack(int monsterID, int skillID) { }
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

// RVA: 0x208CBFC Offset: 0x2088BFC VA: 0x208CBFC
// public void SkillUse(short skillID, sbyte skillLv, int targetUUID, sbyte targetKind) { }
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
        case 3:
            // RVA: 0x24B5150 Offset: 0x24B1150 VA: 0x24B5150
            // public int getSkillMotion(int skillID) -> mov w0, #0; ret
            PATCH_SWITCH(targetLibName, "0x24B5150", "00 00 80 52 C0 03 5F D6", boolean);
            break;
        case 4: {
            g_playerIsFly.store(boolean, std::memory_order_release);
            void *player = resolve_player_instance();
            if (player != nullptr) {
                apply_player_is_fly(player, boolean);
            }
            LOGI(OBFUSCATE("Walkthrough Wall (isFly) en=%d player=%p"), boolean ? 1 : 0, player);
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
            LOGI(OBFUSCATE("GM Speed (m_gmSpeed) val=%d player=%p"), v, player);
            break;
        }
        case 8: {
            g_logMapChanges.store(boolean, std::memory_order_release);
            if (boolean) {
                uintptr_t mapInst = g_lastMapInstance.load(std::memory_order_acquire);
                LOGI(OBFUSCATE("MapInfo enabled lastMapInst=%p lastWarp=(%d,%d)"),
                     reinterpret_cast<void *>(mapInst),
                     g_lastWarpX.load(std::memory_order_acquire),
                     g_lastWarpZ.load(std::memory_order_acquire));
            }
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
        int retGetInst = DobbyHook(playerGetInstanceAddr, nullptr, (void **)&orig_Player_get_Instance);
        LOGI(OBFUSCATE("DobbyHook Player_get_Instance ret=%d orig=%p"), retGetInst, orig_Player_get_Instance);
    }

    void *playerMoveAddr = (void *)getAbsoluteAddress(targetLibName, OBFUSCATE("0x21CD930"));
    if (playerMoveAddr != nullptr) {
        int retMove = DobbyHook(playerMoveAddr, (void *)hook_Player_Move, (void **)&orig_Player_Move);
        LOGI(OBFUSCATE("DobbyHook Player_Move ret=%d orig=%p"), retMove, orig_Player_Move);
    }

    void *checkWarpAddr = (void *)getAbsoluteAddress(targetLibName, OBFUSCATE("0x2814BC8"));
    if (checkWarpAddr != nullptr) {
        int retWarp = DobbyHook(checkWarpAddr, (void *)hook_CheckWarp, (void **)&orig_CheckWarp);
        LOGI(OBFUSCATE("DobbyHook CheckWarp ret=%d orig=%p"), retWarp, orig_CheckWarp);
    }

    void *mapInfoLoadAddr = (void *)getAbsoluteAddress(targetLibName, OBFUSCATE("0x28152E4"));
    if (mapInfoLoadAddr != nullptr) {
        int retMapLoad = DobbyHook(mapInfoLoadAddr, (void *)hook_mapInfoLoad, (void **)&orig_mapInfoLoad);
        LOGI(OBFUSCATE("DobbyHook mapInfoLoad ret=%d orig=%p"), retMapLoad, orig_mapInfoLoad);
    }

    void *monsterAttackAddr = (void *)getAbsoluteAddress(targetLibName, OBFUSCATE("0x208CB84"));
    if (monsterAttackAddr != nullptr) {
        int ret = DobbyHook(monsterAttackAddr, (void *)hook_MonsterToAttack, (void **)&orig_MonsterToAttack);
        LOGI(OBFUSCATE("DobbyHook MonsterToAttack ret=%d orig=%p"), ret, orig_MonsterToAttack);
    }

    void *skillUseAddr = (void *)getAbsoluteAddress(targetLibName, OBFUSCATE("0x208CBFC"));
    if (skillUseAddr != nullptr) {
        int ret = DobbyHook(skillUseAddr, (void *)hook_SkillUse, (void **)&orig_SkillUse);
        LOGI(OBFUSCATE("DobbyHook SkillUse ret=%d orig=%p"), ret, orig_SkillUse);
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
80 52 C0 03 5F D6", boolean);
            break;
        case 4: {
            g_playerIsFly.store(boolean, std::memory_order_release);
            void *player = resolve_player_instance();
            if (player != nullptr) {
                apply_player_is_fly(player, boolean);
            }
            LOGI(OBFUSCATE("Walkthrough Wall (isFly) en=%d player=%p"), boolean ? 1 : 0, player);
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
            LOGI(OBFUSCATE("GM Speed (m_gmSpeed) val=%d player=%p"), v, player);
            break;
        }
        case 8: {
            g_logMapChanges.store(boolean, std::memory_order_release);
            if (boolean) {
                uintptr_t mapBase = g_lastMapInstance.load(std::memory_order_acquire);
                if (mapBase < 0x10000) {
                    void *player = resolve_player_instance();
                    mapBase = reinterpret_cast<uintptr_t>(player);
                }
                log_map_info(mapBase, true);
            }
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
        int retGetInst = DobbyHook(playerGetInstanceAddr, nullptr, (void **)&orig_Player_get_Instance);
        LOGI(OBFUSCATE("DobbyHook Player_get_Instance ret=%d orig=%p"), retGetInst, orig_Player_get_Instance);
    }

    void *playerMoveAddr = (void *)getAbsoluteAddress(targetLibName, OBFUSCATE("0x21CD930"));
    if (playerMoveAddr != nullptr) {
        int retMove = DobbyHook(playerMoveAddr, (void *)hook_Player_Move, (void **)&orig_Player_Move);
        LOGI(OBFUSCATE("DobbyHook Player_Move ret=%d orig=%p"), retMove, orig_Player_Move);
    }

    void *monsterAttackAddr = (void *)getAbsoluteAddress(targetLibName, OBFUSCATE("0x208CB84"));
    if (monsterAttackAddr != nullptr) {
        int ret = DobbyHook(monsterAttackAddr, (void *)hook_MonsterToAttack, (void **)&orig_MonsterToAttack);
        LOGI(OBFUSCATE("DobbyHook MonsterToAttack ret=%d orig=%p"), ret, orig_MonsterToAttack);
    }

    void *skillUseAddr = (void *)getAbsoluteAddress(targetLibName, OBFUSCATE("0x208CBFC"));
    if (skillUseAddr != nullptr) {
        int ret = DobbyHook(skillUseAddr, (void *)hook_SkillUse, (void **)&orig_SkillUse);
        LOGI(OBFUSCATE("DobbyHook SkillUse ret=%d orig=%p"), ret, orig_SkillUse);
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

#include "xinput_hooks.hpp"
#include "config.hpp"
#include "log.hpp"
#include "MinHook.h"
#include <xinput.h>
#include <atomic>
#include <cstring>

namespace ngw {
namespace {

constexpr size_t kMaxXInputMods = 5;
const wchar_t* kXInputDlls[kMaxXInputMods] = {
    L"xinput1_4.dll",
    L"xinput1_3.dll",
    L"xinput9_1_0.dll",
    L"xinput1_2.dll",
    L"xinput1_1.dll",
};

using XInputGetState_t              = DWORD (WINAPI*)(DWORD, XINPUT_STATE*);
using XInputSetState_t              = DWORD (WINAPI*)(DWORD, XINPUT_VIBRATION*);
using XInputGetCapabilities_t       = DWORD (WINAPI*)(DWORD, DWORD, XINPUT_CAPABILITIES*);
using XInputGetBatteryInformation_t = DWORD (WINAPI*)(DWORD, BYTE, XINPUT_BATTERY_INFORMATION*);

struct XInputSlotHooks {
    HMODULE                       mod               = nullptr;
    void*                         pGetState         = nullptr;
    void*                         pGetStateEx       = nullptr;
    void*                         pSetState         = nullptr;
    void*                         pGetCapabilities  = nullptr;
    void*                         pGetBattery       = nullptr;
    XInputGetState_t              oGetState         = nullptr;
    XInputGetState_t              oGetStateEx       = nullptr;
    XInputSetState_t              oSetState         = nullptr;
    XInputGetCapabilities_t       oGetCapabilities  = nullptr;
    XInputGetBatteryInformation_t oGetBattery       = nullptr;
};

XInputSlotHooks g_mods[kMaxXInputMods]{};
SRWLOCK g_xinputLock = SRWLOCK_INIT;

bool IsSlotAllowed(DWORD dwUserIndex) {
    return dwUserIndex < 4 && g_cfg.xinputAllowed[dwUserIndex];
}

template <size_t Idx>
DWORD WINAPI Hk_XInputGetState(DWORD dwUserIndex, XINPUT_STATE* pState) {
    if (!IsSlotAllowed(dwUserIndex)) {
        if (pState) std::memset(pState, 0, sizeof(*pState));
        return ERROR_DEVICE_NOT_CONNECTED;
    }
    LogOnce("xinput_getstate", "[XInput] Active (slot %lu allowed)", dwUserIndex);
    return g_mods[Idx].oGetState(dwUserIndex, pState);
}

template <size_t Idx>
DWORD WINAPI Hk_XInputGetStateEx(DWORD dwUserIndex, XINPUT_STATE* pState) {
    if (!IsSlotAllowed(dwUserIndex)) {
        if (pState) std::memset(pState, 0, sizeof(*pState));
        return ERROR_DEVICE_NOT_CONNECTED;
    }
    LogOnce("xinput_getstateex", "[XInput] GetStateEx active (slot %lu allowed)", dwUserIndex);
    return g_mods[Idx].oGetStateEx(dwUserIndex, pState);
}

template <size_t Idx>
DWORD WINAPI Hk_XInputSetState(DWORD dwUserIndex, XINPUT_VIBRATION* pVibration) {
    if (!IsSlotAllowed(dwUserIndex)) return ERROR_DEVICE_NOT_CONNECTED;
    return g_mods[Idx].oSetState(dwUserIndex, pVibration);
}

template <size_t Idx>
DWORD WINAPI Hk_XInputGetCapabilities(DWORD dwUserIndex, DWORD dwFlags, XINPUT_CAPABILITIES* pCaps) {
    if (!IsSlotAllowed(dwUserIndex)) {
        if (pCaps) std::memset(pCaps, 0, sizeof(*pCaps));
        return ERROR_DEVICE_NOT_CONNECTED;
    }
    return g_mods[Idx].oGetCapabilities(dwUserIndex, dwFlags, pCaps);
}

template <size_t Idx>
DWORD WINAPI Hk_XInputGetBatteryInformation(DWORD dwUserIndex, BYTE devType, XINPUT_BATTERY_INFORMATION* pBat) {
    if (!IsSlotAllowed(dwUserIndex)) {
        if (pBat) std::memset(pBat, 0, sizeof(*pBat));
        return ERROR_DEVICE_NOT_CONNECTED;
    }
    return g_mods[Idx].oGetBattery(dwUserIndex, devType, pBat);
}

template <typename T>
bool HookOrRehookProc(void*& trackedTarget, void* proc, void* detour, T* orig, bool forceRehook) {
    if (!proc) return false;
    if (trackedTarget == proc && !forceRehook) return false;

    if (trackedTarget == proc && forceRehook) {
        MH_DisableHook(proc);
        MH_RemoveHook(proc);
    }

    MH_STATUS s = MH_CreateHook(proc, detour, reinterpret_cast<void**>(orig));
    if (s == MH_OK || s == MH_ERROR_ALREADY_CREATED) {
        if (MH_EnableHook(proc) == MH_OK) {
            trackedTarget = proc;
            return true;
        }
    }
    return false;
}

template <size_t Idx>
bool InstallForSlot(bool forceRehook) {
    HMODULE mod = GetModuleHandleW(kXInputDlls[Idx]);
    if (!mod) return false;

    auto& slot = g_mods[Idx];
    bool isNewMod = (slot.mod != mod);
    if (!isNewMod && !forceRehook) return false;

    bool didAny = false;
    didAny |= HookOrRehookProc(slot.pGetState,
                               reinterpret_cast<void*>(GetProcAddress(mod, "XInputGetState")),
                               reinterpret_cast<void*>(&Hk_XInputGetState<Idx>),
                               &slot.oGetState, forceRehook && !isNewMod);
    didAny |= HookOrRehookProc(slot.pGetStateEx,
                               reinterpret_cast<void*>(GetProcAddress(mod, MAKEINTRESOURCEA(100))),
                               reinterpret_cast<void*>(&Hk_XInputGetStateEx<Idx>),
                               &slot.oGetStateEx, forceRehook && !isNewMod);
    didAny |= HookOrRehookProc(slot.pSetState,
                               reinterpret_cast<void*>(GetProcAddress(mod, "XInputSetState")),
                               reinterpret_cast<void*>(&Hk_XInputSetState<Idx>),
                               &slot.oSetState, forceRehook && !isNewMod);
    didAny |= HookOrRehookProc(slot.pGetCapabilities,
                               reinterpret_cast<void*>(GetProcAddress(mod, "XInputGetCapabilities")),
                               reinterpret_cast<void*>(&Hk_XInputGetCapabilities<Idx>),
                               &slot.oGetCapabilities, forceRehook && !isNewMod);
    didAny |= HookOrRehookProc(slot.pGetBattery,
                               reinterpret_cast<void*>(GetProcAddress(mod, "XInputGetBatteryInformation")),
                               reinterpret_cast<void*>(&Hk_XInputGetBatteryInformation<Idx>),
                               &slot.oGetBattery, forceRehook && !isNewMod);

    if (isNewMod && didAny) {
        slot.mod = mod;
        Log("[XInput] Hooked %s (AllowedSlots=[%d,%d,%d,%d])",
            Narrow(kXInputDlls[Idx]).c_str(),
            g_cfg.xinputAllowed[0], g_cfg.xinputAllowed[1],
            g_cfg.xinputAllowed[2], g_cfg.xinputAllowed[3]);
    }
    return didAny;
}

std::atomic<ULONGLONG> g_lastRehookTick{0};

} // namespace

bool TryInstallXInputHooks() {
    if (!g_cfg.xinputEnable) return false;

    bool forceRehook = false;
    if (g_cfg.xinputRehook) {
        ULONGLONG now = GetTickCount64();
        ULONGLONG prev = g_lastRehookTick.load(std::memory_order_relaxed);
        if (prev != 0 && (now - prev) >= 3000) {
            if (g_lastRehookTick.compare_exchange_strong(prev, now))
                forceRehook = true;
        } else if (prev == 0) {
            g_lastRehookTick.store(now, std::memory_order_relaxed);
        }
    }

    AcquireSRWLockExclusive(&g_xinputLock);
    bool any = false;
    any |= InstallForSlot<0>(forceRehook);
    any |= InstallForSlot<1>(forceRehook);
    any |= InstallForSlot<2>(forceRehook);
    any |= InstallForSlot<3>(forceRehook);
    any |= InstallForSlot<4>(forceRehook);
    ReleaseSRWLockExclusive(&g_xinputLock);
    return any;
}

}

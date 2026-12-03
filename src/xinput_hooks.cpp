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

// Maps a game's logical XInput user index (0..3) to the physical slot allowed for this instance.
// Returns -1 if this logical slot is not assigned / blocked.
int MapLogicalToPhysicalSlot(DWORD gameIndex) {
    if (gameIndex >= 4) return -1;

    if (g_cfg.xinputRemapToSlot0) {
        if (static_cast<int>(gameIndex) >= g_cfg.xinputAllowedCount) return -1;
        return g_cfg.xinputAllowedSlots[gameIndex];
    }

    // Preserve physical slot numbers; allow only if present in AllowedSlots.
    for (int i = 0; i < g_cfg.xinputAllowedCount; ++i) {
        if (g_cfg.xinputAllowedSlots[i] == static_cast<int>(gameIndex))
            return static_cast<int>(gameIndex);
    }
    return -1;
}

template <size_t Idx>
DWORD WINAPI Hk_XInputGetState(DWORD dwUserIndex, XINPUT_STATE* pState) {
    int phys = MapLogicalToPhysicalSlot(dwUserIndex);
    if (phys < 0) {
        if (pState) std::memset(pState, 0, sizeof(*pState));
        return ERROR_DEVICE_NOT_CONNECTED;
    }
    LogOnce("xinput_getstate", "[XInput] Active (logical %lu -> physical %d)", dwUserIndex, phys);
    return g_mods[Idx].oGetState(static_cast<DWORD>(phys), pState);
}

template <size_t Idx>
DWORD WINAPI Hk_XInputGetStateEx(DWORD dwUserIndex, XINPUT_STATE* pState) {
    int phys = MapLogicalToPhysicalSlot(dwUserIndex);
    if (phys < 0) {
        if (pState) std::memset(pState, 0, sizeof(*pState));
        return ERROR_DEVICE_NOT_CONNECTED;
    }
    LogOnce("xinput_getstateex", "[XInput] GetStateEx active (logical %lu -> physical %d)", dwUserIndex, phys);
    return g_mods[Idx].oGetStateEx(static_cast<DWORD>(phys), pState);
}

template <size_t Idx>
DWORD WINAPI Hk_XInputSetState(DWORD dwUserIndex, XINPUT_VIBRATION* pVibration) {
    int phys = MapLogicalToPhysicalSlot(dwUserIndex);
    if (phys < 0) return ERROR_DEVICE_NOT_CONNECTED;
    if (g_cfg.xinputDisableRumble) {
        XINPUT_VIBRATION zero{};
        return g_mods[Idx].oSetState(static_cast<DWORD>(phys), &zero);
    }
    return g_mods[Idx].oSetState(static_cast<DWORD>(phys), pVibration);
}

template <size_t Idx>
DWORD WINAPI Hk_XInputGetCapabilities(DWORD dwUserIndex, DWORD dwFlags, XINPUT_CAPABILITIES* pCaps) {
    int phys = MapLogicalToPhysicalSlot(dwUserIndex);
    if (phys < 0) {
        if (pCaps) std::memset(pCaps, 0, sizeof(*pCaps));
        return ERROR_DEVICE_NOT_CONNECTED;
    }
    return g_mods[Idx].oGetCapabilities(static_cast<DWORD>(phys), dwFlags, pCaps);
}

template <size_t Idx>
DWORD WINAPI Hk_XInputGetBatteryInformation(DWORD dwUserIndex, BYTE devType, XINPUT_BATTERY_INFORMATION* pBat) {
    int phys = MapLogicalToPhysicalSlot(dwUserIndex);
    if (phys < 0) {
        if (pBat) std::memset(pBat, 0, sizeof(*pBat));
        return ERROR_DEVICE_NOT_CONNECTED;
    }
    return g_mods[Idx].oGetBattery(static_cast<DWORD>(phys), devType, pBat);
}

template <typename T>
bool HookOrRehookProc(void*& trackedTarget, void* proc, void* detour, T* orig, bool forceRehook) {
    if (!proc) return false;
    if (trackedTarget == proc && !forceRehook) return false;

    if (trackedTarget == proc && forceRehook) {
        // Re-enable in case another wrapper patched over our jump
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
    // Ordinal 100 = XInputGetStateEx (undocumented, includes Guide button)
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
        Log("[XInput] Hooked %s (RemapToPlayerOne=%d, AllowedCount=%d)",
            Narrow(kXInputDlls[Idx]).c_str(), g_cfg.xinputRemapToSlot0, g_cfg.xinputAllowedCount);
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

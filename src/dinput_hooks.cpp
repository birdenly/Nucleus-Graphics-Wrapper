#include "dinput_hooks.hpp"
#include "config.hpp"
#include "log.hpp"
#include "MinHook.h"
#include <unknwn.h>
#include <atomic>
#include <unordered_set>

namespace ngw {
namespace {

constexpr DWORD kDISCL_EXCLUSIVE    = 0x00000001;
constexpr DWORD kDISCL_NONEXCLUSIVE = 0x00000002;
constexpr DWORD kDISCL_FOREGROUND   = 0x00000004;
constexpr DWORD kDISCL_BACKGROUND   = 0x00000008;

std::atomic<bool> g_diHooked{false};
std::atomic<bool> g_di8Hooked{false};
SRWLOCK g_vtableLock = SRWLOCK_INIT;
std::unordered_set<void*> g_hookedVtables;

using DirectInputCreateA_t  = HRESULT (WINAPI*)(HINSTANCE, DWORD, void**, IUnknown*);
using DirectInputCreateW_t  = HRESULT (WINAPI*)(HINSTANCE, DWORD, void**, IUnknown*);
using DirectInputCreateEx_t = HRESULT (WINAPI*)(HINSTANCE, DWORD, REFIID, void**, IUnknown*);
using DirectInput8Create_t  = HRESULT (WINAPI*)(HINSTANCE, DWORD, REFIID, void**, IUnknown*);

// IDirectInput*::CreateDevice is vtable slot 3 on both DI1-7 and DI8.
// IDirectInputDevice*::SetCooperativeLevel is vtable slot 13 on both DI1-7 and DI8.
using DI_CreateDevice_t        = HRESULT (STDMETHODCALLTYPE*)(void*, REFGUID, void**, IUnknown*);
using DIDev_SetCoopLevel_t     = HRESULT (STDMETHODCALLTYPE*)(void*, HWND, DWORD);

DirectInputCreateA_t  o_DirectInputCreateA  = nullptr;
DirectInputCreateW_t  o_DirectInputCreateW  = nullptr;
DirectInputCreateEx_t o_DirectInputCreateEx = nullptr;
DirectInput8Create_t  o_DirectInput8Create  = nullptr;
DI_CreateDevice_t     o_CreateDevice        = nullptr;
DIDev_SetCoopLevel_t  o_SetCoopLevel        = nullptr;

template <typename T>
void HookVtableSlot(void* iface, size_t slot, void* detour, T* orig, const char* name) {
    if (!iface) return;
    void** vtbl = *reinterpret_cast<void***>(iface);
    if (!vtbl) return;
    void* target = vtbl[slot];
    if (!target) return;

    AcquireSRWLockExclusive(&g_vtableLock);
    bool already = !g_hookedVtables.insert(target).second;
    ReleaseSRWLockExclusive(&g_vtableLock);
    if (already) return;

    MH_STATUS s = MH_CreateHook(target, detour, reinterpret_cast<void**>(orig));
    if (s == MH_OK) s = MH_EnableHook(target);
    if (s == MH_OK) Log("[DInput] Hooked %s (0x%p)", name, target);
    else Log("[DInput] Hook %s failed: %s", name, MH_StatusToString(s));
}

HRESULT STDMETHODCALLTYPE Hk_SetCoopLevel(void* dev, HWND hwnd, DWORD flags) {
    if (g_cfg.preventMouseHijack) {
        DWORD origFlags = flags;
        if (flags & kDISCL_EXCLUSIVE) {
            flags &= ~kDISCL_EXCLUSIVE;
            flags |= kDISCL_NONEXCLUSIVE;
        }
        if (g_cfg.fakeForeground && (flags & kDISCL_FOREGROUND)) {
            flags &= ~kDISCL_FOREGROUND;
            flags |= kDISCL_BACKGROUND;
        }
        if (flags != origFlags) {
            LogOnce("dinput_coop", "[DInput] Forced DISCL_NONEXCLUSIVE (0x%lx -> 0x%lx)", origFlags, flags);
        }
    }
    return o_SetCoopLevel(dev, hwnd, flags);
}

HRESULT STDMETHODCALLTYPE Hk_CreateDevice(void* di, REFGUID rguid, void** outDev, IUnknown* unkOuter) {
    HRESULT hr = o_CreateDevice(di, rguid, outDev, unkOuter);
    if (SUCCEEDED(hr) && outDev && *outDev) {
        HookVtableSlot(*outDev, 13, reinterpret_cast<void*>(&Hk_SetCoopLevel), &o_SetCoopLevel, "IDirectInputDevice::SetCooperativeLevel");
    }
    return hr;
}

void HookDI(void* di) {
    if (!di) return;
    HookVtableSlot(di, 3, reinterpret_cast<void*>(&Hk_CreateDevice), &o_CreateDevice, "IDirectInput::CreateDevice");
}

HRESULT WINAPI Hk_DirectInputCreateA(HINSTANCE inst, DWORD ver, void** outDI, IUnknown* unk) {
    HRESULT hr = o_DirectInputCreateA(inst, ver, outDI, unk);
    if (SUCCEEDED(hr) && outDI && *outDI) HookDI(*outDI);
    return hr;
}

HRESULT WINAPI Hk_DirectInputCreateW(HINSTANCE inst, DWORD ver, void** outDI, IUnknown* unk) {
    HRESULT hr = o_DirectInputCreateW(inst, ver, outDI, unk);
    if (SUCCEEDED(hr) && outDI && *outDI) HookDI(*outDI);
    return hr;
}

HRESULT WINAPI Hk_DirectInputCreateEx(HINSTANCE inst, DWORD ver, REFIID iid, void** outDI, IUnknown* unk) {
    HRESULT hr = o_DirectInputCreateEx(inst, ver, iid, outDI, unk);
    if (SUCCEEDED(hr) && outDI && *outDI) HookDI(*outDI);
    return hr;
}

HRESULT WINAPI Hk_DirectInput8Create(HINSTANCE inst, DWORD ver, REFIID iid, void** outDI, IUnknown* unk) {
    HRESULT hr = o_DirectInput8Create(inst, ver, iid, outDI, unk);
    if (SUCCEEDED(hr) && outDI && *outDI) HookDI(*outDI);
    return hr;
}

} // namespace

bool TryInstallDInputHooks() {
    if (!g_cfg.preventMouseHijack) return false;
    bool didAny = false;

    if (!g_diHooked.load() && GetModuleHandleW(L"dinput.dll")) {
        if (!g_diHooked.exchange(true)) {
            MH_CreateHookApi(L"dinput.dll", "DirectInputCreateA",  reinterpret_cast<void*>(&Hk_DirectInputCreateA),  reinterpret_cast<void**>(&o_DirectInputCreateA));
            MH_CreateHookApi(L"dinput.dll", "DirectInputCreateW",  reinterpret_cast<void*>(&Hk_DirectInputCreateW),  reinterpret_cast<void**>(&o_DirectInputCreateW));
            MH_CreateHookApi(L"dinput.dll", "DirectInputCreateEx", reinterpret_cast<void*>(&Hk_DirectInputCreateEx), reinterpret_cast<void**>(&o_DirectInputCreateEx));
            MH_EnableHook(MH_ALL_HOOKS);
            Log("[DInput] Hooked dinput.dll (DirectInput 1-7)");
            didAny = true;
        }
    }

    if (!g_di8Hooked.load() && GetModuleHandleW(L"dinput8.dll")) {
        if (!g_di8Hooked.exchange(true)) {
            MH_CreateHookApi(L"dinput8.dll", "DirectInput8Create", reinterpret_cast<void*>(&Hk_DirectInput8Create), reinterpret_cast<void**>(&o_DirectInput8Create));
            MH_EnableHook(MH_ALL_HOOKS);
            Log("[DInput] Hooked dinput8.dll (DirectInput 8)");
            didAny = true;
        }
    }

    return didAny;
}

}

#include "ddraw_hooks.hpp"
#include "config.hpp"
#include "d3d9_hooks.hpp"
#include "dxgi_hooks.hpp"
#include "fps_limiter.hpp"
#include "log.hpp"
#include "window_hooks.hpp"
#include "MinHook.h"
#include <unknwn.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <unordered_set>

namespace ngw {

#ifdef _WIN64
// Legacy DirectDraw / Direct3D 6 / Direct3D 7 games are 32-bit (x86) on Windows.
bool TryInstallDDrawHooks() { return false; }
#else
namespace {

// Self-contained DirectDraw / D3D6 / D3D7 constants (no legacy DX7 SDK required)
constexpr DWORD kDDSCL_FULLSCREEN        = 0x00000001;
constexpr DWORD kDDSCL_ALLOWREBOOT       = 0x00000002;
constexpr DWORD kDDSCL_NORMAL            = 0x00000008;
constexpr DWORD kDDSCL_EXCLUSIVE         = 0x00000010;
constexpr DWORD kDDSCL_ALLOWMODEX        = 0x00000040;

constexpr DWORD kDDSD_CAPS               = 0x00000001;
constexpr DWORD kDDSD_BACKBUFFERCOUNT    = 0x00000020;
constexpr DWORD kDDSCAPS_COMPLEX         = 0x00000008;
constexpr DWORD kDDSCAPS_FLIP            = 0x00000010;
constexpr DWORD kDDSCAPS_PRIMARYSURFACE  = 0x00000200;

constexpr HRESULT kDD_OK = 0;

struct DDSCAPS_MIN {
    DWORD dwCaps;
};

// Leading fields shared by DDSURFACEDESC (D3D1-6) and DDSURFACEDESC2 (D3D7)
struct DDSURFACEDESC_HEAD {
    DWORD dwSize;
    DWORD dwFlags;
    DWORD dwHeight;
    DWORD dwWidth;
    LONG  lPitch;
    DWORD dwBackBufferCount;
};

std::atomic<bool> g_ddrawHooked{false};
SRWLOCK g_vtableLock = SRWLOCK_INIT;
std::unordered_set<void*> g_hookedVtables;

using DirectDrawCreate_t    = HRESULT (WINAPI*)(GUID*, void**, IUnknown*);
using DirectDrawCreateEx_t  = HRESULT (WINAPI*)(GUID*, void**, REFIID, IUnknown*);

// IDirectDraw / IDirectDraw7 vtable slots:
//   6  = CreateSurface
//   20 = SetCooperativeLevel
//   21 = SetDisplayMode
using DD_CreateSurface_t       = HRESULT (STDMETHODCALLTYPE*)(void*, void*, void**, IUnknown*);
using DD_SetCooperativeLevel_t = HRESULT (STDMETHODCALLTYPE*)(void*, HWND, DWORD);
using DD_SetDisplayMode_t      = HRESULT (STDMETHODCALLTYPE*)(void*, DWORD, DWORD, DWORD);
using DD7_SetDisplayMode_t     = HRESULT (STDMETHODCALLTYPE*)(void*, DWORD, DWORD, DWORD, DWORD, DWORD);

// IDirectDrawSurface / IDirectDrawSurface7 vtable slots:
//   5  = Blt
//   11 = Flip
using DDS_Blt_t  = HRESULT (STDMETHODCALLTYPE*)(void*, RECT*, void*, RECT*, DWORD, void*);
using DDS_Flip_t = HRESULT (STDMETHODCALLTYPE*)(void*, void*, DWORD);

DirectDrawCreate_t       o_DirectDrawCreate       = nullptr;
DirectDrawCreateEx_t     o_DirectDrawCreateEx     = nullptr;
DD_CreateSurface_t       o_CreateSurface          = nullptr;
DD_SetCooperativeLevel_t o_SetCooperativeLevel    = nullptr;
DD_SetDisplayMode_t      o_SetDisplayMode         = nullptr;
DD7_SetDisplayMode_t     o_SetDisplayMode7        = nullptr;
DDS_Blt_t                o_SurfaceBlt             = nullptr;
DDS_Flip_t               o_SurfaceFlip            = nullptr;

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
    if (s == MH_OK) Log("[DDraw] Hooked %s (0x%p)", name, target);
    else Log("[DDraw] Hook %s failed: %s", name, MH_StatusToString(s));
}

HRESULT STDMETHODCALLTYPE Hk_SurfaceFlip(void* surf, void* targetOverride, DWORD flags) {
    LogOnce("ddraw_flip", "[DDraw] Primary Surface Flip active");
    HRESULT hr = o_SurfaceFlip(surf, targetOverride, flags);
    if (SUCCEEDED(hr)) LimitFrameRate();
    return hr;
}

HRESULT STDMETHODCALLTYPE Hk_SurfaceBlt(void* surf, RECT* dstRect, void* srcSurf, RECT* srcRect, DWORD flags, void* bltFx) {
    HRESULT hr = o_SurfaceBlt(surf, dstRect, srcSurf, srcRect, flags, bltFx);
    if (SUCCEEDED(hr) && srcSurf != nullptr) {
        LogOnce("ddraw_blt", "[DDraw] Primary Surface Blt active");
        LimitFrameRate();
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE Hk_SetCooperativeLevel(void* dd, HWND hwnd, DWORD flags) {
    if (hwnd) RegisterGameWindow(hwnd);
    if (g_cfg.forceWindowed && (flags & (kDDSCL_FULLSCREEN | kDDSCL_EXCLUSIVE))) {
        flags &= ~(kDDSCL_FULLSCREEN | kDDSCL_EXCLUSIVE | kDDSCL_ALLOWMODEX | kDDSCL_ALLOWREBOOT);
        flags |= kDDSCL_NORMAL;
        LogOnce("ddraw_coop", "[DDraw] Forced SetCooperativeLevel(DDSCL_NORMAL)");
    }
    return o_SetCooperativeLevel(dd, hwnd, flags);
}

HRESULT STDMETHODCALLTYPE Hk_SetDisplayMode(void* dd, DWORD w, DWORD h, DWORD bpp) {
    if (g_cfg.forceWindowed) {
        LogOnce("ddraw_mode", "[DDraw] Blocked SetDisplayMode(%lux%lu@%lu)", w, h, bpp);
        return kDD_OK;
    }
    return o_SetDisplayMode(dd, w, h, bpp);
}

HRESULT STDMETHODCALLTYPE Hk_SetDisplayMode7(void* dd, DWORD w, DWORD h, DWORD bpp, DWORD refresh, DWORD flags) {
    if (g_cfg.forceWindowed) {
        LogOnce("ddraw7_mode", "[DDraw7] Blocked SetDisplayMode(%lux%lu@%lu)", w, h, bpp);
        return kDD_OK;
    }
    return o_SetDisplayMode7(dd, w, h, bpp, refresh, flags);
}

bool IsPrimarySurfaceDesc(void* rawDesc) {
    if (!rawDesc) return false;
    auto* head = static_cast<const DDSURFACEDESC_HEAD*>(rawDesc);
    if (head->dwSize != 108 && head->dwSize != 124) return false; // sizeof(DDSURFACEDESC)=108, DDSURFACEDESC2=124
    if (!(head->dwFlags & kDDSD_CAPS)) return false;
    // ddsCaps offset is 104 in DDSURFACEDESC and 104 in DDSURFACEDESC2
    const DWORD* capsPtr = reinterpret_cast<const DWORD*>(static_cast<const uint8_t*>(rawDesc) + 104);
    return (*capsPtr & kDDSCAPS_PRIMARYSURFACE) != 0;
}

HRESULT STDMETHODCALLTYPE Hk_CreateSurface(void* dd, void* desc, void** outSurf, IUnknown* unkOuter) {
    bool isPrimary = IsPrimarySurfaceDesc(desc);
    HRESULT hr = o_CreateSurface(dd, desc, outSurf, unkOuter);

    // If native DDraw rejected a complex/flippable primary surface in DDSCL_NORMAL windowed mode,
    // retry once without DDSCAPS_FLIP | DDSCAPS_COMPLEX.
    if (FAILED(hr) && isPrimary && g_cfg.forceWindowed && desc) {
        auto* head = static_cast<const DDSURFACEDESC_HEAD*>(desc);
        uint8_t copy[124]{};
        if (head->dwSize <= sizeof(copy)) {
            std::memcpy(copy, desc, head->dwSize);
            auto* copyHead = reinterpret_cast<DDSURFACEDESC_HEAD*>(copy);
            copyHead->dwFlags &= ~kDDSD_BACKBUFFERCOUNT;
            copyHead->dwBackBufferCount = 0;
            DWORD* capsPtr = reinterpret_cast<DWORD*>(copy + 104);
            *capsPtr &= ~(kDDSCAPS_FLIP | kDDSCAPS_COMPLEX);
            hr = o_CreateSurface(dd, copy, outSurf, unkOuter);
            if (SUCCEEDED(hr)) {
                LogOnce("ddraw_primary_fix", "[DDraw] Created windowed primary surface (stripped FLIP/COMPLEX)");
            }
        }
    }

    if (SUCCEEDED(hr) && isPrimary && outSurf && *outSurf) {
        HookVtableSlot(*outSurf, 11, reinterpret_cast<void*>(&Hk_SurfaceFlip), &o_SurfaceFlip, "IDirectDrawSurface::Flip");
        HookVtableSlot(*outSurf, 5,  reinterpret_cast<void*>(&Hk_SurfaceBlt),  &o_SurfaceBlt,  "IDirectDrawSurface::Blt");
    }
    return hr;
}

void HookDDrawObject(void* dd, bool isDDraw7) {
    if (!dd) return;
    HookVtableSlot(dd, 6,  reinterpret_cast<void*>(&Hk_CreateSurface),       &o_CreateSurface,       "IDirectDraw::CreateSurface");
    HookVtableSlot(dd, 20, reinterpret_cast<void*>(&Hk_SetCooperativeLevel), &o_SetCooperativeLevel, "IDirectDraw::SetCooperativeLevel");
    if (isDDraw7) {
        HookVtableSlot(dd, 21, reinterpret_cast<void*>(&Hk_SetDisplayMode7), &o_SetDisplayMode7, "IDirectDraw7::SetDisplayMode");
    } else {
        HookVtableSlot(dd, 21, reinterpret_cast<void*>(&Hk_SetDisplayMode),  &o_SetDisplayMode,  "IDirectDraw::SetDisplayMode");
    }
}

HRESULT WINAPI Hk_DirectDrawCreate(GUID* guid, void** outDD, IUnknown* unkOuter) {
    if (g_cfg.ddrawTo9) {
        std::wstring path = g_asiDir + L"\\ddraw_d3d9.dll";
        if (HMODULE wrapper = LoadLibraryW(path.c_str())) {
            auto fn = reinterpret_cast<DirectDrawCreate_t>(GetProcAddress(wrapper, "DirectDrawCreate"));
            if (fn) {
                LogOnce("ddraw_to9", "[DDraw] Delegating DirectDrawCreate to ddraw_d3d9.dll (D3D6/7 -> D3D9)");
                TryInstallD3D9Hooks();
                TryInstallDxgiHooks();
                return fn(guid, outDD, unkOuter);
            }
        }
    }
    HRESULT hr = o_DirectDrawCreate(guid, outDD, unkOuter);
    if (SUCCEEDED(hr) && outDD && *outDD) HookDDrawObject(*outDD, false);
    return hr;
}

HRESULT WINAPI Hk_DirectDrawCreateEx(GUID* guid, void** outDD, REFIID iid, IUnknown* unkOuter) {
    if (g_cfg.ddrawTo9) {
        std::wstring path = g_asiDir + L"\\ddraw_d3d9.dll";
        if (HMODULE wrapper = LoadLibraryW(path.c_str())) {
            auto fn = reinterpret_cast<DirectDrawCreateEx_t>(GetProcAddress(wrapper, "DirectDrawCreateEx"));
            if (fn) {
                LogOnce("ddraw_ex_to9", "[DDraw] Delegating DirectDrawCreateEx to ddraw_d3d9.dll (D3D6/7 -> D3D9)");
                TryInstallD3D9Hooks();
                TryInstallDxgiHooks();
                return fn(guid, outDD, iid, unkOuter);
            }
        }
    }
    HRESULT hr = o_DirectDrawCreateEx(guid, outDD, iid, unkOuter);
    if (SUCCEEDED(hr) && outDD && *outDD) HookDDrawObject(*outDD, true);
    return hr;
}

} // namespace

bool TryInstallDDrawHooks() {
    if (!g_cfg.hookDDraw) return false;
    if (g_ddrawHooked.load() || !GetModuleHandleW(L"ddraw.dll")) return false;
    if (g_ddrawHooked.exchange(true)) return false;

    MH_CreateHookApi(L"ddraw.dll", "DirectDrawCreate",   reinterpret_cast<void*>(&Hk_DirectDrawCreate),   reinterpret_cast<void**>(&o_DirectDrawCreate));
    MH_CreateHookApi(L"ddraw.dll", "DirectDrawCreateEx", reinterpret_cast<void*>(&Hk_DirectDrawCreateEx), reinterpret_cast<void**>(&o_DirectDrawCreateEx));
    MH_EnableHook(MH_ALL_HOOKS);
    Log("[DDraw] Hooked ddraw.dll entrypoints (D3D6/D3D7/DirectDraw)");
    return true;
}
#endif

}

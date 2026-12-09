#include "d3d9_hooks.hpp"
#include "banner.hpp"
#include "config.hpp"
#include "fps_limiter.hpp"
#include "log.hpp"
#include "window_hooks.hpp"
#include "MinHook.h"
#include <d3d9.h>
#include <atomic>
#include <unordered_set>

namespace ngw {
namespace {

std::atomic<bool> g_d3d9Hooked{false};
std::atomic<double> g_d3d9GameAspect{0.0};
SRWLOCK g_vtableLock = SRWLOCK_INIT;
std::unordered_set<void*> g_hookedVtables;

using Direct3DCreate9_t   = IDirect3D9* (WINAPI*)(UINT);
using Direct3DCreate9Ex_t = HRESULT (WINAPI*)(UINT, IDirect3D9Ex**);
using GetAdapterDisplayMode_t = HRESULT (STDMETHODCALLTYPE*)(IDirect3D9*, UINT, D3DDISPLAYMODE*);

using CreateDevice_t   = HRESULT (STDMETHODCALLTYPE*)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);
using CreateDeviceEx_t = HRESULT (STDMETHODCALLTYPE*)(IDirect3D9Ex*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*, D3DDISPLAYMODEEX*, IDirect3DDevice9Ex**);
using Reset_t          = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
using Present_t        = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
using PresentEx_t      = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice9Ex*, const RECT*, const RECT*, HWND, const RGNDATA*, DWORD);
using ResetEx_t        = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice9Ex*, D3DPRESENT_PARAMETERS*, D3DDISPLAYMODEEX*);

Direct3DCreate9_t   o_Direct3DCreate9   = nullptr;
Direct3DCreate9Ex_t o_Direct3DCreate9Ex = nullptr;
GetAdapterDisplayMode_t o_GetAdapterDisplayMode = nullptr;
CreateDevice_t      o_CreateDevice      = nullptr;
CreateDeviceEx_t    o_CreateDeviceEx    = nullptr;
Reset_t             o_Reset             = nullptr;
Present_t           o_Present           = nullptr;
PresentEx_t         o_PresentEx         = nullptr;
ResetEx_t           o_ResetEx           = nullptr;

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
    if (s == MH_OK) Log("[D3D9] Hooked %s (0x%p)", name, target);
    else Log("[D3D9] Hook %s failed: %s", name, MH_StatusToString(s));
}

void PatchPresentParams(D3DPRESENT_PARAMETERS* pp) {
    if (!pp) return;
    if (pp->BackBufferWidth > 0 && pp->BackBufferHeight > 0 && g_d3d9GameAspect.load() <= 0.0) {
        g_d3d9GameAspect.store(static_cast<double>(pp->BackBufferWidth) / static_cast<double>(pp->BackBufferHeight));
    }
    if (g_cfg.forceWindowed) {
        pp->Windowed = TRUE;
        pp->FullScreen_RefreshRateInHz = 0;
        if (pp->SwapEffect == D3DSWAPEFFECT_FLIP) pp->SwapEffect = D3DSWAPEFFECT_DISCARD;
    }
    if (g_cfg.hasResolutionOverride() && g_cfg.overrideBackBuffer) {
        if (g_cfg.keepAspectRatio) {
            double aspect = g_cfg.aspectRatio > 0.0 ? g_cfg.aspectRatio : g_d3d9GameAspect.load();
            RECT fitted{};
            if (ComputeAspectRect(g_cfg.width, g_cfg.height, aspect, fitted)) {
                pp->BackBufferWidth = static_cast<UINT>(fitted.right - fitted.left);
                pp->BackBufferHeight = static_cast<UINT>(fitted.bottom - fitted.top);
            } else {
                pp->BackBufferWidth = static_cast<UINT>(g_cfg.width);
                pp->BackBufferHeight = static_cast<UINT>(g_cfg.height);
            }
        } else {
            pp->BackBufferWidth = static_cast<UINT>(g_cfg.width);
            pp->BackBufferHeight = static_cast<UINT>(g_cfg.height);
        }
    }
    if (g_cfg.vsync == 0) {
        pp->PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    } else if (g_cfg.vsync == 1) {
        pp->PresentationInterval = D3DPRESENT_INTERVAL_ONE;
    }
}

bool ComputeD3D9DestRect(HWND wnd, RECT& outRect) {
    if (!g_cfg.keepAspectRatio) return false;
    HWND target = wnd ? wnd : GetTrackedGameWindow();
    if (!target) return false;
    RECT client{};
    if (!GetClientRect(target, &client)) return false;
    double aspect = g_cfg.aspectRatio > 0.0 ? g_cfg.aspectRatio : g_d3d9GameAspect.load();
    return ComputeAspectRect(client.right - client.left, client.bottom - client.top, aspect, outRect);
}

HRESULT STDMETHODCALLTYPE Hk_Reset(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp) {
    D3DPRESENT_PARAMETERS local{};
    if (pp) { local = *pp; PatchPresentParams(&local); pp = &local; }
    HRESULT hr = o_Reset(dev, pp);
    if (SUCCEEDED(hr) && pp && pp->hDeviceWindow) RegisterGameWindow(pp->hDeviceWindow);
    return hr;
}

HRESULT STDMETHODCALLTYPE Hk_ResetEx(IDirect3DDevice9Ex* dev, D3DPRESENT_PARAMETERS* pp, D3DDISPLAYMODEEX* mode) {
    D3DPRESENT_PARAMETERS local{};
    if (pp) { local = *pp; PatchPresentParams(&local); pp = &local; }
    if (g_cfg.forceWindowed) mode = nullptr;
    HRESULT hr = o_ResetEx(dev, pp, mode);
    if (SUCCEEDED(hr) && pp && pp->hDeviceWindow) RegisterGameWindow(pp->hDeviceWindow);
    return hr;
}

HRESULT STDMETHODCALLTYPE Hk_Present(IDirect3DDevice9* dev, const RECT* src, const RECT* dst, HWND wnd, const RGNDATA* dirty) {
    LogOnce("d3d9_present", "[D3D9] Present active");
    PlayHookSound();
    RECT aspectDst{};
    if (!dst && ComputeD3D9DestRect(wnd, aspectDst)) {
        dst = &aspectDst;
        LogOnce("d3d9_aspect", "[D3D9] Presenting with aspect-ratio black bars (%ldx%ld)",
                aspectDst.right - aspectDst.left, aspectDst.bottom - aspectDst.top);
    }
    HRESULT hr = o_Present(dev, src, dst, wnd, dirty);
    if (SUCCEEDED(hr)) {
        if (g_cfg.overrideBackBuffer) NotifyInternalSizeSync(wnd);
        LimitFrameRate(wnd);
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE Hk_PresentEx(IDirect3DDevice9Ex* dev, const RECT* src, const RECT* dst, HWND wnd, const RGNDATA* dirty, DWORD flags) {
    LogOnce("d3d9_presentex", "[D3D9Ex] PresentEx active");
    PlayHookSound();
    RECT aspectDst{};
    if (!dst && ComputeD3D9DestRect(wnd, aspectDst)) {
        dst = &aspectDst;
        LogOnce("d3d9ex_aspect", "[D3D9Ex] Presenting with aspect-ratio black bars (%ldx%ld)",
                aspectDst.right - aspectDst.left, aspectDst.bottom - aspectDst.top);
    }
    HRESULT hr = o_PresentEx(dev, src, dst, wnd, dirty, flags);
    if (SUCCEEDED(hr)) {
        if (g_cfg.overrideBackBuffer) NotifyInternalSizeSync(wnd);
        LimitFrameRate(wnd);
    }
    return hr;
}

void HookDevice(IDirect3DDevice9* dev, bool isEx, HWND hwnd) {
    if (!dev) return;
    if (hwnd) RegisterGameWindow(hwnd);
    HookVtableSlot(dev, 16, reinterpret_cast<void*>(&Hk_Reset),   &o_Reset,   "IDirect3DDevice9::Reset");
    HookVtableSlot(dev, 17, reinterpret_cast<void*>(&Hk_Present), &o_Present, "IDirect3DDevice9::Present");
    if (isEx) {
        HookVtableSlot(dev, 121, reinterpret_cast<void*>(&Hk_PresentEx), &o_PresentEx, "IDirect3DDevice9Ex::PresentEx");
        HookVtableSlot(dev, 132, reinterpret_cast<void*>(&Hk_ResetEx),   &o_ResetEx,   "IDirect3DDevice9Ex::ResetEx");
    }
}

HRESULT STDMETHODCALLTYPE Hk_CreateDevice(
    IDirect3D9* d3d, UINT adapter, D3DDEVTYPE type, HWND focusWnd, DWORD flags,
    D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** outDev) {
    D3DPRESENT_PARAMETERS local{};
    if (pp) { local = *pp; PatchPresentParams(&local); pp = &local; }
    HWND w = (pp && pp->hDeviceWindow) ? pp->hDeviceWindow : focusWnd;
    if (w) RegisterGameWindow(w);
    HRESULT hr = o_CreateDevice(d3d, adapter, type, focusWnd, flags, pp, outDev);
    if (SUCCEEDED(hr) && outDev && *outDev) HookDevice(*outDev, false, w);
    return hr;
}

HRESULT STDMETHODCALLTYPE Hk_CreateDeviceEx(
    IDirect3D9Ex* d3d, UINT adapter, D3DDEVTYPE type, HWND focusWnd, DWORD flags,
    D3DPRESENT_PARAMETERS* pp, D3DDISPLAYMODEEX* mode, IDirect3DDevice9Ex** outDev) {
    D3DPRESENT_PARAMETERS local{};
    if (pp) { local = *pp; PatchPresentParams(&local); pp = &local; }
    if (g_cfg.forceWindowed) mode = nullptr;
    HWND w = (pp && pp->hDeviceWindow) ? pp->hDeviceWindow : focusWnd;
    if (w) RegisterGameWindow(w);
    HRESULT hr = o_CreateDeviceEx(d3d, adapter, type, focusWnd, flags, pp, mode, outDev);
    if (SUCCEEDED(hr) && outDev && *outDev) HookDevice(*outDev, true, w);
    return hr;
}

HRESULT STDMETHODCALLTYPE Hk_GetAdapterDisplayMode(IDirect3D9* d3d, UINT adapter, D3DDISPLAYMODE* pMode) {
    HRESULT hr = o_GetAdapterDisplayMode(d3d, adapter, pMode);
    if (SUCCEEDED(hr) && pMode && g_cfg.spoofDisplayResolution && g_cfg.hasResolutionOverride()) {
        pMode->Width  = static_cast<UINT>(g_cfg.width);
        pMode->Height = static_cast<UINT>(g_cfg.height);
        LogOnce("d3d9_disp_mode", "[D3D9] Spoofed GetAdapterDisplayMode to %ux%u", pMode->Width, pMode->Height);
    }
    return hr;
}

IDirect3D9* WINAPI Hk_Direct3DCreate9(UINT sdkVersion) {
    IDirect3D9* d3d = o_Direct3DCreate9(sdkVersion);
    if (d3d) {
        HookVtableSlot(d3d, 8,  reinterpret_cast<void*>(&Hk_GetAdapterDisplayMode), &o_GetAdapterDisplayMode, "IDirect3D9::GetAdapterDisplayMode");
        HookVtableSlot(d3d, 16, reinterpret_cast<void*>(&Hk_CreateDevice),          &o_CreateDevice,          "IDirect3D9::CreateDevice");
    }
    return d3d;
}

HRESULT WINAPI Hk_Direct3DCreate9Ex(UINT sdkVersion, IDirect3D9Ex** outD3D) {
    HRESULT hr = o_Direct3DCreate9Ex(sdkVersion, outD3D);
    if (SUCCEEDED(hr) && outD3D && *outD3D) {
        HookVtableSlot(*outD3D, 8,  reinterpret_cast<void*>(&Hk_GetAdapterDisplayMode), &o_GetAdapterDisplayMode, "IDirect3D9::GetAdapterDisplayMode");
        HookVtableSlot(*outD3D, 16, reinterpret_cast<void*>(&Hk_CreateDevice),          &o_CreateDevice,          "IDirect3D9::CreateDevice");
        HookVtableSlot(*outD3D, 20, reinterpret_cast<void*>(&Hk_CreateDeviceEx),        &o_CreateDeviceEx,        "IDirect3D9Ex::CreateDeviceEx");
    }
    return hr;
}

} // namespace

bool TryInstallD3D9Hooks() {
    if (!g_cfg.hookD3D9) return false;
    if (g_d3d9Hooked.load() || !GetModuleHandleW(L"d3d9.dll")) return false;
    if (g_d3d9Hooked.exchange(true)) return false;

    MH_CreateHookApi(L"d3d9.dll", "Direct3DCreate9",   reinterpret_cast<void*>(&Hk_Direct3DCreate9),   reinterpret_cast<void**>(&o_Direct3DCreate9));
    MH_CreateHookApi(L"d3d9.dll", "Direct3DCreate9Ex", reinterpret_cast<void*>(&Hk_Direct3DCreate9Ex), reinterpret_cast<void**>(&o_Direct3DCreate9Ex));
    MH_EnableHook(MH_ALL_HOOKS);
    Log("[D3D9] Hooked d3d9.dll entrypoints (DX9/DX9Ex)");
    return true;
}

}

#include "d3d8_hooks.hpp"
#include "config.hpp"
#include "d3d9_hooks.hpp"
#include "fps_limiter.hpp"
#include "log.hpp"
#include "window_hooks.hpp"
#include "MinHook.h"
#include <atomic>
#include <cstdint>
#include <unordered_set>

namespace ngw {

#ifdef _WIN64
// Direct3D 8 is 32-bit (x86) only on Windows.
bool TryInstallD3D8Hooks() { return false; }
#else
namespace {

// Self-contained D3D8 ABI definitions (no legacy DX8 SDK required)
struct D3DPRESENT_PARAMETERS8 {
    UINT  BackBufferWidth;
    UINT  BackBufferHeight;
    UINT  BackBufferFormat;
    UINT  BackBufferCount;
    UINT  MultiSampleType;
    UINT  SwapEffect;
    HWND  hDeviceWindow;
    BOOL  Windowed;
    BOOL  EnableAutoDepthStencil;
    UINT  AutoDepthStencilFormat;
    DWORD Flags;
    UINT  FullScreen_RefreshRateInHz;
    UINT  FullScreen_PresentationInterval;
};

constexpr UINT kD3DSwapEffectDiscard = 1;
constexpr UINT kD3DSwapEffectFlip    = 2;

std::atomic<bool> g_d3d8Hooked{false};
std::atomic<double> g_d3d8GameAspect{0.0};
SRWLOCK g_vtableLock = SRWLOCK_INIT;
std::unordered_set<void*> g_hookedVtables;

using Direct3DCreate8_t = void* (WINAPI*)(UINT);
using CreateDevice8_t   = HRESULT (STDMETHODCALLTYPE*)(void*, UINT, UINT, HWND, DWORD, D3DPRESENT_PARAMETERS8*, void**);
using Reset8_t          = HRESULT (STDMETHODCALLTYPE*)(void*, D3DPRESENT_PARAMETERS8*);
using Present8_t        = HRESULT (STDMETHODCALLTYPE*)(void*, const RECT*, const RECT*, HWND, const RGNDATA*);

Direct3DCreate8_t o_Direct3DCreate8 = nullptr;
CreateDevice8_t   o_CreateDevice8   = nullptr;
Reset8_t          o_Reset8          = nullptr;
Present8_t        o_Present8        = nullptr;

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
    if (s == MH_OK) Log("[D3D8] Hooked %s (0x%p)", name, target);
    else Log("[D3D8] Hook %s failed: %s", name, MH_StatusToString(s));
}

void PatchPresentParams8(D3DPRESENT_PARAMETERS8* pp) {
    if (!pp) return;
    if (pp->BackBufferWidth > 0 && pp->BackBufferHeight > 0 && g_d3d8GameAspect.load() <= 0.0) {
        g_d3d8GameAspect.store(static_cast<double>(pp->BackBufferWidth) / static_cast<double>(pp->BackBufferHeight));
    }
    if (g_cfg.forceWindowed) {
        pp->Windowed = TRUE;
        pp->FullScreen_RefreshRateInHz = 0;
        pp->FullScreen_PresentationInterval = 0; // Must be 0 (DEFAULT) in windowed mode on D3D8
        if (pp->SwapEffect == kD3DSwapEffectFlip) pp->SwapEffect = kD3DSwapEffectDiscard;
    }
    if (g_cfg.hasResolutionOverride()) {
        if (g_cfg.keepAspectRatio) {
            double aspect = g_cfg.aspectRatio > 0.0 ? g_cfg.aspectRatio : g_d3d8GameAspect.load();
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
}

HRESULT STDMETHODCALLTYPE Hk_Reset8(void* dev, D3DPRESENT_PARAMETERS8* pp) {
    D3DPRESENT_PARAMETERS8 local{};
    if (pp) { local = *pp; PatchPresentParams8(&local); pp = &local; }
    HRESULT hr = o_Reset8(dev, pp);
    if (SUCCEEDED(hr) && pp && pp->hDeviceWindow) RegisterGameWindow(pp->hDeviceWindow);
    return hr;
}

HRESULT STDMETHODCALLTYPE Hk_Present8(void* dev, const RECT* src, const RECT* dst, HWND wnd, const RGNDATA* dirty) {
    LogOnce("d3d8_present", "[D3D8] Present active");
    RECT aspectDst{};
    if (!dst && g_cfg.keepAspectRatio) {
        HWND target = wnd ? wnd : GetTrackedGameWindow();
        RECT client{};
        double aspect = g_cfg.aspectRatio > 0.0 ? g_cfg.aspectRatio : g_d3d8GameAspect.load();
        if (target && GetClientRect(target, &client) &&
            ComputeAspectRect(client.right - client.left, client.bottom - client.top, aspect, aspectDst)) {
            dst = &aspectDst;
            LogOnce("d3d8_aspect", "[D3D8] Presenting with aspect-ratio black bars (%ldx%ld)",
                    aspectDst.right - aspectDst.left, aspectDst.bottom - aspectDst.top);
        }
    }
    HRESULT hr = o_Present8(dev, src, dst, wnd, dirty);
    if (SUCCEEDED(hr)) LimitFrameRate(wnd);
    return hr;
}

HRESULT STDMETHODCALLTYPE Hk_CreateDevice8(
    void* d3d8, UINT adapter, UINT devType, HWND focusWnd, DWORD behaviorFlags,
    D3DPRESENT_PARAMETERS8* pp, void** outDev) {
    D3DPRESENT_PARAMETERS8 local{};
    if (pp) { local = *pp; PatchPresentParams8(&local); pp = &local; }
    HWND w = (pp && pp->hDeviceWindow) ? pp->hDeviceWindow : focusWnd;
    if (w) RegisterGameWindow(w);
    HRESULT hr = o_CreateDevice8(d3d8, adapter, devType, focusWnd, behaviorFlags, pp, outDev);
    if (SUCCEEDED(hr) && outDev && *outDev) {
        HookVtableSlot(*outDev, 14, reinterpret_cast<void*>(&Hk_Reset8),   &o_Reset8,   "IDirect3DDevice8::Reset");
        HookVtableSlot(*outDev, 15, reinterpret_cast<void*>(&Hk_Present8), &o_Present8, "IDirect3DDevice8::Present");
    }
    return hr;
}

void* WINAPI Hk_Direct3DCreate8(UINT sdkVersion) {
    if (g_cfg.d3d8to9) {
        std::wstring path = g_asiDir + L"\\d3d8to9.dll";
        HMODULE d8to9 = LoadLibraryW(path.c_str());
        if (d8to9) {
            auto fn = reinterpret_cast<Direct3DCreate8_t>(GetProcAddress(d8to9, "Direct3DCreate8"));
            if (fn) {
                LogOnce("d3d8to9_delegated", "[D3D8] Delegating Direct3DCreate8 to d3d8to9.dll (DX8 -> DX9)");
                TryInstallD3D9Hooks();
                return fn(sdkVersion);
            }
        }
    }

    void* d3d8 = o_Direct3DCreate8(sdkVersion);
    if (d3d8) {
        HookVtableSlot(d3d8, 15, reinterpret_cast<void*>(&Hk_CreateDevice8), &o_CreateDevice8, "IDirect3D8::CreateDevice");
    }
    return d3d8;
}

} // namespace

bool TryInstallD3D8Hooks() {
    if (!g_cfg.hookD3D8) return false;
    if (g_d3d8Hooked.load() || !GetModuleHandleW(L"d3d8.dll")) return false;
    if (g_d3d8Hooked.exchange(true)) return false;

    MH_CreateHookApi(L"d3d8.dll", "Direct3DCreate8", reinterpret_cast<void*>(&Hk_Direct3DCreate8), reinterpret_cast<void**>(&o_Direct3DCreate8));
    MH_EnableHook(MH_ALL_HOOKS);
    Log("[D3D8] Hooked d3d8.dll Direct3DCreate8");
    return true;
}
#endif

}

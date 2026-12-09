#include "dxgi_hooks.hpp"
#include "banner.hpp"
#include "config.hpp"
#include "fps_limiter.hpp"
#include "log.hpp"
#include "window_hooks.hpp"
#include "MinHook.h"
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dxgi1_5.h>
#include <atomic>
#include <unordered_set>
#include <vector>

namespace ngw {
namespace {

std::atomic<bool> g_dxgiHooked{false};
std::atomic<bool> g_d3d11Hooked{false};
std::atomic<double> g_dxgiGameAspect{0.0};
SRWLOCK g_vtableLock = SRWLOCK_INIT;
std::unordered_set<void*> g_hookedVtables;

using CreateDXGIFactory_t  = HRESULT (WINAPI*)(REFIID, void**);
using CreateDXGIFactory1_t = HRESULT (WINAPI*)(REFIID, void**);
using CreateDXGIFactory2_t = HRESULT (WINAPI*)(UINT, REFIID, void**);
using D3D11CreateDeviceAndSwapChain_t = HRESULT (WINAPI*)(
    IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT,
    const DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**, ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);

using CreateSwapChain_t        = HRESULT (STDMETHODCALLTYPE*)(IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);
using CreateSwapChainForHwnd_t = HRESULT (STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*, IDXGISwapChain1**);
using Present_t                = HRESULT (STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using Present1_t               = HRESULT (STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
using SetFullscreenState_t     = HRESULT (STDMETHODCALLTYPE*)(IDXGISwapChain*, BOOL, IDXGIOutput*);
using ResizeBuffers_t          = HRESULT (STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using ResizeTarget_t           = HRESULT (STDMETHODCALLTYPE*)(IDXGISwapChain*, const DXGI_MODE_DESC*);
using GetOutputDesc_t          = HRESULT (STDMETHODCALLTYPE*)(IDXGIOutput*, DXGI_OUTPUT_DESC*);
using GetDisplayModeList_t     = HRESULT (STDMETHODCALLTYPE*)(IDXGIOutput*, DXGI_FORMAT, UINT, UINT*, DXGI_MODE_DESC*);

CreateDXGIFactory_t             o_CreateDXGIFactory             = nullptr;
CreateDXGIFactory1_t            o_CreateDXGIFactory1            = nullptr;
CreateDXGIFactory2_t            o_CreateDXGIFactory2            = nullptr;
D3D11CreateDeviceAndSwapChain_t o_D3D11CreateDeviceAndSwapChain = nullptr;

CreateSwapChain_t        o_CreateSwapChain        = nullptr;
CreateSwapChainForHwnd_t o_CreateSwapChainForHwnd = nullptr;
Present_t                o_Present                = nullptr;
Present1_t               o_Present1               = nullptr;
SetFullscreenState_t     o_SetFullscreenState     = nullptr;
ResizeBuffers_t          o_ResizeBuffers          = nullptr;
ResizeTarget_t           o_ResizeTarget           = nullptr;
GetOutputDesc_t          o_GetOutputDesc          = nullptr;
GetDisplayModeList_t     o_GetDisplayModeList     = nullptr;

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
    if (s == MH_OK) {
        Log("[DXGI] Hooked %s (0x%p)", name, target);
    } else {
        Log("[DXGI] Hook %s failed: %s", name, MH_StatusToString(s));
    }
}

void ApplyVSyncOverride(UINT& syncInterval, UINT& flags) {
    if (g_cfg.vsync == 0) {
        syncInterval = 0;
    } else if (g_cfg.vsync > 0) {
        syncInterval = static_cast<UINT>(g_cfg.vsync);
        flags &= ~DXGI_PRESENT_ALLOW_TEARING;
    }
}

HWND GetSwapChainHwnd(IDXGISwapChain* sc) {
    if (!sc) return nullptr;
    DXGI_SWAP_CHAIN_DESC desc{};
    if (SUCCEEDED(sc->GetDesc(&desc))) return desc.OutputWindow;
    return nullptr;
}

HRESULT STDMETHODCALLTYPE Hk_Present(IDXGISwapChain* sc, UINT syncInterval, UINT flags) {
    LogOnce("dxgi_present", "[DXGI] Present active");
    HWND hwnd = GetSwapChainHwnd(sc);
    if (!(flags & DXGI_PRESENT_TEST)) {
        PlayHookSound();
    }
    ApplyVSyncOverride(syncInterval, flags);
    HRESULT hr = o_Present(sc, syncInterval, flags);
    if (SUCCEEDED(hr) && !(flags & DXGI_PRESENT_TEST)) {
        if (g_cfg.overrideBackBuffer) NotifyInternalSizeSync(hwnd);
        LimitFrameRate(hwnd);
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE Hk_Present1(IDXGISwapChain1* sc, UINT syncInterval, UINT flags, const DXGI_PRESENT_PARAMETERS* params) {
    LogOnce("dxgi_present1", "[DXGI] Present1 active");
    HWND hwnd = GetSwapChainHwnd(sc);
    if (!(flags & DXGI_PRESENT_TEST)) {
        PlayHookSound();
    }
    ApplyVSyncOverride(syncInterval, flags);
    HRESULT hr = o_Present1(sc, syncInterval, flags, params);
    if (SUCCEEDED(hr) && !(flags & DXGI_PRESENT_TEST)) {
        if (g_cfg.overrideBackBuffer) NotifyInternalSizeSync(hwnd);
        LimitFrameRate(hwnd);
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE Hk_SetFullscreenState(IDXGISwapChain* sc, BOOL fullscreen, IDXGIOutput* target) {
    if (g_cfg.forceWindowed && fullscreen) {
        LogOnce("dxgi_fs_block", "[DXGI] Blocked IDXGISwapChain::SetFullscreenState(TRUE)");
        return S_OK;
    }
    return o_SetFullscreenState(sc, fullscreen, target);
}

HRESULT STDMETHODCALLTYPE Hk_GetOutputDesc(IDXGIOutput* out, DXGI_OUTPUT_DESC* pDesc) {
    HRESULT hr = o_GetOutputDesc(out, pDesc);
    if (SUCCEEDED(hr) && pDesc && g_cfg.spoofDisplayResolution && g_cfg.hasResolutionOverride()) {
        int left = g_cfg.hasPositionOverride() ? g_cfg.posX : pDesc->DesktopCoordinates.left;
        int top  = g_cfg.hasPositionOverride() ? g_cfg.posY : pDesc->DesktopCoordinates.top;
        pDesc->DesktopCoordinates = { left, top, left + g_cfg.width, top + g_cfg.height };
        LogOnce("dxgi_output_desc", "[DXGI] Spoofed IDXGIOutput::GetDesc DesktopCoordinates to %dx%d", g_cfg.width, g_cfg.height);
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE Hk_GetDisplayModeList(
    IDXGIOutput* out, DXGI_FORMAT format, UINT flags, UINT* pNumModes, DXGI_MODE_DESC* pDesc) {
    if (!g_cfg.hasResolutionOverride() || !pNumModes) {
        return o_GetDisplayModeList(out, format, flags, pNumModes, pDesc);
    }

    const UINT targetW = static_cast<UINT>(g_cfg.width);
    const UINT targetH = static_cast<UINT>(g_cfg.height);

    // Query real mode list
    UINT realCount = 0;
    HRESULT hr = o_GetDisplayModeList(out, format, flags, &realCount, nullptr);
    if (FAILED(hr)) return hr;

    std::vector<DXGI_MODE_DESC> modes(realCount);
    if (realCount > 0) {
        hr = o_GetDisplayModeList(out, format, flags, &realCount, modes.data());
        if (FAILED(hr)) return hr;
        modes.resize(realCount);
    }

    std::vector<DXGI_MODE_DESC> filtered;
    filtered.reserve(modes.size() + 1);
    bool hasTarget = false;
    DXGI_RATIONAL sampleRate{60, 1};
    for (const auto& m : modes) {
        if (m.RefreshRate.Denominator != 0) sampleRate = m.RefreshRate;
        if (m.Width == targetW && m.Height == targetH) hasTarget = true;
        if (g_cfg.spoofDisplayResolution && (m.Width > targetW || m.Height > targetH)) continue;
        filtered.push_back(m);
    }

    if (!hasTarget) {
        DXGI_MODE_DESC custom{};
        custom.Width = targetW;
        custom.Height = targetH;
        custom.RefreshRate = sampleRate;
        custom.Format = format;
        custom.ScanlineOrdering = DXGI_MODE_SCANLINE_ORDER_PROGRESSIVE;
        custom.Scaling = DXGI_MODE_SCALING_UNSPECIFIED;
        filtered.push_back(custom);
        LogOnce("dxgi_mode_inject", "[DXGI] Injected %ux%u into IDXGIOutput::GetDisplayModeList", targetW, targetH);
    }

    if (!pDesc) {
        *pNumModes = static_cast<UINT>(filtered.size());
        return S_OK;
    }

    UINT toCopy = *pNumModes;
    bool overflow = toCopy < filtered.size();
    if (toCopy > filtered.size()) toCopy = static_cast<UINT>(filtered.size());
    for (UINT i = 0; i < toCopy; ++i) pDesc[i] = filtered[i];
    *pNumModes = toCopy;
    return overflow ? DXGI_ERROR_MORE_DATA : S_OK;
}

void ComputeDxgiBackbufferSize(UINT origW, UINT origH, UINT& outW, UINT& outH) {
    if (origW > 0 && origH > 0 && g_dxgiGameAspect.load() <= 0.0) {
        g_dxgiGameAspect.store(static_cast<double>(origW) / static_cast<double>(origH));
    }
    if (!g_cfg.hasResolutionOverride() || !g_cfg.overrideBackBuffer) {
        outW = origW;
        outH = origH;
        return;
    }
    if (g_cfg.keepAspectRatio) {
        double aspect = g_cfg.aspectRatio > 0.0 ? g_cfg.aspectRatio : g_dxgiGameAspect.load();
        RECT fitted{};
        if (ComputeAspectRect(g_cfg.width, g_cfg.height, aspect, fitted)) {
            outW = static_cast<UINT>(fitted.right - fitted.left);
            outH = static_cast<UINT>(fitted.bottom - fitted.top);
            return;
        }
    }
    outW = static_cast<UINT>(g_cfg.width);
    outH = static_cast<UINT>(g_cfg.height);
}

HRESULT STDMETHODCALLTYPE Hk_ResizeBuffers(IDXGISwapChain* sc, UINT count, UINT width, UINT height, DXGI_FORMAT fmt, UINT flags) {
    if (g_cfg.hasResolutionOverride() && g_cfg.overrideBackBuffer) {
        ComputeDxgiBackbufferSize(width, height, width, height);
        LogOnce("dxgi_resize_buffers", "[DXGI] Forced ResizeBuffers backbuffer to %ux%u", width, height);
    }
    return o_ResizeBuffers(sc, count, width, height, fmt, flags);
}

HRESULT STDMETHODCALLTYPE Hk_ResizeTarget(IDXGISwapChain* sc, const DXGI_MODE_DESC* desc) {
    if (g_cfg.forceWindowed && desc) {
        DXGI_MODE_DESC copy = *desc;
        if (g_cfg.hasResolutionOverride()) {
            copy.Width = static_cast<UINT>(g_cfg.width);
            copy.Height = static_cast<UINT>(g_cfg.height);
        }
        return o_ResizeTarget(sc, &copy);
    }
    return o_ResizeTarget(sc, desc);
}

void HookSwapChain(IDXGISwapChain* sc, HWND hwnd) {
    if (!sc) return;
    if (hwnd) RegisterGameWindow(hwnd);
    else if (HWND w = GetSwapChainHwnd(sc)) RegisterGameWindow(w);

    HookVtableSlot(sc, 8,  reinterpret_cast<void*>(&Hk_Present),            &o_Present,            "IDXGISwapChain::Present");
    HookVtableSlot(sc, 10, reinterpret_cast<void*>(&Hk_SetFullscreenState), &o_SetFullscreenState, "IDXGISwapChain::SetFullscreenState");
    HookVtableSlot(sc, 13, reinterpret_cast<void*>(&Hk_ResizeBuffers),      &o_ResizeBuffers,      "IDXGISwapChain::ResizeBuffers");
    HookVtableSlot(sc, 14, reinterpret_cast<void*>(&Hk_ResizeTarget),       &o_ResizeTarget,       "IDXGISwapChain::ResizeTarget");

    IDXGISwapChain1* sc1 = nullptr;
    if (SUCCEEDED(sc->QueryInterface(__uuidof(IDXGISwapChain1), reinterpret_cast<void**>(&sc1))) && sc1) {
        HookVtableSlot(sc1, 22, reinterpret_cast<void*>(&Hk_Present1), &o_Present1, "IDXGISwapChain1::Present1");
        sc1->Release();
    }
}

HRESULT STDMETHODCALLTYPE Hk_CreateSwapChain(IDXGIFactory* factory, IUnknown* device, DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** outSc) {
    DXGI_SWAP_CHAIN_DESC local{};
    if (desc) {
        local = *desc;
        if (g_cfg.forceWindowed) local.Windowed = TRUE;
        if (local.OutputWindow) RegisterGameWindow(local.OutputWindow);
        if (g_cfg.hasResolutionOverride()) {
            UINT origW = local.BufferDesc.Width, origH = local.BufferDesc.Height;
            ComputeDxgiBackbufferSize(origW, origH, local.BufferDesc.Width, local.BufferDesc.Height);
            LogOnce("dxgi_sc_res", "[DXGI] Forced CreateSwapChain backbuffer %ux%u -> %ux%u",
                    origW, origH, local.BufferDesc.Width, local.BufferDesc.Height);
        }
        desc = &local;
    }
    HRESULT hr = o_CreateSwapChain(factory, device, desc, outSc);
    if (SUCCEEDED(hr) && outSc && *outSc) {
        HookSwapChain(*outSc, desc ? desc->OutputWindow : nullptr);
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE Hk_CreateSwapChainForHwnd(
    IDXGIFactory2* factory, IUnknown* device, HWND hwnd,
    const DXGI_SWAP_CHAIN_DESC1* desc, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fsDesc,
    IDXGIOutput* restrictOutput, IDXGISwapChain1** outSc) {
    DXGI_SWAP_CHAIN_DESC1 localDesc{};
    if (hwnd) RegisterGameWindow(hwnd);
    if (desc) {
        localDesc = *desc;
        if (g_cfg.hasResolutionOverride()) {
            UINT origW = localDesc.Width, origH = localDesc.Height;
            ComputeDxgiBackbufferSize(origW, origH, localDesc.Width, localDesc.Height);
            LogOnce("dxgi_sc_hwnd_res", "[DXGI] Forced CreateSwapChainForHwnd backbuffer %ux%u -> %ux%u",
                    origW, origH, localDesc.Width, localDesc.Height);
        }
        if (g_cfg.keepAspectRatio &&
            (localDesc.SwapEffect == DXGI_SWAP_EFFECT_FLIP_DISCARD ||
             localDesc.SwapEffect == DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL)) {
            localDesc.Scaling = DXGI_SCALING_ASPECT_RATIO_STRETCH;
            LogOnce("dxgi_aspect", "[DXGI] Enabled DXGI_SCALING_ASPECT_RATIO_STRETCH for black bars");
        }
        desc = &localDesc;
    }
    DXGI_SWAP_CHAIN_FULLSCREEN_DESC localFs{};
    if (g_cfg.forceWindowed) {
        if (fsDesc) localFs = *fsDesc;
        localFs.Windowed = TRUE;
        fsDesc = &localFs;
    }
    HRESULT hr = o_CreateSwapChainForHwnd(factory, device, hwnd, desc, fsDesc, restrictOutput, outSc);
    if (SUCCEEDED(hr) && outSc && *outSc) {
        HookSwapChain(*outSc, hwnd);
    }
    return hr;
}

void HookFactory(void* factoryPtr) {
    if (!factoryPtr) return;
    IUnknown* unk = static_cast<IUnknown*>(factoryPtr);

    IDXGIFactory* f0 = nullptr;
    if (SUCCEEDED(unk->QueryInterface(__uuidof(IDXGIFactory), reinterpret_cast<void**>(&f0))) && f0) {
        HookVtableSlot(f0, 10, reinterpret_cast<void*>(&Hk_CreateSwapChain), &o_CreateSwapChain, "IDXGIFactory::CreateSwapChain");
        // Hook IDXGIOutput::GetDisplayModeList via primary adapter output
        IDXGIAdapter* adapter = nullptr;
        if (SUCCEEDED(f0->EnumAdapters(0, &adapter)) && adapter) {
            IDXGIOutput* output = nullptr;
            if (SUCCEEDED(adapter->EnumOutputs(0, &output)) && output) {
                HookVtableSlot(output, 7, reinterpret_cast<void*>(&Hk_GetOutputDesc),      &o_GetOutputDesc,      "IDXGIOutput::GetDesc");
                HookVtableSlot(output, 8, reinterpret_cast<void*>(&Hk_GetDisplayModeList), &o_GetDisplayModeList, "IDXGIOutput::GetDisplayModeList");
                output->Release();
            }
            adapter->Release();
        }
        f0->Release();
    }

    IDXGIFactory2* f2 = nullptr;
    if (SUCCEEDED(unk->QueryInterface(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&f2))) && f2) {
        HookVtableSlot(f2, 15, reinterpret_cast<void*>(&Hk_CreateSwapChainForHwnd), &o_CreateSwapChainForHwnd, "IDXGIFactory2::CreateSwapChainForHwnd");
        f2->Release();
    }
}

HRESULT WINAPI Hk_CreateDXGIFactory(REFIID riid, void** ppFactory) {
    HRESULT hr = o_CreateDXGIFactory(riid, ppFactory);
    if (SUCCEEDED(hr) && ppFactory && *ppFactory) HookFactory(*ppFactory);
    return hr;
}

HRESULT WINAPI Hk_CreateDXGIFactory1(REFIID riid, void** ppFactory) {
    HRESULT hr = o_CreateDXGIFactory1(riid, ppFactory);
    if (SUCCEEDED(hr) && ppFactory && *ppFactory) HookFactory(*ppFactory);
    return hr;
}

HRESULT WINAPI Hk_CreateDXGIFactory2(UINT flags, REFIID riid, void** ppFactory) {
    HRESULT hr = o_CreateDXGIFactory2(flags, riid, ppFactory);
    if (SUCCEEDED(hr) && ppFactory && *ppFactory) HookFactory(*ppFactory);
    return hr;
}

HRESULT WINAPI Hk_D3D11CreateDeviceAndSwapChain(
    IDXGIAdapter* adapter, D3D_DRIVER_TYPE driverType, HMODULE sw, UINT flags,
    const D3D_FEATURE_LEVEL* levels, UINT numLevels, UINT sdkVersion,
    const DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** outSc,
    ID3D11Device** outDev, D3D_FEATURE_LEVEL* outLevel, ID3D11DeviceContext** outCtx) {
    DXGI_SWAP_CHAIN_DESC local{};
    if (desc) {
        local = *desc;
        if (g_cfg.forceWindowed) local.Windowed = TRUE;
        if (local.OutputWindow) RegisterGameWindow(local.OutputWindow);
        if (g_cfg.hasResolutionOverride()) {
            UINT origW = local.BufferDesc.Width, origH = local.BufferDesc.Height;
            ComputeDxgiBackbufferSize(origW, origH, local.BufferDesc.Width, local.BufferDesc.Height);
            LogOnce("dxgi_sc_res", "[DXGI] Forced CreateSwapChain backbuffer %ux%u -> %ux%u",
                    origW, origH, local.BufferDesc.Width, local.BufferDesc.Height);
        }
        desc = &local;
    }
    HRESULT hr = o_D3D11CreateDeviceAndSwapChain(adapter, driverType, sw, flags, levels, numLevels, sdkVersion, desc, outSc, outDev, outLevel, outCtx);
    if (SUCCEEDED(hr) && outSc && *outSc) {
        HookSwapChain(*outSc, desc ? desc->OutputWindow : nullptr);
    }
    return hr;
}

} // namespace

bool TryInstallDxgiHooks() {
    if (!g_cfg.hookDXGI) return false;
    bool didAny = false;

    if (!g_dxgiHooked.load() && GetModuleHandleW(L"dxgi.dll")) {
        if (!g_dxgiHooked.exchange(true)) {
            MH_CreateHookApi(L"dxgi.dll", "CreateDXGIFactory",  reinterpret_cast<void*>(&Hk_CreateDXGIFactory),  reinterpret_cast<void**>(&o_CreateDXGIFactory));
            MH_CreateHookApi(L"dxgi.dll", "CreateDXGIFactory1", reinterpret_cast<void*>(&Hk_CreateDXGIFactory1), reinterpret_cast<void**>(&o_CreateDXGIFactory1));
            MH_CreateHookApi(L"dxgi.dll", "CreateDXGIFactory2", reinterpret_cast<void*>(&Hk_CreateDXGIFactory2), reinterpret_cast<void**>(&o_CreateDXGIFactory2));
            MH_EnableHook(MH_ALL_HOOKS);
            Log("[DXGI] Hooked dxgi.dll factory entrypoints (DX10/DX11/DX12)");
            didAny = true;
        }
    }

    if (!g_d3d11Hooked.load() && GetModuleHandleW(L"d3d11.dll")) {
        if (!g_d3d11Hooked.exchange(true)) {
            MH_CreateHookApi(L"d3d11.dll", "D3D11CreateDeviceAndSwapChain",
                             reinterpret_cast<void*>(&Hk_D3D11CreateDeviceAndSwapChain),
                             reinterpret_cast<void**>(&o_D3D11CreateDeviceAndSwapChain));
            MH_EnableHook(MH_ALL_HOOKS);
            Log("[DXGI] Hooked d3d11.dll D3D11CreateDeviceAndSwapChain");
            didAny = true;
        }
    }

    return didAny;
}

}

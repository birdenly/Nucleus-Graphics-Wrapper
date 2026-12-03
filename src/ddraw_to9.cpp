#include "ddraw_to9.hpp"
#include "config.hpp"
#include "fps_limiter.hpp"
#include "log.hpp"
#include "window_hooks.hpp"

#ifdef _WIN64
namespace ngw {
HRESULT CreateNativeDDrawTo9(void**, bool) { return E_NOTIMPL; }
}
#else

#include <ddraw.h>
#include <d3d9.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <vector>

namespace ngw {
namespace {

using Direct3DCreate9_fn = IDirect3D9* (WINAPI*)(UINT);

class NgwDDraw7;
class NgwDDrawSurface7;

// ---------------------------------------------------------------------------
// Palette (8-bit indexed color support)
// ---------------------------------------------------------------------------
class NgwDDrawPalette final : public IDirectDrawPalette {
public:
    NgwDDrawPalette(DWORD flags, LPPALETTEENTRY entries) : m_flags(flags) {
        if (entries) {
            std::memcpy(m_entries, entries, sizeof(m_entries));
        } else {
            for (int i = 0; i < 256; ++i) {
                m_entries[i].peRed = static_cast<BYTE>(i);
                m_entries[i].peGreen = static_cast<BYTE>(i);
                m_entries[i].peBlue = static_cast<BYTE>(i);
                m_entries[i].peFlags = 0;
            }
        }
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, LPVOID* ppvObj) override {
        if (!ppvObj) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDirectDrawPalette) {
            *ppvObj = this;
            AddRef();
            return S_OK;
        }
        *ppvObj = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_ref; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --m_ref;
        if (r == 0) delete this;
        return r;
    }

    HRESULT STDMETHODCALLTYPE GetCaps(LPDWORD caps) override {
        if (!caps) return DDERR_INVALIDPARAMS;
        *caps = m_flags;
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE GetEntries(DWORD, DWORD base, DWORD num, LPPALETTEENTRY entries) override {
        if (!entries || base >= 256) return DDERR_INVALIDPARAMS;
        DWORD count = std::min<DWORD>(num, 256 - base);
        std::memcpy(entries, &m_entries[base], count * sizeof(PALETTEENTRY));
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE Initialize(LPDIRECTDRAW, DWORD, LPPALETTEENTRY) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE SetEntries(DWORD, DWORD start, DWORD count, LPPALETTEENTRY entries) override {
        if (!entries || start >= 256) return DDERR_INVALIDPARAMS;
        DWORD n = std::min<DWORD>(count, 256 - start);
        std::memcpy(&m_entries[start], entries, n * sizeof(PALETTEENTRY));
        return DD_OK;
    }

    uint32_t ColorXRGB(uint8_t idx) const {
        const auto& e = m_entries[idx];
        return 0xFF000000u | (uint32_t(e.peRed) << 16) | (uint32_t(e.peGreen) << 8) | uint32_t(e.peBlue);
    }

private:
    std::atomic<ULONG> m_ref{1};
    DWORD m_flags = 0;
    PALETTEENTRY m_entries[256]{};
};

// ---------------------------------------------------------------------------
// Clipper
// ---------------------------------------------------------------------------
class NgwDDrawClipper final : public IDirectDrawClipper {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, LPVOID* ppvObj) override {
        if (!ppvObj) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDirectDrawClipper) {
            *ppvObj = this;
            AddRef();
            return S_OK;
        }
        *ppvObj = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_ref; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --m_ref;
        if (r == 0) delete this;
        return r;
    }

    HRESULT STDMETHODCALLTYPE GetClipList(LPRECT, LPRGNDATA, LPDWORD) override { return DDERR_NOCLIPLIST; }
    HRESULT STDMETHODCALLTYPE GetHWnd(HWND* outHwnd) override {
        if (!outHwnd) return DDERR_INVALIDPARAMS;
        *outHwnd = m_hwnd;
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE Initialize(LPDIRECTDRAW, DWORD) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE IsClipListChanged(BOOL* changed) override {
        if (changed) *changed = FALSE;
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE SetClipList(LPRGNDATA, DWORD) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE SetHWnd(DWORD, HWND hwnd) override {
        m_hwnd = hwnd;
        if (hwnd) RegisterGameWindow(hwnd);
        return DD_OK;
    }

private:
    std::atomic<ULONG> m_ref{1};
    HWND m_hwnd = nullptr;
};

// ---------------------------------------------------------------------------
// Pixel format helpers
// ---------------------------------------------------------------------------
void FillPixelFormat(DDPIXELFORMAT& pf, DWORD bpp) {
    std::memset(&pf, 0, sizeof(pf));
    pf.dwSize = sizeof(DDPIXELFORMAT);
    pf.dwRGBBitCount = bpp;
    if (bpp == 8) {
        pf.dwFlags = DDPF_RGB | DDPF_PALETTEINDEXED8;
    } else if (bpp == 16) {
        pf.dwFlags = DDPF_RGB;
        pf.dwRBitMask = 0xF800;
        pf.dwGBitMask = 0x07E0;
        pf.dwBBitMask = 0x001F;
    } else if (bpp == 24) {
        pf.dwFlags = DDPF_RGB;
        pf.dwRBitMask = 0x00FF0000;
        pf.dwGBitMask = 0x0000FF00;
        pf.dwBBitMask = 0x000000FF;
    } else {
        pf.dwFlags = DDPF_RGB;
        pf.dwRGBBitCount = 32;
        pf.dwRBitMask = 0x00FF0000;
        pf.dwGBitMask = 0x0000FF00;
        pf.dwBBitMask = 0x000000FF;
    }
}

// ---------------------------------------------------------------------------
// DirectDraw7 -> Direct3D9 Presenter Host
// ---------------------------------------------------------------------------
class NgwDDraw7 final : public IDirectDraw7 {
public:
    NgwDDraw7() = default;
    ~NgwDDraw7() { ReleaseD3D9(); }

    void PresentSurface(NgwDDrawSurface7* surf);

    HWND  GetHwnd() const { return m_hwnd ? m_hwnd : GetTrackedGameWindow(); }
    DWORD GetModeW() const { return m_modeW; }
    DWORD GetModeH() const { return m_modeH; }
    DWORD GetModeBpp() const { return m_modeBpp; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, LPVOID* ppvObj) override {
        if (!ppvObj) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDirectDraw || riid == IID_IDirectDraw2 ||
            riid == IID_IDirectDraw4 || riid == IID_IDirectDraw7) {
            *ppvObj = this;
            AddRef();
            return S_OK;
        }
        LogOnce("ddraw_to9_qi_unsupported", "[DDrawTo9] Unsupported QueryInterface requested (e.g. 3D D3D6/7 interface)");
        *ppvObj = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_ref; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --m_ref;
        if (r == 0) delete this;
        return r;
    }

    HRESULT STDMETHODCALLTYPE Compact() override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE CreateClipper(DWORD, LPDIRECTDRAWCLIPPER* out, IUnknown*) override {
        if (!out) return DDERR_INVALIDPARAMS;
        *out = new NgwDDrawClipper();
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE CreatePalette(DWORD flags, LPPALETTEENTRY entries, LPDIRECTDRAWPALETTE* out, IUnknown*) override {
        if (!out) return DDERR_INVALIDPARAMS;
        *out = new NgwDDrawPalette(flags, entries);
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE CreateSurface(LPDDSURFACEDESC2 desc, LPDIRECTDRAWSURFACE7* out, IUnknown*) override;
    HRESULT STDMETHODCALLTYPE DuplicateSurface(LPDIRECTDRAWSURFACE7, LPDIRECTDRAWSURFACE7*) override { return DDERR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumDisplayModes(DWORD, LPDDSURFACEDESC2, LPVOID ctx, LPDDENUMMODESCALLBACK2 cb) override {
        if (!cb) return DDERR_INVALIDPARAMS;
        struct Mode { DWORD w, h, bpp; };
        const Mode modes[] = {
            {640, 480, 8}, {640, 480, 16}, {640, 480, 32},
            {800, 600, 16}, {800, 600, 32},
            {1024, 768, 16}, {1024, 768, 32},
            {1280, 720, 32}, {1920, 1080, 32}
        };
        for (const auto& m : modes) {
            DDSURFACEDESC2 d{};
            d.dwSize = sizeof(d);
            d.dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT | DDSD_REFRESHRATE;
            d.dwWidth = m.w;
            d.dwHeight = m.h;
            d.dwRefreshRate = 60;
            FillPixelFormat(d.ddpfPixelFormat, m.bpp);
            if (cb(&d, ctx) == DDENUMRET_CANCEL) break;
        }
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE EnumSurfaces(DWORD, LPDDSURFACEDESC2, LPVOID, LPDDENUMSURFACESCALLBACK7) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE FlipToGDISurface() override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE GetCaps(LPDDCAPS driverCaps, LPDDCAPS helCaps) override {
        auto fill = [](LPDDCAPS c) {
            if (!c) return;
            DWORD sz = c->dwSize;
            std::memset(c, 0, sz);
            c->dwSize = sz;
            c->dwCaps = DDCAPS_BLT | DDCAPS_BLTCOLORFILL | DDCAPS_BLTSTRETCH | DDCAPS_PALETTE;
            c->dwVidMemTotal = 256 * 1024 * 1024;
            c->dwVidMemFree  = 256 * 1024 * 1024;
            c->ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_BACKBUFFER | DDSCAPS_COMPLEX | DDSCAPS_FLIP | DDSCAPS_OFFSCREENPLAIN;
        };
        fill(driverCaps);
        fill(helCaps);
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDisplayMode(LPDDSURFACEDESC2 desc) override {
        if (!desc) return DDERR_INVALIDPARAMS;
        DWORD sz = desc->dwSize;
        std::memset(desc, 0, sz);
        desc->dwSize = sz;
        desc->dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT | DDSD_REFRESHRATE;
        desc->dwWidth = m_modeW;
        desc->dwHeight = m_modeH;
        desc->dwRefreshRate = 60;
        FillPixelFormat(desc->ddpfPixelFormat, m_modeBpp);
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFourCCCodes(LPDWORD num, LPDWORD) override {
        if (num) *num = 0;
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE GetGDISurface(LPDIRECTDRAWSURFACE7*) override { return DDERR_NOTFOUND; }
    HRESULT STDMETHODCALLTYPE GetMonitorFrequency(LPDWORD freq) override {
        if (freq) *freq = 60;
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE GetScanLine(LPDWORD line) override {
        if (line) *line = 0;
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE GetVerticalBlankStatus(LPBOOL isInVB) override {
        if (isInVB) *isInVB = TRUE;
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE Initialize(GUID*) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE RestoreDisplayMode() override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE SetCooperativeLevel(HWND hwnd, DWORD) override {
        if (hwnd) {
            m_hwnd = hwnd;
            RegisterGameWindow(hwnd);
        }
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE SetDisplayMode(DWORD w, DWORD h, DWORD bpp, DWORD, DWORD) override {
        if (w > 0 && h > 0) {
            m_modeW = w;
            m_modeH = h;
        }
        if (bpp == 8 || bpp == 16 || bpp == 24 || bpp == 32) {
            m_modeBpp = bpp;
        }
        Log("[DDrawTo9] Virtual display mode set: %lux%lu@%lu-bit", m_modeW, m_modeH, m_modeBpp);
        EnsureD3D9(m_modeW, m_modeH);
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE WaitForVerticalBlank(DWORD, HANDLE) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE GetAvailableVidMem(LPDDSCAPS2, LPDWORD total, LPDWORD freeMem) override {
        if (total) *total = 256 * 1024 * 1024;
        if (freeMem) *freeMem = 256 * 1024 * 1024;
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE GetSurfaceFromDC(HDC, LPDIRECTDRAWSURFACE7*) override { return DDERR_NOTFOUND; }
    HRESULT STDMETHODCALLTYPE RestoreAllSurfaces() override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE TestCooperativeLevel() override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE GetDeviceIdentifier(LPDDDEVICEIDENTIFIER2 id, DWORD) override {
        if (!id) return DDERR_INVALIDPARAMS;
        std::memset(id, 0, sizeof(*id));
        strcpy_s(id->szDriver, sizeof(id->szDriver), "d3d9.dll");
        strcpy_s(id->szDescription, sizeof(id->szDescription), "Nucleus Native DDrawTo9");
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE StartModeTest(LPSIZE, DWORD, DWORD) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE EvaluateMode(DWORD, DWORD*) override { return DD_OK; }

private:
    bool EnsureD3D9(DWORD srcW, DWORD srcH) {
        HWND hwnd = GetHwnd();
        if (!hwnd) return false;

        if (!m_d3d9) {
            HMODULE mod = LoadLibraryW(L"d3d9.dll");
            if (!mod) return false;
            auto createFn = reinterpret_cast<Direct3DCreate9_fn>(GetProcAddress(mod, "Direct3DCreate9"));
            if (!createFn) return false;
            m_d3d9 = createFn(D3D_SDK_VERSION);
            if (!m_d3d9) return false;
        }

        if (!m_dev) {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            UINT bbW = g_cfg.hasResolutionOverride() ? static_cast<UINT>(g_cfg.width) : static_cast<UINT>(std::max<LONG>(rc.right - rc.left, LONG(srcW)));
            UINT bbH = g_cfg.hasResolutionOverride() ? static_cast<UINT>(g_cfg.height) : static_cast<UINT>(std::max<LONG>(rc.bottom - rc.top, LONG(srcH)));

            D3DPRESENT_PARAMETERS pp{};
            pp.Windowed = TRUE;
            pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
            pp.hDeviceWindow = hwnd;
            pp.BackBufferFormat = D3DFMT_X8R8G8B8;
            pp.BackBufferWidth = bbW;
            pp.BackBufferHeight = bbH;
            pp.PresentationInterval = (g_cfg.vsync == 0) ? D3DPRESENT_INTERVAL_IMMEDIATE : D3DPRESENT_INTERVAL_ONE;

            HRESULT hr = m_d3d9->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd,
                                              D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED, &pp, &m_dev);
            if (FAILED(hr)) {
                hr = m_d3d9->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd,
                                          D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED, &pp, &m_dev);
            }
            if (FAILED(hr) || !m_dev) {
                Log("[DDrawTo9] Failed to create D3D9 device (hr=0x%08lx)", hr);
                return false;
            }
            Log("[DDrawTo9] Created native D3D9 presenter (%ux%u)", bbW, bbH);
        }

        if (!m_uploadSurf || m_uploadW != srcW || m_uploadH != srcH) {
            if (m_uploadSurf) { m_uploadSurf->Release(); m_uploadSurf = nullptr; }
            if (SUCCEEDED(m_dev->CreateOffscreenPlainSurface(srcW, srcH, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &m_uploadSurf, nullptr))) {
                m_uploadW = srcW;
                m_uploadH = srcH;
            }
        }
        return m_dev && m_uploadSurf;
    }

    void ReleaseD3D9() {
        if (m_uploadSurf) { m_uploadSurf->Release(); m_uploadSurf = nullptr; }
        if (m_dev)        { m_dev->Release(); m_dev = nullptr; }
        if (m_d3d9)       { m_d3d9->Release(); m_d3d9 = nullptr; }
    }

    std::atomic<ULONG> m_ref{1};
    HWND m_hwnd = nullptr;
    DWORD m_modeW = 640, m_modeH = 480, m_modeBpp = 16;

    IDirect3D9* m_d3d9 = nullptr;
    IDirect3DDevice9* m_dev = nullptr;
    IDirect3DSurface9* m_uploadSurf = nullptr;
    DWORD m_uploadW = 0, m_uploadH = 0;
};

// ---------------------------------------------------------------------------
// DirectDrawSurface7 (Software backing + D3D9 Primary Presentation)
// ---------------------------------------------------------------------------
class NgwDDrawSurface7 final : public IDirectDrawSurface7 {
public:
    NgwDDrawSurface7(NgwDDraw7* owner, DWORD w, DWORD h, DWORD bpp, DWORD caps, bool isPrimary)
        : m_owner(owner), m_w(w), m_h(h), m_bpp(bpp), m_caps(caps), m_isPrimary(isPrimary) {
        m_owner->AddRef();
        m_bytesPerPixel = std::max<DWORD>(1, bpp / 8);
        m_pitch = ((m_w * m_bytesPerPixel) + 3) & ~3u;
        m_pixels.resize(size_t(m_pitch) * m_h, 0);

        if (isPrimary && (caps & (DDSCAPS_FLIP | DDSCAPS_COMPLEX))) {
            m_backBuffer = new NgwDDrawSurface7(owner, w, h, bpp, DDSCAPS_BACKBUFFER, false);
        }
    }

    ~NgwDDrawSurface7() {
        if (m_dc) ReleaseDC(m_dc);
        if (m_backBuffer) m_backBuffer->Release();
        if (m_palette) m_palette->Release();
        if (m_clipper) m_clipper->Release();
        if (m_owner) m_owner->Release();
    }

    DWORD Width() const { return m_w; }
    DWORD Height() const { return m_h; }
    DWORD Bpp() const { return m_bpp; }
    DWORD Pitch() const { return m_pitch; }
    const uint8_t* Pixels() const { return m_pixels.data(); }
    NgwDDrawPalette* Palette() const { return m_palette; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, LPVOID* ppvObj) override {
        if (!ppvObj) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDirectDrawSurface ||
            riid == IID_IDirectDrawSurface2 || riid == IID_IDirectDrawSurface3 ||
            riid == IID_IDirectDrawSurface4 || riid == IID_IDirectDrawSurface7) {
            *ppvObj = this;
            AddRef();
            return S_OK;
        }
        *ppvObj = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_ref; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --m_ref;
        if (r == 0) delete this;
        return r;
    }

    HRESULT STDMETHODCALLTYPE AddAttachedSurface(LPDIRECTDRAWSURFACE7) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE AddOverlayDirtyRect(LPRECT) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE Blt(LPRECT dstRect, LPDIRECTDRAWSURFACE7 srcSurf, LPRECT srcRect, DWORD flags, LPDDBLTFX fx) override {
        RECT dRc = dstRect ? *dstRect : RECT{0, 0, LONG(m_w), LONG(m_h)};
        dRc.left   = std::clamp<LONG>(dRc.left,   0, LONG(m_w));
        dRc.right  = std::clamp<LONG>(dRc.right,  0, LONG(m_w));
        dRc.top    = std::clamp<LONG>(dRc.top,    0, LONG(m_h));
        dRc.bottom = std::clamp<LONG>(dRc.bottom, 0, LONG(m_h));
        if (dRc.right <= dRc.left || dRc.bottom <= dRc.top) return DD_OK;

        if ((flags & DDBLT_COLORFILL) && fx) {
            DWORD fill = fx->dwFillColor;
            for (LONG y = dRc.top; y < dRc.bottom; ++y) {
                uint8_t* row = m_pixels.data() + size_t(y) * m_pitch;
                for (LONG x = dRc.left; x < dRc.right; ++x) {
                    if (m_bytesPerPixel == 1) row[x] = static_cast<uint8_t>(fill);
                    else if (m_bytesPerPixel == 2) reinterpret_cast<uint16_t*>(row)[x] = static_cast<uint16_t>(fill);
                    else if (m_bytesPerPixel == 4) reinterpret_cast<uint32_t*>(row)[x] = fill;
                }
            }
        } else if (srcSurf) {
            auto* src = static_cast<NgwDDrawSurface7*>(srcSurf);
            RECT sRc = srcRect ? *srcRect : RECT{0, 0, LONG(src->m_w), LONG(src->m_h)};
            LONG sw = std::max<LONG>(1, sRc.right - sRc.left);
            LONG sh = std::max<LONG>(1, sRc.bottom - sRc.top);
            LONG dw = dRc.right - dRc.left;
            LONG dh = dRc.bottom - dRc.top;

            if (src->m_bytesPerPixel == m_bytesPerPixel) {
                for (LONG y = 0; y < dh; ++y) {
                    LONG sy = std::clamp<LONG>(sRc.top + (y * sh) / dh, 0, LONG(src->m_h) - 1);
                    const uint8_t* sRow = src->m_pixels.data() + size_t(sy) * src->m_pitch;
                    uint8_t* dRow = m_pixels.data() + size_t(dRc.top + y) * m_pitch;
                    if (sw == dw) {
                        std::memcpy(dRow + size_t(dRc.left) * m_bytesPerPixel,
                                    sRow + size_t(std::clamp<LONG>(sRc.left, 0, LONG(src->m_w) - 1)) * m_bytesPerPixel,
                                    size_t(dw) * m_bytesPerPixel);
                    } else {
                        for (LONG x = 0; x < dw; ++x) {
                            LONG sx = std::clamp<LONG>(sRc.left + (x * sw) / dw, 0, LONG(src->m_w) - 1);
                            std::memcpy(dRow + size_t(dRc.left + x) * m_bytesPerPixel,
                                        sRow + size_t(sx) * m_bytesPerPixel, m_bytesPerPixel);
                        }
                    }
                }
            }
        }

        if (m_isPrimary) m_owner->PresentSurface(this);
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE BltBatch(LPDDBLTBATCH, DWORD, DWORD) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE BltFast(DWORD x, DWORD y, LPDIRECTDRAWSURFACE7 srcSurf, LPRECT srcRect, DWORD) override {
        if (!srcSurf) return DDERR_INVALIDPARAMS;
        auto* src = static_cast<NgwDDrawSurface7*>(srcSurf);
        RECT sRc = srcRect ? *srcRect : RECT{0, 0, LONG(src->m_w), LONG(src->m_h)};
        RECT dRc{LONG(x), LONG(y), LONG(x) + (sRc.right - sRc.left), LONG(y) + (sRc.bottom - sRc.top)};
        return Blt(&dRc, srcSurf, &sRc, 0, nullptr);
    }
    HRESULT STDMETHODCALLTYPE DeleteAttachedSurface(DWORD, LPDIRECTDRAWSURFACE7) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE EnumAttachedSurfaces(LPVOID, LPDDENUMSURFACESCALLBACK7) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE EnumOverlayZOrders(DWORD, LPVOID, LPDDENUMSURFACESCALLBACK7) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE Flip(LPDIRECTDRAWSURFACE7, DWORD) override {
        if (m_backBuffer) {
            std::swap(m_pixels, m_backBuffer->m_pixels);
        }
        m_owner->PresentSurface(this);
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE GetAttachedSurface(LPDDSCAPS2, LPDIRECTDRAWSURFACE7* out) override {
        if (!out) return DDERR_INVALIDPARAMS;
        if (m_backBuffer) {
            m_backBuffer->AddRef();
            *out = m_backBuffer;
            return DD_OK;
        }
        *out = nullptr;
        return DDERR_NOTFOUND;
    }
    HRESULT STDMETHODCALLTYPE GetBltStatus(DWORD) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE GetCaps(LPDDSCAPS2 caps) override {
        if (!caps) return DDERR_INVALIDPARAMS;
        std::memset(caps, 0, sizeof(*caps));
        caps->dwCaps = m_caps;
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE GetClipper(LPDIRECTDRAWCLIPPER* out) override {
        if (!out) return DDERR_INVALIDPARAMS;
        if (m_clipper) m_clipper->AddRef();
        *out = m_clipper;
        return m_clipper ? DD_OK : DDERR_NOCLIPPERATTACHED;
    }
    HRESULT STDMETHODCALLTYPE GetColorKey(DWORD, LPDDCOLORKEY) override { return DDERR_NOCOLORKEY; }
    HRESULT STDMETHODCALLTYPE GetDC(HDC* outDc) override {
        if (!outDc) return DDERR_INVALIDPARAMS;
        if (!m_dc) {
            BITMAPINFO bmi{};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = LONG(m_w);
            bmi.bmiHeader.biHeight = -LONG(m_h); // top-down
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;
            void* dibBits = nullptr;
            m_dc = CreateCompatibleDC(nullptr);
            m_dib = CreateDIBSection(m_dc, &bmi, DIB_RGB_COLORS, &dibBits, nullptr, 0);
            m_oldBmp = SelectObject(m_dc, m_dib);
            m_dibBits = static_cast<uint32_t*>(dibBits);
        }
        *outDc = m_dc;
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFlipStatus(DWORD) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE GetOverlayPosition(LPLONG, LPLONG) override { return DDERR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE GetPalette(LPDIRECTDRAWPALETTE* out) override {
        if (!out) return DDERR_INVALIDPARAMS;
        if (m_palette) m_palette->AddRef();
        *out = m_palette;
        return m_palette ? DD_OK : DDERR_NOPALETTEATTACHED;
    }
    HRESULT STDMETHODCALLTYPE GetPixelFormat(LPDDPIXELFORMAT pf) override {
        if (!pf) return DDERR_INVALIDPARAMS;
        FillPixelFormat(*pf, m_bpp);
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE GetSurfaceDesc(LPDDSURFACEDESC2 desc) override {
        if (!desc) return DDERR_INVALIDPARAMS;
        DWORD sz = desc->dwSize ? desc->dwSize : sizeof(DDSURFACEDESC2);
        std::memset(desc, 0, sz);
        desc->dwSize = sz;
        desc->dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT;
        desc->dwWidth = m_w;
        desc->dwHeight = m_h;
        desc->lPitch = LONG(m_pitch);
        desc->ddsCaps.dwCaps = m_caps;
        FillPixelFormat(desc->ddpfPixelFormat, m_bpp);
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE Initialize(LPDIRECTDRAW, LPDDSURFACEDESC2) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE IsLost() override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE Lock(LPRECT rect, LPDDSURFACEDESC2 desc, DWORD, HANDLE) override {
        if (!desc) return DDERR_INVALIDPARAMS;
        GetSurfaceDesc(desc);
        size_t offset = 0;
        if (rect) offset = size_t(std::max<LONG>(0, rect->top)) * m_pitch + size_t(std::max<LONG>(0, rect->left)) * m_bytesPerPixel;
        desc->lpSurface = m_pixels.data() + offset;
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE ReleaseDC(HDC dc) override {
        if (dc && dc == m_dc) {
            if (m_dibBits && m_bpp == 32) {
                for (DWORD y = 0; y < m_h; ++y)
                    std::memcpy(m_pixels.data() + size_t(y) * m_pitch, m_dibBits + size_t(y) * m_w, size_t(m_w) * 4);
            }
            if (m_isPrimary) m_owner->PresentSurface(this);
            SelectObject(m_dc, m_oldBmp);
            DeleteObject(m_dib);
            DeleteDC(m_dc);
            m_dc = nullptr; m_dib = nullptr; m_oldBmp = nullptr; m_dibBits = nullptr;
        }
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE Restore() override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE SetClipper(LPDIRECTDRAWCLIPPER clipper) override {
        if (m_clipper) m_clipper->Release();
        m_clipper = static_cast<NgwDDrawClipper*>(clipper);
        if (m_clipper) m_clipper->AddRef();
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE SetColorKey(DWORD, LPDDCOLORKEY) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE SetOverlayPosition(LONG, LONG) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE SetPalette(LPDIRECTDRAWPALETTE pal) override {
        if (m_palette) m_palette->Release();
        m_palette = static_cast<NgwDDrawPalette*>(pal);
        if (m_palette) m_palette->AddRef();
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE Unlock(LPRECT) override {
        if (m_isPrimary) m_owner->PresentSurface(this);
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE UpdateOverlay(LPRECT, LPDIRECTDRAWSURFACE7, LPRECT, DWORD, LPDDOVERLAYFX) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE UpdateOverlayDisplay(DWORD) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE UpdateOverlayZOrder(DWORD, LPDIRECTDRAWSURFACE7) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE GetDDInterface(LPVOID* out) override {
        if (!out) return DDERR_INVALIDPARAMS;
        m_owner->AddRef();
        *out = m_owner;
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE PageLock(DWORD) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE PageUnlock(DWORD) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE SetSurfaceDesc(LPDDSURFACEDESC2, DWORD) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, LPVOID, DWORD, DWORD) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, LPVOID, LPDWORD) override { return DDERR_NOTFOUND; }
    HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE GetUniquenessValue(LPDWORD val) override { if (val) *val = 1; return DD_OK; }
    HRESULT STDMETHODCALLTYPE ChangeUniquenessValue() override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE SetPriority(DWORD) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE GetPriority(LPDWORD p) override { if (p) *p = 0; return DD_OK; }
    HRESULT STDMETHODCALLTYPE SetLOD(DWORD) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE GetLOD(LPDWORD l) override { if (l) *l = 0; return DD_OK; }

private:
    std::atomic<ULONG> m_ref{1};
    NgwDDraw7* m_owner = nullptr;
    DWORD m_w = 0, m_h = 0, m_bpp = 16, m_bytesPerPixel = 2, m_pitch = 0, m_caps = 0;
    bool m_isPrimary = false;
    std::vector<uint8_t> m_pixels;
    NgwDDrawSurface7* m_backBuffer = nullptr;
    NgwDDrawPalette* m_palette = nullptr;
    NgwDDrawClipper* m_clipper = nullptr;
    HDC m_dc = nullptr;
    HBITMAP m_dib = nullptr;
    HGDIOBJ m_oldBmp = nullptr;
    uint32_t* m_dibBits = nullptr;
};

HRESULT STDMETHODCALLTYPE NgwDDraw7::CreateSurface(LPDDSURFACEDESC2 desc, LPDIRECTDRAWSURFACE7* out, IUnknown*) {
    if (!desc || !out) return DDERR_INVALIDPARAMS;
    bool isPrimary = (desc->dwFlags & DDSD_CAPS) && (desc->ddsCaps.dwCaps & DDSCAPS_PRIMARYSURFACE);
    DWORD w = (desc->dwFlags & DDSD_WIDTH)  && desc->dwWidth  > 0 ? desc->dwWidth  : m_modeW;
    DWORD h = (desc->dwFlags & DDSD_HEIGHT) && desc->dwHeight > 0 ? desc->dwHeight : m_modeH;
    DWORD bpp = (desc->dwFlags & DDSD_PIXELFORMAT) && desc->ddpfPixelFormat.dwRGBBitCount > 0
                    ? desc->ddpfPixelFormat.dwRGBBitCount
                    : m_modeBpp;
    DWORD caps = (desc->dwFlags & DDSD_CAPS) ? desc->ddsCaps.dwCaps : DDSCAPS_OFFSCREENPLAIN;
    *out = new NgwDDrawSurface7(this, w, h, bpp, caps, isPrimary);
    return DD_OK;
}

void NgwDDraw7::PresentSurface(NgwDDrawSurface7* surf) {
    if (!surf) return;
    DWORD w = surf->Width();
    DWORD h = surf->Height();
    if (!EnsureD3D9(w, h)) return;

    D3DLOCKED_RECT lr{};
    if (SUCCEEDED(m_uploadSurf->LockRect(&lr, nullptr, 0))) {
        const uint8_t* srcBase = surf->Pixels();
        DWORD srcPitch = surf->Pitch();
        DWORD bpp = surf->Bpp();
        NgwDDrawPalette* pal = surf->Palette();

        for (DWORD y = 0; y < h; ++y) {
            const uint8_t* sRow = srcBase + size_t(y) * srcPitch;
            uint32_t* dRow = reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(lr.pBits) + size_t(y) * lr.Pitch);
            if (bpp == 8) {
                for (DWORD x = 0; x < w; ++x)
                    dRow[x] = pal ? pal->ColorXRGB(sRow[x]) : (0xFF000000u | (uint32_t(sRow[x]) * 0x010101u));
            } else if (bpp == 16) {
                const uint16_t* s16 = reinterpret_cast<const uint16_t*>(sRow);
                for (DWORD x = 0; x < w; ++x) {
                    uint16_t p = s16[x];
                    uint32_t r = ((p >> 11) & 0x1F) * 255 / 31;
                    uint32_t g = ((p >> 5)  & 0x3F) * 255 / 63;
                    uint32_t b = ( p        & 0x1F) * 255 / 31;
                    dRow[x] = 0xFF000000u | (r << 16) | (g << 8) | b;
                }
            } else if (bpp == 24) {
                for (DWORD x = 0; x < w; ++x)
                    dRow[x] = 0xFF000000u | (uint32_t(sRow[x * 3 + 2]) << 16) | (uint32_t(sRow[x * 3 + 1]) << 8) | uint32_t(sRow[x * 3]);
            } else {
                std::memcpy(dRow, sRow, size_t(w) * 4);
            }
        }
        m_uploadSurf->UnlockRect();
    }

    IDirect3DSurface9* backBuf = nullptr;
    if (SUCCEEDED(m_dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuf)) && backBuf) {
        m_dev->StretchRect(m_uploadSurf, nullptr, backBuf, nullptr, D3DTEXF_LINEAR);
        backBuf->Release();
    }

    RECT aspectDst{};
    const RECT* pDst = nullptr;
    if (g_cfg.keepAspectRatio) {
        RECT client{};
        HWND hwnd = GetHwnd();
        double aspect = g_cfg.aspectRatio > 0.0 ? g_cfg.aspectRatio : (double(w) / double(h));
        if (hwnd && GetClientRect(hwnd, &client) &&
            ComputeAspectRect(client.right - client.left, client.bottom - client.top, aspect, aspectDst)) {
            pDst = &aspectDst;
        }
    }

    m_dev->Present(nullptr, pDst, nullptr, nullptr);
    LimitFrameRate(GetHwnd());
}

} // namespace

HRESULT CreateNativeDDrawTo9(void** outDD, bool) {
    if (!outDD) return DDERR_INVALIDPARAMS;
    *outDD = new NgwDDraw7();
    LogOnce("ddraw_to9_native", "[DDrawTo9] Created built-in native DirectDraw -> D3D9 translator");
    return DD_OK;
}

} // namespace ngw
#endif

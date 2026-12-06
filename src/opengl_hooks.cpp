#include "opengl_hooks.hpp"
#include "banner.hpp"
#include "config.hpp"
#include "fps_limiter.hpp"
#include "log.hpp"
#include "window_hooks.hpp"
#include "MinHook.h"
#include <atomic>
#include <cstring>

namespace ngw {
namespace {

std::atomic<bool> g_glHooked{false};

using wglSwapBuffers_t    = BOOL (WINAPI*)(HDC);
using wglGetProcAddress_t = PROC (WINAPI*)(LPCSTR);
using wglSwapIntervalEXT_t = BOOL (WINAPI*)(int);

wglSwapBuffers_t     o_wglSwapBuffers     = nullptr;
wglGetProcAddress_t  o_wglGetProcAddress  = nullptr;
wglSwapIntervalEXT_t o_wglSwapIntervalEXT = nullptr;

BOOL WINAPI Hk_wglSwapIntervalEXT(int interval) {
    if (g_cfg.vsync >= 0) {
        interval = g_cfg.vsync;
    }
    return o_wglSwapIntervalEXT ? o_wglSwapIntervalEXT(interval) : FALSE;
}

PROC WINAPI Hk_wglGetProcAddress(LPCSTR name) {
    PROC p = o_wglGetProcAddress(name);
    if (p && name && g_cfg.vsync >= 0 && std::strcmp(name, "wglSwapIntervalEXT") == 0) {
        o_wglSwapIntervalEXT = reinterpret_cast<wglSwapIntervalEXT_t>(p);
        LogOnce("gl_swapinterval", "[OpenGL] Intercepted wglSwapIntervalEXT (VSync=%d)", g_cfg.vsync);
        return reinterpret_cast<PROC>(&Hk_wglSwapIntervalEXT);
    }
    return p;
}

BOOL WINAPI Hk_wglSwapBuffers(HDC hdc) {
    LogOnce("gl_swapbuffers", "[OpenGL] wglSwapBuffers active");
    HWND wnd = hdc ? WindowFromDC(hdc) : nullptr;
    if (wnd && !GetTrackedGameWindow()) RegisterGameWindow(wnd);

    if (g_cfg.vsync >= 0 && o_wglSwapIntervalEXT) {
        static std::atomic<bool> applied{false};
        if (!applied.exchange(true)) o_wglSwapIntervalEXT(g_cfg.vsync);
    }

    BOOL ok = o_wglSwapBuffers(hdc);
    if (ok) {
        PlayHookSound();
        LimitFrameRate(wnd);
    }
    return ok;
}

} // namespace

bool TryInstallOpenGLHooks() {
    if (!g_cfg.hookOpenGL) return false;
    if (g_glHooked.load() || !GetModuleHandleW(L"opengl32.dll")) return false;
    if (g_glHooked.exchange(true)) return false;

    MH_CreateHookApi(L"opengl32.dll", "wglSwapBuffers",    reinterpret_cast<void*>(&Hk_wglSwapBuffers),    reinterpret_cast<void**>(&o_wglSwapBuffers));
    MH_CreateHookApi(L"opengl32.dll", "wglGetProcAddress", reinterpret_cast<void*>(&Hk_wglGetProcAddress), reinterpret_cast<void**>(&o_wglGetProcAddress));
    MH_EnableHook(MH_ALL_HOOKS);
    Log("[OpenGL] Hooked opengl32.dll wglSwapBuffers & wglGetProcAddress");
    return true;
}

}

#include "config.hpp"
#include "d3d8_hooks.hpp"
#include "d3d9_hooks.hpp"
#include "ddraw_hooks.hpp"
#include "dinput_hooks.hpp"
#include "dxgi_hooks.hpp"
#include "fps_limiter.hpp"
#include "log.hpp"
#include "opengl_hooks.hpp"
#include "window_hooks.hpp"
#include "xinput_hooks.hpp"
#include "MinHook.h"
#include <atomic>

namespace ngw {
namespace {

enum Status : unsigned {
    Started      = 1,
    WindowReady  = 2,
    DxgiReady    = 4,
    D3D9Ready    = 8,
    D3D8Ready    = 16,
    OpenGLReady  = 32,
    XInputReady  = 64,
    DDrawReady   = 128,
};

std::atomic<unsigned> g_status{0};
std::atomic<bool> g_shutdown{false};

bool IsIgnoredHelperProcess() {
    wchar_t exePath[MAX_PATH * 2]{};
    DWORD n = GetModuleFileNameW(nullptr, exePath, DWORD(std::size(exePath)));
    if (!n || n >= std::size(exePath)) return false;
    std::wstring name = FileNameOf(exePath);
    return _wcsnicmp(name.c_str(), L"UnityCrashHandler", 17) == 0 ||
           _wcsnicmp(name.c_str(), L"CrashReport", 11) == 0;
}

DWORD WINAPI WatcherThread(void*) {
    ApplyProcessDpiAwareness();
    // Poll for dynamically loaded graphics APIs as the game initializes.
    while (!g_shutdown.load(std::memory_order_acquire)) {
        if (TryInstallDxgiHooks())   g_status.fetch_or(DxgiReady);
        if (TryInstallD3D9Hooks())   g_status.fetch_or(D3D9Ready);
        if (TryInstallD3D8Hooks())   g_status.fetch_or(D3D8Ready);
        if (TryInstallDDrawHooks())  g_status.fetch_or(DDrawReady);
        if (TryInstallOpenGLHooks()) g_status.fetch_or(OpenGLReady);
        if (TryInstallXInputHooks()) g_status.fetch_or(XInputReady);
        TryInstallDInputHooks();
        TickAutoHideCursor();
        Sleep(50);
    }
    return 0;
}

} // namespace
} // namespace ngw

extern "C" __declspec(dllexport) unsigned __cdecl NGW_GetStatus() {
    return ngw::g_status.load();
}

extern "C" __declspec(dllexport) const char* __cdecl NGW_GetVersion() {
#ifdef _WIN64
    return "1.0.0-x64";
#else
    return "1.0.0-x86";
#endif
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        if (ngw::IsIgnoredHelperProcess()) return TRUE;

        wchar_t modPath[MAX_PATH * 2]{};
        GetModuleFileNameW(hModule, modPath, DWORD(std::size(modPath)));
        ngw::g_asiDir = ngw::DirOf(modPath);

        ngw::LoadConfig(ngw::g_asiDir + L"\\NucleusGraphics.ini");
        ngw::InitLog(ngw::g_asiDir + L"\\NucleusGraphics.log", ngw::g_cfg.enableLog);

        wchar_t exePath[MAX_PATH * 2]{};
        GetModuleFileNameW(nullptr, exePath, DWORD(std::size(exePath)));
        ngw::Log("==== Nucleus-Graphics-Wrapper %s loaded in %s ====",
                 NGW_GetVersion(), ngw::Narrow(ngw::FileNameOf(exePath)).c_str());
        ngw::Log("Config: ForceWindowed=%d Borderless=%d Res=%dx%d Pos=%d,%d FPSLimit=%.2f BgFPS=%.2f VSync=%d FakeFocus=%d AutoHideCursor=%d",
                 ngw::g_cfg.forceWindowed, ngw::g_cfg.borderless,
                 ngw::g_cfg.width, ngw::g_cfg.height, ngw::g_cfg.posX, ngw::g_cfg.posY,
                 ngw::g_cfg.fpsLimit, ngw::g_cfg.backgroundFpsLimit, ngw::g_cfg.vsync,
                 ngw::g_cfg.fakeForeground, ngw::g_cfg.autoHideCursor);

        MH_STATUS s = MH_Initialize();
        if (s != MH_OK && s != MH_ERROR_ALREADY_INITIALIZED) {
            ngw::Log("MH_Initialize failed: %s", MH_StatusToString(s));
            return TRUE;
        }

        ngw::InitFpsLimiter();
        ngw::InstallWindowHooks();
        MH_EnableHook(MH_ALL_HOOKS);
        ngw::g_status.fetch_or(ngw::Started | ngw::WindowReady);

        // Hook any graphics DLL already loaded before DllMain
        if (ngw::TryInstallDxgiHooks())   ngw::g_status.fetch_or(ngw::DxgiReady);
        if (ngw::TryInstallD3D9Hooks())   ngw::g_status.fetch_or(ngw::D3D9Ready);
        if (ngw::TryInstallD3D8Hooks())   ngw::g_status.fetch_or(ngw::D3D8Ready);
        if (ngw::TryInstallDDrawHooks())  ngw::g_status.fetch_or(ngw::DDrawReady);
        if (ngw::TryInstallOpenGLHooks()) ngw::g_status.fetch_or(ngw::OpenGLReady);
        if (ngw::TryInstallXInputHooks()) ngw::g_status.fetch_or(ngw::XInputReady);
        ngw::TryInstallDInputHooks();

        HANDLE t = CreateThread(nullptr, 0, ngw::WatcherThread, nullptr, 0, nullptr);
        if (t) CloseHandle(t);
    } else if (reason == DLL_PROCESS_DETACH && !reserved) {
        ngw::g_shutdown.store(true);
        ngw::ShutdownFpsLimiter();
    }
    return TRUE;
}

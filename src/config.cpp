#include "config.hpp"
#include "log.hpp"
#include <cstdlib>

namespace ngw {

Config g_cfg{};
std::wstring g_asiDir;

namespace {

bool ReadBool(const wchar_t* ini, const wchar_t* sec, const wchar_t* key, bool def) {
    wchar_t buf[64]{};
    GetPrivateProfileStringW(sec, key, def ? L"1" : L"0", buf, 64, ini);
    if (_wcsicmp(buf, L"1") == 0 || _wcsicmp(buf, L"true") == 0 || _wcsicmp(buf, L"yes") == 0)
        return true;
    if (_wcsicmp(buf, L"0") == 0 || _wcsicmp(buf, L"false") == 0 || _wcsicmp(buf, L"no") == 0)
        return false;
    return def;
}

int ReadInt(const wchar_t* ini, const wchar_t* sec, const wchar_t* key, int def) {
    return static_cast<int>(GetPrivateProfileIntW(sec, key, def, ini));
}

double ReadDouble(const wchar_t* ini, const wchar_t* sec, const wchar_t* key, double def) {
    wchar_t buf[64]{};
    GetPrivateProfileStringW(sec, key, L"", buf, 64, ini);
    if (buf[0] == L'\0') return def;
    wchar_t* end = nullptr;
    double val = std::wcstod(buf, &end);
    if (end == buf) return def;
    return val;
}

double ReadAspectRatio(const wchar_t* ini, const wchar_t* sec, const wchar_t* key) {
    wchar_t buf[64]{};
    GetPrivateProfileStringW(sec, key, L"0", buf, 64, ini);
    if (buf[0] == L'\0') return 0.0;
    // Support "16:9", "4:3", "16:10" or decimal "1.777"
    const wchar_t* colon = wcschr(buf, L':');
    if (colon) {
        double w = std::wcstod(buf, nullptr);
        double h = std::wcstod(colon + 1, nullptr);
        return (w > 0.0 && h > 0.0) ? (w / h) : 0.0;
    }
    double val = std::wcstod(buf, nullptr);
    return val > 0.0 ? val : 0.0;
}

} // namespace

void LoadConfig(const std::wstring& iniPath) {
    const wchar_t* p = iniPath.c_str();

    g_cfg.enableLog = ReadBool(p, L"Logging", L"EnableLog", true);

    // [Window]
    g_cfg.forceWindowed          = ReadBool(p, L"Window", L"ForceWindowed", true);
    g_cfg.borderless             = ReadBool(p, L"Window", L"Borderless", true);
    g_cfg.width                  = ReadInt(p,  L"Window", L"Width", 0);
    g_cfg.height                 = ReadInt(p,  L"Window", L"Height", 0);
    g_cfg.posX                   = ReadInt(p,  L"Window", L"PosX", 0);
    g_cfg.posY                   = ReadInt(p,  L"Window", L"PosY", 0);
    g_cfg.alwaysOnTop            = ReadBool(p, L"Window", L"AlwaysOnTop", false);
    g_cfg.lockWindowStyle        = ReadBool(p, L"Window", L"LockWindowStyle", true);
    g_cfg.spoofDisplayResolution = ReadBool(p, L"Window", L"SpoofDisplayResolution", false);
    g_cfg.keepAspectRatio        = ReadBool(p, L"Window", L"KeepAspectRatio", false);
    g_cfg.aspectRatio            = ReadAspectRatio(p, L"Window", L"AspectRatio");

    if (!g_cfg.hasResolutionOverride()) {
        g_cfg.spoofDisplayResolution = false;
    }

    // [FrameRate]
    g_cfg.fpsLimit           = ReadDouble(p, L"FrameRate", L"FPSLimit", 0.0);
    g_cfg.backgroundFpsLimit = ReadDouble(p, L"FrameRate", L"BackgroundFPSLimit", 0.0);
    g_cfg.vsync              = ReadInt(p,    L"FrameRate", L"VSync", -1);
    if (g_cfg.fpsLimit < 0.0) g_cfg.fpsLimit = 0.0;

    // [Focus]
    g_cfg.fakeForeground          = ReadBool(p, L"Focus", L"FakeForeground", true);
    g_cfg.blockDeactivateMessages = ReadBool(p, L"Focus", L"BlockDeactivateMessages", true);
    g_cfg.unconfineCursor         = ReadBool(p, L"Focus", L"UnconfineCursor", true);
    g_cfg.preventMouseHijack      = ReadBool(p, L"Focus", L"PreventMouseHijack", true);
    g_cfg.hideCursor              = ReadBool(p, L"Focus", L"HideCursor", false);
    g_cfg.autoHideCursor          = ReadBool(p, L"Focus", L"AutoHideCursor", false);

    // [Graphics]
    g_cfg.hookDXGI   = ReadBool(p, L"Graphics", L"HookDXGI", true);
    g_cfg.hookD3D9   = ReadBool(p, L"Graphics", L"HookD3D9", true);
    g_cfg.hookD3D8   = ReadBool(p, L"Graphics", L"HookD3D8", true);
    g_cfg.d3d8to9    = ReadBool(p, L"Graphics", L"D3D8to9", false);
    g_cfg.hookDDraw  = ReadBool(p, L"Graphics", L"HookDDraw", true);
    g_cfg.ddrawTo9   = ReadBool(p, L"Graphics", L"DDrawTo9", false);
    g_cfg.hookOpenGL = ReadBool(p, L"Graphics", L"HookOpenGL", true);

    // [Input.XInput]
    g_cfg.xinputEnable = ReadBool(p, L"Input.XInput", L"Enable", false);
    g_cfg.xinputRehook = ReadBool(p, L"Input.XInput", L"Rehook", false);

    wchar_t slotsBuf[128]{};
    GetPrivateProfileStringW(L"Input.XInput", L"AllowedSlots", L"0,1,2,3", slotsBuf, 128, p);
    for (int i = 0; i < 4; ++i) g_cfg.xinputAllowed[i] = false;
    const wchar_t* cur = slotsBuf;
    while (*cur) {
        while (*cur == L' ' || *cur == L'\t' || *cur == L',') ++cur;
        if (!*cur) break;
        wchar_t* end = nullptr;
        long val = std::wcstol(cur, &end, 10);
        if (end == cur) {
            ++cur;
            continue;
        }
        if (val >= 0 && val <= 3) g_cfg.xinputAllowed[val] = true;
        cur = end;
    }
}

}

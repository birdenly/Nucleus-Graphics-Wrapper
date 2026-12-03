#pragma once
#include <windows.h>
#include <string>

namespace ngw {

struct Config {
    // [Window]
    bool forceWindowed          = true;
    bool borderless             = true;
    bool overrideResolution     = false;
    int  width                  = 0;
    int  height                 = 0;
    bool overridePosition       = false;
    int  posX                   = 0;
    int  posY                   = 0;
    bool alwaysOnTop            = false;
    bool lockWindowStyle        = true;
    bool spoofDisplayResolution = false;

    // [FrameRate]
    double fpsLimit             = 0.0;   // 0 = unlimited
    double backgroundFpsLimit   = 0.0;   // 0 = same as fpsLimit, <0 = unlimited
    int    vsync                = -1;    // -1 = game default, 0 = force off, 1 = force on

    // [Focus]
    bool fakeForeground          = true;
    bool blockDeactivateMessages = true;
    bool unconfineCursor         = true;
    bool hideCursor              = false;

    // [Graphics]
    bool hookDXGI               = true;  // DX10 / DX11 / DX12
    bool hookD3D9               = true;  // DX9 / DX9Ex
    bool hookD3D8               = true;  // DX8 (x86)
    bool d3d8to9                = false; // Delegate Direct3DCreate8 to d3d8to9.dll (x86)
    bool hookOpenGL             = true;  // OpenGL

    // [Logging]
    bool enableLog              = true;
};

extern Config g_cfg;
extern std::wstring g_asiDir;

void LoadConfig(const std::wstring& iniPath);

}

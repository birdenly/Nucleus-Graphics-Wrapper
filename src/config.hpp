#pragma once
#include <windows.h>
#include <string>

namespace ngw {

struct Config {
    // [Window]
    bool forceWindowed          = true;
    bool borderless             = true;
    int  width                  = 0;     // 0 = do not override resolution
    int  height                 = 0;     // 0 = do not override resolution
    int  posX                   = 0;     // 0,0 = do not override position
    int  posY                   = 0;
    bool alwaysOnTop            = false;
    bool spoofDisplayResolution = false;
    bool keepAspectRatio        = false; // Preserve aspect ratio with black bars (letterbox/pillarbox)
    double aspectRatio          = 0.0;   // 0 = auto from game's backbuffer, or decimal e.g. 1.777, 1.333
    bool overrideBackBuffer     = true;  // 1 = force D3D8/D3D9/DXGI backbuffer to Width x Height; 0 = keep game's backbuffer and let Present() scale to the window
    bool forceDpiAware          = false; // Enable Per-Monitor DPI Awareness v2 (useful on 125%/150% Windows scaling)

    bool hasResolutionOverride() const { return width > 0 && height > 0; }
    bool hasPositionOverride()   const { return posX != 0 || posY != 0; }

    // [FrameRate]
    double fpsLimit             = 0.0;   // 0 = unlimited
    double backgroundFpsLimit   = 0.0;   // 0 = same as fpsLimit, <0 = unlimited
    int    vsync                = -1;    // -1 = game default, 0 = force off, 1 = force on

    // [Focus]
    bool fakeForeground          = true;
    bool blockDeactivateMessages = true;
    bool unconfineCursor         = true;
    bool preventMouseHijack      = true;  // Blocks SetCursorPos/SetCapture when unfocused + forces DirectInput DISCL_NONEXCLUSIVE

    // [Misc]
    bool autoHideCursor          = false; // Hide cursor after inactivity, show on mouse move
    bool hookSound               = true;  // Play a short chime when the wrapper hooks the renderer

    // [Graphics]
    bool hookDXGI               = true;  // DX10 / DX11 / DX12
    bool hookD3D9               = true;  // DX9 / DX9Ex
    bool hookD3D8               = true;  // DX8 (x86)
    bool d3d8to9                = false; // Built-in crosire/d3d8to9 translation (x86)
    bool hookDDraw              = true;  // DirectDraw / D3D6 / D3D7 (x86)
    bool hookOpenGL             = true;  // OpenGL

    // [Input.XInput]
    bool xinputEnable           = false; // Enable XInput slot filtering
    bool xinputRehook           = false; // Re-hook if another module loads/overwrites XInput
    bool xinputAllowed[4]       = {true, true, true, true}; // Allowed physical XInput slots (0..3)

    // [Logging]
    bool enableLog              = true;
};

extern Config g_cfg;
extern std::wstring g_asiDir;

void LoadConfig(const std::wstring& iniPath);

}

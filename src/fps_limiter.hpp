#pragma once
#include <windows.h>

namespace ngw {

void InitFpsLimiter();
void ShutdownFpsLimiter();

// Call once per presented frame (DXGI Present, D3D9 Present, D3D8 Present, OpenGL SwapBuffers).
void LimitFrameRate(HWND gameWnd = nullptr);

}

#pragma once
#include <windows.h>

namespace ngw {

void InstallWindowHooks();
void ApplyProcessDpiAwareness();
void RegisterGameWindow(HWND hwnd);
void ApplyWindowSettings(HWND hwnd);
void NotifyInternalSizeSync(HWND hwnd);
void TickAutoHideCursor();
HWND GetTrackedGameWindow();
HWND RealGetForegroundWindow();

// Computes a centered letterbox/pillarbox RECT inside (containerW x containerH) for targetAspect.
bool ComputeAspectRect(int containerW, int containerH, double targetAspect, RECT& outRect);

}

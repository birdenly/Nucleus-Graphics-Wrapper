#pragma once
#include <windows.h>

namespace ngw {

void InstallWindowHooks();
void RegisterGameWindow(HWND hwnd);
void ApplyWindowSettings(HWND hwnd);
void TickAutoHideCursor();
HWND GetTrackedGameWindow();
HWND RealGetForegroundWindow();

}

#pragma once
#include <windows.h>

namespace ngw {

// Displays a temporary click-through red "Nucleus Graphics Wrapper Hooked" banner
// at the top-left of the game window (once per launch).
void TriggerHookBanner(HWND gameWnd);

}

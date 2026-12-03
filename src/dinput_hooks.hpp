#pragma once

namespace ngw {

// Scans loaded dinput.dll / dinput8.dll and forces DISCL_NONEXCLUSIVE
// (preventing old games like South Park from locking the mouse and blocking Alt+Tab).
bool TryInstallDInputHooks();

}

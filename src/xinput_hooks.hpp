#pragma once

namespace ngw {

// Scans loaded XInput DLLs (xinput1_4, xinput1_3, xinput9_1_0, xinput1_2, xinput1_1)
// and installs or refreshes hooks. Safe to call repeatedly from WatcherThread.
bool TryInstallXInputHooks();

}

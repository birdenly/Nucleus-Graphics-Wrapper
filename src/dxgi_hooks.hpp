#pragma once

namespace ngw {

// Attempts to hook dxgi.dll / d3d11.dll if loaded. Safe to call repeatedly.
bool TryInstallDxgiHooks();

}

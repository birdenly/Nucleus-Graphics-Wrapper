#pragma once
#include <windows.h>

namespace ngw {

// Creates a built-in crosire/d3d8to9 Direct3D8 object backed by Direct3D 9 (x86 only).
void* CreateBuiltInD3D8To9(UINT sdkVersion);

}

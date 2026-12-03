#pragma once
#include <windows.h>

namespace ngw {

// Creates a native DirectDraw -> Direct3D 9 translated object (x86 only).
HRESULT CreateNativeDDrawTo9(void** outDD, bool isDDraw7);

}

#include "d3d8_to9_bridge.hpp"
#include "d3d9_hooks.hpp"
#include "log.hpp"

#ifdef _WIN64
namespace ngw {
void* CreateBuiltInD3D8To9(UINT) { return nullptr; }
}
#else

#ifndef D3D8TO9NOLOG
#define D3D8TO9NOLOG
#endif
#include "d3dx9.hpp"
#include "d3d8to9.hpp"

// Globals expected by crosire/d3d8to9 sources
PFN_D3DXAssembleShader D3DXAssembleShader = nullptr;
PFN_D3DXDisassembleShader D3DXDisassembleShader = nullptr;
PFN_D3DXLoadSurfaceFromSurface D3DXLoadSurfaceFromSurface = nullptr;

namespace ngw {

void* CreateBuiltInD3D8To9(UINT) {
    HMODULE d3d9Mod = LoadLibraryW(L"d3d9.dll");
    if (!d3d9Mod) {
        Log("[D3D8to9] Failed to load d3d9.dll");
        return nullptr;
    }

    // Ensure our D3D9 hooks are active before creating the underlying IDirect3D9
    TryInstallD3D9Hooks();

    using Direct3DCreate9_fn = IDirect3D9* (WINAPI*)(UINT);
    auto create9 = reinterpret_cast<Direct3DCreate9_fn>(GetProcAddress(d3d9Mod, "Direct3DCreate9"));
    if (!create9) return nullptr;

    IDirect3D9* d3d9 = create9(D3D_SDK_VERSION);
    if (!d3d9) return nullptr;

    if (!D3DXAssembleShader || !D3DXDisassembleShader || !D3DXLoadSurfaceFromSurface) {
        if (HMODULE d3dx = LoadLibraryW(L"d3dx9_43.dll")) {
            D3DXAssembleShader = reinterpret_cast<PFN_D3DXAssembleShader>(GetProcAddress(d3dx, "D3DXAssembleShader"));
            D3DXDisassembleShader = reinterpret_cast<PFN_D3DXDisassembleShader>(GetProcAddress(d3dx, "D3DXDisassembleShader"));
            D3DXLoadSurfaceFromSurface = reinterpret_cast<PFN_D3DXLoadSurfaceFromSurface>(GetProcAddress(d3dx, "D3DXLoadSurfaceFromSurface"));
        } else {
            LogOnce("d3d8to9_nod3dx", "[D3D8to9] d3dx9_43.dll not found; shader assembly/surface copy fallbacks disabled");
        }
    }

    LogOnce("d3d8to9_builtin", "[D3D8to9] Created built-in crosire/d3d8to9 Direct3D8 -> Direct3D9 translator");
    return new Direct3D8(d3d9);
}

}
#endif

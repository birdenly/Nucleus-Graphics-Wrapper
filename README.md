# Nucleus-Graphics-Wrapper

**Nucleus-Graphics-Wrapper** is a lightweight, unified native C++ ASI helper plugin for [Nucleus Co-op](https://github.com/SplitScreen-Me/splitscreenme-nucleus) that combines cross-API windowing, borderless, resolution override, focus spoofing, cursor unconfining, VSync control, and low-jitter FPS limiting into a single `.ini`-configured plugin.

Inspired by techniques from [Special K](https://github.com/SpecialKO/SpecialK), [ThirteenAG Widescreen Fixes](https://github.com/ThirteenAG/), [dxwrapper](https://github.com/elishacloud/dxwrapper), and [d3d8to9](https://github.com/crosire/d3d8to9).

If you want to give a thanks: https://ko-fi.com/birden

---

## Features

- **Unified Multi-API Hooks:**
  - **DXGI (DX10 / DX11 / DX12):** Hooks `CreateSwapChain`, `CreateSwapChainForHwnd`, `D3D11CreateDeviceAndSwapChain`, `Present`, `Present1`, `SetFullscreenState`, `ResizeBuffers`, `ResizeTarget`, and `IDXGIOutput::GetDisplayModeList` (injects/filters custom split-screen resolutions).
  - **Direct3D 9 / 9Ex:** Hooks `Direct3DCreate9(Ex)`, `CreateDevice(Ex)`, `Present(Ex)`, and `Reset(Ex)`.
  - **Direct3D 8 (x86) + Optional `d3d8to9`:** Hooks `Direct3DCreate8`, `CreateDevice`, `Present`, and `Reset` natively, or optionally delegates to `d3d8to9.dll` (`D3D8to9=1`) so DX8 games run through DX9 with full DX9 hooks.
  - **DirectDraw / Direct3D 6 & 7 (x86) + Optional `DDrawTo9`:** Hooks `DirectDrawCreate(Ex)`, `SetCooperativeLevel` (windowed `DDSCL_NORMAL`), `SetDisplayMode`, `CreateSurface`, and primary surface `Flip`/`Blt` for FPS limiting, or optionally delegates to `ddraw_d3d9.dll` (`DDrawTo9=1`) so D3D6/7 games run through DX9/DX11 with full wrapper hooks.
  - **OpenGL:** Hooks `wglSwapBuffers` and `wglSwapIntervalEXT`.
- **Win32 Window & Display Control:** Forces windowed + borderless style, blocks exclusive fullscreen (`ChangeDisplaySettings*` `CDS_FULLSCREEN`), locks window size/position/style, and optionally spoofs `GetSystemMetrics` screen dimensions for split-screen resolutions.
- **Background Focus, Anti Mouse-Hijack & Cursor Control:** Spoofs `GetForegroundWindow` / `GetActiveWindow` / `GetFocus`, blocks window deactivation messages (`WM_ACTIVATE`, `WM_ACTIVATEAPP`, `WM_NCACTIVATE`, `WM_KILLFOCUS`) via `WndProc` subclassing, unconfines `ClipCursor`, prevents old games from hijacking the mouse or blocking Alt+Tab (`PreventMouseHijack=1`: forces DirectInput `DISCL_NONEXCLUSIVE` and blocks `SetCursorPos`/`SetCapture` when unfocused), hides duplicate cursors (`HideCursor`), or auto-hides the cursor after inactivity (`AutoHideCursor`).
- **Hybrid Low-Jitter FPS Limiter:** Uses `QueryPerformanceCounter` + high-resolution waitable timer + sub-millisecond spin-wait, with separate `FPSLimit` and `BackgroundFPSLimit`.
- **Per-Instance XInput Filtering (`[Input.XInput]`):** Hooks all XInput DLLs (`xinput1_4`, `xinput1_3`, `xinput9_1_0`, `xinput1_2`, `xinput1_1`, including ordinal 100 `XInputGetStateEx`) so only the configured controller slots (`AllowedSlots`) can access the game, with optional `Rehook`.
- **Clean Per-Run Logging:** Recreates `NucleusGraphics.log` on every launch and deduplicates repeated hook hits.

---

## Installation

1. Download `Nucleus-Graphics-Wrapper.zip` from the [Releases](../../releases) page.
2. Select the binary matching your game's architecture:
   - 64-bit games: `x64\NucleusGraphicsWrapper.asi`
   - 32-bit games: `x86\NucleusGraphicsWrapper.asi`
3. Place `NucleusGraphicsWrapper.asi` and `NucleusGraphics.ini` alongside the game's main `.exe`.
4. Install [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader):
   - Place the ASI Loader DLL in the same folder, renamed to a DLL loaded by the game (e.g. `dinput8.dll`, `dsound.dll`, `winmm.dll`).
   - Avoid `winhttp.dll` (BepInEx/Doorstop) or `version.dll` (MelonLoader) if using those mod loaders.

---

## Configuration (`NucleusGraphics.ini`)

```ini
[Window]
ForceWindowed=1
Borderless=1
Width=0
Height=0
PosX=0
PosY=0
AlwaysOnTop=0
LockWindowStyle=1
SpoofDisplayResolution=0
KeepAspectRatio=0
AspectRatio=0

[FrameRate]
FPSLimit=0
BackgroundFPSLimit=0
VSync=-1

[Focus]
FakeForeground=1
BlockDeactivateMessages=1
UnconfineCursor=1
PreventMouseHijack=1
HideCursor=0
AutoHideCursor=0

[Graphics]
HookDXGI=1
HookD3D9=1
HookD3D8=1
D3D8to9=0
HookDDraw=1
DDrawTo9=0
HookOpenGL=1

[Input.XInput]
Enable=0
Rehook=0
AllowedSlots=0,1,2,3

[Logging]
EnableLog=1
```

| Section / Key | Description |
|---|---|
| `Window.ForceWindowed` | Forces windowed mode across DX8/DX9/DXGI and blocks `ChangeDisplaySettings(CDS_FULLSCREEN)`. |
| `Window.Borderless` | Strips window borders/titlebar (`WS_POPUP`). |
| `Window.Width` / `Height` | Overrides window, swapchain, and DXGI mode-list resolution when both are `> 0` (`0` = disabled). |
| `Window.PosX` / `PosY` | Forces window position when either is non-zero (`0, 0` = disabled). |
| `Window.AlwaysOnTop` | Keeps the game window topmost. |
| `Window.LockWindowStyle` | Prevents the game from restoring borders or overriding size/position. |
| `Window.SpoofDisplayResolution` | Spoofs `GetSystemMetrics(SM_CXSCREEN/SM_CYSCREEN)` and filters larger DXGI display modes above `Width` × `Height`. |
| `Window.KeepAspectRatio` | Prevents stretched rendering by keeping the aspect ratio with black bars (letterbox/pillarbox) via D3D8/D3D9 `Present` dest rect and DXGI `ASPECT_RATIO_STRETCH`. |
| `Window.AspectRatio` | Target aspect ratio when `KeepAspectRatio=1` (`0` = auto from game backbuffer, or e.g. `16:9`, `4:3`, `16:10`, `1.777`). |
| `FrameRate.FPSLimit` | Target FPS (`0` = unlimited). |
| `FrameRate.BackgroundFPSLimit` | Optional FPS limit when unfocused (`0` = same as `FPSLimit`, `-1` = unlimited). |
| `FrameRate.VSync` | `-1` = game default, `0` = force off, `1` = force on. |
| `Focus.FakeForeground` | Spoofs `GetForegroundWindow`, `GetActiveWindow`, and `GetFocus` to the game window. |
| `Focus.BlockDeactivateMessages` | Blocks `WM_ACTIVATE(WA_INACTIVE)`, `WM_ACTIVATEAPP(FALSE)`, `WM_NCACTIVATE(FALSE)`, `WM_KILLFOCUS`. |
| `Focus.UnconfineCursor` | Prevents the game from trapping the mouse cursor with `ClipCursor`. |
| `Focus.PreventMouseHijack` | Forces DirectInput `DISCL_NONEXCLUSIVE` (fixes broken Alt+Tab in legacy games) and blocks `SetCursorPos`/`SetCapture` when unfocused. |
| `Focus.HideCursor` | Always hides the Windows cursor inside the instance. |
| `Focus.AutoHideCursor` | Automatically hides the Windows cursor after 3s of mouse inactivity and shows it again on mouse movement. |
| `Graphics.D3D8to9` | On x86 DX8 games, delegates `Direct3DCreate8` to `d3d8to9.dll` (if placed beside the `.asi`). |
| `Graphics.DDrawTo9` | On x86 D3D6/7 games, delegates `DirectDrawCreate(Ex)` to `ddraw_d3d9.dll` (e.g. `dxwrapper`/`dgVoodoo` DDraw DLL placed beside the `.asi`). |
| `Input.XInput.Enable` | Enables XInput controller slot filtering for this instance (`0` = off, `1` = on). |
| `Input.XInput.Rehook` | Periodically re-applies XInput hooks in case another wrapper or SDK overwrites them. |
| `Input.XInput.AllowedSlots` | Comma-separated controller slots (`0`–`3`) allowed to reach this instance (all others report disconnected). |

---

## Building from Source

Prerequisites:
- Windows with Visual Studio 2019/2022/vNext (with C++ Desktop Development tools installed).

To build both `x64` and `x86` binaries:
```cmd
build.bat
```
Output binaries are generated in `bin\x64\NucleusGraphicsWrapper.asi` and `bin\x86\NucleusGraphicsWrapper.asi`.

To run the automated Win32 + DXGI/D3D11 + FPS limiter smoke tests:
```cmd
python tests\smoke_test.py
```

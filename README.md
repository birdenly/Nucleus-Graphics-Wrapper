# Nucleus-Graphics-Wrapper

Nucleus-Graphics-Wrapper is an ASI plugin for [Nucleus Co-op](https://github.com/SplitScreen-Me/splitscreenme-nucleus) or standalone use that fixes or adds window, display, focus, FPS, and controller features that a game does not support on its own.

Works with DirectX 6/7 (DirectDraw), DirectX 8 (with optional built-in [d3d8to9](https://github.com/crosire/d3d8to9)), DirectX 9, DirectX 10/11/12, and OpenGL.

Inspired by [Special K](https://github.com/SpecialKO/SpecialK), [ThirteenAG Wrappers](https://github.com/ThirteenAG/), [dxwrapper](https://github.com/elishacloud/dxwrapper), and [d3d8to9](https://github.com/crosire/d3d8to9).

If you want to give a thanks: https://ko-fi.com/birden. No perks or help will be given to this, Ko-fi is actually for different non-AI projects I do.

---

## What It Does

- **Window & Resolution:** Forces games into windowed or borderless mode, locks the window size and position, forces the internal resolution to match, and can keep the aspect ratio with black bars so the image does not stretch.
- **Background Focus & Mouse:** Keeps games running normally when they are not the active window, stops them from trapping or stealing the mouse cursor, and fixes broken Alt+Tab in older games.
- **FPS Limiter & VSync:** Caps frame rate (with an optional separate cap when unfocused) and lets you force VSync on or off.
- **Controller Isolation:** Lets you restrict which Xbox/XInput controller slots (`0`–`3`) each game window can see.
- **Hook Confirmation & Logs:** Plays a short chime when the wrapper attaches to the game and writes a clean `NucleusGraphics.log` on each run. This idea came from XinputPlus, for a more general and easier way to identify if it hooked for the user.

---

## How to Use

1. Download `Nucleus-Graphics-Wrapper.zip` from the [Releases](../../releases) page.
2. Pick the `.asi` file that matches your game:
   - 64-bit games: `x64\NucleusGraphicsWrapper.asi`
   - 32-bit games: `x86\NucleusGraphicsWrapper.asi`
3. Copy `NucleusGraphicsWrapper.asi` and `NucleusGraphics.ini` into the game's folder (next to the `.exe`).
4. Install [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader) in the same folder, renamed to a DLL the game loads (for example `dinput8.dll`, `dsound.dll`, or `winmm.dll`).
5. Edit `NucleusGraphics.ini` to enable the options you need.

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
SpoofDisplayResolution=0
KeepAspectRatio=0
AspectRatio=0
OverrideBackBuffer=1
ForceDpiAware=0

[FrameRate]
FPSLimit=0
BackgroundFPSLimit=0
VSync=-1

[Focus]
FakeForeground=1
BlockDeactivateMessages=1
UnconfineCursor=1
PreventMouseHijack=1

[Misc]
AutoHideCursor=0
HookSound=1

[Graphics]
HookDXGI=1
HookD3D9=1
HookD3D8=1
D3D8to9=0
HookDDraw=1
HookOpenGL=1

[Input.XInput]
Enable=0
Rehook=0
AllowedSlots=0,1,2,3

[Logging]
EnableLog=1
```

### Options Explained

| Option | What it does |
|---|---|
| `Window.ForceWindowed` | Forces the game to run in windowed mode instead of exclusive fullscreen. |
| `Window.Borderless` | Removes the window title bar and borders. |
| `Window.Width` / `Height` | Forces the window and game resolution (`0` = leave as game default). |
| `Window.PosX` / `PosY` | Moves and locks the window to a specific screen position (`0, 0` = disabled). |
| `Window.AlwaysOnTop` | Keeps the game window above other windows. |
| `Window.SpoofDisplayResolution` | Makes the game think your monitor's resolution is `Width` × `Height` (helps games in borderless fullscreen or games that hide split-screen resolutions). |
| `Window.KeepAspectRatio` | Keeps the original proportions using black bars instead of stretching the image. |
| `Window.AspectRatio` | Custom aspect ratio when `KeepAspectRatio=1` (`0` = automatic, or a decimal like `1.777` for 16:9 or `1.333` for 4:3). |
| `Window.OverrideBackBuffer` | Forces the D3D8/D3D9/DXGI backbuffer to `Width` × `Height` (`1` = default). Set to `0` for older games that hardcode their viewport so the game renders at its own resolution and `Present()` scales to the window. |
| `Window.ForceDpiAware` | Disables Windows DPI scaling for the game (`1` = on; useful for older games on 125%/150% display scaling). |
| `FrameRate.FPSLimit` | Maximum FPS (`0` = unlimited). |
| `FrameRate.BackgroundFPSLimit` | Maximum FPS when the window is in the background (`0` = same as `FPSLimit`, `-1` = unlimited). |
| `FrameRate.VSync` | `-1` = game default, `0` = force off, `1` = force on. |
| `Focus.FakeForeground` | Tells the game its window is always active so it does not pause in the background. |
| `Focus.BlockDeactivateMessages` | Ignores Windows messages that tell the game it lost focus. |
| `Focus.UnconfineCursor` | Stops the game from locking the mouse cursor inside its window. |
| `Focus.PreventMouseHijack` | Prevents older games from stealing the mouse or breaking Alt+Tab when unfocused. |
| `Misc.AutoHideCursor` | Hides the Windows mouse cursor after 3 seconds of inactivity and shows it again when you move the mouse. |
| `Misc.HookSound` | Plays a short sound when the wrapper hooks into the game (`1` = on, `0` = off). |
| `Graphics.Hook*` | Enables or disables hooks for each graphics API (`DXGI`, `D3D9`, `D3D8`, `DDraw`, `OpenGL`). |
| `Graphics.D3D8to9` | For 32-bit DirectX 8 games: translates DirectX 8 to DirectX 9 using built-in `d3d8to9` by [crosire](https://github.com/crosire) (no extra DLL needed). |
| `Input.XInput.Enable` | Turns on controller slot filtering for this game window (`1` = on, `0` = off). |
| `Input.XInput.Rehook` | Re-applies the controller filter if another mod or overlay overwrites it. |
| `Input.XInput.AllowedSlots` | Which controller slots (`0`–`3`) this window can use, separated by commas (the rest appear disconnected). |
| `Logging.EnableLog` | Writes `NucleusGraphics.log` next to the `.asi` on each launch (`1` = on, `0` = off). |

---

## Building from Source

Requires Windows and Visual Studio 2019/2022 with C++ Desktop Development tools.

```cmd
build.bat
```

Outputs `bin\x64\NucleusGraphicsWrapper.asi` and `bin\x86\NucleusGraphicsWrapper.asi`.

To run the smoke tests:
```cmd
python tests\smoke_test.py
```

---

## License

Licensed under the [GNU General Public License v3.0](LICENSE). Third-party libraries under `third_party/` keep their original licenses.

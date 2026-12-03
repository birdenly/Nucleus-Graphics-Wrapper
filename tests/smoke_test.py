import ctypes
from ctypes import wintypes
import os
import shutil
import struct
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ASI_X64 = os.path.join(ROOT, "bin", "x64", "NucleusGraphicsWrapper.asi")
ASI_X86 = os.path.join(ROOT, "bin", "x86", "NucleusGraphicsWrapper.asi")

# 1) Verify PE headers for both architectures
for label, path, expected_machine in [("x64", ASI_X64, 0x8664), ("x86", ASI_X86, 0x014C)]:
    assert os.path.isfile(path), f"Missing binary: {path}"
    data = open(path, "rb").read()
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    machine = struct.unpack_from("<H", data, pe_off + 4)[0]
    assert machine == expected_machine, f"{label} machine mismatch: {hex(machine)}"
    print(f"[PASS] {label} PE machine={hex(machine)} ({len(data)} bytes)")

# 2) Stage x64 ASI + custom INI in a temp directory
tmp_dir = tempfile.mkdtemp(prefix="ngw_test_")
asi_dst = os.path.join(tmp_dir, "NucleusGraphicsWrapper.asi")
ini_dst = os.path.join(tmp_dir, "NucleusGraphics.ini")
log_dst = os.path.join(tmp_dir, "NucleusGraphics.log")
shutil.copy2(ASI_X64, asi_dst)

with open(log_dst, "w", encoding="utf-8") as f:
    f.write("STALE_PREVIOUS_RUN\n")

with open(ini_dst, "w", encoding="utf-8") as f:
    f.write(
        "[Window]\n"
        "ForceWindowed=1\n"
        "Borderless=1\n"
        "Width=640\n"
        "Height=360\n"
        "PosX=0\n"
        "PosY=0\n"
        "AlwaysOnTop=0\n"
        "LockWindowStyle=1\n"
        "SpoofDisplayResolution=1\n\n"
        "[FrameRate]\n"
        "FPSLimit=30\n"
        "BackgroundFPSLimit=0\n"
        "VSync=0\n\n"
        "[Focus]\n"
        "FakeForeground=1\n"
        "BlockDeactivateMessages=1\n"
        "UnconfineCursor=1\n"
        "PreventMouseHijack=1\n\n"
        "[Misc]\n"
        "AutoHideCursor=1\n\n"
        "[Graphics]\n"
        "HookDXGI=1\n"
        "HookD3D9=1\n"
        "HookD3D8=1\n"
        "D3D8to9=0\n"
        "HookOpenGL=1\n\n"
        "[Input.XInput]\n"
        "Enable=1\n"
        "Rehook=1\n"
        "AllowedSlots=1\n\n"
        "[Logging]\n"
        "EnableLog=1\n"
    )

# Load ASI into current 64-bit Python process
ngw = ctypes.WinDLL(asi_dst)
ngw.NGW_GetVersion.restype = ctypes.c_char_p
ngw.NGW_GetStatus.restype = ctypes.c_uint

ver = ngw.NGW_GetVersion().decode()
assert ver == "1.0.0-x64", f"Unexpected version: {ver}"
print(f"[PASS] Loaded ASI version={ver}")

# 3) Test Win32 window creation, borderless style, resolution override, spoofed metrics, fake foreground, CDS block
user32 = ctypes.windll.user32
kernel32 = ctypes.windll.kernel32
hinst = kernel32.GetModuleHandleW(None)

WS_OVERLAPPEDWINDOW = 0x00CF0000
WS_CAPTION = 0x00C00000
WS_THICKFRAME = 0x00040000
WS_POPUP = 0x80000000
GWL_STYLE = -16
SM_CXSCREEN = 0
SM_CYSCREEN = 1
CDS_FULLSCREEN = 0x00000004

user32.CreateWindowExW.restype = wintypes.HWND
user32.GetWindowLongPtrW.restype = ctypes.c_ssize_t
user32.GetForegroundWindow.restype = wintypes.HWND

hwnd = user32.CreateWindowExW(
    0, "STATIC", "NGW Test Game", WS_OVERLAPPEDWINDOW,
    100, 100, 1024, 768, None, None, hinst, None
)
assert hwnd, "CreateWindowExW failed"

style = user32.GetWindowLongPtrW(hwnd, GWL_STYLE)
assert (style & WS_CAPTION) == 0, f"WS_CAPTION was not stripped! style={hex(style)}"
assert (style & WS_THICKFRAME) == 0, f"WS_THICKFRAME was not stripped! style={hex(style)}"
assert (style & WS_POPUP) != 0, f"WS_POPUP was not set! style={hex(style)}"
print(f"[PASS] Borderless applied (style={hex(style & 0xFFFFFFFF)})")

rect = wintypes.RECT()
user32.GetWindowRect(hwnd, ctypes.byref(rect))
w = rect.right - rect.left
h = rect.bottom - rect.top
assert (w, h) == (640, 360), f"Expected 640x360, got {w}x{h}"
print(f"[PASS] OverrideResolution applied ({w}x{h})")

cx = user32.GetSystemMetrics(SM_CXSCREEN)
cy = user32.GetSystemMetrics(SM_CYSCREEN)
assert (cx, cy) == (640, 360), f"Expected spoofed 640x360, got {cx}x{cy}"
print(f"[PASS] SpoofDisplayResolution active ({cx}x{cy})")

fg = user32.GetForegroundWindow()
assert fg == hwnd, f"Expected FakeForeground hwnd={hwnd}, got {fg}"
print(f"[PASS] FakeForeground active (hwnd={hex(fg)})")

cds_res = user32.ChangeDisplaySettingsW(None, CDS_FULLSCREEN)
assert cds_res == 0, f"Expected CDS_FULLSCREEN blocked (0), got {cds_res}"
print("[PASS] ChangeDisplaySettingsW(CDS_FULLSCREEN) blocked")

# 4) Dynamically load graphics + XInput DLLs and verify watcher hooks all of them
ctypes.WinDLL("dxgi.dll")
d3d11 = ctypes.WinDLL("d3d11.dll")
ctypes.WinDLL("d3d9.dll")
ctypes.WinDLL("opengl32.dll")
xinput = ctypes.WinDLL("xinput1_4.dll")
# Wait up to 2s for WatcherThread to hook all dynamically loaded DLLs
expected_bits = 1 | 2 | 4 | 8 | 32 | 64
status = 0
for _ in range(80):
    status = ngw.NGW_GetStatus()
    if (status & expected_bits) == expected_bits:
        break
    time.sleep(0.025)
assert (status & expected_bits) == expected_bits, f"Missing hook bits: status={bin(status)}"
print(f"[PASS] All dynamic graphics + XInput APIs hooked (status={status})")

# Verify XInput slot filtering (AllowedSlots=1 => slots 0, 2, 3 must return ERROR_DEVICE_NOT_CONNECTED=1167)
state_buf = (ctypes.c_byte * 16)()
for blocked in (0, 2, 3):
    res_blocked = xinput.XInputGetState(blocked, state_buf)
    assert res_blocked == 1167, f"Expected ERROR_DEVICE_NOT_CONNECTED (1167) for blocked slot {blocked}, got {res_blocked}"
print("[PASS] XInput slot filtering active (blocked slots 0, 2, 3 -> ERROR_DEVICE_NOT_CONNECTED)")

# 5) Create a real D3D11 WARP Device + DXGI SwapChain requesting Fullscreen (Windowed=0)
class DXGI_RATIONAL(ctypes.Structure):
    _fields_ = [("Numerator", wintypes.UINT), ("Denominator", wintypes.UINT)]

class DXGI_MODE_DESC(ctypes.Structure):
    _fields_ = [
        ("Width", wintypes.UINT), ("Height", wintypes.UINT),
        ("RefreshRate", DXGI_RATIONAL), ("Format", wintypes.UINT),
        ("ScanlineOrdering", wintypes.UINT), ("Scaling", wintypes.UINT),
    ]

class DXGI_SAMPLE_DESC(ctypes.Structure):
    _fields_ = [("Count", wintypes.UINT), ("Quality", wintypes.UINT)]

class DXGI_SWAP_CHAIN_DESC(ctypes.Structure):
    _fields_ = [
        ("BufferDesc", DXGI_MODE_DESC),
        ("SampleDesc", DXGI_SAMPLE_DESC),
        ("BufferUsage", wintypes.UINT),
        ("BufferCount", wintypes.UINT),
        ("OutputWindow", wintypes.HWND),
        ("Windowed", wintypes.BOOL),
        ("SwapEffect", wintypes.UINT),
        ("Flags", wintypes.UINT),
    ]

desc = DXGI_SWAP_CHAIN_DESC()
desc.BufferDesc.Width = 1280
desc.BufferDesc.Height = 720
desc.BufferDesc.Format = 28  # DXGI_FORMAT_R8G8B8A8_UNORM
desc.SampleDesc.Count = 1
desc.BufferUsage = 0x20  # DXGI_USAGE_RENDER_TARGET_OUTPUT
desc.BufferCount = 1
desc.OutputWindow = hwnd
desc.Windowed = 0  # Intentionally request exclusive fullscreen!
desc.SwapEffect = 0  # DXGI_SWAP_EFFECT_DISCARD

sc_ptr = ctypes.c_void_p()
dev_ptr = ctypes.c_void_p()
ctx_ptr = ctypes.c_void_p()
D3D_DRIVER_TYPE_WARP = 5
D3D11_SDK_VERSION = 7

hr = d3d11.D3D11CreateDeviceAndSwapChain(
    None, D3D_DRIVER_TYPE_WARP, None, 0, None, 0, D3D11_SDK_VERSION,
    ctypes.byref(desc), ctypes.byref(sc_ptr), ctypes.byref(dev_ptr), None, ctypes.byref(ctx_ptr)
)
assert hr == 0 and sc_ptr.value, f"D3D11CreateDeviceAndSwapChain failed: hr={hex(hr & 0xFFFFFFFF)}"

# Read IDXGISwapChain vtable: Release=2, Present=8, SetFullscreenState=10, GetDesc=12
vtbl = ctypes.cast(ctypes.c_void_p.from_address(sc_ptr.value), ctypes.POINTER(ctypes.c_void_p))
GetDesc_t = ctypes.WINFUNCTYPE(ctypes.c_long, ctypes.c_void_p, ctypes.POINTER(DXGI_SWAP_CHAIN_DESC))
SetFS_t = ctypes.WINFUNCTYPE(ctypes.c_long, ctypes.c_void_p, wintypes.BOOL, ctypes.c_void_p)
Present_t = ctypes.WINFUNCTYPE(ctypes.c_long, ctypes.c_void_p, wintypes.UINT, wintypes.UINT)
Release_t = ctypes.WINFUNCTYPE(wintypes.ULONG, ctypes.c_void_p)

actual_desc = DXGI_SWAP_CHAIN_DESC()
hr = GetDesc_t(vtbl[12])(sc_ptr, ctypes.byref(actual_desc))
assert hr == 0
assert actual_desc.Windowed == 1, "ForceWindowed failed on DXGI SwapChain!"
assert (actual_desc.BufferDesc.Width, actual_desc.BufferDesc.Height) == (640, 360), (
    f"OverrideResolution failed on DXGI SwapChain: {actual_desc.BufferDesc.Width}x{actual_desc.BufferDesc.Height}"
)
print(f"[PASS] D3D11 SwapChain forced Windowed=1 at {actual_desc.BufferDesc.Width}x{actual_desc.BufferDesc.Height}")

hr = SetFS_t(vtbl[10])(sc_ptr, 1, None)
assert hr == 0, f"SetFullscreenState(TRUE) failed: {hex(hr & 0xFFFFFFFF)}"
print("[PASS] IDXGISwapChain::SetFullscreenState(TRUE) blocked cleanly")

# Benchmark 9 presents at FPSLimit=30 (~266ms expected)
t0 = time.perf_counter()
present_fn = Present_t(vtbl[8])
for _ in range(9):
    hr = present_fn(sc_ptr, 0, 0)
    assert hr >= 0, f"Present failed: {hex(hr & 0xFFFFFFFF)}"
elapsed_ms = (time.perf_counter() - t0) * 1000.0
assert elapsed_ms >= 220.0, f"FPS limiter did not throttle! 9 frames took only {elapsed_ms:.1f}ms"
print(f"[PASS] Hybrid FPS Limiter active on DXGI Present: 9 frames @ 30 FPS took {elapsed_ms:.1f}ms")

# Cleanup COM + window
for p in (sc_ptr, ctx_ptr, dev_ptr):
    if p.value:
        v = ctypes.cast(ctypes.c_void_p.from_address(p.value), ctypes.POINTER(ctypes.c_void_p))
        Release_t(v[2])(p)
user32.DestroyWindow(hwnd)

# 6) Verify fresh per-run log
log_text = open(log_dst, "r", encoding="utf-8").read()
assert "STALE_PREVIOUS_RUN" not in log_text, "Previous run log was not cleared!"
assert "[DXGI] Present active" in log_text
assert "[DXGI] Blocked IDXGISwapChain::SetFullscreenState(TRUE)" in log_text
assert log_text.count("[DXGI] Present active") == 1, "Present log was not deduplicated!"
print("[PASS] Fresh deduplicated NucleusGraphics.log verified!\n")
print("ALL NUCLEUS GRAPHICS WRAPPER TESTS PASSED!")

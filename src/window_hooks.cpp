#include "window_hooks.hpp"
#include "config.hpp"
#include "log.hpp"
#include "MinHook.h"
#include <atomic>
#include <unordered_map>

namespace ngw {
namespace {

std::atomic<HWND> g_gameWnd{nullptr};
std::atomic<ULONGLONG> g_lastMouseTick{0};
std::atomic<bool> g_cursorAutoHidden{false};
thread_local bool g_inInternalWindowOp = false;

SRWLOCK g_wndProcLock = SRWLOCK_INIT;
std::unordered_map<HWND, WNDPROC> g_origWndProcs;

// Originals
using CreateWindowExA_t        = HWND (WINAPI*)(DWORD, LPCSTR, LPCSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
using CreateWindowExW_t        = HWND (WINAPI*)(DWORD, LPCWSTR, LPCWSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
using SetWindowLongA_t         = LONG (WINAPI*)(HWND, int, LONG);
using SetWindowLongW_t         = LONG (WINAPI*)(HWND, int, LONG);
#ifdef _WIN64
using SetWindowLongPtrA_t      = LONG_PTR (WINAPI*)(HWND, int, LONG_PTR);
using SetWindowLongPtrW_t      = LONG_PTR (WINAPI*)(HWND, int, LONG_PTR);
#endif
using SetWindowPos_t           = BOOL (WINAPI*)(HWND, HWND, int, int, int, int, UINT);
using MoveWindow_t             = BOOL (WINAPI*)(HWND, int, int, int, int, BOOL);
using ChangeDisplaySettingsA_t   = LONG (WINAPI*)(DEVMODEA*, DWORD);
using ChangeDisplaySettingsW_t   = LONG (WINAPI*)(DEVMODEW*, DWORD);
using ChangeDisplaySettingsExA_t = LONG (WINAPI*)(LPCSTR, DEVMODEA*, HWND, DWORD, LPVOID);
using ChangeDisplaySettingsExW_t = LONG (WINAPI*)(LPCWSTR, DEVMODEW*, HWND, DWORD, LPVOID);
using GetSystemMetrics_t       = int (WINAPI*)(int);
using GetForegroundWindow_t    = HWND (WINAPI*)();
using GetActiveWindow_t        = HWND (WINAPI*)();
using GetFocus_t               = HWND (WINAPI*)();
using ClipCursor_t             = BOOL (WINAPI*)(const RECT*);
using ShowCursor_t             = int (WINAPI*)(BOOL);
using SetCursorPos_t           = BOOL (WINAPI*)(int, int);
using SetCapture_t             = HWND (WINAPI*)(HWND);

CreateWindowExA_t          o_CreateWindowExA          = nullptr;
CreateWindowExW_t          o_CreateWindowExW          = nullptr;
SetWindowLongA_t           o_SetWindowLongA           = nullptr;
SetWindowLongW_t           o_SetWindowLongW           = nullptr;
#ifdef _WIN64
SetWindowLongPtrA_t        o_SetWindowLongPtrA        = nullptr;
SetWindowLongPtrW_t        o_SetWindowLongPtrW        = nullptr;
#endif
SetWindowPos_t             o_SetWindowPos             = nullptr;
MoveWindow_t               o_MoveWindow               = nullptr;
ChangeDisplaySettingsA_t   o_ChangeDisplaySettingsA   = nullptr;
ChangeDisplaySettingsW_t   o_ChangeDisplaySettingsW   = nullptr;
ChangeDisplaySettingsExA_t o_ChangeDisplaySettingsExA = nullptr;
ChangeDisplaySettingsExW_t o_ChangeDisplaySettingsExW = nullptr;
GetSystemMetrics_t         o_GetSystemMetrics         = nullptr;
GetForegroundWindow_t      o_GetForegroundWindow      = nullptr;
GetActiveWindow_t          o_GetActiveWindow          = nullptr;
GetFocus_t                 o_GetFocus                 = nullptr;
ClipCursor_t               o_ClipCursor               = nullptr;
ShowCursor_t               o_ShowCursor               = nullptr;
SetCursorPos_t             o_SetCursorPos             = nullptr;
SetCapture_t               o_SetCapture               = nullptr;

constexpr LONG_PTR kBorderMask = WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU | WS_BORDER | WS_DLGFRAME;

bool IsTargetWindow(HWND hwnd) {
    if (!hwnd) return false;
    HWND tracked = g_gameWnd.load(std::memory_order_acquire);
    return tracked && hwnd == tracked;
}

LONG_PTR SanitizeBorderlessStyle(LONG_PTR style) {
    if (!g_cfg.borderless) return style;
    style &= ~kBorderMask;
    style |= WS_POPUP;
    return style;
}

LONG_PTR SanitizeBorderlessExStyle(LONG_PTR exStyle) {
    if (!g_cfg.borderless) return exStyle;
    exStyle &= ~(WS_EX_DLGMODALFRAME | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE | WS_EX_WINDOWEDGE);
    if (g_cfg.alwaysOnTop) exStyle |= WS_EX_TOPMOST;
    return exStyle;
}

LRESULT CALLBACK HookedWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (IsTargetWindow(hwnd)) {
        if (g_cfg.autoHideCursor) {
            if (msg == WM_MOUSEMOVE || msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MOUSEWHEEL) {
                g_lastMouseTick.store(GetTickCount64(), std::memory_order_relaxed);
                g_cursorAutoHidden.store(false, std::memory_order_relaxed);
            } else if (msg == WM_SETCURSOR && LOWORD(lParam) == HTCLIENT && g_cursorAutoHidden.load(std::memory_order_relaxed)) {
                SetCursor(nullptr);
                return TRUE;
            }
        }
        if (g_cfg.keepAspectRatio && msg == WM_ERASEBKGND) {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            RECT rc{};
            if (hdc && GetClientRect(hwnd, &rc)) {
                FillRect(hdc, &rc, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
                return 1;
            }
        }
        if (g_cfg.hideCursor && msg == WM_SETCURSOR && LOWORD(lParam) == HTCLIENT) {
            SetCursor(nullptr);
            return TRUE;
        }
        if (g_cfg.blockDeactivateMessages) {
            switch (msg) {
                case WM_ACTIVATE:
                    if (LOWORD(wParam) == WA_INACTIVE) {
                        LogOnce("wndproc_activate", "[Focus] Blocked WM_ACTIVATE(WA_INACTIVE)");
                        return 0;
                    }
                    break;
                case WM_ACTIVATEAPP:
                    if (wParam == FALSE) {
                        LogOnce("wndproc_activateapp", "[Focus] Blocked WM_ACTIVATEAPP(FALSE)");
                        return 0;
                    }
                    break;
                case WM_NCACTIVATE:
                    if (wParam == FALSE) return TRUE;
                    break;
                case WM_KILLFOCUS:
                    LogOnce("wndproc_killfocus", "[Focus] Blocked WM_KILLFOCUS");
                    return 0;
                default:
                    break;
            }
        }
    }

    WNDPROC orig = nullptr;
    AcquireSRWLockShared(&g_wndProcLock);
    auto it = g_origWndProcs.find(hwnd);
    if (it != g_origWndProcs.end()) orig = it->second;
    ReleaseSRWLockShared(&g_wndProcLock);

    if (orig) return CallWindowProcW(orig, hwnd, msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void SubclassGameWindow(HWND hwnd) {
    if ((!g_cfg.blockDeactivateMessages && !g_cfg.autoHideCursor && !g_cfg.hideCursor && !g_cfg.keepAspectRatio) || !hwnd || !IsWindow(hwnd)) return;
    if (GetWindowThreadProcessId(hwnd, nullptr) != GetCurrentThreadId()) {
        // SetWindowLongPtrW for GWL_WNDPROC is safe across threads in the same process on Windows,
        // but check if already subclassed first.
    }
    AcquireSRWLockExclusive(&g_wndProcLock);
    if (g_origWndProcs.find(hwnd) != g_origWndProcs.end()) {
        ReleaseSRWLockExclusive(&g_wndProcLock);
        return;
    }
    g_inInternalWindowOp = true;
    LONG_PTR prev = SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&HookedWndProc));
    g_inInternalWindowOp = false;
    if (prev && prev != reinterpret_cast<LONG_PTR>(&HookedWndProc)) {
        g_origWndProcs[hwnd] = reinterpret_cast<WNDPROC>(prev);
        LogOnce("wndproc_subclass", "[Focus] Subclassed game WndProc to block deactivation messages");
    }
    ReleaseSRWLockExclusive(&g_wndProcLock);
}

HWND WINAPI Hk_CreateWindowExA(DWORD exStyle, LPCSTR cls, LPCSTR title, DWORD style,
                               int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE inst, LPVOID param) {
    if (!parent && !(style & WS_CHILD) && w >= 320 && h >= 200) {
        if (g_cfg.borderless) {
            style = static_cast<DWORD>(SanitizeBorderlessStyle(style));
            exStyle = static_cast<DWORD>(SanitizeBorderlessExStyle(exStyle));
        }
        if (g_cfg.hasResolutionOverride()) { w = g_cfg.width; h = g_cfg.height; }
        if (g_cfg.hasPositionOverride())   { x = g_cfg.posX;  y = g_cfg.posY; }
    }
    HWND hwnd = o_CreateWindowExA(exStyle, cls, title, style, x, y, w, h, parent, menu, inst, param);
    if (hwnd && !parent && !(style & WS_CHILD) && w >= 320 && h >= 200 && !g_gameWnd.load()) {
        RegisterGameWindow(hwnd);
    }
    return hwnd;
}

HWND WINAPI Hk_CreateWindowExW(DWORD exStyle, LPCWSTR cls, LPCWSTR title, DWORD style,
                               int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE inst, LPVOID param) {
    if (!parent && !(style & WS_CHILD) && w >= 320 && h >= 200) {
        if (g_cfg.borderless) {
            style = static_cast<DWORD>(SanitizeBorderlessStyle(style));
            exStyle = static_cast<DWORD>(SanitizeBorderlessExStyle(exStyle));
        }
        if (g_cfg.hasResolutionOverride()) { w = g_cfg.width; h = g_cfg.height; }
        if (g_cfg.hasPositionOverride())   { x = g_cfg.posX;  y = g_cfg.posY; }
    }
    HWND hwnd = o_CreateWindowExW(exStyle, cls, title, style, x, y, w, h, parent, menu, inst, param);
    if (hwnd && !parent && !(style & WS_CHILD) && w >= 320 && h >= 200 && !g_gameWnd.load()) {
        RegisterGameWindow(hwnd);
    }
    return hwnd;
}

LONG WINAPI Hk_SetWindowLongA(HWND hwnd, int idx, LONG val) {
    if (!g_inInternalWindowOp && g_cfg.lockWindowStyle && IsTargetWindow(hwnd)) {
        if (idx == GWL_STYLE)   val = static_cast<LONG>(SanitizeBorderlessStyle(val));
        if (idx == GWL_EXSTYLE) val = static_cast<LONG>(SanitizeBorderlessExStyle(val));
    }
    return o_SetWindowLongA(hwnd, idx, val);
}

LONG WINAPI Hk_SetWindowLongW(HWND hwnd, int idx, LONG val) {
    if (!g_inInternalWindowOp && g_cfg.lockWindowStyle && IsTargetWindow(hwnd)) {
        if (idx == GWL_STYLE)   val = static_cast<LONG>(SanitizeBorderlessStyle(val));
        if (idx == GWL_EXSTYLE) val = static_cast<LONG>(SanitizeBorderlessExStyle(val));
    }
    return o_SetWindowLongW(hwnd, idx, val);
}

#ifdef _WIN64
LONG_PTR WINAPI Hk_SetWindowLongPtrA(HWND hwnd, int idx, LONG_PTR val) {
    if (!g_inInternalWindowOp && g_cfg.lockWindowStyle && IsTargetWindow(hwnd)) {
        if (idx == GWL_STYLE)   val = SanitizeBorderlessStyle(val);
        if (idx == GWL_EXSTYLE) val = SanitizeBorderlessExStyle(val);
    }
    return o_SetWindowLongPtrA(hwnd, idx, val);
}

LONG_PTR WINAPI Hk_SetWindowLongPtrW(HWND hwnd, int idx, LONG_PTR val) {
    if (!g_inInternalWindowOp && g_cfg.lockWindowStyle && IsTargetWindow(hwnd)) {
        if (idx == GWL_STYLE)   val = SanitizeBorderlessStyle(val);
        if (idx == GWL_EXSTYLE) val = SanitizeBorderlessExStyle(val);
    }
    return o_SetWindowLongPtrW(hwnd, idx, val);
}
#endif

BOOL WINAPI Hk_SetWindowPos(HWND hwnd, HWND after, int x, int y, int cx, int cy, UINT flags) {
    if (!g_inInternalWindowOp && g_cfg.lockWindowStyle && IsTargetWindow(hwnd)) {
        if (g_cfg.hasResolutionOverride() && !(flags & SWP_NOSIZE)) {
            cx = g_cfg.width;
            cy = g_cfg.height;
        }
        if (g_cfg.hasPositionOverride() && !(flags & SWP_NOMOVE)) {
            x = g_cfg.posX;
            y = g_cfg.posY;
        }
        if (g_cfg.alwaysOnTop) {
            after = HWND_TOPMOST;
            flags &= ~SWP_NOZORDER;
        }
    }
    return o_SetWindowPos(hwnd, after, x, y, cx, cy, flags);
}

BOOL WINAPI Hk_MoveWindow(HWND hwnd, int x, int y, int w, int h, BOOL repaint) {
    if (!g_inInternalWindowOp && g_cfg.lockWindowStyle && IsTargetWindow(hwnd)) {
        if (g_cfg.hasResolutionOverride()) { w = g_cfg.width; h = g_cfg.height; }
        if (g_cfg.hasPositionOverride())   { x = g_cfg.posX;  y = g_cfg.posY; }
    }
    return o_MoveWindow(hwnd, x, y, w, h, repaint);
}

LONG WINAPI Hk_ChangeDisplaySettingsA(DEVMODEA* dm, DWORD flags) {
    if (g_cfg.forceWindowed && (flags & CDS_FULLSCREEN)) {
        LogOnce("cds_a", "[Window] Blocked ChangeDisplaySettingsA(CDS_FULLSCREEN)");
        return DISP_CHANGE_SUCCESSFUL;
    }
    return o_ChangeDisplaySettingsA(dm, flags);
}

LONG WINAPI Hk_ChangeDisplaySettingsW(DEVMODEW* dm, DWORD flags) {
    if (g_cfg.forceWindowed && (flags & CDS_FULLSCREEN)) {
        LogOnce("cds_w", "[Window] Blocked ChangeDisplaySettingsW(CDS_FULLSCREEN)");
        return DISP_CHANGE_SUCCESSFUL;
    }
    return o_ChangeDisplaySettingsW(dm, flags);
}

LONG WINAPI Hk_ChangeDisplaySettingsExA(LPCSTR dev, DEVMODEA* dm, HWND hwnd, DWORD flags, LPVOID param) {
    if (g_cfg.forceWindowed && (flags & CDS_FULLSCREEN)) {
        LogOnce("cdsex_a", "[Window] Blocked ChangeDisplaySettingsExA(CDS_FULLSCREEN)");
        return DISP_CHANGE_SUCCESSFUL;
    }
    return o_ChangeDisplaySettingsExA(dev, dm, hwnd, flags, param);
}

LONG WINAPI Hk_ChangeDisplaySettingsExW(LPCWSTR dev, DEVMODEW* dm, HWND hwnd, DWORD flags, LPVOID param) {
    if (g_cfg.forceWindowed && (flags & CDS_FULLSCREEN)) {
        LogOnce("cdsex_w", "[Window] Blocked ChangeDisplaySettingsExW(CDS_FULLSCREEN)");
        return DISP_CHANGE_SUCCESSFUL;
    }
    return o_ChangeDisplaySettingsExW(dev, dm, hwnd, flags, param);
}

int WINAPI Hk_GetSystemMetrics(int index) {
    if (g_cfg.spoofDisplayResolution) {
        if (index == SM_CXSCREEN) return g_cfg.width;
        if (index == SM_CYSCREEN) return g_cfg.height;
    }
    return o_GetSystemMetrics(index);
}

HWND WINAPI Hk_GetForegroundWindow() {
    if (g_cfg.fakeForeground) {
        HWND w = g_gameWnd.load(std::memory_order_acquire);
        if (w && IsWindow(w)) return w;
    }
    return o_GetForegroundWindow();
}

HWND WINAPI Hk_GetActiveWindow() {
    if (g_cfg.fakeForeground) {
        HWND w = g_gameWnd.load(std::memory_order_acquire);
        if (w && IsWindow(w)) return w;
    }
    return o_GetActiveWindow();
}

HWND WINAPI Hk_GetFocus() {
    if (g_cfg.fakeForeground) {
        HWND w = g_gameWnd.load(std::memory_order_acquire);
        if (w && IsWindow(w)) return w;
    }
    return o_GetFocus();
}

BOOL WINAPI Hk_ClipCursor(const RECT* rect) {
    if (g_cfg.unconfineCursor && rect != nullptr) {
        LogOnce("clip_cursor", "[Focus] Blocked ClipCursor confinement");
        return o_ClipCursor(nullptr);
    }
    return o_ClipCursor(rect);
}

int WINAPI Hk_ShowCursor(BOOL show) {
    if ((g_cfg.hideCursor || (g_cfg.autoHideCursor && g_cursorAutoHidden.load(std::memory_order_relaxed))) && show) {
        return o_ShowCursor(FALSE);
    }
    return o_ShowCursor(show);
}

BOOL WINAPI Hk_SetCursorPos(int x, int y) {
    if (g_cfg.preventMouseHijack) {
        HWND game = g_gameWnd.load(std::memory_order_acquire);
        HWND realFg = RealGetForegroundWindow();
        if (game && realFg && realFg != game) {
            LogOnce("block_setcursorpos", "[Focus] Blocked SetCursorPos while unfocused (anti mouse-hijack)");
            return TRUE;
        }
    }
    return o_SetCursorPos(x, y);
}

HWND WINAPI Hk_SetCapture(HWND hwnd) {
    if (g_cfg.preventMouseHijack) {
        HWND game = g_gameWnd.load(std::memory_order_acquire);
        HWND realFg = RealGetForegroundWindow();
        if (game && realFg && realFg != game) {
            LogOnce("block_setcapture", "[Focus] Blocked SetCapture while unfocused");
            return nullptr;
        }
    }
    return o_SetCapture(hwnd);
}

template <typename T>
void HookUser32(const char* name, void* detour, T* orig) {
    MH_STATUS s = MH_CreateHookApi(L"user32.dll", name, detour, reinterpret_cast<void**>(orig));
    if (s != MH_OK) {
        Log("[Window] Hook %s failed: %s", name, MH_StatusToString(s));
    }
}

} // namespace

HWND GetTrackedGameWindow() {
    return g_gameWnd.load(std::memory_order_acquire);
}

HWND RealGetForegroundWindow() {
    return o_GetForegroundWindow ? o_GetForegroundWindow() : GetForegroundWindow();
}

void RegisterGameWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return;
    HWND prev = g_gameWnd.exchange(hwnd, std::memory_order_acq_rel);
    if (prev != hwnd) {
        Log("[Window] Registered game HWND=0x%p", hwnd);
    }
    SubclassGameWindow(hwnd);
    ApplyWindowSettings(hwnd);
}

void ApplyWindowSettings(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return;
    g_inInternalWindowOp = true;

    if (g_cfg.borderless) {
        LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        LONG_PTR newStyle = SanitizeBorderlessStyle(style);
        if (newStyle != style) SetWindowLongPtrW(hwnd, GWL_STYLE, newStyle);

        LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        LONG_PTR newEx = SanitizeBorderlessExStyle(exStyle);
        if (newEx != exStyle) SetWindowLongPtrW(hwnd, GWL_EXSTYLE, newEx);
    }

    UINT flags = SWP_FRAMECHANGED | SWP_NOACTIVATE;
    int x = 0, y = 0, w = 0, h = 0;
    if (g_cfg.hasPositionOverride()) { x = g_cfg.posX; y = g_cfg.posY; }
    else flags |= SWP_NOMOVE;

    if (g_cfg.hasResolutionOverride()) { w = g_cfg.width; h = g_cfg.height; }
    else flags |= SWP_NOSIZE;

    HWND insertAfter = g_cfg.alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST;
    if (!g_cfg.alwaysOnTop) flags |= SWP_NOZORDER;

    if (o_SetWindowPos) o_SetWindowPos(hwnd, insertAfter, x, y, w, h, flags);
    else SetWindowPos(hwnd, insertAfter, x, y, w, h, flags);

    if (g_cfg.unconfineCursor && o_ClipCursor) o_ClipCursor(nullptr);

    g_inInternalWindowOp = false;
}

bool ComputeAspectRect(int containerW, int containerH, double targetAspect, RECT& outRect) {
    if (containerW <= 0 || containerH <= 0 || targetAspect <= 0.0) return false;
    double containerAspect = static_cast<double>(containerW) / static_cast<double>(containerH);
    if (containerAspect > targetAspect) {
        // Pillarbox (black bars on left & right)
        int fitW = static_cast<int>(containerH * targetAspect + 0.5);
        if (fitW > containerW) fitW = containerW;
        int padX = (containerW - fitW) / 2;
        outRect = { padX, 0, padX + fitW, containerH };
    } else {
        // Letterbox (black bars on top & bottom)
        int fitH = static_cast<int>(containerW / targetAspect + 0.5);
        if (fitH > containerH) fitH = containerH;
        int padY = (containerH - fitH) / 2;
        outRect = { 0, padY, containerW, padY + fitH };
    }
    return true;
}

void TickAutoHideCursor() {
    if (!g_cfg.autoHideCursor) return;
    ULONGLONG now = GetTickCount64();
    ULONGLONG last = g_lastMouseTick.load(std::memory_order_relaxed);
    if (last == 0) {
        g_lastMouseTick.store(now, std::memory_order_relaxed);
        return;
    }
    if (!g_cursorAutoHidden.load(std::memory_order_relaxed) && (now - last) >= 3000) {
        g_cursorAutoHidden.store(true, std::memory_order_relaxed);
        HWND w = g_gameWnd.load(std::memory_order_acquire);
        if (w && IsWindow(w)) PostMessageW(w, WM_SETCURSOR, reinterpret_cast<WPARAM>(w), MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
        LogOnce("autohide_cursor", "[Focus] AutoHideCursor hid cursor after inactivity");
    }
}

void InstallWindowHooks() {
    LoadLibraryW(L"user32.dll");

    HookUser32("CreateWindowExA",          reinterpret_cast<void*>(&Hk_CreateWindowExA),          &o_CreateWindowExA);
    HookUser32("CreateWindowExW",          reinterpret_cast<void*>(&Hk_CreateWindowExW),          &o_CreateWindowExW);
    HookUser32("SetWindowLongA",           reinterpret_cast<void*>(&Hk_SetWindowLongA),           &o_SetWindowLongA);
    HookUser32("SetWindowLongW",           reinterpret_cast<void*>(&Hk_SetWindowLongW),           &o_SetWindowLongW);
#ifdef _WIN64
    HookUser32("SetWindowLongPtrA",        reinterpret_cast<void*>(&Hk_SetWindowLongPtrA),        &o_SetWindowLongPtrA);
    HookUser32("SetWindowLongPtrW",        reinterpret_cast<void*>(&Hk_SetWindowLongPtrW),        &o_SetWindowLongPtrW);
#endif
    HookUser32("SetWindowPos",             reinterpret_cast<void*>(&Hk_SetWindowPos),             &o_SetWindowPos);
    HookUser32("MoveWindow",               reinterpret_cast<void*>(&Hk_MoveWindow),               &o_MoveWindow);
    HookUser32("ChangeDisplaySettingsA",   reinterpret_cast<void*>(&Hk_ChangeDisplaySettingsA),   &o_ChangeDisplaySettingsA);
    HookUser32("ChangeDisplaySettingsW",   reinterpret_cast<void*>(&Hk_ChangeDisplaySettingsW),   &o_ChangeDisplaySettingsW);
    HookUser32("ChangeDisplaySettingsExA", reinterpret_cast<void*>(&Hk_ChangeDisplaySettingsExA), &o_ChangeDisplaySettingsExA);
    HookUser32("ChangeDisplaySettingsExW", reinterpret_cast<void*>(&Hk_ChangeDisplaySettingsExW), &o_ChangeDisplaySettingsExW);
    HookUser32("GetSystemMetrics",         reinterpret_cast<void*>(&Hk_GetSystemMetrics),         &o_GetSystemMetrics);
    HookUser32("GetForegroundWindow",      reinterpret_cast<void*>(&Hk_GetForegroundWindow),      &o_GetForegroundWindow);
    HookUser32("GetActiveWindow",          reinterpret_cast<void*>(&Hk_GetActiveWindow),          &o_GetActiveWindow);
    HookUser32("GetFocus",                 reinterpret_cast<void*>(&Hk_GetFocus),                 &o_GetFocus);
    HookUser32("ClipCursor",               reinterpret_cast<void*>(&Hk_ClipCursor),               &o_ClipCursor);
    HookUser32("ShowCursor",               reinterpret_cast<void*>(&Hk_ShowCursor),               &o_ShowCursor);
    HookUser32("SetCursorPos",             reinterpret_cast<void*>(&Hk_SetCursorPos),             &o_SetCursorPos);
    HookUser32("SetCapture",               reinterpret_cast<void*>(&Hk_SetCapture),               &o_SetCapture);

    Log("[Window] Win32 Window, Display, Focus, and Cursor hooks installed");
}

}

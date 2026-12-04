#include "banner.hpp"
#include "config.hpp"
#include "log.hpp"
#include <atomic>

namespace ngw {
namespace {

std::atomic<bool> g_bannerShown{false};
constexpr DWORD kBannerDurationMs = 4000;
constexpr COLORREF kColorKey = RGB(0, 0, 0);

LRESULT CALLBACK BannerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);

        HBRUSH bg = CreateSolidBrush(kColorKey);
        FillRect(hdc, &rc, bg);
        DeleteObject(bg);

        HFONT font = CreateFontW(
            -18, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            NONANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        HFONT oldFont = static_cast<HFONT>(SelectObject(hdc, font));

        SetBkMode(hdc, TRANSPARENT);
        const wchar_t* text = L"Nucleus Graphics Wrapper Hooked";

        // Subtle dark offset for readability without blending into color key
        RECT shadowRc = rc;
        OffsetRect(&shadowRc, 1, 1);
        SetTextColor(hdc, RGB(20, 4, 4));
        DrawTextW(hdc, text, -1, &shadowRc, DT_LEFT | DT_TOP | DT_SINGLELINE);

        SetTextColor(hdc, RGB(255, 42, 42));
        DrawTextW(hdc, text, -1, &rc, DT_LEFT | DT_TOP | DT_SINGLELINE);

        SelectObject(hdc, oldFont);
        DeleteObject(font);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

DWORD WINAPI BannerThread(LPVOID param) {
    HWND gameWnd = static_cast<HWND>(param);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = BannerWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"NGW_HookBannerClass";
    RegisterClassExW(&wc);

    int x = 12, y = 10;
    if (gameWnd && IsWindow(gameWnd)) {
        RECT gr{};
        if (GetWindowRect(gameWnd, &gr)) {
            x = gr.left + 12;
            y = gr.top + 10;
        }
    }

    HWND overlay = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
        wc.lpszClassName, L"", WS_POPUP,
        x, y, 360, 32, nullptr, nullptr, wc.hInstance, nullptr);
    if (!overlay) return 0;

    SetLayeredWindowAttributes(overlay, kColorKey, 0, LWA_COLORKEY);
    ShowWindow(overlay, SW_SHOWNOACTIVATE);
    UpdateWindow(overlay);

    ULONGLONG start = GetTickCount64();
    MSG msg{};
    while (GetTickCount64() - start < kBannerDurationMs) {
        while (PeekMessageW(&msg, overlay, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        // Keep aligned to game window top-left if Nucleus moves it during startup
        if (gameWnd && IsWindow(gameWnd)) {
            RECT gr{};
            if (GetWindowRect(gameWnd, &gr)) {
                int nx = gr.left + 12;
                int ny = gr.top + 10;
                if (nx != x || ny != y) {
                    x = nx;
                    y = ny;
                    SetWindowPos(overlay, HWND_TOPMOST, x, y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
                }
            }
        }
        Sleep(30);
    }

    DestroyWindow(overlay);
    return 0;
}

} // namespace

void TriggerHookBanner(HWND gameWnd) {
    if (!g_cfg.showHookBanner) return;
    if (g_bannerShown.exchange(true)) return;
    HANDLE t = CreateThread(nullptr, 0, BannerThread, gameWnd, 0, nullptr);
    if (t) CloseHandle(t);
}

}

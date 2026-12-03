#include "fps_limiter.hpp"
#include "config.hpp"
#include "window_hooks.hpp"
#include <mmsystem.h>
#include <atomic>
#include <cstdint>

#pragma comment(lib, "winmm.lib")

namespace ngw {
namespace {

LARGE_INTEGER g_freq{};
HANDLE g_waitTimer = nullptr;
bool g_timerPeriodSet = false;
SRWLOCK g_frameLock = SRWLOCK_INIT;
int64_t g_nextFrameTick = 0;

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

} // namespace

void InitFpsLimiter() {
    QueryPerformanceFrequency(&g_freq);
    g_waitTimer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!g_waitTimer) {
        g_waitTimer = CreateWaitableTimerW(nullptr, TRUE, nullptr);
    }
    if (timeBeginPeriod(1) == TIMERR_NOERROR) {
        g_timerPeriodSet = true;
    }
}

void ShutdownFpsLimiter() {
    if (g_waitTimer) {
        CloseHandle(g_waitTimer);
        g_waitTimer = nullptr;
    }
    if (g_timerPeriodSet) {
        timeEndPeriod(1);
        g_timerPeriodSet = false;
    }
}

void LimitFrameRate(HWND gameWnd) {
    double targetFps = g_cfg.fpsLimit;

    // Optional separate background FPS limit when unfocused
    if (g_cfg.backgroundFpsLimit != 0.0) {
        HWND fg = RealGetForegroundWindow();
        HWND target = gameWnd ? gameWnd : GetTrackedGameWindow();
        if (target && fg && fg != target) {
            targetFps = (g_cfg.backgroundFpsLimit < 0.0) ? 0.0 : g_cfg.backgroundFpsLimit;
        }
    }

    if (targetFps <= 0.0 || g_freq.QuadPart <= 0) return;

    const int64_t frameTicks = static_cast<int64_t>(static_cast<double>(g_freq.QuadPart) / targetFps);
    const int64_t spinMargin = g_freq.QuadPart / 500; // 2.0 ms final spin window

    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);

    int64_t deadline = 0;
    AcquireSRWLockExclusive(&g_frameLock);
    if (g_nextFrameTick == 0 || (now.QuadPart - g_nextFrameTick) > frameTicks * 2) {
        g_nextFrameTick = now.QuadPart + frameTicks;
    } else {
        g_nextFrameTick += frameTicks;
    }
    deadline = g_nextFrameTick;
    ReleaseSRWLockExclusive(&g_frameLock);

    // Coarse wait using high-resolution waitable timer
    while (true) {
        QueryPerformanceCounter(&now);
        int64_t remaining = deadline - now.QuadPart;
        if (remaining <= 0) break;

        if (remaining > spinMargin) {
            int64_t waitTicks = remaining - spinMargin;
            int64_t wait100ns = (waitTicks * 10000000LL) / g_freq.QuadPart;
            if (wait100ns > 1000 && g_waitTimer) {
                LARGE_INTEGER due{};
                due.QuadPart = -wait100ns;
                if (SetWaitableTimer(g_waitTimer, &due, 0, nullptr, nullptr, FALSE)) {
                    WaitForSingleObject(g_waitTimer, 100);
                    continue;
                }
            }
            Sleep(1);
        } else {
            // Fine sub-millisecond spin-wait for low frame-time jitter
            YieldProcessor();
        }
    }
}

}

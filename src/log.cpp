#define _CRT_SECURE_NO_WARNINGS
#include "log.hpp"
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <unordered_set>

namespace ngw {
namespace {

std::wstring g_logPath;
bool g_logEnabled = true;
SRWLOCK g_dedupLock = SRWLOCK_INIT;
std::unordered_set<std::string> g_seenKeys;

void WriteFormatted(const char* msg) {
    if (!g_logEnabled || g_logPath.empty()) return;
    DWORD savedErr = GetLastError();

    SYSTEMTIME st;
    GetLocalTime(&st);
    char line[2300];
    int len = std::snprintf(line, sizeof(line), "[%02d:%02d:%02d.%03d] %s\r\n",
                            st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, msg);
    if (len > 0) {
        HANDLE h = CreateFileW(g_logPath.c_str(), FILE_APPEND_DATA,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                               OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            WriteFile(h, line, static_cast<DWORD>(std::strlen(line)), &written, nullptr);
            CloseHandle(h);
        }
    }

    SetLastError(savedErr);
}

} // namespace

void InitLog(const std::wstring& logPath, bool enabled) {
    g_logPath = logPath;
    g_logEnabled = enabled;
    if (enabled && !logPath.empty()) {
        DeleteFileW(logPath.c_str());
    }
}

void Log(const char* fmt, ...) {
    if (!g_logEnabled) return;
    char msg[2048];
    va_list va;
    va_start(va, fmt);
    std::vsnprintf(msg, sizeof(msg), fmt, va);
    va_end(va);
    WriteFormatted(msg);
}

void LogOnce(const char* key, const char* fmt, ...) {
    if (!g_logEnabled || !key) return;
    bool isNew = false;
    AcquireSRWLockExclusive(&g_dedupLock);
    isNew = g_seenKeys.insert(key).second;
    ReleaseSRWLockExclusive(&g_dedupLock);
    if (!isNew) return;

    char msg[2048];
    va_list va;
    va_start(va, fmt);
    std::vsnprintf(msg, sizeof(msg), fmt, va);
    va_end(va);
    WriteFormatted(msg);
}

std::string Narrow(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), &s[0], n, nullptr, nullptr);
    return s;
}

std::wstring Widen(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), &w[0], n);
    return w;
}

std::wstring DirOf(const std::wstring& path) {
    size_t p = path.find_last_of(L"\\/");
    return p == std::wstring::npos ? L"." : path.substr(0, p);
}

std::wstring FileNameOf(const std::wstring& path) {
    size_t p = path.find_last_of(L"\\/");
    return p == std::wstring::npos ? path : path.substr(p + 1);
}

}

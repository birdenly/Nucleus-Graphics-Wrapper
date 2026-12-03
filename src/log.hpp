#pragma once
#include <windows.h>
#include <string>

namespace ngw {

void InitLog(const std::wstring& logPath, bool enabled);
void Log(const char* fmt, ...);
void LogOnce(const char* key, const char* fmt, ...);

std::string Narrow(const std::wstring& w);
std::wstring Widen(const std::string& s);
std::wstring DirOf(const std::wstring& path);
std::wstring FileNameOf(const std::wstring& path);

}

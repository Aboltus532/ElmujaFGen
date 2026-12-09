#include "common/Log.h"

#include "common/Common.h"

#include <cstdio>
#include <share.h>
#include <mutex>

namespace {
std::mutex g_mutex;
FILE* g_file = nullptr;
}  // namespace

void Log::Init(const std::filesystem::path& file) {
    std::lock_guard lock(g_mutex);
    if (g_file) fclose(g_file);
    g_file = nullptr;
    // _SH_DENYWR: другие программы могут читать лог, пока ElmujaFGen работает
    g_file = _wfsopen(file.c_str(), L"ab", _SH_DENYWR);
}

void Log::Shutdown() {
    std::lock_guard lock(g_mutex);
    if (g_file) fclose(g_file);
    g_file = nullptr;
}

void Log::Write(const char* level, const std::string& text) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    const std::string line = std::format("{:02}:{:02}:{:02}.{:03} {} {}\n", st.wHour, st.wMinute, st.wSecond,
                                         st.wMilliseconds, level, text);
    std::lock_guard lock(g_mutex);
    if (g_file) {
        fwrite(line.data(), 1, line.size(), g_file);
        fflush(g_file);  // строки лога редкие — сразу на диск, чтобы ничего не терять при падении
    }
    OutputDebugStringW(FromUtf8(line).c_str());
}

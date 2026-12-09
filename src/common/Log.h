// Простой лог в файл (logs/elmujafgen.log) и в отладчик (OutputDebugString).
// Пример: Log::Info("Окно {}x{}", w, h);
#pragma once

#include <filesystem>
#include <format>
#include <string>

namespace Log {

void Init(const std::filesystem::path& file);
void Shutdown();
void Write(const char* level, const std::string& text);

template <class... Args>
void Info(std::format_string<Args...> fmt, Args&&... args) {
    Write("INFO ", std::format(fmt, std::forward<Args>(args)...));
}

template <class... Args>
void Warn(std::format_string<Args...> fmt, Args&&... args) {
    Write("WARN ", std::format(fmt, std::forward<Args>(args)...));
}

template <class... Args>
void Error(std::format_string<Args...> fmt, Args&&... args) {
    Write("ERROR", std::format(fmt, std::forward<Args>(args)...));
}

}  // namespace Log

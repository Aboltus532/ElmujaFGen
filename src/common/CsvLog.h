// Запись CSV-лога (по строке на каждый выведенный кадр).
// Пишем через буфер 64 КБ, чтобы не дёргать диск каждый кадр.
#pragma once

#include <cstdio>
#include <filesystem>
#include <string>

class CsvLog {
public:
    CsvLog() = default;
    CsvLog(const CsvLog&) = delete;
    CsvLog& operator=(const CsvLog&) = delete;
    ~CsvLog() { Close(); }

    bool Open(const std::filesystem::path& file, const char* header);
    void WriteLine(const std::string& line);  // строка без '\n'
    void Close();
    bool IsOpen() const { return file_ != nullptr; }

private:
    FILE* file_ = nullptr;
};

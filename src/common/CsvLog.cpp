#include "common/CsvLog.h"

#include <share.h>

bool CsvLog::Open(const std::filesystem::path& file, const char* header) {
    Close();
    file_ = _wfsopen(file.c_str(), L"wb", _SH_DENYWR);  // читать CSV можно прямо во время записи
    if (!file_) return false;
    setvbuf(file_, nullptr, _IOFBF, 1 << 16);
    fputs(header, file_);
    fputc('\n', file_);
    return true;
}

void CsvLog::WriteLine(const std::string& line) {
    if (!file_) return;
    fwrite(line.data(), 1, line.size(), file_);
    fputc('\n', file_);
}

void CsvLog::Close() {
    if (file_) fclose(file_);
    file_ = nullptr;
}

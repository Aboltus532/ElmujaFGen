#include "common/Common.h"

#include <format>

std::string ToUtf8(std::wstring_view w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring FromUtf8(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}

namespace {
// Имена частых кодов DXGI: системный текст для некоторых из них вводит в заблуждение
// (например, для 0x887A0026 Windows пишет про «брошенный keyed mutex», а это потеря доступа к DDA)
const char* DxgiErrorName(HRESULT hr) {
    switch (uint32_t(hr)) {
        case 0x887A0001: return "DXGI_ERROR_INVALID_CALL";
        case 0x887A0005: return "DXGI_ERROR_DEVICE_REMOVED";
        case 0x887A0006: return "DXGI_ERROR_DEVICE_HUNG";
        case 0x887A0007: return "DXGI_ERROR_DEVICE_RESET";
        case 0x887A000A: return "DXGI_ERROR_WAS_STILL_DRAWING";
        case 0x887A000B: return "DXGI_ERROR_FRAME_STATISTICS_DISJOINT";
        case 0x887A0020: return "DXGI_ERROR_DRIVER_INTERNAL_ERROR";
        case 0x887A0022: return "DXGI_ERROR_NOT_CURRENTLY_AVAILABLE";
        case 0x887A0026: return "DXGI_ERROR_ACCESS_LOST";
        case 0x887A0027: return "DXGI_ERROR_WAIT_TIMEOUT";
        case 0x887A0028: return "DXGI_ERROR_SESSION_DISCONNECTED";
        case 0x887A002B: return "DXGI_ERROR_ACCESS_DENIED";
        default: return nullptr;
    }
}

// Системный текст ошибки: по-английски (логи на английском), а если английских сообщений
// в системе нет — на языке системы
std::wstring SystemMessage(DWORD code) {
    const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS;
    wchar_t* msg = nullptr;
    if (!FormatMessageW(flags, nullptr, code, MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US),
                        reinterpret_cast<wchar_t*>(&msg), 0, nullptr))
        FormatMessageW(flags, nullptr, code, 0, reinterpret_cast<wchar_t*>(&msg), 0, nullptr);
    std::wstring text = msg ? msg : L"";
    if (msg) LocalFree(msg);
    // Системные сообщения заканчиваются на ".\r\n" — обрезаем хвост
    while (!text.empty() && (text.back() == L'\r' || text.back() == L'\n' || text.back() == L' ' || text.back() == L'.'))
        text.pop_back();
    return text;
}
}  // namespace

std::string HrToString(HRESULT hr) {
    std::string result = std::format("0x{:08X}", uint32_t(hr));
    if (const char* name = DxgiErrorName(hr)) return result + " (" + name + ")";
    const std::wstring text = SystemMessage(DWORD(hr));
    if (!text.empty()) result += " (" + ToUtf8(text) + ")";
    return result;
}

// Общие мелочи: ComPtr, время QPC, перевод строк, текст ошибок HRESULT.
#pragma once

#include <windows.h>
#include <wrl/client.h>

#include <cstdint>
#include <string>
#include <string_view>

using Microsoft::WRL::ComPtr;

// ---------------------------------------------------------------------------
// Время
// Всё время в программе меряем в тиках QueryPerformanceCounter (QPC):
// в них же приходят метки кадров от DDA/WGC и статистика показа от DXGI,
// поэтому их можно напрямую вычитать друг из друга.
// ---------------------------------------------------------------------------
inline int64_t QpcNow() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

inline int64_t QpcFrequency() {
    static const int64_t freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f.QuadPart;
    }();
    return freq;
}

inline double QpcToMs(int64_t ticks) { return double(ticks) * 1000.0 / double(QpcFrequency()); }
inline int64_t MsToQpc(double ms) { return int64_t(ms * double(QpcFrequency()) / 1000.0); }

// WinRT отдаёт время кадра в единицах по 100 нс, но от того же счётчика QPC.
// Считаем по частям, чтобы не переполнить int64 при большом аптайме.
inline int64_t Hns100ToQpc(int64_t hns) {
    const int64_t f = QpcFrequency();
    return (hns / 10'000'000) * f + (hns % 10'000'000) * f / 10'000'000;
}

// ---------------------------------------------------------------------------
// Строки: внутри программы тексты в UTF-8, Win32 API — в UTF-16.
// ---------------------------------------------------------------------------
std::string ToUtf8(std::wstring_view w);
std::wstring FromUtf8(std::string_view s);

// Текст ошибки, например "0x887A0004 (Указанное устройство не поддерживает…)"
std::string HrToString(HRESULT hr);

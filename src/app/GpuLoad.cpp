#include "app/GpuLoad.h"

#include <pdhmsg.h>

#include <algorithm>
#include <cwchar>
#include <map>
#include <string>
#include <vector>

GpuLoadMonitor::~GpuLoadMonitor() {
    if (query_) PdhCloseQuery(query_);
}

bool GpuLoadMonitor::Init() {
    if (PdhOpenQueryW(nullptr, 0, &query_) != ERROR_SUCCESS) return false;
    // Все движки всех видеокарт всех процессов: «pid_1234_luid_0x…_0x…_phys_0_eng_0_engtype_3D»
    if (PdhAddEnglishCounterW(query_, L"\\GPU Engine(*)\\Utilization Percentage", 0, &counter_) != ERROR_SUCCESS) {
        PdhCloseQuery(query_);
        query_ = nullptr;
        return false;
    }
    PdhCollectQueryData(query_);  // первый отсчёт: процентам нужны два
    return true;
}

bool GpuLoadMonitor::Measure(DWORD gamePid, DWORD ourPid, LUID adapter, Sample* out) {
    if (!query_ || PdhCollectQueryData(query_) != ERROR_SUCCESS) return false;
    DWORD bytes = 0, count = 0;
    if (PdhGetFormattedCounterArrayW(counter_, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &bytes, &count, nullptr) !=
        PDH_MORE_DATA)
        return false;
    std::vector<BYTE> buf(bytes);
    auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buf.data());
    if (PdhGetFormattedCounterArrayW(counter_, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &bytes, &count, items) !=
        ERROR_SUCCESS)
        return false;

    wchar_t ourLuid[64];
    swprintf_s(ourLuid, L"_luid_0x%08X_0x%08X_", static_cast<unsigned>(adapter.HighPart),
               static_cast<unsigned>(adapter.LowPart));

    // Как в Диспетчере задач: загрузка — это загрузка самого занятого движка (3D, Graphics_1, Compute,
    // Copy…), а загрузка движка — сумма по процессам. Долю игры и нашу считаем так же, но каждую отдельно:
    // игра и мы можем работать на разных движках (LarpCity — на «Graphics_1», мы — на «3D»), и доля
    // «на самом занятом движке» показывала нам 0%. Только видеокарта, на которой мы работаем (монитор);
    // заметная работа игры на другой видеокарте — отдельный признак.
    struct Engine {
        double total = 0, game = 0, ours = 0;
    };
    std::map<std::wstring, Engine> engines;
    double gameElsewhere = 0;
    for (DWORD i = 0; i < count; ++i) {
        if (items[i].FmtValue.CStatus != PDH_CSTATUS_VALID_DATA && items[i].FmtValue.CStatus != PDH_CSTATUS_NEW_DATA)
            continue;
        const wchar_t* name = items[i].szName;
        unsigned pid = 0;
        if (swscanf_s(name, L"pid_%u_", &pid) != 1) continue;
        const wchar_t* rest = wcsstr(name, L"_luid_");
        if (!rest) continue;
        const double v = items[i].FmtValue.doubleValue;
        if (_wcsnicmp(rest, ourLuid, wcslen(ourLuid)) != 0) {
            if (pid == gamePid) gameElsewhere += v;
            continue;
        }
        Engine& e = engines[rest];
        e.total += v;
        if (pid == gamePid) e.game += v;
        if (pid == ourPid) e.ours += v;
    }
    if (engines.empty()) return false;
    Sample s;
    for (const auto& [key, e] : engines) {
        s.total = std::max(s.total, e.total);
        s.game = std::max(s.game, e.game);
        s.ours = std::max(s.ours, e.ours);
    }
    s.total = std::min(s.total, 100.0);
    s.game = std::min(s.game, 100.0);
    s.ours = std::min(s.ours, 100.0);
    s.gameOnOtherGpu = gameElsewhere > 5.0;
    *out = s;
    return true;
}

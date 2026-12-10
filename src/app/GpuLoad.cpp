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
    // Все движки всех видеокарт всех процессов: «pid_1234_luid_0x…_phys_0_eng_0_engtype_3D»
    if (PdhAddEnglishCounterW(query_, L"\\GPU Engine(*)\\Utilization Percentage", 0, &counter_) != ERROR_SUCCESS) {
        PdhCloseQuery(query_);
        query_ = nullptr;
        return false;
    }
    PdhCollectQueryData(query_);  // первый отсчёт: процентам нужны два
    return true;
}

bool GpuLoadMonitor::Measure(DWORD gamePid, DWORD ourPid, Sample* out) {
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

    // Как в Диспетчере задач: загрузка видеокарты — это загрузка самого занятого движка (3D, Compute,
    // Copy…), а загрузка движка — сумма по процессам. Ключ движка — всё имя без «pid_N_».
    struct Engine {
        double total = 0, game = 0, ours = 0;
    };
    std::map<std::wstring, Engine> engines;
    for (DWORD i = 0; i < count; ++i) {
        if (items[i].FmtValue.CStatus != PDH_CSTATUS_VALID_DATA && items[i].FmtValue.CStatus != PDH_CSTATUS_NEW_DATA)
            continue;
        const wchar_t* name = items[i].szName;
        unsigned pid = 0;
        if (swscanf_s(name, L"pid_%u_", &pid) != 1) continue;
        const wchar_t* rest = wcsstr(name, L"_luid_");
        if (!rest) continue;
        Engine& e = engines[rest];
        const double v = items[i].FmtValue.doubleValue;
        e.total += v;
        if (pid == gamePid) e.game += v;
        if (pid == ourPid) e.ours += v;
    }
    if (engines.empty()) return false;
    const Engine* busiest = nullptr;
    for (const auto& [key, e] : engines)
        if (!busiest || e.total > busiest->total) busiest = &e;
    out->total = std::min(busiest->total, 100.0);
    out->game = std::min(busiest->game, 100.0);
    out->ours = std::min(busiest->ours, 100.0);
    return true;
}

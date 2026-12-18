#include "app/Settings.h"

#include "common/Log.h"

#include <nlohmann/json.hpp>

#include <cstring>
#include <fstream>

const char* CaptureMethodName(CaptureMethod m) {
    return m == CaptureMethod::WGC ? "WGC" : "DDA";
}

const char* GenModeName(int mode) {
    switch (mode) {
        case kGenX2: return "x2";
        case kGenX3: return "x3";
        case kGenAuto: return "auto";
        default: return "off";
    }
}

int ParseGenMode(const char* name) {
    if (!strcmp(name, "x1") || !strcmp(name, "off")) return kGenOff;
    if (!strcmp(name, "x2")) return kGenX2;
    if (!strcmp(name, "x3")) return kGenX3;
    if (!strcmp(name, "auto")) return kGenAuto;
    return 0;
}

bool Settings::Load(const std::filesystem::path& file) {
    std::ifstream in(file);
    if (!in) return false;  // файла ещё нет — остаёмся на значениях по умолчанию
    try {
        const nlohmann::json j = nlohmann::json::parse(in);
        capture = j.value("capture", std::string("dda")) == "wgc" ? CaptureMethod::WGC : CaptureMethod::DDA;
        clickThrough = j.value("clickThrough", clickThrough);
        showStats = j.value("showStats", showStats);
        csvLog = j.value("csvLog", csvLog);
        // До 0.5.0 было только "genMode": "x1" | "x2" — "x1" означает «генерация выключена»
        const int mode = ParseGenMode(j.value("genMode", std::string("x2")).c_str());
        generation = j.value("generation", mode != kGenOff);
        genMode = mode >= kGenX2 ? mode : kGenX2;
        vrr = j.value("vrr", vrr);
        lowLatency = j.value("lowLatency", lowLatency);
        const std::string prio = j.value("gpuPriority", std::string("realtime"));
        gpuPriority = prio == "normal" ? 0 : prio == "high" ? 1 : 2;
        return true;
    } catch (const std::exception& e) {
        Log::Warn("Failed to read settings.json: {}", e.what());
        return false;
    }
}

bool Settings::Save(const std::filesystem::path& file) const {
    nlohmann::json j;
    j["capture"] = capture == CaptureMethod::WGC ? "wgc" : "dda";
    j["clickThrough"] = clickThrough;
    j["showStats"] = showStats;
    j["csvLog"] = csvLog;
    j["generation"] = generation;
    j["genMode"] = GenModeName(genMode);
    j["vrr"] = vrr;
    j["lowLatency"] = lowLatency;
    j["gpuPriority"] = gpuPriority == 0 ? "normal" : gpuPriority == 1 ? "high" : "realtime";

    std::ofstream out(file);
    if (!out) return false;
    out << j.dump(2) << '\n';
    return bool(out);
}

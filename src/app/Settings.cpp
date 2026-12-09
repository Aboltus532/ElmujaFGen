#include "app/Settings.h"

#include "common/Log.h"

#include <nlohmann/json.hpp>

#include <fstream>

const char* CaptureMethodName(CaptureMethod m) {
    return m == CaptureMethod::WGC ? "WGC" : "DDA";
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
        genMode = j.value("genMode", std::string("x2")) == "x1" ? 1 : 2;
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
    j["genMode"] = genMode >= 2 ? "x2" : "x1";

    std::ofstream out(file);
    if (!out) return false;
    out << j.dump(2) << '\n';
    return bool(out);
}

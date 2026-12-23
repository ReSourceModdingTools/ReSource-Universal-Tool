#pragma once
#include "foundation/alpha/weapon_config_reader.h"
#include <algorithm>
#include <format>
namespace rsr::alpha
{
struct AdsModifier
{
    std::string name, entry, exit, group;
    bool ambiguous = false;
    std::map<std::string, std::string> values;
};
struct AdsBaseline
{
    std::string config, viewmodel, entrySource, exitSource;
    float entry = -1, exit = -1;
    std::vector<AdsModifier> modifiers;
};
struct AdsMotion
{
    int seq = -1, variant = -1, bone = -2;
    float seconds = 0;
    std::string source;
    float tolerance = -1;
    bool poseBlending = false;
    std::vector<float> poseValues;
};
inline AdsBaseline ConfigBaseline(const AlphaConfig::Document &d, const AlphaConfig::Values &values,
                                  bool requireTiming = true)
{
    AdsBaseline b;
    b.config = d.name;
    auto seconds = [&](const char *key, float &output, std::string &source) {
        auto it = values.find({"WeaponData", key});
        if (it == values.end() || it->second.ambiguous || !AlphaConfig::Seconds(it->second.value, output))
        {
            output = -1;
            if (requireTiming)
                throw std::runtime_error(std::string("Missing/conflicting ADS timing: ") + key);
            return;
        }
        source = it->second.source + ":" + std::to_string(it->second.line);
    };
    seconds("zoom_time_in", b.entry, b.entrySource);
    seconds("zoom_time_out", b.exit, b.exitSource);
    if (auto it = values.find({"WeaponData", "viewmodel"}); it != values.end() && !it->second.ambiguous)
        b.viewmodel = it->second.value;
    std::map<std::string, AdsModifier> mods;
    for (auto &[key, v] : values)
        if (v.scope.starts_with("WeaponData/Mods/") && v.key != "viewmodel" && v.key != "printname")
        {
            auto &m = mods[v.scope];
            m.name = v.scope;
            m.ambiguous |= v.ambiguous;
            m.values[v.key] = v.value;
            if (v.key == "zoom_time_in")
                m.entry = v.value;
            else if (v.key == "zoom_time_out")
                m.exit = v.value;
            m.group = v.scope.find("/stock_") != std::string::npos    ? "Stock"
                      : v.scope.find("/optic_") != std::string::npos  ? "Optic"
                      : v.scope.find("/barrel_") != std::string::npos ? "Barrel"
                      : v.scope.find("/mag_") != std::string::npos    ? "Magazine"
                      : v.scope.find("/bolt_") != std::string::npos   ? "Bolt"
                                                                      : "Other";
        }
    for (auto &[key, m] : mods)
        b.modifiers.push_back(std::move(m));
    return b;
}

}

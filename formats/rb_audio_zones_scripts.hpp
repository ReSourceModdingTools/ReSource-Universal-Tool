#pragma once
#include "formats/map_document.hpp"

namespace rsr::map::audio_zones
{
// RUT world metadata only. The suffix is the definition name, the value
// stores the mix and optional loop. Never emit this as an engine KeyValue.
inline constexpr std::string_view prefix = "_resource_audio_soundscape_";
struct Definition
{
    std::string name, mix{"1.0"}, loop;
    bool automatic{true};
};
struct Zone
{
    int priority{};
    float extent{}, distance{}, fade{};
    std::string event, environment;
};
struct Mix
{
    std::string environment;
    bool tied{};
    std::vector<std::pair<std::string, float>> gains;
};
Mix blend(std::vector<Zone> zones);
std::string preview(const Document &, Vec3, const std::vector<std::string> &environments);
struct Panel
{
    float listener[3]{};
    std::string report;
    std::uint64_t report_revision{};
    Definition draft;
    std::vector<Definition> installed;
    std::string original, folder, filter;
    std::vector<std::string> environments, stock;
    std::uint64_t revision{};
};
using Files = std::vector<std::pair<std::string, std::string>>;
std::vector<Definition> parse_stock(std::string_view);
std::vector<Definition> definitions(const Document &);
Files compile(const Document &, std::string_view map);
bool update(Editor &, const Panel &, bool remove, std::string &error);
}

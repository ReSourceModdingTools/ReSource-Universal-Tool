#pragma once
// maps/<map>_props.rson: the script_name, RUI and RUI arguments of static props. The engine reads it by static prop
// index when it lists the panels of a map and hands the values to the script callback
// OnEnumStaticPropRui as StaticPropRui.scriptName, ruiName and args. Keys: rsr/map_scripts.hpp.
#include "formats/map_document.hpp"
#include "formats/map_static_props.hpp"
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace rsr::map
{
struct StaticPropRuiRow
{
    std::string script_name, rui; // rui: base name, the engine adds ui/ and .rpak
    std::vector<std::pair<std::string, std::string>> args;
    bool empty() const
    {
        return script_name.empty() && rui.empty() && args.empty();
    }
    bool operator==(const StaticPropRuiRow &) const = default;
};
// 1 row per packed static prop, in packed order; empty when no static prop carries any of the keys.
std::vector<StaticPropRuiRow> static_prop_rui_rows(const Document &, const bsp::StaticPropDictionary &packed,
                                                   std::vector<std::string> &warnings);
// RPak v8 with the 1 rson asset. created is the FILETIME of the header.
std::vector<std::uint8_t> write_static_prop_rui_pak(const std::string &map, const std::vector<StaticPropRuiRow> &,
                                                    std::uint64_t created);
void test_static_prop_rui();
} // namespace rsr::map

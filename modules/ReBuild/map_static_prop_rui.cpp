// Static prop RUI data (modules/ReBuild/map_static_prop_rui.hpp).
#include "modules/ReBuild/map_static_prop_rui.hpp"
#include "foundation/core.hpp"
#include "foundation/guid.hpp"
#include "modules/ReBuild/map_entity_io_partition.hpp"
#include "formats/map_scripts.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <limits>
#include <map>
#include <unordered_map>

namespace rsr::map
{
namespace
{
using Bytes = std::vector<std::uint8_t>;
constexpr std::uint32_t text_node = 2, object_node = 8, node_array = 0x1008; // native rson type tags
constexpr std::uint32_t node_size = 40; // name, tag, count, value, next, and 8 bytes the packed form leaves 0
void put(Bytes &b, std::size_t at, std::uint64_t v, unsigned width)
{
    for (unsigned i = 0; i < width; ++i)
        b[at + i] = std::uint8_t(v >> (8 * i));
}
std::uint64_t get(const Bytes &b, std::size_t at, unsigned width)
{
    std::uint64_t v = 0;
    for (unsigned i = 0; i < width; ++i)
        v |= std::uint64_t(b.at(at + i)) << (8 * i);
    return v;
}
std::string rui_base_name(std::string rui)
{
    if (const auto slash = rui.find_last_of("/\\"); slash != rui.npos)
        rui.erase(0, slash + 1);
    if (rui.ends_with(".rpak"))
        rui.resize(rui.size() - 5);
    return rui;
}
StaticPropRuiRow authored_row(const Entity &e)
{
    StaticPropRuiRow row;
    row.script_name = e.property("script_name");
    row.rui = rui_base_name(e.property(map_scripts::prop_rui_key));
    for (const auto &[key, value] : e.properties)
        if (key.starts_with(map_scripts::prop_rui_arg_prefix) && key.size() > map_scripts::prop_rui_arg_prefix.size())
            row.args.push_back({key.substr(map_scripts::prop_rui_arg_prefix.size()), value});
    std::sort(row.args.begin(), row.args.end());
    return row;
}
// What the serialized row keeps of a placement: 32-bit floats and the skin.
std::string placement(const bsp::StaticPropInstance &p)
{
    const std::array<float, 8> v{float(p.origin.x), float(p.origin.y), float(p.origin.z), float(p.angles.x),
                                 float(p.angles.y), float(p.angles.z), float(p.scale), float(p.skin)};
    std::string key;
    for (const float f : v)
    {
        const auto bits = std::bit_cast<std::uint32_t>(f == 0 ? 0.0f : f);
        key.append(reinterpret_cast<const char *>(&bits), sizeof bits);
    }
    return key;
}
struct DataPage
{
    Bytes bytes;
    std::vector<std::uint32_t> pointers; // offsets of pointer fields, all into this page
    std::uint32_t reserve(std::size_t size, std::size_t align)
    {
        const auto at = (bytes.size() + align - 1) / align * align;
        if (at + size > (std::numeric_limits<std::uint32_t>::max)())
            throw Error("Static prop RUI data exceeds the size of an RPak page");
        bytes.resize(at + size, 0);
        return std::uint32_t(at);
    }
    void point(std::uint32_t field, std::uint32_t target)
    {
        put(bytes, field, 0, 4), put(bytes, field + 4, target, 4);
        pointers.push_back(field);
    }
    // The engine reads a string's length from the 4 bytes before its text.
    std::uint32_t text(const std::string &s)
    {
        const auto at = reserve(4 + s.size() + 1, 4);
        put(bytes, at, s.size(), 4);
        std::copy(s.begin(), s.end(), bytes.begin() + at + 4);
        return at + 4;
    }
    std::uint32_t node(const std::string &name, std::uint32_t tag)
    {
        const auto at = reserve(node_size, 8);
        point(at, text(name));
        put(bytes, at + 8, tag, 4);
        return at;
    }
};
} // namespace

std::vector<StaticPropRuiRow> static_prop_rui_rows(const Document &document, const bsp::StaticPropDictionary &packed,
                                                   std::vector<std::string> &warnings)
{
    std::unordered_map<ObjectId, StaticPropRuiRow> authored;
    Document only; // the props that carry data, read exactly as the map compiler reads them
    for (const auto &e : document.entities)
        if (entity_io::partition_profile().static_props(lower(e.property("classname"))))
            if (auto row = authored_row(e); !row.empty())
            {
                authored.emplace(e.id, std::move(row));
                only.entities.push_back(e);
                only.next_id = std::max(only.next_id, e.id + 1);
            }
    if (authored.empty())
        return {};
    for (auto &e : only.entities)
        std::erase_if(e.properties, [](const auto &p) { return p.first == bsp::static_prop_key_parent_entity ||
                                                               p.first == bsp::static_prop_key_parent_model ||
                                                               p.first == bsp::static_prop_key_parent_transform; });
    bsp::StaticPropDictionary placed;
    std::string error;
    if (!bsp::collect_static_props(only, placed, error))
        throw Error("Static prop RUI data: " + error);
    std::unordered_map<std::string, std::vector<std::size_t>> rows;
    for (std::size_t i = packed.instances.size(); i--;)
        rows[placement(packed.instances[i])].push_back(i);
    std::vector<StaticPropRuiRow> out(packed.instances.size());
    bool any = false;
    for (const auto &prop : placed.instances)
    {
        const auto found = rows.find(placement(prop));
        if (found == rows.end() || found->second.empty())
        {
            warnings.push_back("Static prop " + std::to_string(prop.entity) +
                               " has a script_name or RUI but is not among the packed props; its RUI data is left out.");
            continue;
        }
        out[found->second.back()] = authored.at(prop.entity);
        found->second.pop_back();
        any = true;
    }
    return any ? out : std::vector<StaticPropRuiRow>{};
}

std::vector<std::uint8_t> write_static_prop_rui_pak(const std::string &map, const std::vector<StaticPropRuiRow> &rows,
                                                    std::uint64_t created)
{
    constexpr std::uint32_t data_page = 0, head_page = 1, head_size = 16;
    if (rows.empty() || rows.size() > (std::numeric_limits<std::uint32_t>::max)() / 8)
        throw Error("Static prop RUI row count cannot be written");
    DataPage data;
    data.reserve(rows.size() * 8, 8); // 1 entry per static prop, null when the prop has no data
    for (std::size_t i = 0; i < rows.size(); ++i)
    {
        const auto &row = rows[i];
        auto link = std::uint32_t(i * 8);
        const auto append = [&](std::uint32_t &from, const std::string &name, std::uint32_t tag) {
            const auto at = data.node(name, tag);
            data.point(from, at);
            from = at + 24;
            return at;
        };
        const auto text = [&](std::uint32_t &from, const std::string &name, const std::string &value) {
            const auto at = append(from, name, text_node);
            data.point(at + 16, data.text(value));
        };
        if (!row.script_name.empty())
            text(link, "script_name", row.script_name);
        if (!row.rui.empty())
            text(link, "rui", row.rui);
        if (!row.args.empty())
        {
            auto child = append(link, "rui_args", object_node) + 16;
            for (const auto &[name, value] : row.args)
                text(child, name, value);
        }
    }
    data.reserve(0, 8);
    Bytes head(head_size, 0);
    put(head, 0, node_array, 4), put(head, 4, rows.size(), 4);
    put(head, 8, data_page, 4), put(head, 12, 0, 4);

    std::sort(data.pointers.begin(), data.pointers.end());
    Bytes out(128, 0);
    const auto add = [&](std::uint64_t v, unsigned width) {
        const auto at = out.size();
        out.resize(at + width);
        put(out, at, v, width);
    };
    // Segments, pages and asset row as in the game's own rson assets (common_early.rpak).
    add(0, 4), add(16, 4), add(head.size(), 8);
    add(1, 4), add(16, 4), add(data.bytes.size(), 8);
    add(1, 4), add(8, 4), add(data.bytes.size(), 4);
    add(0, 4), add(16, 4), add(head.size(), 4);
    for (const auto at : data.pointers)
        add(data_page, 4), add(at, 4);
    add(head_page, 4), add(8, 4);
    Bytes asset(80, 0);
    put(asset, 0, string_to_guid("maps/" + map + "_props.rson"), 8);
    put(asset, 16, head_page, 4);
    put(asset, 24, 0xffffffffu, 4);
    put(asset, 32, ~std::uint64_t(0), 8);
    put(asset, 40, ~std::uint64_t(0), 8);
    put(asset, 48, head_page + 1, 2);
    put(asset, 50, 1, 2);
    put(asset, 68, head_size, 4);
    put(asset, 72, 1, 4);
    std::memcpy(asset.data() + 76, "rson", 4);
    out.insert(out.end(), asset.begin(), asset.end());
    out.insert(out.end(), data.bytes.begin(), data.bytes.end());
    out.insert(out.end(), head.begin(), head.end());
    put(out, 0, 0x6b615052, 4), put(out, 4, 8, 2), put(out, 8, created, 8);
    put(out, 24, out.size(), 8), put(out, 48, out.size(), 8);
    put(out, 76, 2, 2), put(out, 78, 2, 2);
    put(out, 84, data.pointers.size() + 1, 4), put(out, 88, 1, 4);
    return out;
}

void test_static_prop_rui()
{
    const auto need = [](bool ok, const char *why) {
        if (!ok)
            throw Error(std::string("Static prop RUI test: ") + why);
    };
    Document document;
    Entity prop;
    prop.set_property("classname", "prop_static");
    prop.set_property("model", "mdl/test/screen.rmdl");
    prop.set_property("angles", "0 90 0");
    prop.set_property("solid", "0");
    for (const char *origin : {"1 2 3", "4 5 6.1", "7 8 9"})
    {
        prop.id = document.next_id++;
        prop.set_property("origin", origin);
        document.entities.push_back(prop);
    }
    document.entities[1].set_property("script_name", "leftScreen");
    document.entities[1].set_property(std::string(map_scripts::prop_rui_key), "ui/apex_screen.rpak");
    document.entities[1].set_property(std::string(map_scripts::prop_rui_arg_prefix) + "apex_screen_mods", "red");
    document.entities[1].set_property(std::string(map_scripts::prop_rui_arg_prefix) + "other", "");
    bsp::StaticPropDictionary packed;
    std::string error;
    std::vector<std::string> warnings;
    need(bsp::collect_static_props(document, packed, error), "a named static prop is accepted");
    std::reverse(packed.instances.begin(), packed.instances.end());
    std::swap(packed.instances[0], packed.instances[1]);
    const auto rows = static_prop_rui_rows(document, packed, warnings);
    need(warnings.empty() && rows.size() == 3 && !rows[0].empty() && rows[1].empty() && rows[2].empty(),
         "data follows its prop into packed order");
    // Read back the way the engine does.
    const auto pak = write_static_prop_rui_pak("mp_test", rows, 1);
    const auto data = get(pak, 128 + 32 + 8, 4), pointers = get(pak, 84, 4);
    const auto asset = 128 + 32 + 24 + pointers * 8, base = asset + 80, head = base + data;
    need(get(pak, 24, 8) == pak.size() && head + 16 == pak.size(), "file size");
    need(get(pak, asset, 8) == string_to_guid("maps/mp_test_props.rson"), "asset name");
    need(get(pak, head, 4) == node_array && get(pak, head + 4, 4) == rows.size(), "1 entry per static prop");
    const auto follow = [&](std::uint64_t field) { return base + get(pak, field + 4, 4); };
    const auto text = [&](std::uint64_t field) {
        const auto at = follow(field);
        const auto size = get(pak, at - 4, 4);
        need(pak.at(at + size) == 0, "text ends in 0");
        return std::string(pak.begin() + std::ptrdiff_t(at), pak.begin() + std::ptrdiff_t(at + size));
    };
    need(get(pak, base + 8, 8) == 0 && get(pak, base + 16, 8) == 0, "a prop without data has no entry");
    StaticPropRuiRow read;
    for (auto n = follow(base);;)
    {
        const auto name = text(n);
        if (name == "script_name")
            read.script_name = text(n + 16);
        else if (name == "rui")
            read.rui = text(n + 16);
        else if (name == "rui_args" && get(pak, n + 8, 4) == object_node)
            for (auto a = follow(n + 16);;)
            {
                read.args.push_back({text(a), text(a + 16)});
                if (!get(pak, a + 24, 8))
                    break;
                a = follow(a + 24);
            }
        if (!get(pak, n + 24, 8))
            break;
        n = follow(n + 24);
    }
    need(read == rows[0] && read.rui == "apex_screen" && read.args.size() == 2, "values read back");
}
} // namespace rsr::map

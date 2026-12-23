// Independent codec; no
// third-party implementation is copied. Schema credits: snake-biscuits/bsp_tool
// contributors (TF2 sprp13 field observations), validation below.
#include "modules/ReBuild/map_bsp_import_props.hpp"
#include "foundation/map_parallel.hpp"
#include "modules/ReBuild/map_bsp_header_format.hpp"
#include "modules/ReBuild/map_tf2_direct_props.hpp"
#include "foundation/core.hpp"
#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <map>
#include <limits>
#include <set>
#include <tuple>
#include <stdexcept>
#include "foundation/map_naming.hpp"
namespace rsr::map
{
namespace
{
using Data = std::span<const std::uint8_t>;
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
std::uint32_t u32(Data b, std::size_t p)
{
    need(p <= b.size() && b.size() - p >= 4, "Truncated source recovery integer");
    return std::uint32_t(b[p]) | std::uint32_t(b[p + 1]) << 8 | std::uint32_t(b[p + 2]) << 16 |
           std::uint32_t(b[p + 3]) << 24;
}
std::uint16_t u16(Data b, std::size_t p)
{
    need(p <= b.size() && b.size() - p >= 2, "Truncated source recovery short");
    return std::uint16_t(b[p]) | std::uint16_t(b[p + 1]) << 8;
}
struct Source
{
    Data bytes;
    Data lump(unsigned n) const
    {
        auto p = 16 + n * 16;
        const std::size_t offset = u32(bytes, p), size = u32(bytes, p + 4);
        need(u32(bytes, p + 8) == 0 && !u32(bytes, p + 12), "Unsupported source recovery lump metadata");
        need(offset <= bytes.size() && size <= bytes.size() - offset && (!size || offset >= 2064),
             "Source recovery lump exceeds BSP extent");
        return bytes.subspan(offset, size);
    }
};
Source source(Data b)
{
    need(b.size() >= bsp37_header_bytes() && b.size() <= 0x7fffffffu && u32(b, 0) == 0x50534272 && u32(b, 4) == 37 &&
             u32(b, 12) == 127,
         "Recovery requires internal TF|2 BSP37 up to INT32_MAX bytes");
    return {b};
}
std::string text(Data b, std::size_t limit)
{
    need(b.size() <= limit, "Source text exceeds recovery budget");
    if (!b.empty() && !b.back())
        b = b.first(b.size() - 1);
    need(std::find(b.begin(), b.end(), 0) == b.end(), "Embedded NUL in source text");
    return {b.begin(), b.end()};
}
bool token(std::string_view s)
{
    if (s.empty() || s.size() > 64)
        return false;
    return std::all_of(s.begin(), s.end(),
                       [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; });
}
std::vector<std::string> partitions(Source s)
{
    auto raw = text(s.lump(24), 4096);
    need(raw.starts_with("01*"), "Unsupported ENTITY_PARTITIONS header");
    std::vector<std::string> names;
    std::set<std::string> seen;
    std::size_t p = 3;
    while (p < raw.size())
    {
        need(raw[p] == ' ', "Invalid ENTITY_PARTITIONS separator");
        ++p;
        auto end = raw.find(' ', p);
        if (end == raw.npos)
            end = raw.size();
        auto name = raw.substr(p, end - p);
        need(token(name) && seen.insert(name).second && names.size() < 32,
             "Unsafe/duplicate/excessive source partition name");
        names.push_back(std::move(name));
        p = end;
    }
    return names;
}
std::string number(float n)
{
    char b[64];
    auto result =
        std::to_chars(b, b + sizeof(b), n, std::chars_format::general, std::numeric_limits<float>::max_digits10);
    need(result.ec == std::errc{}, "Float32 source text formatting failed");
    return {b, result.ptr};
}
std::string vector(Data b, std::size_t p, double limit)
{
    std::string result;
    for (unsigned i = 0; i < 3; ++i)
    {
        float f = std::bit_cast<float>(u32(b, p + i * 4));
        need(std::isfinite(f) && std::abs(double(f)) <= limit, "Nonfinite/unbounded static-prop transform");
        if (i)
            result += ' ';
        result += number(f);
    }
    return result;
}
std::string hex(Data b)
{
    constexpr char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(b.size() * 2);
    for (auto n : b)
    {
        out += digits[n >> 4];
        out += digits[n & 15];
    }
    return out;
}
std::string path(Data b)
{
    need(b.size() == 128, "Invalid source model slot");
    auto end = std::find(b.begin(), b.end(), 0);
    need(end != b.begin() && end != b.end(), "Source model slot is empty/unterminated");
    need(std::all_of(end, b.end(), [](auto n) { return n == 0; }), "Source model slot has nonzero padding");
    std::string result(b.begin(), end), canonical = result;
    for (auto &c : canonical)
    {
        if (c == '\\')
            c = '/';
        if (c >= 'A' && c <= 'Z')
            c = char(c - 'A' + 'a');
    }
    need((canonical.starts_with("models/") || canonical.starts_with("mdl/")) &&
             (canonical.ends_with(".mdl") || canonical.ends_with(".rmdl")),
         "Source model namespace/extension unsupported");
    std::size_t first = 0;
    for (std::size_t i = 0; i <= canonical.size(); ++i)
    {
        if (i < canonical.size())
        {
            unsigned char c = canonical[i];
            need(c >= 33 && c <= 126 && c != ':' && c != '\"', "Unsafe source model path");
            if (c != '/')
                continue;
        }
        auto component = canonical.substr(first, i - first);
        need(!component.empty() && component != "." && component != "..", "Unsafe source model path component");
        first = i + 1;
    }
    return result;
}
void provenance(Entity &e, std::string partition, std::size_t ordinal, std::string_view sha)
{
    for (const auto &[key, value] : e.properties)
        need(!key.starts_with("_resource_import_"), "Source entity collides with reserved recovery provenance");
    e.set_property("_resource_import_partition", std::move(partition));
    e.set_property("_resource_import_ordinal", std::to_string(ordinal));
    e.set_property("_resource_import_sha256", std::string(sha));
}
}
bool discover_titanfall2_entity_partitions(Data b, std::string_view map, std::vector<std::string> &output,
                                           std::string &error)
{
    error.clear();
    try
    {
        need(token(map), "Source map discovery requires a safe ASCII basename");
        auto names = partitions(source(b));
        std::vector<std::string> next;
        for (const auto &name : names)
            next.push_back(map_layout_path("entityPartition", map, name));
        output = std::move(next);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool inspect_titanfall2_static_prop_models(Data b, std::vector<std::string> &output, std::string &error)
{
    error.clear();
    try
    {
        auto s = source(b);
        const auto game = s.lump(35);
        need(game.size() >= 4 && game.size() <= 0x7fffffffu, "Source game-lump size exceeds model inventory profile");
        const auto entries = u32(game, 0);
        need(4 + std::size_t(entries) * 16 <= game.size(), "Invalid source game-lump directory");
        Data payload;
        unsigned found = 0;
        for (unsigned i = 0; i < entries; ++i)
        {
            const auto at = 4 + std::size_t(i) * 16;
            if (u32(game, at) != 0x73707270)
                continue;
            ++found;
            need(u16(game, at + 4) == 0 && u16(game, at + 6) == 13,
                 "Source model inventory requires uncompressed sprp13");
            const std::size_t off = u32(game, at + 8), n = u32(game, at + 12), base = u32(b, 16 + 35 * 16);
            need(off >= base + 4 + std::size_t(entries) * 16 && off <= base + game.size() &&
                     n <= base + game.size() - off,
                 "sprp model payload escapes source game lump");
            payload = b.subspan(off, n);
        }
        need(found <= 1, "Duplicate source sprp directories");
        std::set<std::string> unique;
        if (found)
        {
            need(payload.size() >= 16, "Truncated source model inventory");
            const auto count = u32(payload, 0);
            need(count <= 65536 && std::size_t(count) * 128 <= payload.size() - 16,
                 "sprp model dictionary exceeds payload");
            for (std::size_t i = 0; i < count; ++i)
                unique.insert(path(payload.subspan(4 + i * 128, 128)));
            const auto at = 4 + std::size_t(count) * 128;
            const auto props = u32(payload, at);
            need(u32(payload, at + 4) <= props && u32(payload, at + 8) <= props &&
                     std::size_t(props) * 64 <= payload.size() - at - 12,
                 "sprp source instance counts exceed inventory profile");
            const auto tail = at + 12 + std::size_t(props) * 64;
            const bool empty = count == 0 && props == 0 && payload.size() == 16;
            need(empty || payload.size() - tail >= 4, "Source sprp parent count is absent");
            if (!empty)
            {
                const auto parents = u32(payload, tail);
                need(std::size_t(parents) * 64 == payload.size() - tail - 4, "Source sprp parent table extent differs");
            }
            for (std::size_t i = 0; i < props; ++i)
                need(u16(payload, at + 12 + i * 64 + 28) < count, "Source prop model index exceeds dictionary");
        }
        std::vector<std::string> next(unique.begin(), unique.end());
        output = std::move(next);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool recover_titanfall2_bsp_props_and_sidecars(Data b, std::span<const BspImportEntityPartition> provided,
                                               ObjectId first, BspPropEntityRecovery &output, std::string &error)
{
    return read_tf2_prop_records(b, provided, first, output, error, true);
}
bool read_tf2_prop_records(Data b, std::span<const BspImportEntityPartition> provided, ObjectId first,
                           BspPropEntityRecovery &output, std::string &error, bool include_partitions)
{
    error.clear();
    try
    {
        auto s = source(b);
        auto declared = include_partitions ? partitions(s) : std::vector<std::string>{};
        need(provided.size() == declared.size(), "Every declared source partition must be supplied exactly once");
        std::map<std::string, const BspImportEntityPartition *> inputs;
        std::size_t selected = 0;
        for (const auto &row : provided)
        {
            need(token(row.partition) && inputs.emplace(row.partition, &row).second,
                 "Duplicate/unsafe source partition");
            need(selected <= map_memory_budget(0) && row.bytes.size() <= map_memory_budget(0) - selected,
                 "Aggregate source sidecars exceed the available memory");
            selected += row.bytes.size();
        }
        for (const auto &name : declared)
            need(inputs.contains(name), "Missing declared source entity partition");
        need(first > 0 && first <= max_object_id, "Invalid first recovery object ID");
        BspPropEntityRecovery next;
        next.source_sha256 = sha256_hex(b);
        next.next_id = first;
        std::set<std::string> required;
        std::map<std::tuple<std::string, std::string, std::string, std::string, std::string>, std::size_t> usage;
        auto append = [&](Entity e, std::string partition, std::size_t ordinal) {
            need(next.next_id <= max_object_id, "Recovered entity count/identity limit exceeded");
            e.id = next.next_id++;
            const auto model = e.property("model");
            if (!model.empty() && model.front() != '*')
            {
                const auto cls = e.property("classname"), spawn = e.property("spawnclass"), solid = e.property("solid");
                auto key = std::tuple{model, cls, partition, spawn, solid};
                auto [item, inserted] = usage.emplace(key, next.model_usage.size());
                if (inserted)
                    next.model_usage.push_back({model, cls, partition, spawn, solid, 0, {}});
                auto &row = next.model_usage[item->second];
                ++row.entities;
                if (row.source_ordinal_samples.size() < 8)
                    row.source_ordinal_samples.push_back(std::uint32_t(ordinal));
            }
            provenance(e, partition, ordinal, next.source_sha256);
            next.provenance.push_back({e.id, std::move(partition), std::uint32_t(ordinal)});
            next.entities.push_back(std::move(e));
        };
        auto game = s.lump(35);
        need(game.size() >= 4 && game.size() <= 0x7fffffffu, "Source game-lump size outside bounded recovery profile");
        const auto entries = u32(game, 0);
        need(4 + std::size_t(entries) * 16 <= game.size(), "Invalid source game-lump directory");
        Data payload;
        std::size_t payload_abs = 0;
        unsigned found = 0;
        for (unsigned i = 0; i < entries; ++i)
        {
            auto at = 4 + std::size_t(i) * 16;
            if (u32(game, at) != 0x73707270)
                continue;
            ++found;
            need(u16(game, at + 4) == 0 && u16(game, at + 6) == 13, "Source props require uncompressed sprp13");
            const std::size_t off = u32(game, at + 8), n = u32(game, at + 12), game_begin = u32(b, 16 + 35 * 16);
            need(off >= game_begin + 4 + std::size_t(entries) * 16 && off <= game_begin + game.size() &&
                     n <= game_begin + game.size() - off,
                 "sprp payload escapes its source game lump");
            payload = b.subspan(off, n);
            payload_abs = off;
        }
        need(found <= 1, "Duplicate source sprp directories");
        if (found)
        {
            need(payload.size() >= 16, "Truncated sprp13 payload");
            const auto models = u32(payload, 0);
            need(std::size_t(models) * 128 <= payload.size() - 16, "sprp model table exceeds payload");
            std::vector<std::string> names;
            names.reserve(models);
            for (std::size_t i = 0; i < models; ++i)
                names.push_back(path(payload.subspan(4 + i * 128, 128)));
            const auto counts = 4 + std::size_t(models) * 128;
            const auto count = u32(payload, counts);
            next.raw_first_transparent = u32(payload, counts + 4);
            next.raw_first_alpha_sorted = u32(payload, counts + 8);
            need(next.raw_first_transparent <= count && next.raw_first_alpha_sorted <= count &&
                     std::size_t(count) * 64 <= payload.size() - counts - 12,
                 "sprp13 instance counts exceed recovery profile");
            const auto start = counts + 12, tail = start + std::size_t(count) * 64;
            const bool empty_payload = models == 0 && count == 0 && payload.size() == 16;
            need(empty_payload || payload.size() - tail >= 4, "sprp13 tail count is absent");
            const auto parents = empty_payload ? 0 : u32(payload, tail);
            need(empty_payload || (std::size_t(parents) * 64 == payload.size() - tail - 4),
                 "Unsupported/truncated sprp13 parent-tail extent");
            next.parent_records = parents;
            next.sprp_payload.assign(payload.begin(), payload.end());
            for (std::size_t i = 0; i < count; ++i)
            {
                auto row = payload.subspan(start + i * 64, 64);
                const auto model = u16(row, 28);
                need(model < names.size(), "Static-prop model reference exceeds dictionary");
                float scale = std::bit_cast<float>(u32(row, 24));
                need(std::isfinite(scale) && scale > 0 && scale <= 1024, "Invalid static-prop model scale");
                Entity e;
                e.set_property("classname", "prop_static");
                e.set_property("model", names[model]);
                e.set_property("origin", vector(row, 0, 1e7));
                e.set_property("angles", vector(row, 12, 360000));
                e.set_property("modelscale", number(scale));
                e.set_property("skin", std::to_string(u16(row, 32)));
                e.set_property("solid", std::to_string(row[30]));
                e.set_property("staticpropflags", std::to_string(row[31]));
                e.set_property("_resource_source_sprp13_row", hex(row));
                e.set_property("_resource_source_sprp13_model_index", std::to_string(model));
                e.set_property("_resource_source_sprp13_file_offset", std::to_string(payload_abs + start + i * 64));
                append(std::move(e), "sprp13", i);
                required.insert(names[model]);
                if (row[30])
                    ++next.colliding_props;
            }
            next.static_props = count;
        }
        for (const auto &name : declared)
        {
            const auto &data = *inputs.at(name);
            auto body = text(data.bytes, map_memory_budget(0));
            constexpr std::string_view header = "ENTITIES01\n";
            need(body.starts_with(header), "Source sidecar requires exact ENTITIES01 header");
            body.erase(0, header.size());
            std::string escaped = "{\n\"classname\" \"worldspawn\"\n}\n";
            escaped.reserve(escaped.size() + body.size() * 2);
            for (char c : body)
            {
                if (c == '\\')
                    escaped += '\\';
                escaped += c;
            }
            Document parsed;
            if (!parse(escaped, parsed, error,
                       Limits{escaped.size(), escaped.size(), escaped.size(), escaped.size(), escaped.size()}))
                return false;
            for (std::size_t i = 1; i < parsed.entities.size(); ++i)
            {
                auto &e = parsed.entities[i];
                need(e.property("classname") != "worldspawn" && e.brushes.empty(),
                     "Source sidecar contains world or source brush records");
                const auto model = e.property("model");
                if (!model.empty() && model.front() != '*')
                    required.insert(model);
                append(std::move(e), name, i - 1);
                ++next.sidecar_entities;
            }
            next.partitions.push_back(data);
        }
        next.required_model_paths.assign(required.begin(), required.end());
        next.warnings = {
            "Recovered source static props and entity partitions only; native collision, visibility, scripts, AI "
            "behavior and Apex compatibility are not converted.",
            "Every model path requires exact source MDL companion/dependency recovery, original converter execution "
            "and target model/material packaging before game use.",
            "Raw sprp13 record, dictionary/parent payload and partition bytes are retained; parent-tail semantics and "
            "lighting/index fields are not invented."};
        output = std::move(next);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}

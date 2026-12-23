#include "foundation/map_entity_io_descriptor.hpp"
// Apex Legends rBSP (retail S3) static-prop and entity recovery. Game lump and sprp layout:
// Every sprp version that ships (47..51)
// has 64-byte StaticProp_t rows followed by 64-byte StaticPropParent_t rows; the game reads neither the entry
// flags nor its version.
#include "modules/ReBuild/map_bsp_import_apex_props.hpp"
#include "formats/map_static_props.hpp"
#include "foundation/map_import_budget.hpp"
#include "foundation/map_parallel.hpp"
#include "foundation/core.hpp"
#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <tuple>
#include <unordered_map>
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
    need(p <= b.size() && b.size() - p >= 4, "Truncated Apex game lump integer");
    return std::uint32_t(b[p]) | std::uint32_t(b[p + 1]) << 8 | std::uint32_t(b[p + 2]) << 16 |
           std::uint32_t(b[p + 3]) << 24;
}
std::uint16_t u16(Data b, std::size_t p)
{
    need(p <= b.size() && b.size() - p >= 2, "Truncated Apex game lump short");
    return std::uint16_t(b[p] | b[p + 1] << 8);
}
float f32(Data b, std::size_t p)
{
    return std::bit_cast<float>(u32(b, p));
}
std::string number(float n)
{
    char b[64];
    auto r = std::to_chars(b, b + sizeof(b), n, std::chars_format::general, std::numeric_limits<float>::max_digits10);
    need(r.ec == std::errc{}, "Float formatting failed");
    std::string s(b, r.ptr);
    return s == "-0" ? "0" : s;
}
// 3 floats as entity text. False when a component is not finite: the game checks no range on a row, so
// finiteness is the only requirement for a value that can be written back.
bool vec3(Data b, std::size_t p, std::string &out)
{
    out.clear();
    for (unsigned i = 0; i < 3; ++i)
    {
        const float f = f32(b, p + i * 4);
        if (!std::isfinite(f))
            return false;
        if (i)
            out += ' ';
        out += number(f);
    }
    return true;
}
std::string hex(Data b)
{
    constexpr char d[] = "0123456789abcdef";
    std::string o;
    o.reserve(b.size() * 2);
    for (auto n : b)
    {
        o += d[n >> 4];
        o += d[n & 15];
    }
    return o;
}
// Model dictionary slot (128 bytes, NUL padded). Empty when the slot has no terminator or holds a byte that
// cannot be written as an entity value; rows that use such a slot are skipped and counted, the others stay.
std::string model_path(Data b)
{
    auto end = std::find(b.begin(), b.end(), std::uint8_t(0));
    if (end == b.end())
        return {};
    std::string s(b.begin(), end);
    for (char c : s)
        if ((unsigned char)c < 32 || (unsigned char)c >= 127 || c == '"')
            return {};
    return s;
}
std::string text(Data b, std::size_t limit, const char *what)
{
    need(b.size() <= limit, what);
    while (!b.empty() && !b.back())
        b = b.first(b.size() - 1);
    return {b.begin(), b.end()};
}

// Source-style entity text: { "key" "value" ... } blocks; duplicate keys kept in order.
std::vector<Entity> parse_entities(std::string_view s, std::vector<std::string> &warnings, const std::string &where)
{
    std::vector<Entity> out;
    std::size_t p = 0;
    auto skip = [&] {
        while (p < s.size())
        {
            char c = s[p];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\0')
            {
                ++p;
                continue;
            }
            if (c == '/' && p + 1 < s.size() && s[p + 1] == '/')
            {
                while (p < s.size() && s[p] != '\n')
                    ++p;
                continue;
            }
            break;
        }
    };
    auto quoted = [&] {
        need(p < s.size() && s[p] == '"', "Expected quoted entity key/value");
        auto end = s.find('"', p + 1);
        need(end != s.npos, "Unterminated quoted entity string");
        std::string r(s.substr(p + 1, end - p - 1));
        p = end + 1;
        return r;
    };
    for (;;)
    {
        skip();
        if (p >= s.size())
            break;
        need(s[p] == '{', "Expected '{' in entity text");
        ++p;
        Entity e;
        for (;;)
        {
            skip();
            need(p < s.size(), "Unterminated entity block");
            if (s[p] == '}')
            {
                ++p;
                break;
            }
            if (s[p] == '{')
            { // brush/patch blocks are not expected in Apex entity text: skip balanced
                int depth = 0;
                do
                {
                    if (s[p] == '{')
                        ++depth;
                    else if (s[p] == '}')
                        --depth;
                    else if (s[p] == '"')
                    {
                        auto end = s.find('"', p + 1);
                        need(end != s.npos, "Unterminated string");
                        p = end;
                    }
                    ++p;
                } while (depth && p < s.size());
                if (warnings.size() < 64)
                    warnings.push_back(where + ": skipped nested block in entity " + std::to_string(out.size()));
                continue;
            }
            auto key = quoted();
            skip();
            auto value = quoted();
            e.properties.emplace_back(std::move(key), std::move(value));
        }
        out.push_back(std::move(e));
    }
    return out;
}

std::string_view prop(const Entity &e, std::string_view k)
{
    for (const auto &[a, b] : e.properties)
        if (a == k)
            return b;
    return {};
}
}

std::optional<ApexSprpLocation> locate_apex_sprp(Data game, std::uint64_t game_file_offset, std::string &error)
{
    error.clear();
    try
    {
        if (game.empty())
            return std::nullopt;
        ApexSprpLocation out;
        out.entries = u32(game, 0);
        need(out.entries <= (game.size() - 4) / 16, "Game-lump directory is larger than lump 0x23");
        const std::size_t dir_end = 4 + std::size_t(out.entries) * 16;
        std::size_t entry = 0;
        std::uint64_t lowest = ~std::uint64_t(0);
        for (std::size_t i = out.entries; i-- > 0;)
        {
            const auto at = 4 + i * 16;
            lowest = (std::min)(lowest, std::uint64_t(u32(game, at + 8)));
            if (u32(game, at) == 0x73707270u && !out.sprp_entries++)
                entry = at;
        }
        if (!out.sprp_entries)
            return std::nullopt;
        out.flags = u16(game, entry + 4);
        out.version = u16(game, entry + 6);
        const std::uint64_t off = u32(game, entry + 8), len = u32(game, entry + 12);
        const auto inside = [&](std::uint64_t at) {
            return at >= dir_end && at <= game.size() && len <= game.size() - at;
        };
        using Rule = ApexSprpLocation::Offset;
        std::uint64_t at = 0;
        if (off >= game_file_offset && inside(off - game_file_offset))
        {
            at = off - game_file_offset;
            out.rule = Rule::file;
        }
        else if (game_file_offset && inside(off))
        {
            at = off;
            out.rule = Rule::lump;
        }
        else if (inside(off - lowest + dir_end))
        {
            at = off - lowest + dir_end;
            out.rule = Rule::layout;
        }
        else
            throw std::runtime_error("Apex sprp payload lies outside game lump 0x23");
        out.offset = std::size_t(at);
        out.size = std::size_t(len);
        return out;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return std::nullopt;
    }
}

bool recover_apex_bsp_props_and_entities(Data entities_lump, Data game,
                                         std::span<const BspImportEntityPartition> provided, ObjectId first,
                                         BspPropEntityRecovery &output, std::string &error,
                                         std::uint64_t game_file_offset)
{
    error.clear();
    try
    {
        need(first > 0 && first <= max_object_id, "Invalid first recovery object ID");
        BspPropEntityRecovery next;
        next.next_id = first;
        {
            std::vector<std::uint8_t> all(entities_lump.begin(), entities_lump.end());
            all.insert(all.end(), game.begin(), game.end());
            next.source_sha256 = sha256_hex(all);
        }
        std::set<std::string> required;
        std::map<std::tuple<std::string, std::string, std::string, std::string, std::string>, std::size_t> usage;
        auto append = [&](Entity e, const std::string &partition, std::size_t ordinal) {
            need(next.next_id <= max_object_id, "Recovered entity identity limit exceeded");
            e.id = next.next_id++;
            const std::string model(prop(e, "model"));
            if (!model.empty() && model.front() != '*')
            {
                required.insert(model);
                const std::string cls(prop(e, "classname")), spawn(prop(e, "spawnclass")), solid(prop(e, "solid"));
                auto key = std::tuple{model, cls, partition, spawn, solid};
                auto [it, ins] = usage.emplace(key, next.model_usage.size());
                if (ins)
                    next.model_usage.push_back({model, cls, partition, spawn, solid, 0, {}});
                auto &row = next.model_usage[it->second];
                ++row.entities;
                if (row.source_ordinal_samples.size() < 8)
                    row.source_ordinal_samples.push_back(std::uint32_t(ordinal));
            }
            e.set_property("_resource_import_partition", partition);
            e.set_property("_resource_import_ordinal", std::to_string(ordinal));
            e.set_property("_resource_import_sha256", next.source_sha256);
            next.provenance.push_back({e.id, partition, std::uint32_t(ordinal)});
            next.entities.push_back(std::move(e));
        };

        // 1) BSP entity lump: worldspawn first. A fault costs this lump only: the partitions and props below are
        // still recovered.
        try
        {
            auto body = text(entities_lump, map_memory_budget(0), "Apex entity lump exceeds the available memory");
            auto ents = parse_entities(body, next.warnings, "entities");
            need(!ents.empty() && prop(ents.front(), "classname") == "worldspawn",
                 "Apex entity lump must start with worldspawn");
            for (std::size_t i = 1; i < ents.size(); ++i)
                need(prop(ents[i], "classname") != "worldspawn", "Apex entity lump contains a second worldspawn");
            for (std::size_t i = 0; i < ents.size(); ++i)
                append(std::move(ents[i]), "entities", i);
        }
        catch (const std::exception &e)
        {
            next.warnings.push_back(std::string("Entity lump 0x00 was not recovered: ") + e.what());
        }

        // 2) Sidecar .ent partitions in caller order. A fault costs the partition it is in.
        {
            std::set<std::string> seen;
            std::size_t total = 0;
            for (const auto &part : provided)
                try
                {
                    need(!part.partition.empty() && seen.insert(part.partition).second,
                         "Duplicate/empty Apex entity partition name");
                    total += part.bytes.size();
                    need(total <= map_memory_budget(0), "Aggregate Apex sidecar size exceeds the available memory");
                    auto body = text(part.bytes, map_memory_budget(0), "Apex sidecar exceeds the available memory");
                    entity_io::strip_sidecar_header(body);
                    auto ents = parse_entities(body, next.warnings, part.partition);
                    std::size_t ordinal = 0;
                    for (auto &e : ents)
                    {
                        if (prop(e, "classname") == "worldspawn")
                        {
                            next.warnings.push_back(part.partition + ": skipped worldspawn record in sidecar");
                            ++ordinal;
                            continue;
                        }
                        append(std::move(e), part.partition, ordinal++);
                        ++next.sidecar_entities;
                    }
                    next.partitions.push_back(part);
                }
                catch (const std::exception &e)
                {
                    next.warnings.push_back("Entity partition '" + part.partition +
                                            "' was not recovered: " + e.what());
                }
        }

        // 3) Static props from game lump 0x23. The game takes the last 'sprp' entry, reads neither its flags nor
        // its version and checks no row field against a range, so the lump size is the only bound here. A fault
        // in this stage is reported and leaves the entities above intact.
        if (!game.empty())
        {
            std::vector<std::pair<Entity, std::size_t>> staged; // prop entity, source row
            std::vector<std::string> notes;
            std::vector<std::uint8_t> kept;
            std::uint16_t version = 0;
            std::size_t rows = 0, parent_rows = 0, colliding = 0;
            std::uint32_t first_transparent = 0, first_alpha_sorted = 0;
            try
            {
                std::string fault;
                const auto located = locate_apex_sprp(game, game_file_offset, fault);
                if (!located && !fault.empty())
                    throw std::runtime_error(fault);
                if (located)
                {
                    using Rule = ApexSprpLocation::Offset;
                    version = located->version;
                    if (located->entries != 1)
                        notes.push_back("Game lump 0x23 lists " + std::to_string(located->entries) +
                                        " entries; the game reads the directory into a 16-byte buffer, so only a "
                                        "count of 1 loads in game.");
                    if (located->sprp_entries > 1)
                        notes.push_back("Game lump 0x23 has " + std::to_string(located->sprp_entries) +
                                        " sprp entries; the last one was read, as in the game.");
                    if (located->flags)
                        notes.push_back("Apex sprp entry flags are " + std::to_string(located->flags) +
                                        "; the game does not read them, so the payload was read as stored.");
                    if (located->rule == Rule::lump)
                        notes.push_back("Apex sprp fileofs is relative to the game lump although the lump sits "
                                        "inside the .bsp; the game seeks it as a .bsp offset.");
                    else if (located->rule == Rule::layout)
                        notes.push_back("Apex sprp fileofs does not point into the game lump; the payload was "
                                        "taken from the directory layout.");
                    const Data payload = game.subspan(located->offset, located->size);
                    const std::size_t models = u32(payload, 0);
                    need(models <= (payload.size() - 4) / 128 && payload.size() - 4 - models * 128 >= 12,
                         "Apex sprp model dictionary exceeds its payload");
                    std::vector<std::string> names(models);
                    for (std::size_t i = 0; i < models; ++i)
                        names[i] = model_path(payload.subspan(4 + i * 128, 128));
                    const std::size_t counts = 4 + models * 128, start = counts + 12;
                    const std::size_t count = u32(payload, counts);
                    first_transparent = u32(payload, counts + 4);
                    first_alpha_sorted = u32(payload, counts + 8);
                    need(count <= (payload.size() - start) / 64, "Apex sprp row count exceeds its payload");
                    need(count <= map_import_budget("RESOURCE_MAP_IMPORT_MAX_PROPS", ~std::size_t(0)),
                         "Apex sprp row count exceeds RESOURCE_MAP_IMPORT_MAX_PROPS");
                    if (count > bsp::static_prop_count_limit)
                        notes.push_back("Apex sprp holds " + std::to_string(count) +
                                        " rows; the game stops with \"Too many static props in map\" above " +
                                        std::to_string(bsp::static_prop_count_limit) + ".");
                    // Rows [0, firstAlphaSorted) draw opaque only, [firstAlphaSorted, firstTransparent) are also
                    // in the translucent list, [firstTransparent, count) draw in the translucent pass only.
                    const bool ordered = first_alpha_sorted <= first_transparent && first_transparent <= count;
                    if (!ordered)
                        notes.push_back("Apex sprp draw ranges are not ordered (firstAlphaSorted " +
                                        std::to_string(first_alpha_sorted) + ", firstTransparent " +
                                        std::to_string(first_transparent) + ", rows " + std::to_string(count) +
                                        "); render groups were not recorded.");
                    // Parent rows follow the prop rows: prop index -> (brush model, row offset). A later row for
                    // the same prop replaces an earlier one.
                    const std::size_t tail = start + count * 64;
                    std::unordered_map<std::uint32_t, std::pair<std::uint32_t, std::size_t>> parent_of;
                    if (payload.size() - tail >= 4)
                    {
                        const std::size_t parents = u32(payload, tail);
                        if (parents <= (payload.size() - tail - 4) / 64)
                        {
                            parent_rows = parents;
                            std::size_t stray = 0;
                            for (std::size_t i = 0; i < parents; ++i)
                            {
                                const auto r = tail + 4 + i * 64;
                                const auto child = u32(payload, r + 0x34);
                                if (child < count)
                                    parent_of[child] = {u32(payload, r + 0x30), r};
                                else
                                    ++stray;
                            }
                            if (stray)
                                notes.push_back(std::to_string(stray) +
                                                " Apex sprp parent rows name a prop past the row count and were "
                                                "ignored.");
                            if (const auto rest = payload.size() - tail - 4 - parents * 64)
                                notes.push_back(std::to_string(rest) +
                                                " bytes follow the Apex sprp parent rows and were not read.");
                        }
                        else
                            notes.push_back("Apex sprp parent count exceeds its payload; parent rows were ignored.");
                    }
                    else if (payload.size() != tail)
                        notes.push_back("Apex sprp payload ends inside the parent count; parent rows were ignored.");
                    // Entities that own a brush model ("model" "*N"): the parents of those rows.
                    std::unordered_map<std::uint32_t, ObjectId> brush_owner;
                    if (!parent_of.empty())
                        for (const auto &e : next.entities)
                        {
                            const auto model = prop(e, "model");
                            if (model.size() < 2 || model.front() != '*')
                                continue;
                            std::uint32_t n = 0;
                            const auto parsed = std::from_chars(model.data() + 1, model.data() + model.size(), n);
                            if (parsed.ec == std::errc{} && parsed.ptr == model.data() + model.size())
                                brush_owner.emplace(n, e.id);
                        }
                    std::size_t bad_model = 0, bad_transform = 0, bad_solid = 0, wide_skin = 0, bad_parent = 0,
                                orphans = 0;
                    staged.reserve(count);
                    for (std::size_t i = 0; i < count; ++i)
                    {
                        const auto row = payload.subspan(start + i * 64, 64);
                        const auto model = u16(row, 0x1C);
                        if (model >= names.size() || names[model].empty())
                        {
                            ++bad_model;
                            continue;
                        }
                        const float scale = f32(row, 0x18);
                        std::string origin, angles;
                        if (!std::isfinite(scale) || scale <= 0 || !vec3(row, 0, origin) || !vec3(row, 0x0C, angles))
                        {
                            ++bad_transform;
                            continue;
                        }
                        Entity e;
                        e.set_property("classname", "prop_static");
                        e.set_property("model", names[model]);
                        e.set_property("origin", origin);
                        e.set_property("angles", angles);
                        e.set_property("modelscale", number(scale));
                        // The runtime prop keeps the low byte of the skin.
                        const std::uint32_t skin = u16(row, 0x20);
                        wide_skin += skin >= bsp::static_prop_instance_skin_limit;
                        e.set_property("skin", std::to_string(skin % bsp::static_prop_instance_skin_limit));
                        // The loader keeps solid 0, 1, 2, 6, 7 and 8 and turns every other value into 0.
                        std::uint8_t solid = row[0x1E];
                        if (!bsp::static_prop_solid_loaded(solid))
                        {
                            ++bad_solid;
                            solid = 0;
                        }
                        e.set_property("solid", std::to_string(solid));
                        e.set_property("staticpropflags", std::to_string(row[0x1F]));
                        // A distance <= 0 selects the automatic fade; an infinite one (it ships) never fades.
                        if (const float fade = f32(row, 0x24); fade > 0)
                            e.set_property("fademaxdist", number(fade));
                        if (row[0x34] != 255 || row[0x35] != 255 || row[0x36] != 255)
                            e.set_property("rendercolor", std::to_string(row[0x34]) + " " + std::to_string(row[0x35]) +
                                                              " " + std::to_string(row[0x36]));
                        if (row[0x37] != 255)
                            e.set_property("renderamt", std::to_string(row[0x37]));
                        if (u32(row, 0x28) || u32(row, 0x2C) || u32(row, 0x30))
                            if (std::string lighting; vec3(row, 0x28, lighting))
                                e.set_property("lightingorigin_position", lighting);
                        e.set_property("_resource_source_sprp_envcubemap", std::to_string(std::int16_t(u16(row, 0x22))));
                        // +3C: contents bits the map compiler removed from this prop's collision leaf.
                        if (const auto removed = u32(row, 0x3C))
                            e.set_property(std::string(bsp::static_prop_key_contents_remove), std::to_string(removed));
                        // +38: not read by the game and 0 on most maps; its meaning is not established, so the
                        // value is kept under the offset.
                        if (const auto word = u32(row, 0x38))
                            e.set_property("_resource_source_sprp_field_38", std::to_string(word));
                        if (const unsigned group = unsigned(i >= first_alpha_sorted) + unsigned(i >= first_transparent);
                            ordered && group)
                            e.set_property(std::string(bsp::static_prop_key_render_group), std::to_string(group));
                        if (auto it = parent_of.find(std::uint32_t(i)); it != parent_of.end())
                        {
                            // localTransform: the prop's 3x4 transform in the brush entity's space, row-major,
                            // scale included. The row above keeps the world-space placement.
                            std::string matrix;
                            bool finite = true;
                            for (unsigned k = 0; k < 12 && finite; ++k)
                            {
                                const float f = f32(payload, it->second.second + k * 4);
                                finite = std::isfinite(f);
                                if (finite)
                                    matrix += (k ? " " : "") + number(f);
                            }
                            if (!finite)
                                ++bad_parent;
                            else
                            {
                                e.set_property(std::string(bsp::static_prop_key_parent_model),
                                               std::to_string(it->second.first));
                                e.set_property(std::string(bsp::static_prop_key_parent_transform), matrix);
                                if (auto owner = brush_owner.find(it->second.first); owner != brush_owner.end())
                                    e.set_property(std::string(bsp::static_prop_key_parent_entity),
                                                   std::to_string(owner->second));
                                else
                                    ++orphans;
                            }
                        }
                        e.set_property("_resource_source_sprp_row", hex(row));
                        e.set_property("_resource_source_sprp_model_index", std::to_string(model));
                        e.set_property("_resource_source_sprp_file_offset",
                                       std::to_string(located->offset + start + i * 64));
                        colliding += solid != 0;
                        staged.emplace_back(std::move(e), i);
                    }
                    if (bad_model)
                        notes.push_back("Skipped " + std::to_string(bad_model) +
                                        " Apex static props whose model index has no usable dictionary name.");
                    if (bad_transform)
                        notes.push_back("Skipped " + std::to_string(bad_transform) +
                                        " Apex static props with a non-finite placement or a scale that is not "
                                        "positive.");
                    if (bad_solid)
                        notes.push_back(std::to_string(bad_solid) +
                                        " Apex static props store a solid value the game loads as 0; imported as "
                                        "not solid.");
                    if (wide_skin)
                        notes.push_back(std::to_string(wide_skin) +
                                        " Apex static props store a skin above 255; the game keeps the low byte, "
                                        "which was imported.");
                    if (bad_parent)
                        notes.push_back(std::to_string(bad_parent) +
                                        " Apex static-prop parent rows hold a non-finite transform and were "
                                        "ignored.");
                    if (orphans)
                        notes.push_back(std::to_string(orphans) +
                                        " parented Apex static props name a brush model no entity owns; the "
                                        "model index and transform were kept.");
                    kept.assign(payload.begin(), payload.end());
                    rows = count;
                }
            }
            catch (const std::exception &fault)
            {
                staged.clear();
                kept.clear();
                rows = parent_rows = colliding = 0;
                first_transparent = first_alpha_sorted = 0;
                notes.push_back(std::string("Static props were not recovered: ") + fault.what());
            }
            for (auto &note : notes)
                next.warnings.push_back(std::move(note));
            next.sprp_payload = std::move(kept);
            next.sprp_rows = rows;
            next.parent_records = parent_rows;
            next.colliding_props = colliding;
            next.raw_first_transparent = first_transparent;
            next.raw_first_alpha_sorted = first_alpha_sorted;
            const std::string partition = "sprp" + std::to_string(version);
            for (auto &[entity, row] : staged)
            {
                append(std::move(entity), partition, row);
                ++next.static_props;
            }
        }
        next.required_model_paths.assign(required.begin(), required.end());
        next.warnings.push_back(
            "Recovered Apex entities, sidecar partitions and static props (contents masks, draw ranges and "
            "brush-model parents included); RMDL assets, collision, visibility and scripts are not converted.");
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

#pragma once
#include "formats/map_document.hpp"
#include "formats/map_entity_io_schema.hpp"
#include "foundation/map_entity_io_descriptor.hpp"
#include "formats/rb_triggers_io.hpp"
#include "formats/map_entity_io.hpp"
#include "formats/map_scripts.hpp"
#include <algorithm>
#include <array>
#include <set>
#include <utility>
#include <vector>

namespace rsr::map
{
bool rb_is_output_s3(std::string_view classname, std::string_view key);
bool rb_is_world_class_s3(std::string_view classname);
struct S3EntityClass;
const S3EntityClass *rb_find_entity_s3(std::string_view classname);
}
namespace rsr::map::entity_output
{
// RUT's audio_output_key convention applies across entity classes. S3 registers
// OnUser1, OnStartTouchAll and OnTrigger.
// The name alone does not establish whether a given class handles the event.
inline bool event_key(std::string_view key, std::string_view classname = {})
{
    if (key.size() < 3 || key.size() > 128)
        return false;
    // Outputs not named On*: the class's own datamap decides when the class is in the schema.
    if (!key.starts_with("On"))
        return !classname.empty() && rb_find_entity_s3(classname) ? rb_is_output_s3(classname, key)
                                                                  : entity_io::native_output(key);
    for (unsigned char c : key)
        if (!(c >= 'A' && c <= 'Z') && !(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9') && c != '_')
            return false;
    return true;
}

// The game scans to quote/NUL, copying backslashes
// and control bytes literally. Keep RUT's single-line document contract.
inline bool token(std::string_view s)
{
    return s.size() <= 2047 && s.find_first_of("\"\r\n\0", 0, 4) == s.npos;
}

// Runtime validators consume the body after removal of headers and final NUL.
// Only the classic project reader uses backslash escapes (map_document.cpp).
inline bool parse_body(std::string_view bytes, Document &out, std::string &error)
{
    if (bytes.find('\\') == bytes.npos)
        return parse(bytes, out, error);
    std::string escaped;
    escaped.reserve(bytes.size());
    for (char c : bytes)
    {
        if (c == '\\')
            escaped += '\\';
        escaped += c;
    }
    return parse(escaped, out, error);
}

// S3 reads the 01 descriptor, '*' main body and named
// ENTITIES%d num_models=%d companions. Their names are %s_%s.ent.
// Order follows RUT's existing profile. Class routing is compiler policy,
// not specified by the loader. Prefer Apex recovery provenance when present.
inline constexpr std::array<std::string_view, 6> names{"env", "fx", "script", "snd", "spawn", "entities"};
inline constexpr char override_key[] = "_resource_entity_partition";
inline std::string declared_partition(const Entity &entity)
{
    auto choice = entity.property(override_key);
    return choice.empty() ? entity.property("_resource_import_partition") : choice;
}
// warnings == nullptr: any unwritable entity or key fails the call (exact re-emission callers).
// warnings != nullptr: an unwritable key is left out and an entity without a classname is not written, each
// with a warning naming the entity; only the lump-size field width still fails.
// The editor authors an on-demand spawner as classname "spawner" + "spawnclass". The game has no such keys: its map
// loader takes a block whose first key is the class to spawn plus "spawner" "1", gives the spawner itself only
// script_name/team keys, and applies every other key to what it spawns. Scripts therefore find it by script_name.
inline bool authored_spawner(const Entity &e) { return e.property("classname") == "spawner"; }
inline std::string spawner_lookup(const Entity &e)
{
    const auto name = e.property("script_name");
    return name.empty() ? e.property("targetname") : name;
}
inline Entity native_spawner(const Entity &authored)
{
    Entity out;
    out.id = authored.id;
    out.properties = {{"classname", authored.property("spawnclass")}, {"spawner", "1"}};
    if (const auto name = spawner_lookup(authored); !name.empty())
        out.properties.emplace_back("script_name", name);
    for (const auto &[key, value] : authored.properties)
        if (key != "classname" && key != "spawnclass" && key != "spawner" && key != "script_name")
            out.properties.emplace_back(key, value);
    return out;
}
// A label lives in the generated client script; the game has no use for its marker unless something names it.
inline bool script_label_only(const Entity &entity)
{
    return !entity.property(map_scripts::world_rui_face_key).empty() && entity.property("targetname").empty() &&
           entity.property("script_name").empty();
}
inline bool append(const Entity &entity, const std::string &classname, int fallback, std::array<std::string, 6> &groups,
                   std::size_t &total, std::string &error,
                   std::vector<std::pair<ObjectId, std::string>> *warnings = nullptr)
{
    auto reject = [&](const char *reason) {
        error = "BSP entity " + std::to_string(entity.id) + ": " + reason;
        return false;
    };
    // Lenient mode: report and continue (returns true); strict mode: reject (returns false).
    auto tolerate = [&](std::string text) {
        if (!warnings)
            return false;
        warnings->emplace_back(entity.id, std::move(text));
        return true;
    };
    if (script_label_only(entity))
        return true;
    if (classname.empty())
    {
        if (tolerate("This object has no type (classname), so it was not written to the map's entity list. Fix: "
                     "select it and set its type, or delete it."))
            return true;
        return reject("Missing classname");
    }
    // Undeclared classes arrive routed by entity_io::partition (entity-partitions.json); no route = main lump.
    std::size_t target = fallback < 0 ? names.size() - 1 : std::size_t(fallback);
    const auto source = declared_partition(entity);
    if (!source.empty())
    {
        auto it = std::find(names.begin(), names.end(), source);
        if (it == names.end())
        {
            if (!tolerate("This object names an entity file (" + source +
                          ") the game does not have; it was written to its usual file instead."))
                return reject("Unknown entity partition");
        }
        else
            target = std::size_t(it - names.begin());
        if (rb_is_world_class_s3(classname) && target != 5)
        {
            if (!tolerate("The world object (worldspawn) can only live in the main entity list; it was written "
                          "there."))
                return reject("Worldspawn requires the main lump");
            target = 5;
        }
    }
    // The only size bound with a format basis: a BSP lump's length field is 32-bit.
    constexpr std::size_t budget = 0xffffffffu;
    if (budget - total < 4)
        return reject("Entity text exceeds the 4 GiB BSP lump size field");
    total += 4;
    auto &body = groups[target];
    body += "{\n";
    std::set<std::string_view> seen;
    for (const auto &[key, value] : entity.properties)
    {
        if (key == override_key || key == entity_io::order_key || key == "_resource_import_partition" ||
            key == "_resource_import_ordinal" || key == "_resource_import_sha256")
            continue;
        // Soundscape definitions are editor-only worldspawn keys; scripts carry them.
        if (rb_is_world_class_s3(classname) && key.starts_with("_resource_audio_soundscape_"))
            continue;
        // Quotes, line breaks and NUL end a token in the quoted entity text format, so such a key cannot be
        // written; in lenient mode it is left out with a warning and the rest of the entity is kept.
        if (key.empty() || !token(key) || !token(value))
        {
            if (tolerate("Setting \"" + key.substr(0, 64) +
                         "\" was left out: keys and values must be one line, without quotes, up to 2047 bytes."))
                continue;
            return reject("Expected a nonempty key and single-line tokens up to 2047 bytes without quotes or NUL");
        }
        if (event_key(key, classname) && !entity_io::exportable(value))
        {
            if (tolerate("Output \"" + key + "\" was left out: its connection is not in a form the game reads."))
                continue;
            return reject("Unsupported entity output connection");
        }
        if (!seen.insert(key).second && (rb_is_world_class_s3(classname) ||
                                         (!event_key(key, classname) && !rb_triggers::repeatable(classname, key) &&
                                          !rb_is_output_s3(classname, key))))
        {
            if (tolerate("Setting \"" + key + "\" appears more than once; the first value was kept."))
                continue;
            return reject("Duplicate scalar key");
        }
        const auto size = key.size() + value.size() + 6;
        if (size > budget - total)
            return reject("Entity text exceeds the 4 GiB BSP lump size field");
        total += size;
        body += '"';
        body += key;
        body += "\" \"";
        body += value;
        body += "\"\n";
    }
    body += "}\n";
    return true;
}
}

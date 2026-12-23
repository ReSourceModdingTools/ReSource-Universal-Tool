// Original native two-endpoint zipline authoring and safe regeneration.
#include "formats/map_entity_output.hpp"
#include "modules/ReBuild/map_zipline.hpp"
#include "modules/ReBuild/map_entity_partition_header.hpp"
#include "formats/rb_ai_navigation.hpp"
#include "map_zipline_gameplay_keys.hpp"
#include "map_spawn_tower.hpp"
#include "formats/map_trigger_compile.hpp"
#include <string_view>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
namespace rsr::map
{
namespace
{
using Fields = std::map<std::string, std::string>;
// A literal costs nothing while the check passes; a string is read only after the check has filled it.
void need(bool pass, const char *why)
{
    if (!pass)
        throw std::runtime_error(std::string(why));
}
void need(bool pass, const std::string &why)
{
    if (!pass)
        throw std::runtime_error(std::string(why));
}
std::string lower(std::string s)
{
    for (auto &c : s)
        if (c >= 'A' && c <= 'Z')
            c = char(c + 32);
    return s;
}
bool native_class(const Entity &e)
{
    const auto name = lower(e.property("classname"));
    return name == "zipline" || name == "zipline_end";
}
std::string number(double v)
{
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::setprecision(17) << v;
    return s.str();
}
std::string point(Vec3 p)
{
    return number(p.x) + " " + number(p.y) + " " + number(p.z);
}
Vec3 vector(std::string_view text)
{
    std::istringstream in{std::string(text)};
    in.imbue(std::locale::classic());
    Vec3 p;
    std::string tail;
    need(bool(in >> p.x >> p.y >> p.z) && !(in >> tail), "Endpoint position must have exactly three finite components");
    for (auto v : {p.x, p.y, p.z})
        need(std::isfinite(v) && std::isfinite(static_cast<float>(v)), "Endpoint coordinate must fit finite float32");
    return p;
}
double real(std::string_view text)
{
    double value{};
    auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    need(parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size() && std::isfinite(value),
         "Invalid finite zipline number");
    return value;
}
std::uint64_t unsigned_number(std::string_view text, unsigned base)
{
    need(!text.empty() && text.size() <= 20, "Invalid numeric identity width");
    if (base == 16 && (text.starts_with("0x") || text.starts_with("0X")))
        text.remove_prefix(2);
    need(!text.empty() && (base != 16 || text.size() <= 16), "Invalid64-bit link GUID width");
    std::uint64_t n{};
    auto parsed = std::from_chars(text.data(), text.data() + text.size(), n, base);
    need(parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size(), "Invalid numeric entity/link identity");
    return n;
}
std::string hex(std::uint64_t n)
{
    std::ostringstream s;
    s << std::hex << std::setfill('0') << std::setw(16) << n;
    return s.str();
}
Fields fields(const Entity &e)
{
    need(e.properties.size() <= 65536, "Excessive zipline property count");
    Fields out;
    for (const auto &[key, value] : e.properties)
        need(out.emplace(key, value).second || entity_output::event_key(key), "Duplicate zipline property");
    return out;
}
std::string text(const Fields &f, const char *key)
{
    auto i = f.find(key);
    need(i != f.end(), std::string("Missing zipline field: ") + key);
    return i->second;
}
bool flag(const Fields &f, const char *key)
{
    auto value = text(f, key);
    const auto n = real(value);
    need(std::floor(n) == n && n >= INT32_MIN && n <= INT32_MAX, std::string("Invalid integer zipline flag: ") + key);
    return n != 0;
}
#include "map_zipline_gameplay_path.inl"
void allowed(const Fields &f, bool start, bool author)
{
    static const auto starts = gameplay_keys::catalog("zipline"), ends = gameplay_keys::catalog("zipline_end");
    const auto &keys = start ? starts : ends;
    for (const auto &[key, value] : f)
    {
        if (key == "classname" || (start && key == "link_to_guid_0"))
            continue;
        if (author &&
            (key == "resource_zipline_schema" || key == "resource_zipline_role" || key == "resource_zipline_partner"))
            continue;
        if (start && key.starts_with(author ? bendPrefix : restPrefix))
            continue;
        need(!key.empty() && key.size() <= 4096 && value.size() <= 4096 && key.find_first_of("\r\n\"") == key.npos &&
                 value.find_first_of("\r\n\"") == value.npos,
             "Malformed zipline field: " + key);
        if (key == "ZiplineBreakableBasePosition")
            vector(value);
        if (key == "ZiplineFadeDistance")
            need(unsigned_number(value, 10) <= 2147483647, "Invalid zipline fade distance");
        if (key == "DetachEndOnUse" || key == "DetachEndOnSpawn" || key == "ZiplineBreakable" ||
            key == "ZiplinePushOffInDirectionX")
            flag(f, key.c_str());
    }
}
ZiplineDraft draft(const Entity &start, const Entity &end, bool author)
{
    auto a = fields(start), b = fields(end);
    allowed(a, true, author);
    allowed(b, false, author);
    need(text(a, "classname") == "zipline" && text(b, "classname") == "zipline_end", "Zipline endpoint class mismatch");
    need(start.brushes.empty() && end.brushes.empty(), "Zipline endpoints cannot contain brush geometry");
    const auto material = text(a, "Material");
    need(!material.empty() && material.front() != '/' && material.find("..") == material.npos &&
             material.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_./- ") ==
                 material.npos,
         "Use a relative cable material path");
    ZiplineDraft out;
    out.material = material;
    out.start = vector(text(a, "origin"));
    out.end = vector(text(b, "origin"));
    read_path(a, out, author);
    out.width = real(text(a, "Width"));
    out.speed_scale = real(text(a, "ZiplineSpeedScale"));
    out.length_scale = real(text(a, "ZiplineLengthScale"));
    const auto detach = unsigned_number(text(a, "ZiplineAutoDetachDistance"), 10);
    const auto endDetach = unsigned_number(text(b, "ZiplineAutoDetachDistance"), 10);
    need(detach <= UINT32_MAX && endDetach >= 1 && endDetach <= UINT32_MAX,
         "Zipline endpoint detach settings exceed bounds");
    if (endDetach != detach)
        out.end_detach_distance = std::uint32_t(endDetach);
    out.detach_distance = std::uint32_t(detach);
    out.vertical = flag(a, "ZiplineVertical");
    out.preserve_velocity = flag(a, "ZiplinePreserveVelocity");
    out.drop_to_bottom = flag(a, "ZiplineDropToBottom");
    out.push_off_direction_x = flag(a, "ZiplinePushOffInDirectionX");
    std::string why;
    need(validate_zipline_draft(out, why), why);
    need(unsigned_number(text(a, "link_guid"), 16) != 0 && unsigned_number(text(b, "link_guid"), 16) != 0 &&
             unsigned_number(text(a, "link_to_guid_0"), 16) == unsigned_number(text(b, "link_guid"), 16),
         "Zipline link does not resolve its paired endpoint");
    return out;
}
std::set<std::uint64_t> all_links(const Document &document, bool definitions_unique = true)
{
    std::set<std::uint64_t> used, definitions;
    for (const auto &e : document.entities)
        for (const auto &[key, value] : e.properties)
        {
            auto canonical = lower(key);
            // An empty link key is an unset optional link (as the GUID lookups below treat it), not an identity.
            if ((canonical == "link_guid" || canonical.starts_with("link_to_guid_")) && !value.empty())
            {
                auto n = unsigned_number(value, 16);
                used.insert(n);
                if (definitions_unique && canonical == "link_guid")
                    need(definitions.insert(n).second,
                         "Duplicate numeric link_guid definitions make native entity links ambiguous");
            }
        }
    return used;
}
std::uint64_t fresh_guid(ObjectId id, std::set<std::uint64_t> &used)
{
    for (std::uint64_t attempt = 0;; ++attempt)
    {
        const auto seed = "resource-zipline-v1:" + std::to_string(id) + ":" + std::to_string(attempt);
        std::uint64_t value = 14695981039346656037ull;
        for (unsigned char c : seed)
        {
            value ^= c;
            value *= 1099511628211ull;
        }
        if (value && used.insert(value).second)
            return value;
    }
}
void parameters(Entity &a, Entity &b, const ZiplineDraft &d)
{
    std::erase_if(a.properties, [](const auto &row) { return row.first.starts_with(bendPrefix); });
    for (std::size_t i = 0; i < d.bends.size(); ++i)
        a.set_property(indexed(bendPrefix, i), point(d.bends[i]));
    a.set_property("origin", point(d.start));
    b.set_property("origin", point(d.end));
    if (!d.material.empty())
        a.set_property("Material", d.material);
    else if (a.property("Material").empty())
        a.set_property("Material", "cable/zipline.vmt");
    a.set_property("Width", number(d.width));
    a.set_property("ZiplineSpeedScale", number(d.speed_scale));
    a.set_property("ZiplineLengthScale", number(d.length_scale));
    a.set_property("ZiplineAutoDetachDistance", std::to_string(d.detach_distance));
    b.set_property("ZiplineAutoDetachDistance",
                   std::to_string(d.end_detach_distance ? d.end_detach_distance : d.detach_distance));
    a.set_property("ZiplineVertical", d.vertical ? "1" : "0");
    a.set_property("ZiplinePreserveVelocity", d.preserve_velocity ? "1" : "0");
    a.set_property("ZiplineDropToBottom", d.drop_to_bottom ? "1" : "0");
    a.set_property("ZiplinePushOffInDirectionX", d.push_off_direction_x ? "1" : "0");
}
}
std::vector<Vec3> zipline_path(const ZiplineDraft &d)
{
    return hangs(d) ? hanging_path(d) : authored_path(d);
}
bool validate_zipline_draft(const ZiplineDraft &d, std::string &error)
{
    try
    {
        check_path(d);
        need(d.material.empty() ||
                 (d.material.front() != '/' && d.material.find("..") == d.material.npos &&
                  d.material.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_./- ") ==
                      d.material.npos),
             "Use a relative cable material path");
        for (auto p : {d.start, d.end})
            for (double v : {p.x, p.y, p.z})
                need(std::isfinite(v) && std::isfinite(static_cast<float>(v)),
                     "Zipline coordinates must fit finite float32");
        auto a = Vec3{float(d.start.x), float(d.start.y), float(d.start.z)},
             b = Vec3{float(d.end.x), float(d.end.y), float(d.end.z)};
        const auto distance = length(b - a);
        need(std::isfinite(distance) && distance > 0, "Zipline endpoints must remain distinct after float32 encoding");
        need(std::isfinite(d.width) && d.width > 0 && std::isfinite(float(d.width)) && std::isfinite(d.speed_scale) &&
                 d.speed_scale > 0 && std::isfinite(float(d.speed_scale)) && std::isfinite(d.length_scale) &&
                 d.length_scale > 0 && std::isfinite(float(d.length_scale)),
             "Zipline width, speed and length scale must be positive finite float32");
        need(d.detach_distance >= 1, "Zipline detach distance must be positive");
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool zipline_pair_entity(const Entity &e)
{
    return native_class(e) || spawn_presets::tower_cable(e);
}
bool zipline_link_value(std::string_view text, std::uint64_t &out)
{
    try
    {
        out = unsigned_number(text, 16);
        return true;
    }
    catch (const std::exception &)
    {
        return false;
    }
}
bool inspect_zipline_pairs(const Document &document, std::vector<ZiplinePair> &output, std::string &error)
{
    try
    {
        need(bsp::validate_trigger_staging(document, error), error);
        (void)all_links(document);
        const auto towers = spawn_presets::check_cables(document);
        std::map<ObjectId, const Entity *> entities;
        for (const auto &e : document.entities)
            need(e.id && entities.emplace(e.id, &e).second, "Invalid or duplicate persistent entity ID");
        std::set<ObjectId> visited;
        std::vector<ZiplinePair> next;
        for (const auto &e : document.entities)
        {
            if (!native_class(e) || spawn_presets::tower_cable(e))
                continue;
            try
            {
                need(e.property("resource_zipline_schema") == "1",
                     "Unowned/complex native ziplines require an explicit supported import route");
                if (e.property("resource_zipline_role") == "end")
                    continue;
                need(e.property("resource_zipline_role") == "start", "Unknown zipline endpoint role");
                const auto id = unsigned_number(e.property("resource_zipline_partner"), 10);
                auto found = entities.find(id);
                need(found != entities.end() && found->second->property("resource_zipline_schema") == "1" &&
                         found->second->property("resource_zipline_role") == "end" &&
                         unsigned_number(found->second->property("resource_zipline_partner"), 10) == e.id,
                     "Zipline endpoint is missing or not reciprocally paired");
                need(visited.insert(e.id).second && visited.insert(id).second,
                     "Zipline endpoints are reused by another pair");
                next.push_back({e.id, id, draft(e, *found->second, true)});
            }
            catch (const std::exception &ex)
            {
                throw std::runtime_error("zipline entity " + std::to_string(e.id) + ": " + ex.what());
            }
        }
        for (const auto &e : document.entities)
            if (native_class(e) && !spawn_presets::tower_cable(e))
                need(visited.contains(e.id),
                     "zipline entity " + std::to_string(e.id) + ": orphan endpoint is not compiled");
        // Assembly cables (check_cables resolved every start to one end above): returned as pairs so the cable
        // draws; their payload stays the assembly's, so the draft carries only the endpoints and material.
        if (towers)
        {
            std::map<std::uint64_t, const Entity *> ends;
            for (const auto &e : document.entities)
                if (spawn_presets::tower_cable(e) && e.property("link_to_guid_0").empty())
                    ends.emplace(unsigned_number(e.property("link_guid"), 16), &e);
            for (const auto &e : document.entities)
                if (spawn_presets::tower_cable(e) && !e.property("link_to_guid_0").empty())
                    if (auto end = ends.find(unsigned_number(e.property("link_to_guid_0"), 16)); end != ends.end())
                    {
                        ZiplineDraft d;
                        d.start = e.origin();
                        d.end = end->second->origin();
                        d.material = e.property("Material");
                        next.push_back({e.id, end->second->id, std::move(d)});
                    }
        }
        output = std::move(next);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool place_zipline(Editor &editor, const ZiplineDraft &input, ObjectId &start_out, ObjectId &end_out,
                   std::string &error)
{
    try
    {
        need(validate_zipline_draft(input, error), error);
        const auto &source = editor.document();
        need(bsp::validate_trigger_staging(source, error), error);
        std::vector<ZiplinePair> existing;
        need(inspect_zipline_pairs(source, existing, error), error);
        auto id = source.next_id;
        need(id && id <= max_object_id - 1, "Zipline placement needs two persistent object IDs");
        auto used = all_links(source);
        auto start_guid = fresh_guid(id, used), end_guid = fresh_guid(id + 1, used);
        Entity a, b;
        a.id = id;
        b.id = id + 1;
        a.set_property("classname", "zipline");
        b.set_property("classname", "zipline_end");
        a.set_property("link_guid", hex(start_guid));
        b.set_property("link_guid", hex(end_guid));
        a.set_property("link_to_guid_0", hex(end_guid));
        for (auto *e : {&a, &b})
            e->set_property("resource_zipline_schema", "1");
        a.set_property("resource_zipline_role", "start");
        b.set_property("resource_zipline_role", "end");
        a.set_property("resource_zipline_partner", std::to_string(b.id));
        b.set_property("resource_zipline_partner", std::to_string(a.id));
        parameters(a, b, input);
        Document next = source;
        next.entities.push_back(std::move(a));
        next.entities.push_back(std::move(b));
        next.next_id = id + 2;
        need(bsp::validate_trigger_staging(next, error), error);
        need(editor.apply_document(std::move(next), error), error);
        start_out = id;
        end_out = id + 1;
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool edit_zipline(Editor &editor, ObjectId start_id, const ZiplineDraft &input, std::string &error)
{
    try
    {
        need(validate_zipline_draft(input, error), error);
        const auto &source = editor.document();
        need(bsp::validate_trigger_staging(source, error), error);
        std::vector<ZiplinePair> pairs;
        need(inspect_zipline_pairs(source, pairs, error), error);
        auto found = std::find_if(pairs.begin(), pairs.end(), [&](const auto &pair) { return pair.start == start_id; });
        need(found != pairs.end(), "Choose an owned zipline start endpoint to edit");
        for (const auto &e : source.entities)
            need(e.id != found->start || !spawn_presets::tower_cable(e),
                 "This cable belongs to a multi-part assembly; move the assembly instead");
        Document next = source;
        auto a = std::find_if(next.entities.begin(), next.entities.end(),
                              [&](const auto &e) { return e.id == found->start; }),
             b = std::find_if(next.entities.begin(), next.entities.end(),
                              [&](const auto &e) { return e.id == found->end; });
        parameters(*a, *b, input);
        need(editor.apply_document(std::move(next), error), error);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
namespace
{
using Warnings = std::vector<std::pair<ObjectId, std::string>>;
void warn(Warnings &warnings, ObjectId id, const std::string &message)
{
    warnings.emplace_back(id, "zipline entity " + std::to_string(id) + ": " + message);
}
// Build-path form of the runtime check: every per-entity problem is reported and the entity is kept as authored.
// Only staging-memory admission stays fatal.
void lenient_runtime_check(const Document &runtime, Warnings &warnings)
{
    std::string why;
    need(bsp::validate_trigger_staging(runtime, why), why);
    std::map<std::uint64_t, const Entity *> by_guid;
    for (const auto &e : runtime.entities)
        for (const auto &[key, value] : e.properties)
        {
            const auto canonical = lower(key);
            if (canonical != "link_guid" && !canonical.starts_with("link_to_guid_"))
                continue;
            std::uint64_t n{};
            if (!zipline_link_value(value, n))
            {
                if (native_class(e) || spawn_presets::tower_cable(e))
                    warn(warnings, e.id, key + " \"" + value + "\" is not hexadecimal; kept as authored");
                continue;
            }
            if (canonical == "link_guid")
                if (auto [at, fresh] = by_guid.emplace(n, &e); !fresh && (native_class(e) || native_class(*at->second)))
                    warn(warnings, e.id,
                         "link_guid duplicates the one on entity " + std::to_string(at->second->id) +
                             "; links to it are ambiguous in game");
        }
    try
    {
        (void)spawn_presets::check_cables(runtime);
    }
    catch (const std::exception &ex)
    {
        warnings.emplace_back(ObjectId{}, std::string("zipline tower cables: ") + ex.what() + "; kept as authored");
    }
    std::set<const Entity *> used;
    for (const auto &e : runtime.entities)
        if (lower(e.property("classname")) == "zipline" && !spawn_presets::tower_cable(e))
            try
            {
                std::uint64_t link{};
                need(zipline_link_value(e.property("link_to_guid_0"), link), "link_to_guid_0 is missing or invalid");
                auto target = by_guid.find(link);
                need(target != by_guid.end(), "Zipline endpoint GUID is unresolved");
                const bool shared = !used.insert(&e).second || !used.insert(target->second).second;
                need(!shared, "Zipline endpoint is shared or forms a chain");
                const auto bends = draft(e, *target->second, false).bends.size();
                if (bends > zipline_interior_points)
                    warn(warnings, e.id,
                         std::to_string(bends + 2) + " rest points exceed the " +
                             std::to_string(zipline_rest_points) +
                             " a zipline holds in game; the game drops this path and hangs the cable by its length scale");
            }
            catch (const std::exception &ex)
            {
                warn(warnings, e.id, std::string(ex.what()) + "; kept as authored");
            }
    for (const auto &e : runtime.entities)
        if (native_class(e) && !spawn_presets::tower_cable(e) && !used.contains(&e))
            warn(warnings, e.id, "endpoint is not linked from any zipline start; kept as authored");
}
void rest_points(Entity &entity, const ZiplineDraft &d)
{
    const auto path = zipline_path(d);
    for (std::size_t i = 0; i < path.size(); ++i)
        entity.set_property(indexed(restPrefix, i), point(path[i]));
}
// Build-path form of prepare_zipline_runtime: pairs that resolve get regenerated rest points, every other
// endpoint is kept as authored with a warning.
Document lenient_prepare(const Document &source, Warnings &warnings)
{
    std::string why;
    need(bsp::validate_trigger_staging(source, why), why);
    std::map<ObjectId, const Entity *> entities;
    for (const auto &e : source.entities)
        if (!entities.emplace(e.id, &e).second && native_class(e))
            warn(warnings, e.id, "persistent entity ID is duplicated; pairing uses the first entity with this ID");
    std::map<ObjectId, ZiplineDraft> drafts;
    std::set<ObjectId> paired, reported;
    for (const auto &e : source.entities)
    {
        if (!native_class(e) || spawn_presets::tower_cable(e) || e.property("resource_zipline_schema") != "1" ||
            e.property("resource_zipline_role") == "end")
            continue;
        try
        {
            need(e.property("resource_zipline_role") == "start", "Unknown zipline endpoint role");
            const auto id = unsigned_number(e.property("resource_zipline_partner"), 10);
            auto found = entities.find(id);
            need(found != entities.end() && found->second->property("resource_zipline_schema") == "1" &&
                     found->second->property("resource_zipline_role") == "end" &&
                     unsigned_number(found->second->property("resource_zipline_partner"), 10) == e.id,
                 "Zipline endpoint is missing or not reciprocally paired");
            need(!paired.contains(e.id) && !paired.contains(id), "Zipline endpoints are reused by another pair");
            auto d = draft(e, *found->second, true);
            paired.insert(e.id);
            paired.insert(id);
            drafts.emplace(e.id, std::move(d));
        }
        catch (const std::exception &ex)
        {
            reported.insert(e.id);
            try
            {
                // The partner shares this warning, so it is not reported again as an orphan.
                reported.insert(ObjectId(unsigned_number(e.property("resource_zipline_partner"), 10)));
            }
            catch (const std::exception &)
            {
            }
            warn(warnings, e.id, std::string(ex.what()) + "; kept as authored without regenerated rest points");
        }
    }
    Document next = source;
    for (auto &entity : next.entities)
        if (native_class(entity) && !spawn_presets::tower_cable(entity))
        {
            const bool authored = entity.property("resource_zipline_schema") == "1";
            if (authored && !paired.contains(entity.id) && !reported.contains(entity.id))
            {
                reported.insert(entity.id);
                warn(warnings, entity.id, "orphan endpoint without a reciprocal partner; kept as authored");
            }
            std::erase_if(entity.properties, [](const auto &row) { return row.first.starts_with("resource_zipline_"); });
            if (auto d = drafts.find(entity.id); d != drafts.end() && entity.property("classname") == "zipline")
            {
                if (d->second.bends.size() > zipline_interior_points)
                    warn(warnings, entity.id,
                         std::to_string(d->second.bends.size() + 2) + " points were sampled down to the " +
                             std::to_string(zipline_rest_points) + " a zipline holds in game");
                rest_points(entity, d->second);
            }
        }
    Warnings runtime;
    lenient_runtime_check(next, runtime);
    for (auto &row : runtime)
        if (!reported.contains(row.first))
            warnings.push_back(std::move(row));
    return next;
}
}
bool prepare_zipline_runtime(const Document &source, Document &output, std::string &error,
                             std::vector<std::pair<ObjectId, std::string>> *warnings)
{
    try
    {
        if (warnings)
        {
            output = lenient_prepare(source, *warnings);
            error.clear();
            return true;
        }
        std::vector<ZiplinePair> pairs;
        need(inspect_zipline_pairs(source, pairs, error), error);
        Document next = source;
        for (auto &entity : next.entities)
            if (native_class(entity) && !spawn_presets::tower_cable(entity))
            {
                std::erase_if(entity.properties,
                              [](const auto &row) { return row.first.starts_with("resource_zipline_"); });
                if (entity.property("classname") == "zipline")
                {
                    auto pair =
                        std::find_if(pairs.begin(), pairs.end(), [&](const auto &p) { return p.start == entity.id; });
                    need(pair != pairs.end(), "Zipline authoring identity disappeared");
                    rest_points(entity, pair->draft);
                }
            }
        need(validate_runtime_ziplines(next, error), error);
        output = std::move(next);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool validate_runtime_ziplines(const Document &runtime, std::string &error,
                               std::vector<std::pair<ObjectId, std::string>> *warnings)
{
    try
    {
        if (warnings)
        {
            lenient_runtime_check(runtime, *warnings);
            error.clear();
            return true;
        }
        if (std::none_of(runtime.entities.begin(), runtime.entities.end(),
                         [](const auto &e) { return native_class(e); }))
        {
            error.clear();
            return true;
        }
        need(bsp::validate_trigger_staging(runtime, error), error);
        (void)all_links(runtime);
        std::map<std::uint64_t, const Entity *> by_guid;
        for (const auto &e : runtime.entities)
            if (!e.property("link_guid").empty())
                by_guid.emplace(unsigned_number(e.property("link_guid"), 16), &e);
        std::set<const Entity *> used;
        auto count = spawn_presets::check_cables(runtime);
        for (const auto &e : runtime.entities)
            if (lower(e.property("classname")) == "zipline" && !spawn_presets::tower_cable(e))
            {
                try
                {
                    ++count;
                    auto target = by_guid.find(unsigned_number(e.property("link_to_guid_0"), 16));
                    need(target != by_guid.end(), "Zipline endpoint GUID is unresolved");
                    (void)draft(e, *target->second, false);
                    need(used.insert(&e).second && used.insert(target->second).second,
                         "Zipline endpoint is shared or forms a chain");
                }
                catch (const std::exception &ex)
                {
                    throw std::runtime_error("zipline entity " + std::to_string(e.id) + ": " + ex.what());
                }
            }
        for (const auto &e : runtime.entities)
            if (native_class(e) && !spawn_presets::tower_cable(e))
                need(used.contains(&e), "zipline entity " + std::to_string(e.id) + ": orphan runtime endpoint");
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool validate_zipline_sidecars(std::span<const bsp::EntitySidecar> sidecars, std::string &error)
{
    try
    {
        std::string text = "{\n\"classname\" \"worldspawn\"\n}\n";
        for (const auto &sidecar : sidecars)
        {
            // Any header the engine reads: the model count belongs to the map, not to the zipline text.
            const auto header = bsp::read_entity_partition_header(sidecar.bytes);
            need(header && sidecar.bytes.size() > header->bytes && sidecar.bytes.back() == 0,
                 "Zipline sidecar does not start with an entity header the game reads");
            text.append(reinterpret_cast<const char *>(sidecar.bytes.data() + header->bytes),
                        sidecar.bytes.size() - header->bytes - 1);
        }
        Document runtime;
        need(entity_output::parse_body(text, runtime, error), error);
        return validate_runtime_ziplines(runtime, error);
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}

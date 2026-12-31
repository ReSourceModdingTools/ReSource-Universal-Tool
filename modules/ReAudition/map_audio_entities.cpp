#include "formats/map_trigger_compile.hpp"
#include "formats/map_entity_io.hpp"
#include "formats/map_entity_output.hpp"
#include "formats/rb_ai_navigation.hpp"
#include "formats/map_entity_io.hpp"
#include "formats/map_audio_point.hpp"
#include <string_view>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <iomanip>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>
#include <deque>
#include <optional>
#include <unordered_map>
#include "foundation/rb_profile.hpp"
namespace rsr::map
{
namespace
{
using K = AudioFieldKind;
// A literal costs nothing while the check passes; a string is read only after the check has filled it.
void need(bool good, const char *msg)
{
    if (!good)
        throw std::runtime_error(std::string(msg));
}
void need(bool good, const std::string &msg)
{
    if (!good)
        throw std::runtime_error(std::string(msg));
}
bool plain(std::string_view s)
{
    if (s.size() > 4096)
        return false;
    for (unsigned char c : s)
        if (c < 32 || c == '"' || c == '\\')
            return false;
    return true;
}
std::string vec(Vec3 v)
{
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::setprecision(17) << v.x << ' ' << v.y << ' ' << v.z;
    return o.str();
}
bool finite(Vec3 v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) &&
           std::max({std::abs(v.x), std::abs(v.y), std::abs(v.z)}) <= ai_navigation_profile().extent;
}
void link_floor(Document &document, AudioEntityDraft &draft, ObjectId own)
{
    if (!audio_role_is(draft.classname, AudioRole::Floor) || !draft.linked_volume)
        return;
    auto target = std::find_if(document.entities.begin(), document.entities.end(),
                               [&](const auto &e) { return e.id == draft.linked_volume; });
    need(target != document.entities.end() && audio_role_is(target->property("classname"), AudioRole::Volume),
         "Floor reference needs an existing soundscape volume");
    auto guid = [&](ObjectId id) {
        return hex64(0xa0d1000000000000ull ^ id);
    };
    auto volume_guid = target->property(audio_keys().identity);
    if (volume_guid.empty())
    {
        volume_guid = guid(target->id);
        target->set_property(std::string(audio_keys().identity), volume_guid);
    }
    auto set = [&](std::string key, std::string val) {
        for (auto &kv : draft.properties)
            if (kv.first == key)
            {
                kv.second = std::move(val);
                return;
            }
        draft.properties.emplace_back(std::move(key), std::move(val));
    };
    set(std::string(audio_keys().floor_link), volume_guid);
    bool own_guid = false;
    for (const auto &kv : draft.properties)
        if (kv.first == audio_keys().identity && !kv.second.empty())
            own_guid = true;
    if (!own_guid)
        set(std::string(audio_keys().identity), guid(own));
}
// A copied entity cannot claim the original native identity.
void resolve_identity(Document &doc, AudioEntityDraft &d, ObjectId id, std::string_view previous)
{
    auto prop = std::find_if(d.properties.begin(), d.properties.end(),
                             [](const auto &kv) { return kv.first == audio_keys().identity; });
    auto guid = prop == d.properties.end() ? std::string{} : prop->second;
    if (!guid.empty())
        for (const auto &e : doc.entities)
            need(e.id == id || e.property(audio_keys().identity) != guid, "Another sound entity already has this GUID. Clear it to get a new one.");
    if (previous.empty() || guid == previous || !find_audio_entity(d.classname)->volume)
        return;
    for (auto &e : doc.entities)
        if (audio_role_is(e.property("classname"), AudioRole::Floor) && e.property(audio_keys().floor_link) == previous)
        {
            need(!guid.empty(), "Unlink the soundscape floors before clearing this GUID");
            e.set_property(std::string(audio_keys().floor_link), guid);
        }
}
void encode(const AudioEntityDraft &d, ObjectId id, ObjectId brush, Entity &e)
{
    e.id = id;
    e.brushes.clear();
    e.properties = {{"classname", d.classname}, {"origin", vec(brush ? (d.minimum + d.maximum) * .5 : d.origin)}};
    e.properties.insert(e.properties.end(), d.properties.begin(), d.properties.end());
    if (find_audio_entity(d.classname)->volume)
    {
        e.set_property("angles", "0 0 0");
        e.brushes.push_back(make_box(brush, d.minimum, d.maximum, "tools/toolstrigger"));
    }
}
}
// S3 authoring views share native classes. No profile metadata enters the BSP.

std::string_view audio_field_key(const AudioEntityDraft &d, const AudioField &f)
{
    if (const auto *s = find_audio_entity(d.classname); s && !s->event_keys.empty() && f.key == s->event_keys.front())
        return point_audio::field(d);
    return f.key;
}

namespace
{
// Audio classes, field sets, roles and presets from foundation/profiles/rebuild/audio-entities.json
// (resource-audio-entities-v1).
struct AudioCatalog
{
    std::vector<AudioEntitySpec> classes;
    std::vector<AudioProfile> presets;
    AudioKeys keys;
    std::map<std::string, std::vector<AudioField>, std::less<>> sets;
    std::deque<std::vector<std::string_view>> lists;
};
const AudioCatalog &audio_catalog()
{
    static const AudioCatalog *catalog = [] {
        namespace P = rb_profile;
        auto *out = new AudioCatalog;
        const auto *root = rb_profile_json("rebuild/audio-entities.json");
        need(root && root->IsObject() && P::text(*root, "schema") == "resource-audio-entities-v1",
             "rebuild/audio-entities.json is missing or has the wrong schema");
        auto list = [&](const rapidjson::Value *v) -> std::span<const std::string_view> {
            if (!v || !v->IsArray() || v->Empty())
                return {};
            auto &l = out->lists.emplace_back();
            for (const auto &x : v->GetArray())
                l.push_back(P::text(x));
            return l;
        };
        if (const auto *k = P::member(root, "keys"))
            out->keys = {P::text(*k, "identity"), P::text(*k, "floorLink"), P::text(*k, "radius"),
                         list(P::member(k, "distances"))};
        static constexpr std::pair<std::string_view, AudioFieldKind> kinds[] = {
            {"text", K::Text}, {"event", K::Event},     {"target", K::Target},
            {"real", K::Real}, {"integer", K::Integer}, {"boolean", K::Boolean}};
        if (const auto *sets = P::member(root, "fieldSets"))
            for (auto set = sets->MemberBegin(); set != sets->MemberEnd(); ++set)
            {
                auto &fields = out->sets[set->name.GetString()];
                for (const auto &f : set->value.GetArray())
                {
                    need(f.IsArray() && f.Size() >= 4 && f.Size() <= 7,
                         "Audio field rows need key, label, initial value and kind, then an optional source, note and more");
                    auto kind = std::find_if(std::begin(kinds), std::end(kinds),
                                             [&](const auto &k) { return k.first == P::text(f[3]); });
                    need(kind != std::end(kinds), "Unknown audio field kind");
                    fields.push_back({P::text(f[0]), P::text(f[1]), P::text(f[2]), kind->second,
                                      f.Size() > 4 ? P::text(f[4]) : std::string_view{},
                                      f.Size() > 5 ? P::text(f[5]) : std::string_view{},
                                      f.Size() > 6 && P::text(f[6]) == "more"});
                }
            }
        static constexpr std::pair<std::string_view, AudioRole> roles[] = {{"emitter", AudioRole::Emitter},
                                                                           {"soundscape", AudioRole::Soundscape},
                                                                           {"volume", AudioRole::Volume},
                                                                           {"floor", AudioRole::Floor}};
        const auto *classes = P::member(root, "classes");
        need(classes && classes->IsArray() && !classes->Empty(), "rebuild/audio-entities.json lists no classes");
        for (const auto &c : classes->GetArray())
        {
            AudioEntitySpec spec{P::text(c, "classname"),
                                 P::text(c, "label"),
                                 P::text(c, "description"),
                                 c.HasMember("volume") && c["volume"].IsBool() && c["volume"].GetBool(),
                                 {}};
            need(!spec.classname.empty(), "Audio class without classname");
            if (const auto name = P::text(c, "fields"); !name.empty())
            {
                auto set = out->sets.find(name);
                need(set != out->sets.end(), "Audio class names an unknown field set");
                spec.fields = set->second;
            }
            if (const auto role = P::text(c, "role"); !role.empty())
            {
                auto r =
                    std::find_if(std::begin(roles), std::end(roles), [&](const auto &x) { return x.first == role; });
                need(r != std::end(roles), "Unknown audio class role");
                spec.role = r->second;
            }
            spec.event_keys = list(P::member(&c, "eventKeys"));
            spec.require_any = list(P::member(&c, "requireAny"));
            spec.require_message = P::text(c, "requireMessage");
            if (const auto *u = P::member(&c, "unlimitedRadius"); u && u->IsNumber())
                spec.unlimited_radius = u->GetDouble();
            spec.note = P::text(c, "note");
            out->classes.push_back(spec);
        }
        if (const auto *presets = P::member(root, "presets"))
            for (const auto &p : presets->GetArray())
                out->presets.push_back(
                    {P::text(p, "label"), P::text(p, "classname"), P::text(p, "help"), list(P::member(&p, "focus"))});
        return out;
    }();
    return *catalog;
}
}
const AudioKeys &audio_keys()
{
    return audio_catalog().keys;
}
std::span<const AudioProfile> audio_profiles()
{
    return audio_catalog().presets;
}
std::span<const AudioEntitySpec> audio_entity_catalog()
{
    return audio_catalog().classes;
}
const AudioEntitySpec *audio_role_class(AudioRole role)
{
    for (const auto &s : audio_entity_catalog())
        if (s.role == role)
            return &s;
    return nullptr;
}
bool audio_role_is(std::string_view name, AudioRole role)
{
    const auto *s = find_audio_entity(name);
    return s && s->role == role;
}
std::string_view audio_client_event_key(std::string_view name)
{
    const auto *s = find_audio_entity(name);
    return s && s->role == AudioRole::Emitter && !s->event_keys.empty() ? s->event_keys.front() : std::string_view{};
}
std::string_view audio_default_class()
{
    const auto *emitter = audio_role_class(AudioRole::Emitter);
    return emitter ? emitter->classname : audio_entity_catalog().front().classname;
}
const AudioEntitySpec *find_audio_entity(std::string_view name)
{
    for (const auto &s : audio_entity_catalog())
        if (s.classname == name)
            return &s;
    return nullptr;
}
bool audio_output_key(std::string_view s)
{
    return entity_output::event_key(s);
}
AudioEntityDraft default_audio_entity(std::string_view name, Vec3 origin)
{
    AudioEntityDraft d;
    d.classname = name;
    d.origin = origin;
    d.minimum = origin - Vec3{64, 64, 64};
    d.maximum = origin + Vec3{64, 64, 64};
    d.properties = {{"targetname", ""}, {"spawnflags", "0"}};
    if (const auto *s = find_audio_entity(name))
        for (const auto &f : s->fields)
            d.properties.emplace_back(f.key, f.initial);
    return d;
}
bool validate_audio_entity_draft(const AudioEntityDraft &d, std::string &error)
{
    try
    {
        const auto *s = find_audio_entity(d.classname);
        need(s, "Unknown audio entity class");
        need(finite(d.origin), "Audio origin is not finite or is outside map bounds");
        std::set<std::string> seen;
        for (const auto &[key, value] : d.properties)
        {
            need(!key.empty() && plain(key) &&
                     (audio_output_key(key) ? entity_io::exportable(value) : plain(value)),
                 "Audio fields contain unsupported text escaping/control characters");
            need(key != "classname" && key != "origin" && key != "model" && (key != "angles" || !s->volume) &&
                     !key.starts_with('*') && !key.starts_with("_resource_"),
                 "Audio field is owned by entity/geometry compilation: " + key);
            need(seen.insert(key).second || audio_output_key(key), "Duplicate audio property: " + key);
            for (const auto &f : s->fields)
                if (key == f.key && !value.empty())
                {
                    if (f.kind == K::Boolean && key == "enabled")
                        need(point_audio::valid_enabled(value), "Enabled must be 0, 1, true or false");
                    else if (f.kind == K::Boolean)
                        need(value == "0" || value == "1", "Must be 0 or 1: " + key);
                    else if (f.kind == K::Real || f.kind == K::Integer)
                    {
                        double n{};
                        auto p = std::from_chars(value.data(), value.data() + value.size(), n);
                        need(p.ec == std::errc{} && p.ptr == value.data() + value.size() && std::isfinite(n),
                             "Must be a number: " + key);
                        if (f.kind == K::Integer)
                            need(std::floor(n) == n && n >= -2147483648. && n <= 2147483647.,
                                 "Must be a whole number between -2147483648 and 2147483647: " + key);
                        if (std::find(audio_keys().distances.begin(), audio_keys().distances.end(), key) !=
                            audio_keys().distances.end())
                        {
                            need((s->unlimited_radius && key == audio_keys().radius && n == *s->unlimited_radius) ||
                                     (n >= 0 && n <= 1000000),
                                 "Distance must be between 0 and 1000000: " + key);
                        }
                    }
                }
        }
        if (!s->volume)
            for (const auto &[key, v] : d.properties)
                if (key == "angles" && !v.empty())
                {
                    std::istringstream in(v);
                    in.imbue(std::locale::classic());
                    Vec3 a;
                    std::string extra;
                    need(bool(in >> a.x >> a.y >> a.z) && !(in >> extra) && finite(a),
                         "Audio angles require three finite coordinates");
                }
        auto has = [&](std::string_view key) {
            return std::any_of(d.properties.begin(), d.properties.end(),
                               [&](const auto &p) { return p.first == key && !p.second.empty(); });
        };
        if (!s->require_any.empty())
            need(std::any_of(s->require_any.begin(), s->require_any.end(), has), std::string(s->require_message));
        if (s->volume)
            need(finite(d.minimum) && finite(d.maximum) && d.maximum.x > d.minimum.x && d.maximum.y > d.minimum.y &&
                     d.maximum.z > d.minimum.z,
                 "Soundscape volume needs ordered finite bounds");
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
// Audio volume identity -> id of the last volume carrying it, in document order (the linear scan's winner).
using AudioVolumeIndex = std::unordered_map<std::string, ObjectId>;
// Shared body of inspect_audio_entity. `e` is the resolved entity (null when absent), `duplicate` reports a
// second entity with the same id. `volumes`, when given, is a lazily built whole-document volume index so
// document-wide validation does not rescan every entity per floor link.
bool inspect_audio_entity_at(const Document &doc, const Entity *e, bool duplicate,
                             std::optional<AudioVolumeIndex> *volumes, AudioEntityDraft &output, std::string &error)
{
    try
    {
        need(!duplicate, "Duplicate audio identity");
        need(e, "Audio entity not found");
        need(find_audio_entity(e->property("classname")), "Selection is not an audio entity");
        AudioEntityDraft d;
        d.classname = e->property("classname");
        d.origin = e->origin();
        for (const auto &kv : e->properties)
            if (kv.first != "classname" && kv.first != "origin" &&
                (kv.first != "angles" || !find_audio_entity(d.classname)->volume))
                d.properties.push_back(kv);
        if (find_audio_entity(d.classname)->volume)
        {
            need(e->brushes.size() == 1 && e->brushes[0].faces.size() == 6,
                 "Editable soundscape volume requires one six-plane box");
            std::vector<FacePolygon> faces;
            need(polygons(e->brushes[0], faces, error), error);
            d.minimum = {1e30, 1e30, 1e30};
            d.maximum = {-1e30, -1e30, -1e30};
            for (const auto &f : faces)
                for (auto p : f.vertices)
                {
                    d.minimum = {std::min(d.minimum.x, p.x), std::min(d.minimum.y, p.y), std::min(d.minimum.z, p.z)};
                    d.maximum = {std::max(d.maximum.x, p.x), std::max(d.maximum.y, p.y), std::max(d.maximum.z, p.z)};
                }
            for (const auto &f : faces)
                for (auto p : f.vertices)
                    need((p.x == d.minimum.x || p.x == d.maximum.x) && (p.y == d.minimum.y || p.y == d.maximum.y) &&
                             (p.z == d.minimum.z || p.z == d.maximum.z),
                         "Rotated/convex source volume cannot be reduced to an axis-aligned box");
        }
        if (audio_role_is(d.classname, AudioRole::Floor))
        {
            for (const auto &kv : d.properties)
                if (kv.first == audio_keys().floor_link && !kv.second.empty())
                {
                    if (volumes)
                    {
                        if (!*volumes)
                        {
                            AudioVolumeIndex index;
                            for (const auto &target : doc.entities)
                                if (audio_role_is(target.property("classname"), AudioRole::Volume))
                                    index[target.property(audio_keys().identity)] = target.id;
                            *volumes = std::move(index);
                        }
                        if (auto found = (*volumes)->find(kv.second); found != (*volumes)->end())
                            d.linked_volume = found->second;
                    }
                    else
                        for (const auto &target : doc.entities)
                            if (audio_role_is(target.property("classname"), AudioRole::Volume) &&
                                target.property(audio_keys().identity) == kv.second)
                                d.linked_volume = target.id;
                }
        }
        need(validate_audio_entity_draft(d, error), error);
        output = std::move(d);
        error.clear();
        return true;
    }
    catch (const std::exception &failure)
    {
        error = failure.what();
        return false;
    }
}
}
bool inspect_audio_entity(const Document &doc, ObjectId id, AudioEntityDraft &output, std::string &error)
{
    const Entity *e = nullptr;
    bool duplicate = false;
    for (const auto &v : doc.entities)
        if (v.id == id)
        {
            duplicate |= e != nullptr;
            e = e ? e : &v;
        }
    return inspect_audio_entity_at(doc, e, duplicate, nullptr, output, error);
}
bool validate_audio_entities(const Document &doc, std::string &error,
                             std::vector<std::pair<ObjectId, std::string>> *warnings)
{
    // Build path: this check never changes the output, so every finding is a per-entity warning and the entity is
    // emitted as authored (volume geometry is compiled, and reported, by collect_trigger_volumes).
    const auto report = [&](ObjectId id, const std::string &message) {
        error = "Audio entity " + std::to_string(id) + ": " + message;
        if (!warnings)
            return false;
        warnings->emplace_back(id, error + "; passed through as authored");
        error.clear();
        return true;
    };
    // One identity census and one lazily built volume index replace a whole-document scan per audio entity.
    std::unordered_map<ObjectId, std::size_t> id_counts;
    id_counts.reserve(doc.entities.size());
    for (const auto &e : doc.entities)
        ++id_counts[e.id];
    std::optional<AudioVolumeIndex> volumes;
    for (const auto &e : doc.entities)
        if (find_audio_entity(e.property("classname")))
        { // Recovered volumes are compiled and checked by collect_trigger_volumes.
            if (audio_role_is(e.property("classname"), AudioRole::Volume))
            {
                if (bsp::has_trigger_planes(e))
                    continue;
                if (!e.brushes.empty())
                {
                    AudioEntityDraft volume;
                    volume.classname = e.property("classname");
                    volume.origin = e.origin();
                    for (const auto &[key, value] : e.properties)
                        if (key != "classname" && key != "origin" && key != "angles")
                            volume.properties.emplace_back(key, value);
                    volume.minimum = {1e30, 1e30, 1e30};
                    volume.maximum = {-1e30, -1e30, -1e30};
                    bool built = true;
                    for (const auto &brush : e.brushes)
                    {
                        std::vector<FacePolygon> faces;
                        if (!polygons(brush, faces, error))
                        {
                            if (!report(e.id, "brush " + std::to_string(brush.id) + ": " + error))
                                return false;
                            built = false;
                            break;
                        }
                        for (const auto &face : faces)
                            for (auto p : face.vertices)
                            {
                                auto &lo = volume.minimum;
                                auto &hi = volume.maximum;
                                lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
                                hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
                            }
                    }
                    if (built && !validate_audio_entity_draft(volume, error) && !report(e.id, error))
                        return false;
                    continue;
                }
            }
            AudioEntityDraft d;
            // The first entity carrying e.id is e itself unless the id is duplicated, which fails first.
            if (!inspect_audio_entity_at(doc, &e, id_counts[e.id] > 1, &volumes, d, error) && !report(e.id, error))
                return false;
        }
    error.clear();
    return true;
}
bool place_audio_entity(Editor &editor, const AudioEntityDraft &d, ObjectId &created, std::string &error)
{
    try
    {
        need(validate_audio_entity_draft(d, error), error);
        auto next = editor.document();
        need(next.entities.size() < 65536 && next.next_id <= max_object_id - 2,
             "Audio placement exceeds entity/identity limit");
        Entity e;
        created = next.next_id++;
        ObjectId brush = find_audio_entity(d.classname)->volume ? next.next_id++ : 0;
        auto linked = d;
        link_floor(next, linked, created);
        resolve_identity(next, linked, created, {});
        encode(linked, created, brush, e);
        next.entities.push_back(std::move(e));
        return editor.apply_document(std::move(next), error);
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool edit_audio_entity(Editor &editor, ObjectId id, const AudioEntityDraft &d, std::uint64_t revision,
                       std::string &error)
{
    try
    {
        need(editor.revision() == revision, "Map changed; inspect the audio entity again before applying");
        need(validate_audio_entity_draft(d, error), error);
        auto next = editor.document();
        auto i = std::find_if(next.entities.begin(), next.entities.end(), [&](const auto &e) { return e.id == id; });
        need(i != next.entities.end() && i->property("classname") == d.classname,
             "Audio entity disappeared or its class changed");
        ObjectId brush = i->brushes.empty() ? 0 : i->brushes.front().id;
        auto linked = d;
        link_floor(next, linked, id);
        resolve_identity(next, linked, id, i->property(audio_keys().identity));
        if (find_audio_entity(d.classname)->volume)
        {
            AudioEntityDraft old;
            need(inspect_audio_entity(next, id, old, error), error);
            auto equal = [](Vec3 a, Vec3 b) {
                return a.x == b.x && a.y == b.y && a.z == b.z;
            };
            bool same = equal(old.minimum, d.minimum) && equal(old.maximum, d.maximum);
            auto original = std::move(i->brushes);
            encode(linked, id, brush, *i);
            if (same)
                i->brushes = std::move(original);
        }
        else if (audio_role_is(linked.classname, AudioRole::Emitter))
            point_audio::update(*i, linked, vec(linked.origin));
        else
            encode(linked, id, brush, *i);
        return editor.apply_document(std::move(next), error);
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}

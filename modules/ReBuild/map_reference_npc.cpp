// NPC section of the reference map. What is shown, where it stands inside its exhibit and every note come from
// foundation/profiles/rebuild/reference-npc.json; this file resolves it against the installed game and writes it.
#include "map_reference_exhibits.hpp"
#include "map_reference_npc.hpp"
#include "map_reference_world.hpp"

#include "formats/asset_locator.hpp"
#include "foundation/core.hpp"
#include "foundation/map_parallel.hpp"
#include "foundation/load_trace.hpp"
#include "formats/map_annotations.hpp"
#include "engine/map_asset_preview.hpp"
#include "modules/ReBuild/map_cover_candidates.hpp"
#include "modules/ReBuild/map_stair_ramp.hpp"
#include "formats/map_npc_authoring.hpp"
#include "formats/map_navmesh.hpp"
#include "formats/map_scripts.hpp"
#include "modules/ReBuild/map_zipline.hpp"
#include "formats/model_metadata.hpp"
#include "formats/model_preview.hpp"
#include "foundation/rb_profile.hpp"
#include "formats/rb_ai_navigation.hpp"
#include "formats/rpak.hpp"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cmath>
#include <map>
#include <locale>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <thread>

namespace rsr::map
{
namespace
{
constexpr const char *cover_prefix = "npc_cover_prop_";
struct ObjectSpec
{
    std::string name, cls, note, cover; // cover: "crouch" or "stand" makes this object a cover prop
    std::vector<std::string> links;
    std::vector<std::string> settings;  // AI settings in order of preference; the first usable one is used
    std::vector<std::string> stand_ins; // the same, for when the game loads no model of the class itself
    std::string hull, with; // hull: NavMesh hull of an NPC larger than a human; with: object it keeps its distance to
    Vec3 at{}, angles{};
    Vec3 body{}; // half width, half depth and height of what stands here, when the object itself does not say
    std::vector<std::pair<std::string, std::string>> fields;
};
struct BoxSpec
{
    Vec3 low{}, high{};
    std::string down; // "+x", "-x", "+y" or "-y": the top slopes to the floor on that side
    std::size_t wall{};
};
// A navigation course as a list of parts. map_reference_npc_layout.inl turns it into boxes, route points and jumps.
struct CoursePart
{
    std::string part, point, note; // point: note of its route point; note: note of its jump or zipline
    unsigned traverse{};           // traverse type that gives its height or length
    std::size_t wall{};
};
struct CourseSpec
{
    std::string prefix;
    unsigned table{}; // reachability table of the NPCs that run it
    std::vector<std::vector<CoursePart>> lanes;
};
struct CourseCable
{
    Vec3 start{}, end{};
    std::string note;
};
struct ExhibitSpec
{
    std::string name, note, cover_from; // cover_from: object the cover nodes hide from
    std::string section;                // empty: the section of the profile
    double width{}, depth{};
    bool show_ai{};
    std::vector<BoxSpec> boxes;
    std::vector<ObjectSpec> objects;
    CourseSpec course;
    std::vector<CourseCable> cables;
};
struct NpcProfile
{
    std::string error, section;
    double min_fill{}, min_seen{};
    Vec3 marker_low{}, marker_high{}; // post beside a point nobody could see, from the point's spot on the floor
    std::vector<std::string> hidden_materials;
    std::vector<ExhibitSpec> exhibits;
    std::map<std::string, std::string> unsupported;
};
std::string vector_text(Vec3 v)
{
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << v.x << ' ' << v.y << ' ' << v.z;
    return out.str();
}
Vec3 read_vector(const rapidjson::Value &v, const char *key)
{
    const auto *a = rb_profile::member(&v, key);
    if (!a)
        return {};
    if (!a->IsArray() || a->Size() != 3)
        throw std::runtime_error(std::string("reference-npc.json: ") + key + " needs 3 numbers");
    return {(*a)[0].GetDouble(), (*a)[1].GetDouble(), (*a)[2].GetDouble()};
}
std::string npc_class_of(const ObjectSpec &);
#include "map_reference_npc_layout.inl"
const NpcProfile &npc_profile()
{
    static const NpcProfile profile = [] {
        NpcProfile p;
        try
        {
            const auto *root = rb_profile_json("rebuild/reference-npc.json");
            if (!root || rb_profile::text(*root, "schema") != "resource-reference-npc-v1")
                throw std::runtime_error("foundation/profiles/rebuild/reference-npc.json is missing or has another schema");
            using rb_profile::member;
            using rb_profile::text;
            p.section = text(*root, "section");
            p.min_fill = rb_profile::real(*root, "cover_min_fill", 0);
            p.min_seen = rb_profile::real(*root, "cover_min_seen", 0);
            if (const auto *marker = member(root, "marker"); marker && marker->IsObject())
                p.marker_low = read_vector(*marker, "low"), p.marker_high = read_vector(*marker, "high");
            p.hidden_materials = rb_profile::strings(member(root, "cover_hidden_materials"));
            if (const auto *rows = member(root, "unsupported"); rows && rows->IsObject())
                for (auto i = rows->MemberBegin(); i != rows->MemberEnd(); ++i)
                    p.unsupported[i->name.GetString()] = std::string(text(i->value));
            const auto *exhibits = member(root, "exhibits");
            if (!exhibits || !exhibits->IsArray())
                throw std::runtime_error("reference-npc.json has no exhibits");
            const auto read_exhibit = [&p](const rapidjson::Value &x) {
                ExhibitSpec e;
                e.name = text(x, "name");
                e.note = text(x, "note");
                e.cover_from = text(x, "cover_from");
                e.section = text(x, "section");
                e.show_ai = rb_profile::real(x, "show_ai", 0) != 0;
                if (const auto *boxes = member(&x, "boxes"); boxes && boxes->IsArray())
                    for (const auto &b : boxes->GetArray())
                        e.boxes.push_back({read_vector(b, "low"), read_vector(b, "high"), std::string(text(b, "down")),
                                           std::size_t(rb_profile::real(b, "wall", 0))});
                if (const auto *objects = member(&x, "objects"); objects && objects->IsArray())
                    for (const auto &o : objects->GetArray())
                    {
                        ObjectSpec s;
                        s.name = text(o, "name");
                        s.cls = text(o, "class");
                        s.note = text(o, "note");
                        s.links = rb_profile::strings(member(&o, "links"));
                        s.cover = text(o, "cover");
                        s.settings = rb_profile::strings(member(&o, "settings"));
                        s.stand_ins = rb_profile::strings(member(&o, "stand_ins"));
                        s.hull = text(o, "hull");
                        s.with = text(o, "with");
                        s.body = read_vector(o, "body");
                        s.at = read_vector(o, "at");
                        s.angles = read_vector(o, "angles");
                        if (const auto *f = member(&o, "fields"); f && f->IsObject())
                            for (auto i = f->MemberBegin(); i != f->MemberEnd(); ++i)
                                s.fields.emplace_back(i->name.GetString(), std::string(text(i->value)));
                        e.objects.push_back(std::move(s));
                    }
                if (const auto *course = member(&x, "course"))
                {
                    e.course.prefix = text(*course, "prefix");
                    e.course.table = unsigned(rb_profile::real(*course, "table", 0));
                    const auto *lanes = member(course, "lanes");
                    if (!lanes || !lanes->IsArray())
                        throw std::runtime_error(e.name + " has a course without lanes");
                    for (const auto &lane : lanes->GetArray())
                    {
                        if (!lane.IsArray())
                            throw std::runtime_error(e.name + " has a lane that is not a list of parts");
                        auto &parts = e.course.lanes.emplace_back();
                        for (const auto &part : lane.GetArray())
                            parts.push_back({std::string(text(part, "part")), std::string(text(part, "point")),
                                             std::string(text(part, "note")),
                                             unsigned(rb_profile::real(part, "traverse", 0)),
                                             std::size_t(rb_profile::real(part, "wall", 0))});
                    }
                }
                try
                {
                    lay_out_exhibit(e);
                }
                catch (const std::exception &why)
                {
                    throw std::runtime_error(e.name + ": " + why.what());
                }
                p.exhibits.push_back(std::move(e));
            };
            for (const auto &x : exhibits->GetArray())
                read_exhibit(x);
            // The navigation courses, same schema.
            const auto *more = rb_profile_json("rebuild/reference-npcnav.json");
            const auto *courses = more ? member(more, "exhibits") : nullptr;
            if (!courses || !courses->IsArray() || text(*more, "schema") != "resource-reference-npc-v1")
                throw std::runtime_error("foundation/profiles/rebuild/reference-npcnav.json is missing or has another schema");
            for (const auto &x : courses->GetArray())
                read_exhibit(x);
        }
        catch (const std::exception &e)
        {
            p.error = e.what();
        }
        return p;
    }();
    return profile;
}

// ---------------------------------------------------------------- cover props
struct CoverModel
{
    std::string name;
    Vec3 low{}, high{};
    double fill{}, seen{}, score{};
};
struct CoverScan
{
    std::atomic_bool done{};
    CoverModel crouch, stand; // written by the worker, read after done
    std::string why;
};
Vec3 to_vec(const PreviewVec3 &v) { return {v[0], v[1], v[2]}; }
// How much of its bounding box the collision fills: 1 for a crate, low for anything hollow, thin or irregular.
double box_fill(const CollisionMesh &mesh, const CoverModel &m)
{
    double volume = 0;
    for (const auto &t : mesh.triangles)
        volume += dot(to_vec(t.a), cross(to_vec(t.b), to_vec(t.c))) / 6;
    const auto size = m.high - m.low;
    return std::abs(volume) / (size.x * size.y * size.z);
}
// How much of the collision box the drawn mesh hides, seen from the side that hides least: 1 for a closed crate, low for
// a frame or scaffold. 0 when nobody sees the model: every material of it must be a drawn one, and a blocker, clip or
// editor helper can be a perfect box too.
double seen_share(const Package &pkg, const Asset &asset, const CoverModel &m)
{
    const auto model = preview_model(pkg, asset);
    if (model.materials.empty() ||
        std::any_of(model.materials.begin(), model.materials.end(), [](const PreviewMaterial &material) {
            const auto name = rsr::lower(material.name);
            const auto &hidden = npc_profile().hidden_materials;
            return std::any_of(hidden.begin(), hidden.end(),
                               [&](const std::string &part) { return name.find(part) != std::string::npos; });
        }))
        return 0;
    const auto size = m.high - m.low;
    double least = 1;
    for (const bool along_x : {true, false})
    {
        // 1 sample per unit of the side.
        const auto wide = std::size_t(std::ceil(along_x ? size.y : size.x)), tall = std::size_t(std::ceil(size.z));
        std::vector<char> hit(wide * tall);
        const auto flat = [&](std::uint32_t index) {
            const auto p = to_vec(model.vertices[index].position) - m.low;
            return std::pair{along_x ? p.y : p.x, p.z};
        };
        for (const auto &part : model.submeshes)
        {
            if (part.lod || part.bodymodel)
                continue;
            const auto end = std::min<std::size_t>(std::size_t(part.first_index) + part.index_count, model.indices.size());
            for (std::size_t i = part.first_index; i + 3 <= end; i += 3)
            {
                const auto *t = &model.indices[i];
                if (std::max({t[0], t[1], t[2]}) >= model.vertices.size())
                    continue;
                const auto [ax, ay] = flat(t[0]);
                const auto [bx, by] = flat(t[1]);
                const auto [cx, cy] = flat(t[2]);
                const double area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
                if (area == 0) // seen edge on
                    continue;
                const auto from = [](double v) { return std::size_t(std::max(0., std::floor(v))); };
                const auto to = [](double v, std::size_t n) { return std::size_t(std::clamp(std::ceil(v), 0., double(n))); };
                const auto x1 = to(std::max({ax, bx, cx}), wide), y1 = to(std::max({ay, by, cy}), tall);
                for (auto y = from(std::min({ay, by, cy})); y < y1; ++y)
                    for (auto x = from(std::min({ax, bx, cx})); x < x1; ++x)
                    {
                        const double px = double(x) + .5, py = double(y) + .5;
                        const double u = ((bx - px) * (cy - py) - (by - py) * (cx - px)) / area;
                        const double v = ((cx - px) * (ay - py) - (cy - py) * (ax - px)) / area;
                        if (u >= 0 && v >= 0 && u + v <= 1)
                            hit[y * wide + x] = 1;
                    }
            }
        }
        least = std::min(least, double(std::count(hit.begin(), hit.end(), 1)) / double(hit.size()));
    }
    return least;
}
void consider_cover(const Package &pkg, const Asset &asset, CoverScan &scan)
{
    CoverModel m;
    try
    {
        const auto data = model_metadata(pkg, asset);
        if (!data.contents || data.bones.size() > 1 || !data.collision || data.collision->triangles.empty())
            return;
        // Bounds of the collision itself: that is what a player hides behind and the NavMesh goes around.
        m.low = m.high = to_vec(data.collision->triangles.front().a);
        for (const auto &t : data.collision->triangles)
            for (const auto &v : {to_vec(t.a), to_vec(t.b), to_vec(t.c)})
            {
                m.low = {std::min(m.low.x, v.x), std::min(m.low.y, v.y), std::min(m.low.z, v.z)};
                m.high = {std::max(m.high.x, v.x), std::max(m.high.y, v.y), std::max(m.high.z, v.z)};
            }
        const auto size = m.high - m.low;
        // The cover tool's own body and probe sizes decide what hides a crouching or a standing NPC.
        const CoverCandidateOptions body;
        const auto narrow = std::min(size.x, size.y), wide = std::max(size.x, size.y);
        if (!(narrow >= 2 * body.radius && wide <= 2 * body.spacing))
            return;
        CoverModel *slot = size.z > body.low_probe && size.z <= body.high_probe        ? &scan.crouch
                           : size.z > body.body_height && size.z <= 2 * body.body_height ? &scan.stand
                                                                                         : nullptr;
        if (!slot)
            return;
        m.fill = box_fill(*data.collision, m);
        m.name = asset.name;
        // Real cover first, then the most box-like: a frame can have perfect box collision and hide nothing.
        if (m.fill + 1 <= slot->score)
            return;
        m.seen = seen_share(pkg, asset, m);
        m.score = m.seen > 0 ? m.fill * m.seen + (m.seen >= npc_profile().min_seen) : 0;
        if (m.score > slot->score)
            *slot = std::move(m);
    }
    catch (const std::exception &)
    {
        // An unreadable model is not a candidate.
    }
}
void scan_cover(std::shared_ptr<CoverScan> scan, std::shared_ptr<const std::vector<Package>> loaded,
                std::shared_ptr<const AssetLocator> index, double min_fill, double min_seen)
{
    try
    {
        const auto good = [&](const CoverModel &m) { return m.fill >= min_fill && m.seen >= min_seen; };
        const auto enough = [&] { return good(scan->crouch) && good(scan->stand); };
        const auto look = [&](const Package &pkg) {
            for (const auto &asset : pkg.assets)
                if (asset.type == "mdl_" && !enough())
                    consider_cover(pkg, asset, *scan);
        };
        const auto shared = ReferencePackages::shared();
        std::set<std::filesystem::path> seen;
        if (loaded)
            for (const auto &pkg : *loaded)
            {
                seen.insert(pkg.path);
                look(pkg);
            }
        if (index && !enough())
        {
            const std::string_view suffix[] = {".rmdl"};
            const auto names = index->names_ending(suffix);
            std::vector<std::filesystem::path> more;
            std::size_t taken = names.size(); // the name whose first copy is found
            index->each_holder(names, [&](std::size_t at, const std::filesystem::path &package, std::string_view,
                                          std::string_view type) {
                if (at == taken || type != "mdl_")
                    return;
                taken = at;
                if (seen.insert(package).second)
                    more.push_back(package);
            });
            for (const auto &path : more)
            {
                if (enough())
                    break;
                try
                {
                    look(shared->open(path)->front());
                }
                catch (const std::exception &)
                {
                }
            }
        }
    }
    catch (const std::exception &e)
    {
        scan->why = e.what();
    }
    scan->done = true;
}
std::shared_ptr<CoverScan> &cover_scan()
{
    static std::shared_ptr<CoverScan> scan;
    return scan;
}
bool npc_data_ready()
{
    std::string why;
    const auto index = installed_asset_index(&why);
    if (!npc_game_data() || (!index && why.empty()) || !reference_world_materials_ready())
        return false;
    auto &scan = cover_scan();
    if (!scan)
    {
        scan = std::make_shared<CoverScan>();
        rsr::map::Worker(scan_cover, scan, map_assets_packages(), index, npc_profile().min_fill,
                    npc_profile().min_seen).detach();
    }
    return scan->done;
}
// Usable settings of a class (the game loads their model on every map), 1 per model so a squad shows different members; the class's own settings first.
std::vector<NpcSettingsInfo> installed_settings(const std::string &cls)
{
    std::vector<NpcSettingsInfo> out;
    const auto data = npc_game_data();
    if (!data)
        return out;
    std::set<std::string> models;
    for (const bool own : {true, false})
        for (const auto &s : data->settings)
            if (s.classname == cls && (s.name == cls) == own && !s.model.empty() &&
                npc_asset_loaded(s.model) && models.insert(rsr::lower(s.model)).second)
                out.push_back(s);
    return out;
}

// The class of the NPC an object is or makes; empty when it makes none.
std::string npc_class_of(const ObjectSpec &o)
{
    if (npc_actor_class(o.cls))
        return o.cls;
    for (const auto &[key, value] : o.fields)
        if (key == "spawnclass")
            return value;
    return {};
}
// The first of the object's own AI settings whose model the game loads, or its stand-in when the class has none.
std::optional<NpcSettingsInfo> chosen_settings(const ObjectSpec &o)
{
    const auto data = npc_game_data();
    if (!data)
        return {};
    const auto first = [&](const std::vector<std::string> &names) -> std::optional<NpcSettingsInfo> {
        for (const auto &name : names)
            for (const auto &s : data->settings)
                if (s.name == name && !s.model.empty() && npc_asset_loaded(s.model))
                    return s;
        return {};
    };
    if (auto own = first(o.settings))
        return own;
    if (o.stand_ins.empty() || (o.settings.empty() && !installed_settings(npc_class_of(o)).empty()))
        return {};
    return first(o.stand_ins);
}
// Whether an object would be an NPC nobody can see: no AI settings of it have a model the game loads.
bool unavailable(const ObjectSpec &o)
{
    if (chosen_settings(o))
        return false;
    if (!o.settings.empty())
        return true;
    const auto cls = npc_class_of(o);
    return !cls.empty() && installed_settings(cls).empty();
}
// The objects an exhibit does without on this install: NPCs nobody could see, and squad helpers left without a squad.
// Most installs lack the ported models, so the exhibit goes on with the rest.
std::set<std::string> objects_left_out(const ExhibitSpec &spec)
{
    std::set<std::string> out, squads;
    const auto squad_of = [](const ObjectSpec &o) {
        for (const auto &[key, value] : o.fields)
            if (key == "squadname")
                return value;
        return std::string();
    };
    for (const auto &o : spec.objects)
        if (unavailable(o))
            out.insert(o.name);
        else if (!npc_class_of(o).empty())
            squads.insert(squad_of(o));
    for (const auto &o : spec.objects)
        if (const auto squad = squad_of(o); npc_class_of(o).empty() && !squad.empty() && !squads.contains(squad))
            out.insert(o.name);
    return out;
}

// Whether players see the object itself: a prop, an NPC, or anything that is not a point only the AI reads.
bool draws(const ObjectSpec &o)
{
    return !o.cover.empty() || !npc_class_of(o).empty() || !find_npc_point_profile(o.cls) ||
           std::find(o.fields.begin(), o.fields.end(), std::pair<std::string, std::string>{"rb_spawn_now", "1"}) !=
               o.fields.end();
}

// ---------------------------------------------------------------- authoring
// A box, or a ramp: the top slopes to nothing on 1 side, so that side has no face.
Brush course_box(ObjectId id, Vec3 origin, const BoxSpec &spec)
{
    auto brush = make_box(id, origin + spec.low, origin + spec.high, reference_world_wall(spec.wall));
    if (spec.down.empty())
        return brush;
    constexpr std::string_view sides[] = {"-x", "+x", "-y", "+y"}; // the order of make_box, whose last face is the top
    const auto side = std::size_t(std::find(std::begin(sides), std::end(sides), spec.down) - std::begin(sides));
    if (side == std::size(sides) || brush.faces.size() != 6)
        throw std::runtime_error("a ramp of the exhibit has no valid direction or size");
    const double floor = origin.z + spec.low.z;
    const Vec3 end = origin + (side % 2 ? spec.high : spec.low);
    for (auto &p : brush.faces.back().points)
        if (side < 2 ? p.x == end.x : p.y == end.y)
            p.z = floor;
    brush.faces.erase(brush.faces.begin() + std::ptrdiff_t(side));
    return brush;
}
void add_notes(Editor &editor, const std::vector<std::pair<ObjectId, std::string>> &notes)
{
    auto all = editor.document().annotations;
    for (const auto &[id, text] : notes)
    {
        Annotation a;
        a.id = next_annotation_id(all);
        a.target = id;
        a.text = text;
        for (const auto &e : editor.document().entities)
            if (e.id == id)
                object_anchor(e, a.position);
        all.push_back(std::move(a));
    }
    std::string error;
    if (!editor.set_annotations(std::move(all), error) && !error.empty())
        throw std::runtime_error("the notes were refused: " + error);
}
bool author_exhibit(Editor &editor, const ExhibitSpec &spec, Vec3 origin, std::string &error)
{
    const auto before = editor.document();
    try
    {
        const Vec3 centre{origin.x + spec.width / 2, origin.y + spec.depth / 2, origin.z};
        Document next = before;
        std::map<std::string, ObjectId> ids;
        std::map<std::string, std::size_t> used_settings;
        std::map<std::string, std::string> node_ids;
        std::set<std::string> taken_nodes, taken_guids;
        for (const auto &e : next.entities)
        {
            taken_nodes.insert(e.property("nodeid"));
            taken_guids.insert(rsr::lower(e.property("link_guid")));
        }
        // "#name" in a field is a node number that is free in this map; the same name is the same number.
        const auto node_id = [&](const std::string &name) {
            auto &id = node_ids[name];
            for (int n = 1; id.empty(); ++n)
                if (taken_nodes.insert(std::to_string(n)).second)
                    id = std::to_string(n);
            return id;
        };
        std::vector<std::pair<ObjectId, std::string>> notes;
        const auto left_out = objects_left_out(spec);
        // Nothing of the exhibit would be seen: each point then gets a post beside it and a label of its own.
        const bool marked = spec.boxes.empty() && std::none_of(spec.objects.begin(), spec.objects.end(), [&](const ObjectSpec &o) {
            return !left_out.contains(o.name) && draws(o);
        });
        struct Prop
        {
            Vec3 low, high;
            bool crouching;
        };
        std::vector<Prop> props;
        const auto scan = cover_scan();
        const auto ground = std::find_if(next.entities.begin(), next.entities.end(),
                                        [](const Entity &e) { return e.property("classname") == "worldspawn"; });
        if (ground == next.entities.end())
            throw std::runtime_error("the map has no worldspawn");
        for (const auto &box : spec.boxes)
        {
            const auto id = next.next_id++;
            ground->brushes.push_back(course_box(id, centre, box));
        }
        std::vector<CompileBounds> level;
        for (const auto &box : spec.boxes)
            if (box.down.empty())
                level.push_back({centre + box.low, centre + box.high});
        for (auto &ramp : stair_ramps(level, true))
        {
            ramp.id = next.next_id++;
            ground->brushes.push_back(std::move(ramp));
        }
        if (marked)
            for (const auto &o : spec.objects)
                if (!left_out.contains(o.name))
                {
                    const auto &p = npc_profile();
                    const Vec3 foot{o.at.x, o.at.y, 0};
                    BoxSpec post{foot + p.marker_low, foot + p.marker_high};
                    post.high.z = std::max(post.high.z, o.at.z); // up to a point in the air
                    const auto id = next.next_id++;
                    ground->brushes.push_back(course_box(id, centre, post));
                }
        if (spec.show_ai)
            ground->set_property(std::string(map_scripts::show_ai_key), "1");
        for (const auto &o : spec.objects)
        {
            const auto own = chosen_settings(o);
            if (left_out.contains(o.name))
            {
                rsr::load_trace("reference map: " + spec.name + " leaves out " + o.name +
                                ", because the game loads no NPC model for it");
                continue;
            }
            const auto id = next.next_id++;
            const auto at = centre + o.at;
            const auto cls = own && npc_actor_class(o.cls) ? own->classname : o.cls;
            Entity entity;
            if (!o.cover.empty())
            {
                const auto &m = o.cover == "crouch" ? scan->crouch : scan->stand;
                if (m.name.empty())
                    throw std::runtime_error("no installed model has box shaped collision of " + o.cover +
                                             " cover height" + (scan->why.empty() ? "" : " (" + scan->why + ")"));
                entity.id = id;
                // Centred on its spot and resting on the floor, wherever the model's own origin is.
                const Vec3 base{at.x - (m.low.x + m.high.x) / 2, at.y - (m.low.y + m.high.y) / 2, at.z - m.low.z};
                entity.properties = {{"classname", "prop_static"}, {"origin", vector_text(base)}, {"angles", "0 0 0"},
                                     {"targetname", cover_prefix + o.name}, {"model", m.name}, {"solid", "6"}};
                props.push_back({base + m.low, base + m.high, o.cover == "crouch"});
            }
            else
            {
                NpcPointDraft d;
                d.classname = cls;
                d.targetname = o.name;
                d.origin = at;
                d.angles = o.angles;
                d.fields = npc_point_defaults(cls, at);
                for (const auto &field : o.fields)
                {
                    const auto same = std::find_if(d.fields.begin(), d.fields.end(),
                                                   [&](const auto &f) { return f.first == field.first; });
                    if (same == d.fields.end())
                        d.fields.push_back(field);
                    else
                        same->second = field.second;
                }
                std::string npc_class = npc_actor_class(cls) ? cls : std::string();
                for (auto &[key, value] : d.fields)
                    if (value.starts_with("#"))
                        value = node_id(value);
                    else if (value == "@crouch" || value == "@stand") // the installed cover prop of that height
                        value = value == "@crouch" ? scan->crouch.name : scan->stand.name;
                    else if (key == "spawnclass")
                        npc_class = own ? value = own->classname : value;
                    else if (key == "end" && std::any_of(o.fields.begin(), o.fields.end(),
                                                         [](const auto &f) { return f.first == "end"; }))
                    {
                        // Written relative to the exhibit centre, stored as a world position.
                        std::istringstream in(value);
                        Vec3 v;
                        in >> v.x >> v.y >> v.z;
                        value = vector_text(centre + v);
                    }
                if (!npc_class.empty())
                {
                    const auto settings = own ? std::vector{*own} : o.settings.empty() ? installed_settings(npc_class)
                                                                                       : std::vector<NpcSettingsInfo>{};
                    if (settings.empty())
                        throw std::runtime_error("the installed game has no AI settings for " + npc_class +
                                                 " whose model the game loads on every map");
                    const auto &s = settings[used_settings[npc_class]++ % settings.size()];
                    d.fields.emplace_back("leveled_aisettings", s.name); // read by the game when the NPC spawns
                    d.fields.emplace_back("aisettings", s.name);         // read by the ReBuild preview
                }
                std::string why;
                if (!find_npc_point_profile(cls))
                {
                    // A class outside the NPC catalog, such as the mover that shows a mover path.
                    entity.id = id;
                    entity.properties = {{"classname", cls}, {"origin", vector_text(at)},
                                         {"angles", vector_text(o.angles)}, {"targetname", o.name}};
                    for (const auto &[key, value] : d.fields)
                    {
                        if (value.empty())
                            throw std::runtime_error(o.name + " has no value for " + key);
                        entity.set_property(key, value);
                    }
                }
                else if (!encode_npc_point(d, id, entity, why))
                    throw std::runtime_error(o.name + ": " + why);
            }
            if (!ids.emplace(o.name, id).second)
                throw std::runtime_error("2 objects are named " + o.name);
            next.entities.push_back(std::move(entity));
            const auto wanted = o.settings.empty() ? npc_class_of(o) : o.settings.front();
            const bool stand_in = own && own->name != wanted;
            const auto *point = marked ? find_npc_point_profile(o.cls) : nullptr;
            const auto title = point ? std::string(point->label) + "\n" : std::string(); // a titled note is a label in game
            notes.emplace_back(id, title + (stand_in ? o.note + " Shown by " + own->name + " because the game does not load the "
                                                  "model of " + wanted + "."
                                            : o.note));
        }
        const auto entity_of = [&](ObjectId id) -> Entity & {
            return *std::find_if(next.entities.begin(), next.entities.end(), [&](const Entity &e) { return e.id == id; });
        };
        const auto link = [&](const ObjectSpec &o, std::size_t slot) {
            const auto to = ids.find(o.links[slot]);
            if (to == ids.end())
                throw std::runtime_error(o.name + " links to " + o.links[slot] + ", which is not in the exhibit");
            auto guid = entity_of(to->second).property("link_guid");
            for (std::uint64_t n = to->second; guid.empty(); ++n)
            {
                char text[17];
                guid.assign(text, std::to_chars(text, text + sizeof text, n, 16).ptr);
                if (!taken_guids.insert(guid).second)
                    guid.clear();
            }
            entity_of(to->second).set_property("link_guid", guid);
            entity_of(ids[o.name]).set_property("link_to_guid_" + std::to_string(slot), guid);
        };
        for (const auto &o : spec.objects)
        {
            for (std::size_t n = 0; n < o.links.size() && !left_out.contains(o.name); ++n)
                if (!left_out.contains(o.links[n]))
                    link(o, n);
        }
        if (!editor.apply_document(std::move(next), error))
            throw std::runtime_error(error.empty() ? "the editor refused the exhibit" : error);
        for (const auto &cable : spec.cables)
        {
            ZiplineDraft draft;
            draft.start = centre + cable.start, draft.end = centre + cable.end;
            ObjectId start = 0, end = 0;
            if (!place_zipline(editor, draft, start, end, error))
                throw std::runtime_error("zipline: " + error);
            notes.emplace_back(start, cable.note);
            notes.emplace_back(end, "Far end of the zipline. " + cable.note);
        }

        if (!props.empty())
        {
            // The cover tool reads brushes, so it gets the exhibit's floor and 1 box per prop.
            const CoverCandidateOptions defaults;
            Document boxes;
            Entity world;
            world.id = boxes.next_id++;
            world.properties = {{"classname", "worldspawn"}};
            const auto floor = boxes.next_id++;
            world.brushes.push_back(make_box(floor, {origin.x, origin.y, origin.z - defaults.body_height},
                                             {origin.x + spec.width, origin.y + spec.depth, origin.z}));
            std::vector<ObjectId> box_ids;
            for (const auto &p : props)
            {
                box_ids.push_back(boxes.next_id++);
                world.brushes.push_back(make_box(box_ids.back(), p.low, p.high));
            }
            boxes.entities.push_back(std::move(world));
            CoverCandidateOptions options;
            options.spacing = options.radius; // fine enough that every prop gets a spot right behind it
            options.floor_objects = {floor};
            CoverCandidateResult found;
            if (!generate_cover_candidates(boxes, options, found, error))
                throw std::runtime_error("cover nodes: " + error);
            const auto threat = std::find_if(spec.objects.begin(), spec.objects.end(),
                                             [&](const ObjectSpec &o) { return o.name == spec.cover_from; });
            if (threat == spec.objects.end())
                throw std::runtime_error("cover_from names no object of the exhibit");
            const auto from = centre + threat->at;
            std::vector<CoverCandidate> chosen;
            for (std::size_t i = 0; i < props.size(); ++i)
            {
                const CoverCandidate *best = nullptr;
                double best_score = 0;
                for (const auto &c : found.candidates)
                {
                    if (c.wall != box_ids[i] || c.crouching != props[i].crouching)
                        continue;
                    // Behind the prop as seen from the threat, in the middle of that side.
                    const auto middle = (props[i].low + props[i].high) * .5;
                    Vec3 away = middle - from, spot = c.origin - middle;
                    away.z = spot.z = 0;
                    const double score = dot(away, spot) / (length(away) * length(spot)) - c.wall_distance / options.wall_reach;
                    if (!best || score > best_score)
                        best = &c, best_score = score;
                }
                if (!best)
                    throw std::runtime_error("the cover tool found no " +
                                             std::string(props[i].crouching ? "crouching" : "standing") +
                                             " spot behind cover prop " + std::to_string(i + 1));
                chosen.push_back(*best);
            }
            std::vector<ObjectId> created;
            if (!place_cover_candidates(editor, chosen, editor.revision(), created, error))
                throw std::runtime_error("cover nodes: " + error);
            for (std::size_t i = 0; i < created.size(); ++i)
                notes.emplace_back(created[i],
                                   std::string(chosen[i].crouching ? "Crouching" : "Standing") +
                                       " cover node. An NPC sent here faces the way the node points and uses the prop in "
                                       "front of it as cover. In your map, run the cover tool or place one by hand "
                                       "behind anything solid, then build the AI graph.");
        }
        if (!left_out.empty() && !notes.empty())
        {
            std::string names;
            for (const auto &name : left_out)
                names += (names.empty() ? "" : ", ") + name;
            notes.front().second += " Left out, because the game does not load their models: " + names + ".";
        }
        add_notes(editor, notes);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        const std::string why = e.what();
        // Nothing half made stays in the map.
        std::string ignored;
        auto restored = before;
        restored.next_id = editor.document().next_id;
        editor.apply_document(std::move(restored), ignored);
        error = why;
        return false;
    }
}
} // namespace

std::vector<ReferenceExhibit> reference_npc_exhibits()
{
    std::vector<ReferenceExhibit> out;
    const auto &profile = npc_profile();
    for (const auto &spec : profile.exhibits)
        out.push_back({spec.name, spec.section.empty() ? profile.section : spec.section, spec.note, spec.width, spec.depth, npc_data_ready,
                       [&spec](Editor &editor, Vec3 origin, std::string &error) {
                           return author_exhibit(editor, spec, origin, error);
                       }});
    return out;
}
bool npc_point_invisible(const Entity &e)
{
    const auto cls = e.property("classname"), editor_class = e.property("editorclass");
    const bool point = find_npc_point_profile(cls) || find_npc_point_profile(editor_class);
    return point && !npc_actor_class(cls) && !npc_actor_class(editor_class) && e.brushes.empty() &&
           e.property("model").empty() && e.property("spawnclass").empty() && e.property("rb_spawn_now") != "1";
}
std::vector<std::string> reference_npc_check(const Document &document)
{
    std::vector<std::string> problems;
    const auto &profile = npc_profile();
    if (!profile.error.empty())
        return {profile.error};
    std::map<std::string, const Entity *> named;
    std::map<ObjectId, std::string> notes;
    for (const auto &e : document.entities)
        if (const auto name = e.property("targetname"); !name.empty())
            named[name] = &e;
    for (const auto &a : document.annotations)
        if (a.target)
            notes[a.target] = a.text;
    const auto has_note = [&](const Entity &e) { return notes.count(e.id) && !notes[e.id].empty(); };
    std::set<std::string> shown, left_out;
    for (const auto &spec : profile.exhibits)
        left_out.merge(objects_left_out(spec));
    const CoverCandidateOptions body;
    std::vector<const Entity *> cover_nodes;
    for (const auto &e : document.entities)
        if (e.property("classname").starts_with("info_node_cover"))
        {
            cover_nodes.push_back(&e);
            shown.insert(e.property("classname"));
        }
    for (const auto &spec : profile.exhibits)
        for (const auto &o : spec.objects)
        {
            const auto label = spec.name + ", " + o.name + ": ";
            const auto it = named.find(o.cover.empty() ? o.name : cover_prefix + o.name);
            if (it == named.end())
            {
                if (left_out.contains(o.name))
                {
                    shown.insert(o.cls); // the class has its example, this install only cannot show it
                    continue;
                }
                problems.push_back(label + "missing from the map");
                continue;
            }
            const auto &e = *it->second;
            if (!has_note(e))
                problems.push_back(label + "has no developer note");
            if (!o.cover.empty())
            {
                const auto model = e.property("model");
                const auto package = npc_asset_package(model);
                if (package.empty())
                {
                    problems.push_back(label + "its model " + model + " is not installed");
                    continue;
                }
                CoverScan one;
                try
                {
                    const auto pkg = open_rpak_metadata(package);
                    for (const auto &asset : pkg.assets)
                        if (asset.type == "mdl_" && rsr::lower(asset.name) == rsr::lower(model))
                            consider_cover(pkg, asset, one);
                }
                catch (const std::exception &)
                {
                }
                const auto &m = o.cover == "crouch" ? one.crouch : one.stand;
                if (m.name.empty() || e.property("solid") == "0")
                {
                    problems.push_back(label + "its model " + model + " has no collision of " + o.cover + " cover height");
                    continue;
                }
                if (m.seen < profile.min_seen)
                    problems.push_back(label + "its model " + model + " is see-through: it hides only " +
                                       std::to_string(int(m.seen * 100)) + " percent of its box");
                const auto low = e.origin() + m.low, high = e.origin() + m.high;
                const auto wanted = o.cover == "crouch" ? "info_node_cover_crouch" : "info_node_cover_stand";
                const bool paired = std::any_of(cover_nodes.begin(), cover_nodes.end(), [&](const Entity *n) {
                    const auto p = n->origin();
                    return n->property("classname") == wanted && has_note(*n) && p.x >= low.x - body.wall_reach &&
                           p.x <= high.x + body.wall_reach && p.y >= low.y - body.wall_reach &&
                           p.y <= high.y + body.wall_reach;
                });
                if (!paired)
                    problems.push_back(label + "no cover node stands at this prop");
                continue;
            }
            const auto editor_class = e.property("editorclass");
            const auto uses = [&](const std::string &name) { return e.property("leveled_aisettings") == name; };
            const bool stand_in = std::any_of(o.stand_ins.begin(), o.stand_ins.end(), uses);
            if (!o.settings.empty() ? !stand_in && std::none_of(o.settings.begin(), o.settings.end(), uses)
                                    : !stand_in && e.property("classname") != o.cls && editor_class != o.cls)
                problems.push_back(label + "is not a " + o.cls);
            shown.insert(o.cls);
            for (const auto &[key, value] : o.fields)
                if (e.property(key).empty())
                    problems.push_back(label + "lost its " + key + " setting");
            for (std::size_t n = 0; n < o.links.size(); ++n)
            {
                if (left_out.contains(o.links[n]))
                    continue;
                const auto to = named.find(o.links[n]);
                const auto guid = e.property("link_to_guid_" + std::to_string(n));
                if (to == named.end() || guid.empty() || to->second->property("link_guid") != guid)
                    problems.push_back(label + "is not linked to " + o.links[n]);
            }
            if (e.property("rb_spawn_now") == "1" && e.property("rb_npc_ai_off") != "1")
                problems.push_back(label + "spawns an NPC whose AI is on");
            if (npc_actor_class(e.property("classname")))
            {
                if (e.property("rb_npc_friendly") != "1")
                    problems.push_back(label + "could attack the player");
                if (!named.count(e.property("rb_npc_area")))
                    problems.push_back(label + "is not contained in an NPC area");
                if (e.property("leveled_aisettings").empty() || e.property("teamnumber").empty())
                    problems.push_back(label + "has no AI settings or team, so the game removes it");
            }
        }
    for (const auto &p : npc_point_catalog())
        if (!npc_actor_class(p.classname) && !shown.count(std::string(p.classname)) &&
            !profile.unsupported.count(std::string(p.classname)))
            problems.push_back(std::string(p.classname) + " is neither shown nor listed as unsupported");
    return problems;
}
}

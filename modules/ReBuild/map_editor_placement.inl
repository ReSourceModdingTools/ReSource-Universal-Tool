
namespace tool_kit // map_editor_tool_kit.inl
{
}
namespace placement
{
double exact(double v)
{
    const double r = std::round(v);
    return std::abs(v - r) < 1e-12 ? r : v;
}
Vec3 turn_vector(Vec3 v, int axis, double degrees)
{
    const double a = degrees * std::acos(-1.) / 180., c = exact(std::cos(a)), sn = exact(std::sin(a));
    switch (axis)
    {
    case 0:
        return {v.x, v.y * c - v.z * sn, v.y * sn + v.z * c};
    case 1:
        return {v.x * c + v.z * sn, v.y, -v.x * sn + v.z * c};
    default:
        return {v.x * c - v.y * sn, v.x * sn + v.y * c, v.z};
    }
}
Vec3 apply(const std::array<Vec3, 3> &b, Vec3 p)
{
    return b[0] * p.x + b[1] * p.y + b[2] * p.z;
}
bool identity(const std::array<Vec3, 3> &b)
{
    return b[0].x == 1 && b[1].y == 1 && b[2].z == 1 && b[0].y == 0 && b[0].z == 0 && b[1].x == 0 && b[1].z == 0 &&
           b[2].x == 0 && b[2].y == 0;
}
// Three whitespace-separated numbers (anything after them is ignored), as a classic-locale stream reads them, parsed
// without a stream: no locale lock, so entity walks on several threads do not serialize on it.
bool read3(const std::string &text, Vec3 &v)
{
    const char *at = text.data(), *const end = at + text.size();
    double out[3];
    for (auto &x : out)
    {
        while (at != end && std::isspace(static_cast<unsigned char>(*at)))
            ++at;
        if (at != end && *at == '+')
            ++at;
        const auto r = std::from_chars(at, end, x);
        if (r.ec != std::errc{})
            return false;
        at = r.ptr;
    }
    v = {out[0], out[1], out[2]};
    return true;
}
std::string text3(Vec3 v)
{
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o.precision(17);
    o << v.x << ' ' << v.y << ' ' << v.z;
    return o.str();
}
// Source angles (pitch yaw roll, degrees) to forward/left/up and back.
std::array<Vec3, 3> angle_axes(Vec3 a)
{
    const double k = std::acos(-1.) / 180., sp = std::sin(a.x * k), cp = std::cos(a.x * k), sy = std::sin(a.y * k),
                 cy = std::cos(a.y * k), sr = std::sin(a.z * k), cr = std::cos(a.z * k);
    return {Vec3{cp * cy, cp * sy, -sp}, Vec3{sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, sr * cp},
            Vec3{cr * sp * cy + sr * sy, cr * sp * sy - sr * cy, cr * cp}};
}
Vec3 axes_angle(const std::array<Vec3, 3> &m)
{
    const double k = 180. / std::acos(-1.), flat = std::sqrt(m[0].x * m[0].x + m[0].y * m[0].y);
    auto clean = [](double v) {
        const double r = std::round(v * 1e9) / 1e9;
        return r == 0 ? 0. : r;
    };
    if (flat > 1e-6)
        return {clean(std::atan2(-m[0].z, flat) * k), clean(std::atan2(m[0].y, m[0].x) * k),
                clean(std::atan2(m[1].z, m[2].z) * k)};
    return {clean(std::atan2(-m[0].z, flat) * k), clean(std::atan2(-m[1].x, m[1].y) * k), 0.};
}
void turn_brush(Brush &b, const std::array<Vec3, 3> &basis)
{
    for (auto &f : b.faces)
        for (auto &p : f.points)
            p = apply(basis, p);
}
void shift_brush(Brush &b, Vec3 d)
{
    for (auto &f : b.faces)
        for (auto &p : f.points)
            p = p + d;
}
// Turns a payload by basis, then rests its lowest point on z=0. edges (optional) receives the outline. ground is a
// height the payload was built on: it counts as a point, so what was built above it keeps its height.
Vec3 vec(TerrainPoint p)
{
    return {p.x, p.y, p.z};
}
// The model an entity shows: its own model key (not a brush model "*n"), else the model its class and aisettings name
// in the game's data (class_model). Empty when neither names one.
std::string entity_model_name(const Entity &e)
{
    auto name = e.property("model");
    if (!name.empty() && name.front() != '*')
        return name;
    return class_model(e.property("classname"), e.property("aisettings"));
}
// An entity's model mesh, once streamed in; requests it otherwise. A model no loaded package holds is decoded for the
// preview alone from the installed package that has it (tool_kit::model_for_preview), so the open map is unchanged.
std::shared_ptr<const ModelPreview> entity_model(const Entity &e)
{
    return tool_kit::model_for_preview(entity_model_name(e), rsr::map::npc_asset_package);
}
double model_scale(const Entity &e)
{
    double v = 1;
    const auto text = e.property("modelscale");
    if (text.empty())
        return 1;
    const auto r = std::from_chars(text.data(), text.data() + text.size(), v);
    return r.ec == std::errc{} && std::isfinite(v) && v > 0 ? v : 1;
}
ModelFrame model_frame(const Entity &e)
{
    ModelFrame f;
    read3(e.property("origin"), f.origin);
    Vec3 a{};
    read3(e.property("angles"), a);
    f.axes = angle_axes(a);
    f.scale = model_scale(e);
    return f;
}
TerrainPoint terrain_point(Vec3 v)
{
    return {v.x, v.y, v.z};
}
void transform(const std::vector<Brush> &brushes, const std::vector<Entity> &entities, const std::array<Vec3, 3> &basis,
               std::vector<Brush> &out_brushes, std::vector<Entity> &out_entities,
               std::vector<std::array<Vec3, 2>> *edges, Vec3 *rest = nullptr,
               const std::vector<TerrainMesh> &terrains = {}, std::vector<TerrainMesh> *out_terrains = nullptr,
               double ground = std::numeric_limits<double>::infinity())
{
    out_brushes = brushes;
    out_entities = entities;
    const bool turned = !identity(basis);
    std::vector<TerrainMesh> local_terrains;
    auto &meshes = out_terrains ? *out_terrains : local_terrains;
    meshes = terrains;
    const std::array<TerrainPoint, 3> columns{terrain_point(basis[0]), terrain_point(basis[1]),
                                              terrain_point(basis[2])};
    for (auto &m : meshes)
        for (auto &v : m.vertices)
        {
            v.position = terrain_point(apply(basis, vec(v.position)));
            v.normal = terrain_point(apply(basis, vec(v.normal)));
            v.tangent = transformed_tangent(v.tangent, columns);
        }
    for (auto &b : out_brushes)
        turn_brush(b, basis);
    for (auto &e : out_entities)
    {
        for (auto &b : e.brushes)
            turn_brush(b, basis);
        if (Vec3 o; read3(e.property("origin"), o))
            e.move([&](Vec3 q) { return apply(basis, q); });
        // Same orientation rule as the gizmo and modal rotate (rsr::map::turn_entity_angles).
        if (turned && e.property("classname") != "worldspawn")
            turn_entity_angles(e, basis);
    }
    double low = ground;
    std::vector<std::array<Vec3, 2>> lines;
    std::vector<FacePolygon> faces;
    std::string error;
    auto outline = [&](const Brush &b) {
        if (!polygons(b, faces, error))
            return;
        for (const auto &f : faces)
            for (std::size_t i = 0; i < f.vertices.size(); ++i)
            {
                low = std::min(low, f.vertices[i].z);
                lines.push_back({f.vertices[i], f.vertices[(i + 1) % f.vertices.size()]});
            }
    };
    for (const auto &b : out_brushes)
        outline(b);
    for (const auto &e : out_entities)
    {
        for (const auto &b : e.brushes)
            outline(b);
        if (Vec3 o; read3(e.property("origin"), o))
            low = std::min(low, o.z);
        if (const auto model = entity_model(e))
        {
            const auto frame = model_frame(e);
            const auto lo = model->bounds_min, hi = model->bounds_max;
            for (int c = 0; c < 8; ++c)
                low = std::min(
                    low, frame(PreviewVec3{c & 1 ? hi[0] : lo[0], c & 2 ? hi[1] : lo[1], c & 4 ? hi[2] : lo[2]}).z);
        }
    }
    // Terrain outlines are their open edges (used by 1 triangle), so a tile of any size shows its border.
    for (const auto &m : meshes)
    {
        std::map<std::pair<std::uint32_t, std::uint32_t>, int> uses;
        for (const auto &tri : m.triangles)
            for (int i = 0; i < 3; ++i)
            {
                auto a = tri.indices[i], b = tri.indices[(i + 1) % 3];
                ++uses[{std::min(a, b), std::max(a, b)}];
            }
        for (const auto &v : m.vertices)
            low = std::min(low, v.position.z);
        for (const auto &[edge, count] : uses)
            if (count == 1 && edge.second < m.vertices.size())
                lines.push_back({vec(m.vertices[edge.first].position), vec(m.vertices[edge.second].position)});
    }
    if (!std::isfinite(low))
        low = 0;
    const Vec3 d{0, 0, -low};
    for (auto &b : out_brushes)
        shift_brush(b, d);
    for (auto &e : out_entities)
    {
        for (auto &b : e.brushes)
            shift_brush(b, d);
        if (Vec3 o; read3(e.property("origin"), o))
            e.move([&](Vec3 q) { return q + d; });
    }
    for (auto &m : meshes)
        for (auto &v : m.vertices)
            v.position = terrain_point(vec(v.position) + d);
    if (rest)
        *rest = d;
    if (edges)
    {
        for (auto &l : lines)
        {
            l[0] = l[0] + d;
            l[1] = l[1] + d;
        }
        *edges = std::move(lines);
    }
}
// Footprint (x, y extent) and its centre of a rested payload, from its outline and entity origins.
void footprint(const std::vector<std::array<Vec3, 2>> &edges, const std::vector<Entity> &entities, Vec3 &centre,
               Vec3 &extent)
{
    Vec3 lo{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity(), 0}, hi{-lo.x, -lo.y, 0};
    auto grow = [&](Vec3 v) {
        lo.x = std::min(lo.x, v.x);
        lo.y = std::min(lo.y, v.y);
        hi.x = std::max(hi.x, v.x);
        hi.y = std::max(hi.y, v.y);
    };
    for (const auto &l : edges)
    {
        grow(l[0]);
        grow(l[1]);
    }
    for (const auto &e : entities)
        if (Vec3 o; read3(e.property("origin"), o))
            grow(o);
    if (!(lo.x <= hi.x))
    {
        centre = {};
        extent = {};
        return;
    }
    centre = {(lo.x + hi.x) * .5, (lo.y + hi.y) * .5, 0};
    extent = {hi.x - lo.x, hi.y - lo.y, 0};
}
// Stretches a rested payload across x and y about a centre; height stays.
// Footprint (x, y) about its centre; height (z) from the payload's base, which rests on z = 0.
Vec3 stretch_point(Vec3 q, Vec3 centre, Vec3 k)
{
    return {centre.x + (q.x - centre.x) * k.x, centre.y + (q.y - centre.y) * k.y, q.z * k.z};
}
void stretch(std::vector<Brush> &brushes, std::vector<Entity> &entities, std::vector<TerrainMesh> &terrains,
             std::vector<std::array<Vec3, 2>> *edges, Vec3 centre, Vec3 k)
{
    if (k.x == 1 && k.y == 1 && k.z == 1)
        return;
    auto brush = [&](Brush &b) {
        for (auto &f : b.faces)
            for (auto &p : f.points)
                p = stretch_point(p, centre, k);
    };
    for (auto &b : brushes)
        brush(b);
    for (auto &e : entities)
    {
        for (auto &b : e.brushes)
            brush(b);
        if (Vec3 o; read3(e.property("origin"), o))
            e.move([&](Vec3 q) { return stretch_point(q, centre, k); });
    }
    for (auto &m : terrains)
        for (auto &v : m.vertices)
        {
            v.position = terrain_point(stretch_point(vec(v.position), centre, k));
            v.normal = terrain_point(normalized(Vec3{v.normal.x / k.x, v.normal.y / k.y, v.normal.z / k.z}));
            v.tangent = transformed_tangent(v.tangent, {TerrainPoint{k.x, 0, 0}, TerrainPoint{0, k.y, 0},
                                                        TerrainPoint{0, 0, k.z}});
        }
    if (edges)
        for (auto &l : *edges)
        {
            l[0] = stretch_point(l[0], centre, k);
            l[1] = stretch_point(l[1], centre, k);
        }
}
std::string folded(std::string_view v)
{
    std::string s(v);
    for (auto &c : s)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
// Link GUIDs are read as hexadecimal (map_zipline.cpp all_links): compare without 0x, leading zeros or case.
std::string guid_key(std::string_view v)
{
    if (v.starts_with("0x") || v.starts_with("0X"))
        v.remove_prefix(2);
    while (v.size() > 1 && v.front() == '0')
        v.remove_prefix(1);
    return folded(v);
}
bool guid_field(const std::string &key)
{
    return key == "link_guid" || key.starts_with("link_to_guid_");
}
// Names and link GUIDs a payload defines belong to the payload: any the map already uses get fresh values, and the
// payload's own references to them follow, so placing the same payload again never joins or duplicates links.
// References to names and GUIDs defined outside the payload stay as they are.
// Case-insensitive key test without building a folded copy (the map side walks every property of every entity).
bool key_is(std::string_view key, std::string_view lower)
{
    if (key.size() != lower.size())
        return false;
    for (std::size_t i = 0; i < key.size(); ++i)
        if (char(std::tolower(static_cast<unsigned char>(key[i]))) != lower[i])
            return false;
    return true;
}
bool key_starts(std::string_view key, std::string_view lower)
{
    return key.size() >= lower.size() && key_is(key.substr(0, lower.size()), lower);
}
void localize_links(const Document &doc, std::vector<Entity> &entities)
{
    std::unordered_set<std::string> names, guids, own_names, own_guids;
    auto collect = [](const std::vector<Entity> &from, std::unordered_set<std::string> &n,
                      std::unordered_set<std::string> &g, bool references) {
        for (const auto &e : from)
            for (const auto &[key, value] : e.properties)
            {
                if (value.empty())
                    continue;
                if (key_is(key, "targetname"))
                    n.insert(folded(value));
                else if (key_is(key, "link_guid") || (references && key_starts(key, "link_to_guid_")))
                    g.insert(guid_key(value));
            }
    };
    collect(entities, own_names, own_guids, false);
    // An instance_name belongs to the payload when 1 of its entities links another payload entity (a whole linked
    // set, such as a hover tank): scripts look its parts up by that name. A single part keeps the instance it is in.
    std::unordered_set<std::string> own_instances;
    for (const auto &e : entities)
    {
        const auto instance = e.property("instance_name");
        if (!instance.empty() && std::any_of(e.properties.begin(), e.properties.end(), [&](const auto &kv) {
                return key_starts(kv.first, "link_to_guid_") && own_guids.contains(guid_key(kv.second));
            }))
            own_instances.insert(folded(instance));
    }
    if (own_names.empty() && own_guids.empty())
        return; // the payload defines no name or GUID, so nothing in it can collide with the map
    collect(doc.entities, names, guids, true);
    std::unordered_map<std::string, std::string> name_map, guid_map, instance_map;
    if (!own_instances.empty())
    {
        std::unordered_set<std::string> instances;
        for (const auto &e : doc.entities)
            if (const auto instance = e.property("instance_name"); !instance.empty())
                instances.insert(folded(instance));
        for (const auto &e : entities)
        {
            const auto instance = e.property("instance_name");
            const auto key = folded(instance);
            if (!own_instances.contains(key) || !instances.contains(key) || instance_map.contains(key))
                continue;
            std::string fresh;
            for (std::size_t i = 1;; ++i)
            {
                fresh = instance + "_" + std::to_string(i);
                if (!instances.contains(folded(fresh)) && !own_instances.contains(folded(fresh)))
                    break;
            }
            instances.insert(folded(fresh));
            instance_map.emplace(key, std::move(fresh));
        }
    }
    std::uint64_t next_guid = 1;
    for (const auto &e : entities)
        for (const auto &[key, value] : e.properties)
        {
            const auto k = folded(key);
            if (k == "targetname" && names.contains(folded(value)) && !name_map.contains(folded(value)))
            {
                std::string fresh;
                for (unsigned i = 1;; ++i)
                {
                    fresh = value + "_" + std::to_string(i);
                    if (!names.contains(folded(fresh)) && !own_names.contains(folded(fresh)))
                        break;
                }
                names.insert(folded(fresh));
                own_names.insert(folded(fresh));
                name_map.emplace(folded(value), std::move(fresh));
            }
            else if (k == "link_guid" && !value.empty() && guids.contains(guid_key(value)) &&
                     !guid_map.contains(guid_key(value)))
            {
                char digits[24];
                for (;; ++next_guid)
                {
                    std::snprintf(digits, sizeof digits, "%llx", static_cast<unsigned long long>(next_guid));
                    if (!guids.contains(digits) && !own_guids.contains(digits))
                        break;
                }
                guids.insert(digits);
                own_guids.insert(digits);
                // Keep the source's spelling: its 0x prefix and its zero-padded width.
                const bool prefixed = value.starts_with("0x") || value.starts_with("0X");
                const std::size_t width = value.size() - (prefixed ? 2 : 0);
                std::string fresh = digits;
                if (fresh.size() < width)
                    fresh.insert(0, width - fresh.size(), '0');
                guid_map.emplace(guid_key(value), (prefixed ? value.substr(0, 2) : std::string()) + fresh);
            }
        }
    if (name_map.empty() && guid_map.empty() && instance_map.empty())
        return;
    for (auto &e : entities)
        for (auto &[key, value] : e.properties)
        {
            const auto k = folded(key);
            if (guid_field(k))
            {
                if (const auto it = guid_map.find(guid_key(value)); it != guid_map.end())
                    value = it->second;
            }
            else if (k == "instance_name")
            {
                if (const auto it = instance_map.find(folded(value)); it != instance_map.end())
                    value = it->second;
            }
            else if (k == "targetname" || k == "target" || k == "nextkey")
            {
                if (const auto it = name_map.find(folded(value)); it != name_map.end())
                    value = it->second;
            }
        }
}
// Adds a transformed payload at a world point; the new IDs go to ids.
bool add(Document &doc, const std::vector<Brush> &brushes, const std::vector<Entity> &incoming, Vec3 at,
         std::vector<ObjectId> &ids, std::string &error)
{
    auto entities = incoming;
    localize_links(doc, entities);
    std::size_t need = brushes.size() + entities.size();
    for (const auto &e : entities)
        need += e.brushes.size();
    if (!doc.next_id || doc.next_id > max_next_id || need > max_next_id - doc.next_id)
    {
        error = "Object ID limit reached.";
        return false;
    }
    if (!brushes.empty())
    {
        Entity *world = nullptr;
        for (auto &e : doc.entities)
            if (e.property("classname") == "worldspawn")
            {
                world = &e;
                break;
            }
        if (!world)
        {
            error = "The map has no worldspawn for new brushes.";
            return false;
        }
        for (auto b : brushes)
        {
            b.id = doc.next_id++;
            shift_brush(b, at);
            ids.push_back(b.id);
            world->brushes.push_back(std::move(b));
        }
    }
    for (auto e : entities)
    {
        e.id = doc.next_id++;
        for (auto &b : e.brushes)
        {
            b.id = doc.next_id++;
            shift_brush(b, at);
        }
        if (Vec3 o; read3(e.property("origin"), o))
            e.move([&](Vec3 q) { return q + at; });
        ids.push_back(e.id);
        doc.entities.push_back(std::move(e));
    }
    return true;
}
}
bool placing(const State &s)
{
    return !s.place.empty();
}
void place_refresh(PlaceHologram &p)
{
    placement::transform(p.brushes, p.entities, p.basis, p.shown, p.shown_entities, &p.edges, &p.rest, p.terrains,
                         &p.shown_terrains, p.keeps_height ? 0 : std::numeric_limits<double>::infinity());
    placement::footprint(p.edges, p.shown_entities, p.centre, p.footprint);
    placement::stretch(p.shown, p.shown_entities, p.shown_terrains, &p.edges, p.centre, p.stretch);
    // Process-wide, so a later payload never repeats an earlier one's serial (p may be reset to {} meanwhile).
    static std::uint64_t serial = 0;
    p.shown_serial = ++serial;
}
// Payloads with geometry (brushes, brush entities, terrain) size by dragging across the ground.
bool place_sizable(const PlaceHologram &p)
{
    if (!p.shown.empty() || !p.shown_terrains.empty())
        return true;
    return std::any_of(p.shown_entities.begin(), p.shown_entities.end(),
                       [](const Entity &e) { return !e.brushes.empty(); });
}
// A tool that owns R, X, Y, Z, digits and Enter this frame: the hologram, or a surface tool that turns.
bool owns_turn_keys(const State &s)
{
    return placing(s) || s.authoring == AuthoringMode::Decal;
}
// Starts the hologram; source tags who regenerates it (PlaceHologram::Primitive: the primitives panel).
// An Authoring source keeps its authoring tool (and its panel) active underneath.
void begin_placement(State &s, std::vector<Brush> brushes, std::vector<Entity> entities,
                     int source /* = PlaceHologram::Fixed */, std::vector<TerrainMesh> terrains /* = {} */)
{
    if (source != PlaceHologram::Authoring)
        activate_authoring(s, AuthoringMode::None);
    auto &p = s.place;
    p = {};
    p.brushes = std::move(brushes);
    p.entities = std::move(entities);
    p.terrains = std::move(terrains);
    p.source = source;
    static std::uint64_t armed = 0;
    p.armed_serial = ++armed;
    place_refresh(p);
    if (!p.empty())
        s.status.clear();
}
// Replaces the payload but keeps the turn, for a panel that regenerates the shape.
void update_placement(State &s, std::vector<Brush> brushes, std::vector<Entity> entities,
                      std::vector<TerrainMesh> terrains /* = {} */)
{
    auto &p = s.place;
    p.brushes = std::move(brushes);
    p.entities = std::move(entities);
    p.terrains = std::move(terrains);
    place_refresh(p);
}
void place_turn(PlaceHologram &p, double degrees)
{
    for (auto &v : p.basis)
        v = placement::turn_vector(v, p.axis, degrees);
    place_refresh(p);
}
bool place_live_valid(const State &s)
{
    const auto &selection = s.editor.selection();
    return !s.place_live.empty() && s.editor.revision() == s.place_live_revision &&
           std::is_permutation(s.place_live.begin(), s.place_live.end(), selection.begin(), selection.end());
}
void place_record_live(State &s, std::vector<ObjectId> ids, Vec3 at, const std::array<Vec3, 3> &basis,
                       Vec3 stretch = {1, 1, 1})
{
    std::string error;
    s.editor.select_many(ids, error);
    changed(s);
    s.place_live = std::move(ids);
    s.place_live_revision = s.editor.revision();
    s.place_live_at = at;
    s.place_live_basis = basis;
    s.place_live_stretch = stretch;
}
bool place_payload(State &s, const PlaceHologram &p, std::vector<ObjectId> &ids, std::string &error);
bool primitive_payload(BrushPrimitiveOptions o, std::vector<Brush> &brushes, std::vector<Entity> &entities,
                       std::string &error); // map_editor_place.inl
// The adjust-last-operation box of a placement: where it went, an extra turn, its size when it sizes, and the shape
// parameters of a primitive. The re-run places the same payload again from the starting document.
void place_offer(State &s, const redo_box::Token &token, const PlaceHologram &placed)
{
    if (!placed.shown_terrains.empty())
        return; // terrain tiles add one undo step per tile; their own panel edits them
    using redo_box::number;
    const double step = s.grid > 0 ? s.grid : 1;
    std::vector<redo_box::Field> f{number("Location X", placed.at.x, "u", step / 8),
                                   number("Y", placed.at.y, "u", step / 8), number("Z", placed.at.z, "u", step / 8),
                                   number("Rotate", 0, "\xC2\xB0", 1),
                                   redo_box::choice("Axis", {"X", "Y", "Z"}, placed.axis)};
    const bool sizable = place_sizable(placed);
    if (sizable)
        for (int a = 0; a < 3; ++a)
            f.push_back(number(a == 0 ? "Size X" : a == 1 ? "Y" : "Z",
                               a == 0 ? placed.stretch.x : a == 1 ? placed.stretch.y : placed.stretch.z, {}, .01, 1e-4));
    // A primitive regenerates from its options: only the ones its kind uses.
    const bool primitive = placed.source == PlaceHologram::Primitive;
    const auto options = s.primitives.options;
    const bool ring = options.kind == BrushPrimitiveKind::CurvedWall || options.kind == BrushPrimitiveKind::Arch;
    if (primitive)
    {
        f.push_back(number("Radius", options.radius, "u", step / 8, .01));
        if (options.kind == BrushPrimitiveKind::Cone)
            f.push_back(number("Top radius", options.top_radius, "u", step / 8, 0));
        f.push_back(number("Height", options.height, "u", step / 8, .01));
        if (ring)
        {
            f.push_back(number("Thickness", options.thickness, "u", step / 8, .01));
            f.push_back(number("Start angle", options.start_angle, "\xC2\xB0", 1));
            f.push_back(number("End angle", options.end_angle, "\xC2\xB0", 1));
        }
        f.push_back(number("Segments", options.segments, {}, 1, ring ? 1 : 3,
                           redo_box::unbounded));
    }
    redo_box::offer(
        s, token, primitive ? "Add shape" : "Place", std::move(f),
        [placed, sizable, primitive, ring, options](State &st, const std::vector<redo_box::Field> &f, std::string &error) {
            PlaceHologram r = placed;
            std::size_t i = 5;
            if (sizable)
            {
                r.stretch = {f[i].value, f[i + 1].value, f[i + 2].value};
                i += 3;
            }
            if (primitive)
            {
                auto o = options;
                o.radius = f[i++].value;
                if (o.kind == BrushPrimitiveKind::Cone)
                    o.top_radius = f[i++].value;
                o.height = f[i++].value;
                if (ring)
                {
                    o.thickness = f[i++].value;
                    o.start_angle = f[i++].value;
                    o.end_angle = f[i++].value;
                }
                o.segments = unsigned(std::llround(f[i++].value));
                if (!primitive_payload(o, r.brushes, r.entities, error))
                    return false;
                st.primitives.options = o;
            }
            r.axis = f[4].choice;
            if (std::abs(f[3].value) > 1e-12)
                for (auto &v : r.basis)
                    v = placement::turn_vector(v, r.axis, f[3].value);
            place_refresh(r);
            r.at = {f[0].value, f[1].value, f[2].value};
            std::vector<ObjectId> ids;
            if (!place_payload(st, r, ids, error))
                return false;
            place_record_live(st, std::move(ids), r.at, r.basis, r.stretch);
            return true;
        });
}
bool place_commit(State &s)
{
    const auto token = redo_box::begin(s);
    std::vector<ObjectId> ids;
    std::string error;
    {
        StallTimer t{"place:payload"};
        if (!place_payload(s, s.place, ids, error))
        {
            s.status = error;
            return false;
        }
    }
    StallTimer t{"place:record"};
    place_record_live(s, std::move(ids), s.place.at, s.place.basis, s.place.stretch);
    place_offer(s, token, s.place);
    return true;
}
// Adds the hologram's shown payload at p.at. False with the reason when the map refused it.
bool place_payload(State &s, const PlaceHologram &p, std::vector<ObjectId> &ids, std::string &error)
{
    auto world = p.shown;
    auto world_entities = p.shown_entities;
    for (auto &b : world)
        placement::shift_brush(b, p.at);
    for (auto &e : world_entities)
    {
        for (auto &b : e.brushes)
            placement::shift_brush(b, p.at);
        if (Vec3 o; placement::read3(e.property("origin"), o))
            e.move([&](Vec3 q) { return q + p.at; });
    }
    if (p.finish)
        p.finish(world, world_entities, [&](Vec3 q) {
            return placement::stretch_point(placement::apply(p.basis, q) + p.rest, p.centre, p.stretch) + p.at;
        });
    if (!world.empty() || !world_entities.empty())
    {
        // Insert only the new objects: no document copy, no whole-map re-validation or diff (placement::add rules:
        // links localized against the map, origins in canonical text).
        placement::localize_links(s.editor.document(), world_entities);
        for (auto &e : world_entities)
            if (Vec3 o; placement::read3(e.property("origin"), o))
                e.set_property("origin", placement::text3(o));
        if (!s.editor.insert_entities(std::move(world), std::move(world_entities), ids, error))
            return false;
    }
    for (auto m : p.shown_terrains)
    {
        for (auto &v : m.vertices)
            v.position = placement::terrain_point(placement::vec(v.position) + p.at);
        if (const auto id = s.editor.add_terrain(std::move(m), error))
            ids.push_back(id);
        else
            return false;
    }
    return true;
}
// Rebuilds the last placed payload (still selected, nothing else edited since) from a regenerated source, keeping
// where it was placed and how it was turned. One undo step.
bool place_rebuild_live(State &s, const std::vector<Brush> &brushes, const std::vector<Entity> &entities)
{
    if (!place_live_valid(s))
        return false;
    std::vector<Brush> shown;
    std::vector<Entity> shown_entities;
    std::vector<std::array<Vec3, 2>> outline;
    placement::transform(brushes, entities, s.place_live_basis, shown, shown_entities, &outline);
    {
        Vec3 centre, extent;
        placement::footprint(outline, shown_entities, centre, extent);
        std::vector<TerrainMesh> none;
        placement::stretch(shown, shown_entities, none, nullptr, centre, s.place_live_stretch);
    }
    auto doc = s.editor.document();
    const auto &old = s.place_live;
    const auto gone = [&](ObjectId id) {
        return std::find(old.begin(), old.end(), id) != old.end();
    };
    doc.entities.erase(
        std::remove_if(doc.entities.begin(), doc.entities.end(), [&](const Entity &e) { return gone(e.id); }),
        doc.entities.end());
    for (auto &e : doc.entities)
        e.brushes.erase(std::remove_if(e.brushes.begin(), e.brushes.end(), [&](const Brush &b) { return gone(b.id); }),
                        e.brushes.end());
    std::vector<ObjectId> ids;
    std::string error;
    if (!placement::add(doc, shown, shown_entities, s.place_live_at, ids, error) ||
        !s.editor.apply_document(std::move(doc), error))
    {
        s.status = error;
        return false;
    }
    place_record_live(s, std::move(ids), s.place_live_at, s.place_live_basis, s.place_live_stretch);
    return true;
}
// The standard turn keys: X / Y / Z choose the axis (when the tool has axes), R / Shift+R turn 90, typed degrees +
// Enter turn by that amount. Returns the degrees to turn this frame.
double turn_keys(int *axis, std::string &typed, bool hovered)
{
    map_shortcuts_set_scope("place", true);
    const char *axis_ids[] = {"place.axis_x", "place.axis_y", "place.axis_z"};
    if (axis)
        for (int a = 0; a < 3; ++a)
            if (shortcut_pressed(axis_ids[a]))
                *axis = a;
    double turn = 0;
    if (shortcut_pressed("place.rotate"))
        turn += 90;
    if (shortcut_pressed("place.rotate_back"))
        turn -= 90;
    if (hovered)
        type_number_keys(typed);
    if (!typed.empty() && shortcut_pressed("place.turn_typed"))
    {
        turn += typed_number(typed).value_or(0);
        typed.clear();
    }
    return turn;
}
// The one hint line of a turning tool; axis is null for a tool that turns about the surface.
void turn_hint(ImDrawList *draw, ImVec2 origin, ImVec2 size, const int *axis, const std::string &typed)
{
    const char *axes[] = {"X", "Y", "Z"};
    const std::string on = axis ? std::string(" on ") + axes[*axis] : std::string();
    const std::string hint =
        typed.empty()
            ? (axis ? std::string("Turn axis ") + axes[*axis] + "    " : std::string()) +
                  shortcut_label("place.rotate") + " turns    Type degrees    Shift places more    Esc ends"
            : std::string("Turn ") + typed + " degrees" + on + "    " + shortcut_label("place.turn_typed") + " applies";
    draw->AddText({origin.x + studio_px(12), origin.y + size.y - studio_px(52)}, IM_COL32(255, 196, 104, 255),
                  hint.c_str());
}
// Ends the hologram; an authoring tool that owns it ends with it.
void end_placement(State &s)
{
    const bool tool = s.place.source == PlaceHologram::Authoring;
    // The panel's own wireframe sits at the stale start pivot; once the hologram is gone it would linger frozen at the
    // camera.
    if (s.place.source == PlaceHologram::Primitive)
        s.primitives.show_preview = false;
    s.place = {};
    // A reason about the hologram that is gone no longer holds.
    if (!s.place_reason.empty() && s.status == s.place_reason)
        s.status.clear();
    s.place_reason.clear();
    s.place_moved = false;
    if (tool)
        activate_authoring(s, AuthoringMode::None);
}
// One placement per click: the placed object stays selected for editing. Shift keeps the hologram for another.
void place_once(State &s)
{
    if (place_commit(s) && !ImGui::GetIO().KeyShift)
        end_placement(s);
}
// A point entity of this class (and these keys) through the hologram: it follows the cursor, a click places it.
void arm_entity_placement(State &s, Entity e)
{
    e.set_property("origin", "0 0 0");
    const auto name = e.property("classname");
    begin_placement(s, {}, {std::move(e)});
    s.place.entity_keys = true;
    s.status = "Click to place " + name + ". Esc cancels.";
}
// What a tool adds to a copy of the map; empty, with the reason in message, when it adds nothing.
static std::vector<Entity> staged_entities(State &s, const std::function<bool(Editor &, std::string &)> &place,
                                           std::string &message)
{
    Editor scratch;
    if (!scratch.apply_document(s.editor.document(), message))
        return {};
    const auto first = scratch.document().next_id;
    if (!place(scratch, message))
        return {};
    std::vector<Entity> added;
    for (const auto &e : scratch.document().entities)
        if (e.id >= first)
            added.push_back(e);
    if (added.empty())
        message = "The tool added nothing to place.";
    return added;
}
// Settings changed while the hologram is up: the same tool runs again and the hologram keeps its turn.
bool refresh_staged_placement(State &s, const std::function<bool(Editor &, std::string &)> &place, std::string &message)
{
    auto added = staged_entities(s, place, message);
    if (added.empty())
        return false;
    update_placement(s, {}, std::move(added));
    return true;
}
// Any tool that adds to the map (gameplay presets, towers, linked sets) places through the hologram: the tool runs on
// a scratch copy of the map around the world origin, and what it added becomes the payload. The copy lets the tool
// check and reserve names and links against the real map. point_keys name further keys that hold payload points
// besides origin; they follow the placement too. Returns false (with the tool's message) when the tool refused.
bool begin_staged_placement(State &s, const std::function<bool(Editor &, std::string &)> &place, std::string &message,
                            std::vector<std::string> point_keys)
{
    auto added = staged_entities(s, place, message);
    if (added.empty())
        return false;
    begin_placement(s, {}, std::move(added));
    // The tool built around the world origin, so z=0 is its ground: a rope hung above it stays that high.
    s.place.keeps_height = true;
    place_refresh(s.place);
    if (!point_keys.empty())
        s.place.finish = [keys = std::move(point_keys)](std::vector<Brush> &, std::vector<Entity> &world,
                                                        const std::function<Vec3(Vec3)> &to_world) {
            for (auto &e : world)
                for (const auto &key : keys)
                    if (Vec3 q; placement::read3(e.property(key), q))
                        e.set_property(key, placement::text3(to_world(q)));
        };
    s.status = "Click to place. R turns, Shift keeps placing, Esc cancels.";
    message = s.status;
    return true;
}
PlaceDrag &place_drag()
{
    static PlaceDrag d;
    return d;
}
// Starts the drag for the previous list item; arm runs once, when the drag begins.
void place_drag_source(State &s, const char *label, const std::function<void()> &arm)
{
    if (!ImGui::BeginDragDropSource())
        return;
    if (!ImGui::GetDragDropPayload())
    {
        auto &d = place_drag();
        d = {};
        d.prior = s.authoring;
        d.prior_page = s.authoring_page;
        arm();
        d.armed = true;
        d.decal = s.authoring == AuthoringMode::Decal && d.prior != AuthoringMode::Decal;
    }
    const int tag = 1;
    ImGui::SetDragDropPayload(place_payload_type, &tag, sizeof tag);
    ImGui::TextUnformatted(label);
    ImGui::EndDragDropSource();
    if (const auto *payload = ImGui::GetDragDropPayload())
        place_drag().source = payload->SourceId;
}
// The viewport follows an armed drag with the cursor even though the drag source holds the mouse.
bool place_drag_hover(const State &s)
{
    return place_drag().armed && ImGui::GetDragDropPayload() && (placing(s) || s.authoring == AuthoringMode::Decal);
}
// A drop on the viewport. Returns true when an armed drag was handled here (placed, or already cancelled); false hands
// the drop to the surface target (materials, and decals that stamp onto the face under the cursor).
bool place_drag_drop(State &s, ImVec2 origin, ImVec2 size)
{
    const auto d = place_drag();
    place_drag() = {};
    if (!d.armed)
        return false;
    if (placing(s))
    {
        if (cursor_point(s, origin, size, s.place.at))
            place_once(s);
        return true;
    }
    return !(d.decal && s.authoring == AuthoringMode::Decal);
}
// A drag that ended anywhere but the viewport cancels what it armed.
void place_drag_cancel(State &s)
{
    auto &d = place_drag();
    if (!d.armed || ImGui::GetDragDropPayload())
        return;
    const auto prior = d.prior;
    const int page = d.prior_page;
    d = {};
    if (placing(s))
        end_placement(s);
    if (s.authoring != prior || s.authoring_page != page)
    {
        activate_authoring(s, prior);
        s.authoring_page = page;
    }
}
// Says why the hologram is not where the cursor points, once per change; clears only its own status line.
void place_note(State &s, std::string reason)
{
    if (reason == s.place_reason)
        return;
    if (!s.place_reason.empty() && s.status == s.place_reason)
        s.status.clear();
    s.place_reason = std::move(reason);
    if (!s.place_reason.empty())
        s.status = s.place_reason;
}
// What a collision owner is called in a status line: an entity's class, name and model; else a terrain mesh.
std::string place_blocker_name(const State &s, ObjectId owner)
{
    const auto &doc = s.editor.document();
    if (const auto ei = s.editor.entity_holding(owner); ei < doc.entities.size())
    {
        const auto &e = doc.entities[ei];
        std::string name = e.property("classname");
        if (const auto target = e.property("targetname"); !target.empty())
            name += " '" + target + "'";
        if (const auto model = e.property("model"); !model.empty() && model.front() != '*')
            name += " (" + std::filesystem::path(model).filename().string() + ")";
        return name.empty() ? "an entity" : name;
    }
    return "a terrain mesh";
}
// With Collide on, the hologram is pushed to contact instead of sinking into anything, like a moved selection: its
// brushes, entity volumes and terrain against every brush, entity volume and terrain mesh in the document. Objects
// that hold the aimed surface point inside them (a large model's bounds, a brush volume, a sky miniature) do not
// push it away from the cursor: the spot was chosen inside them. Any remaining push is shown, never silent.
void place_resolve_solid(State &s, const Vec3 *aim)
{
    auto &p = s.place;
    s.place_moved = false;
    if (!s.move_solid || (p.shown.empty() && p.shown_entities.empty() && p.shown_terrains.empty()))
    {
        place_note(s, {});
        return;
    }
    // The payload against the move universe kept for this map (built on a worker, shared with moves): begun again
    // only for a new payload, or when the universe changed (worker adopt, edit, a move in between).
    auto &c = s.move_collider;
    if (s.place_collider_serial != p.shown_serial || s.place_collider_stamp != c.stamp())
    {
        c.begin_external(s.editor, move_sources_key(s), p.shown, p.shown_entities, p.shown_terrains,
                         [&] { return move_sources(s); });
        s.place_collider_serial = p.shown_serial;
        s.place_collider_stamp = c.stamp();
        s.place_valid = false;
    }
    if (!c.active())
    {
        place_note(s, {});
        return;
    }
    const auto &doc = s.editor.document();
    if (aim)
        c.aim(doc, *aim);
    // Any direction: the shortest push lifts it off a slope and slides it out of a wall.
    const Vec3 free[] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    const Vec3 wanted = p.at;
    bool adjusted = false;
    p.at = c.resolve(doc, p.at, free, s.place_valid ? s.place_valid_at : p.at, &adjusted);
    s.place_valid = !c.penetrates(doc, p.at);
    s.place_valid_at = p.at;
    const double moved = length(p.at - wanted);
    if (!adjusted || moved < move_contact_slack)
    {
        place_note(s, {});
        return;
    }
    s.place_wanted = wanted;
    s.place_moved = true;
    const auto owner = c.blocker(doc, wanted);
    const auto who = owner ? place_blocker_name(s, owner) : std::string("another object");
    char units[32];
    std::snprintf(units, sizeof units, "%.0f", moved);
    place_note(s, s.place_valid ? "Collide moved the placement " + std::string(units) + " units clear of " + who +
                                      ". Turn Collide off to place it at the cursor."
                                : "Collide found no clear spot at the cursor: " + who +
                                      " is in the way. Turn Collide off to place it at the cursor.");
}
namespace tool_kit // map_editor_tool_kit.inl
{
}
// Height of the turned payload as it rests on z = 0, before any height stretch (0 = flat, nothing to lift).
double place_payload_height(const PlaceHologram &p)
{
    if (p.shown.empty() && std::none_of(p.shown_entities.begin(), p.shown_entities.end(),
                                        [](const Entity &e) { return !e.brushes.empty(); }))
        return 0;
    double top = 0;
    for (const auto &e : p.edges)
        top = std::max({top, e[0].z, e[1].z});
    return p.stretch.z > 0 ? top / p.stretch.z : 0;
}
// The hologram's current size: footprint times its stretch, height from the base.
Vec3 place_size(const PlaceHologram &p)
{
    return {p.footprint.x * p.stretch.x, p.footprint.y * p.stretch.y, place_payload_height(p) * p.stretch.z};
}
void placement_input(State &s, bool &hovered, ImVec2 origin, ImVec2 size)
{
    auto &p = s.place;
    if (p.empty())
        return;
    map_shortcuts_set_scope("place", true);
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    {
        if (p.lifting)
        {
            // Esc while pulling height drops the dragged size; the hologram stays.
            p.lifting = false;
            p.stretch = {1, 1, 1};
            place_refresh(p);
            return;
        }
        end_placement(s);
        return;
    }
    if (const double turn = turn_keys(&p.axis, p.typed, hovered); turn != 0)
        place_turn(p, turn);
    {
        std::size_t loaded = 0;
        for (const auto &e : p.entities)
            loaded += placement::entity_model(e) != nullptr;
        if (loaded != p.models_loaded)
        {
            p.models_loaded = loaded;
            place_refresh(p);
        }
    }
    // Pull height: after a base drag, moving the cursor sets the height (along the payload's up axis, from any camera
    // angle); a click or Enter places it. The payload's own height is where it starts.
    if (p.lifting)
    {
        hovered = false;
        const double grid = s.move_grid && s.grid > 0 ? double(s.grid) : 0., step = grid > 0 ? grid : 1.;
        double height = p.lift_base + tool_kit::axis_drag_units(p.lift_mouse, p.lift_per_unit);
        if (grid > 0)
            height = std::round(height / grid) * grid;
        height = std::max(height, step);
        if (const double k = height / p.lift_base; k != p.stretch.z)
        {
            p.stretch.z = k;
            place_refresh(p);
        }
        ImGui::SetMouseCursor(tool_kit::axis_cursor(p.lift_per_unit));
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
            ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false))
        {
            p.lifting = false;
            place_once(s);
            if (placing(s))
            {
                p.stretch = {1, 1, 1};
                place_refresh(p);
            }
        }
        return;
    }
    // Drag to size: press sets a footprint corner on the ground, the drag spans it, then the height follows the cursor
    // until a click (see lifting); a click without a drag places the payload at its own size.
    if (p.sizing)
    {
        hovered = false;
        if (!p.dragged && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
            p.dragged = true;
        if (p.dragged)
        {
            const auto mouse = ImGui::GetIO().MousePos;
            const auto ray = normalized(s.camera.forward() +
                                        s.camera.right() * ((mouse.x - origin.x - size.x * .5) / (size.y * .8660254)) -
                                        s.camera.up() * ((mouse.y - origin.y - size.y * .5) / (size.y * .8660254)));
            if (std::abs(ray.z) > 1e-9)
            {
                const double t = (p.anchor.z - s.camera.eye.z) / ray.z;
                if (t > 0)
                {
                    Vec3 hit = s.camera.eye + ray * t;
                    if (s.move_grid && s.grid > 0)
                    {
                        hit.x = std::round(hit.x / s.grid) * s.grid;
                        hit.y = std::round(hit.y / s.grid) * s.grid;
                    }
                    const double step = s.grid > 0 ? double(s.grid) : 1.;
                    const Vec3 lo{std::min(p.anchor.x, hit.x), std::min(p.anchor.y, hit.y), 0},
                        hi{std::max(p.anchor.x, hit.x), std::max(p.anchor.y, hit.y), 0};
                    p.stretch = {p.footprint.x > 0 ? std::max(hi.x - lo.x, step) / p.footprint.x : 1.,
                                 p.footprint.y > 0 ? std::max(hi.y - lo.y, step) / p.footprint.y : 1., 1};
                    place_refresh(p);
                    p.at = {(lo.x + hi.x) * .5 - p.centre.x, (lo.y + hi.y) * .5 - p.centre.y, p.anchor.z};
                }
            }
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            p.sizing = false;
            if (const double base = place_payload_height(p); p.dragged && base > 0)
            {
                p.lifting = true;
                p.lift_base = base;
                p.lift_mouse = ImGui::GetIO().MousePos;
                p.lift_per_unit = tool_kit::axis_pixels_per_unit(
                    s.camera, p.at + Vec3{p.centre.x, p.centre.y, base}, {0, 0, 1}, origin, size);
                s.status = "Move the cursor to set the height, then click to place. Esc cancels the size.";
                return;
            }
            place_once(s);
            if (placing(s))
            {
                p.stretch = {1, 1, 1};
                place_refresh(p);
            }
        }
        return;
    }
    Vec3 aim;
    p.ready = hovered && !s.flying && cursor_point(s, origin, size, p.at, &aim);
    if (!p.ready)
    {
        s.place_moved = false;
        // Over the viewport with nothing under the cursor: say so instead of hiding the hologram silently.
        place_note(s, hovered && !s.flying
                          ? "Nothing to place on under the cursor: no surface there, and the ground plane (z 0) is "
                            "not in that direction."
                          : std::string());
        return;
    }
    place_resolve_solid(s, &aim);
    hovered = false;
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    {
        if (place_sizable(p))
        {
            p.sizing = true;
            p.dragged = false;
            p.anchor = p.at;
        }
        else
            place_once(s);
    }
}
void placement_draw(const State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    const auto &p = s.place;
    if (p.empty())
        return;
    // Collide could not clear the spot: the hologram shows as blocked (see place_reason in the status bar).
    const bool blocked = s.place_moved && !s.place_valid;
    const ImU32 color = blocked ? IM_COL32(255, 92, 81, 210) : IM_COL32(255, 184, 81, 210);
    const float width = studio_px(1.5f);
    if (p.ready)
    {
        auto line = [&](Vec3 a, Vec3 b) {
            ImVec2 u, v;
            if (project(s.camera, a + p.at, origin, size, u) && project(s.camera, b + p.at, origin, size, v))
                draw->AddLine(u, v, color, width);
        };
        // Collide moved it off the cursor: a line from the cursor spot to where it went.
        if (s.place_moved)
        {
            ImVec2 u, v;
            if (project(s.camera, s.place_wanted, origin, size, u))
            {
                draw->AddCircle(u, studio_px(4.f), color, 0, width);
                if (project(s.camera, p.at, origin, size, v))
                    draw->AddLine(u, v, color, width);
            }
        }
        for (const auto &e : p.edges)
            line(e[0], e[1]);
        static MarkerDefaultsCache cache;
        for (const auto &e : p.shown_entities)
        {
            Vec3 o;
            if (!e.brushes.empty() || !placement::read3(e.property("origin"), o))
                continue;
            if (const auto model = placement::entity_model(e))
            {
                auto frame = placement::model_frame(e);
                frame.origin = frame.origin + p.at;
                if (model_hologram(s, model, frame, color, draw, origin, size))
                    continue;
            }
            const auto style = marker_style(cache, e, e.property("classname"), s.effects.marker_size);
            const Vec3 lo = o + style.mins, hi = o + style.maxs;
            for (int i = 0; i < 8; ++i)
                for (int a = 0; a < 3; ++a)
                    if (!(i & (1 << a)))
                    {
                        const int j = i | (1 << a);
                        line({i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z},
                             {j & 1 ? hi.x : lo.x, j & 2 ? hi.y : lo.y, j & 4 ? hi.z : lo.z});
                    }
            if (style.oriented)
                line(o, o + placement::angle_axes(style.angles)[0] * std::max(style.maxs.x - style.mins.x, 1.));
        }
    }
    if (p.lifting || (p.sizing && p.dragged))
        tool_kit::size_readout(draw, place_size(p));
    turn_hint(draw, origin, size, &p.axis, p.typed);
}
// Terrain tiles place through the hologram: a flat grid centred on the cursor.
void add_terrain(State &s)
{
    auto mesh =
        make_flat_terrain_grid(unsigned(s.terrain_cells), unsigned(s.terrain_cells), s.terrain_spacing, s.material);
    mesh.uv_projection.emplace();
    Vec3 low{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity(), 0},
        high{-low.x, -low.y, 0};
    for (const auto &v : mesh.vertices)
    {
        low.x = std::min(low.x, v.position.x);
        low.y = std::min(low.y, v.position.y);
        high.x = std::max(high.x, v.position.x);
        high.y = std::max(high.y, v.position.y);
    }
    const Vec3 centre{(low.x + high.x) * .5, (low.y + high.y) * .5, 0};
    for (auto &v : mesh.vertices)
        v.position = placement::terrain_point(placement::vec(v.position) - centre);
    std::vector<TerrainMesh> terrains;
    terrains.push_back(std::move(mesh));
    begin_placement(s, {}, {}, PlaceHologram::Fixed, std::move(terrains));
}
// The particle tool's hologram: its emitter follows the cursor while the tool and an effect are chosen.
void particle_placement(State &s)
{
    if (s.authoring != AuthoringMode::Particles || s.particle.effect_name.empty())
        return;
    std::ostringstream scale;
    scale.imbue(std::locale::classic());
    scale.precision(17);
    scale << s.particle.scale;
    Entity e;
    e.set_property("classname", "info_particle_system");
    e.set_property("effect_name", s.particle.effect_name);
    e.set_property("start_active", s.particle.start_active ? "1" : "0");
    e.set_property("scale", scale.str());
    e.set_property("origin", "0 0 0");
    if (!placing(s))
        begin_placement(s, {}, {std::move(e)}, PlaceHologram::Authoring);
    else if (s.place.source == PlaceHologram::Authoring &&
             !(s.place.entities.size() == 1 && s.place.entities[0].properties == e.properties))
        update_placement(s, {}, {std::move(e)});
}

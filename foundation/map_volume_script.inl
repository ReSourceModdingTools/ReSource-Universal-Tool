// Debug drawing of a map's volumes in game (map_scripts.inl includes this in its namespace, before compile()).
// worldspawn _resource_show_volumes "1": the client draws the edges of every volume near the player with its name.
//   brush volumes   any entity whose class the entity schema lists as a non-solid volume (triggers, fog, water)
//   plane volumes   recovered triggers, through the collision the compiler writes for them
//   radius volumes  any entity without brushes that has a radius (sounds, soundscapes)
// The shape is the volume's own geometry and the color comes from its class, so new classes need nothing here.
// The game draws the lines only while enable_debug_overlays is on, and the names only while
// enable_debug_text_overlays is on; both are cheat settings of the player.
constexpr std::string_view volume_runtime = R"SQ(
void function ResourceMap_ShowVolume( array<vector> ends, vector center, float reach, string name, int r, int g, int b )
{
    const float STEP = 1.0 // volumes do not move
    // 2 ticks longer than a step, so the lines never blink and are almost never drawn twice
    float shown = STEP + IntervalPerTick() * 2
    wait RandomFloatRange( 0.0, STEP )
    while ( true )
    {
        entity player = GetLocalViewPlayer()
        if ( IsValid( player ) && GetConVarBool( "enable_debug_overlays" ) && Distance( player.EyePosition(), center ) <= reach )
        {
            for ( int i = 0; i + 1 < ends.len(); i += 2 )
                DebugDrawLine( ends[i], ends[i + 1], r, g, b, true, shown )
            DebugDrawText( center, name, false, shown )
        }
        wait STEP
    }
}
)SQ";
using VolumeEdge = std::pair<Vec3, Vec3>;
// Edges between faces that lie in 1 plane (the triangulation of a flat side) are not part of the outline.
void hull_edges(const bsp::TriggerHull &hull, Vec3 origin, std::vector<VolumeEdge> &out)
{
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::vector<Vec3>> normals;
    for (const auto &f : hull.faces)
    {
        const Vec3 a = hull.vertices.at(f[0]), u = hull.vertices.at(f[1]) - a, v = hull.vertices.at(f[2]) - a;
        Vec3 n{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
        if (const double size = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z); size > 0)
            n = {n.x / size, n.y / size, n.z / size};
        for (std::size_t i = 0; i < 3; ++i)
        {
            const auto p = f[i], q = f[(i + 1) % 3];
            normals[{std::min(p, q), std::max(p, q)}].push_back(n);
        }
    }
    for (const auto &[ends, n] : normals)
        if (n.size() != 2 || n[0].x * n[1].x + n[0].y * n[1].y + n[0].z * n[1].z < 0.9999)
            out.push_back({hull.vertices[ends.first] + origin, hull.vertices[ends.second] + origin});
}
void brush_edges(const Brush &brush, std::vector<VolumeEdge> &out)
{
    std::vector<FacePolygon> faces;
    std::string error;
    if (!polygons(brush, faces, error))
        return;
    // Every edge belongs to 2 faces, which run along it in opposite directions.
    for (const auto &face : faces)
        for (std::size_t i = 0; i < face.vertices.size(); ++i)
        {
            const Vec3 a = face.vertices[i], b = face.vertices[(i + 1) % face.vertices.size()];
            if (std::tie(a.x, a.y, a.z) < std::tie(b.x, b.y, b.z))
                out.push_back({a, b});
        }
}
void sphere_edges(Vec3 center, double radius, std::vector<VolumeEdge> &out)
{
    constexpr int segments = 32; // roundness of the drawn circles
    const auto at = [&](int axis, int i) {
        const double t = 6.283185307179586 * i / segments, c = radius * std::cos(t), s = radius * std::sin(t);
        return center + (axis == 0 ? Vec3{0, c, s} : axis == 1 ? Vec3{c, 0, s} : Vec3{c, s, 0});
    };
    for (int axis = 0; axis < 3; ++axis)
        for (int i = 0; i < segments; ++i)
            out.push_back({at(axis, i), at(axis, i + 1)});
}
// A fully saturated color whose hue follows from the class name alone (FNV-1a).
std::array<int, 3> volume_color(std::string_view classname)
{
    std::uint32_t hash = 2166136261u;
    for (unsigned char c : classname)
        hash = (hash ^ c) * 16777619u;
    const double hue = (hash % 3600) / 600.0;
    const auto channel = [&](double shift) {
        const double k = std::fmod(shift + hue, 6.0);
        return int(std::lround(255 * (1 - std::clamp(std::min(k, 4 - k), 0.0, 1.0))));
    };
    return {channel(5), channel(3), channel(1)};
}
// Titles of the drawn volumes by entity; empty while the map does not draw them.
std::map<ObjectId, std::string> volume_titles(const Document &document)
{
    std::map<ObjectId, std::string> titles;
    const auto world = std::find_if(document.entities.begin(), document.entities.end(),
                                    [](const Entity &e) { return rb_is_world_class_s3(e.property("classname")); });
    if (world == document.entities.end() || world->property(show_volumes_key) != "1")
        return titles;
    for (const auto &e : document.entities)
        if (auto title = e.property(volume_title_key); !title.empty())
            titles.emplace(e.id, std::move(title));
    for (const auto &a : document.annotations) // the first line of the note on an entity names it best
        if (a.target && !a.text.empty())
            titles.try_emplace(a.target, a.text.substr(0, a.text.find('\n')));
    return titles;
}
void volume_script_output(const Document &document, std::map<std::string, std::string> &shipped_code,
                          std::map<std::string, std::string> &shipped_start)
{
    const auto world = std::find_if(document.entities.begin(), document.entities.end(),
                                    [](const Entity &e) { return rb_is_world_class_s3(e.property("classname")); });
    if (world == document.entities.end() || world->property(show_volumes_key) != "1")
        return;
    const auto titles = volume_titles(document);
    std::string functions, starts;
    std::size_t index = 0;
    for (const auto &e : document.entities)
    {
        const auto cls = e.property("classname");
        if (rb_is_world_class_s3(cls))
            continue;
        std::vector<VolumeEdge> edges;
        std::string error;
        if (bsp::has_trigger_planes(e))
        {
            std::vector<std::uint8_t> collision;
            CompileBounds bounds;
            std::vector<bsp::TriggerHull> hulls;
            if (bsp::encode_trigger_halfspaces(e, collision, bounds, error) &&
                bsp::decode_trigger_collision(collision, hulls, error))
                for (const auto &hull : hulls)
                    hull_edges(hull, e.origin(), edges);
        }
        else if (!e.brushes.empty() && rb_class_is_s3("non_solid_volume", cls))
        {
            for (const auto &b : e.brushes)
                brush_edges(b, edges);
        }
        else if (const auto text = e.property("radius"); e.brushes.empty() && !text.empty())
        {
            char *end = nullptr;
            const double radius = std::strtod(text.c_str(), &end);
            if (end != text.c_str() && std::isfinite(radius) && radius > 0)
                sphere_edges(e.origin(), radius, edges);
        }
        if (edges.empty())
            continue;
        Vec3 lo = edges.front().first, hi = lo;
        std::string lines;
        const auto add = [&](const Vec3 &p) {
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
            lines += "    ends.append( " + vector_literal({p.x, p.y, p.z}) + " )\n";
        };
        for (const auto &[a, b] : edges)
            add(a), add(b);
        const double half =
            std::sqrt(std::pow(hi.x - lo.x, 2) + std::pow(hi.y - lo.y, 2) + std::pow(hi.z - lo.z, 2)) / 2;
        const auto title = titles.find(e.id);
        auto name = title != titles.end() ? title->second : e.property("targetname");
        if (name.empty())
            name = cls;
        else if (name != cls)
            name += " (" + cls + ")";
        const auto color = volume_color(cls);
        const auto function = "ResourceMap_Volume" + std::to_string(index++);
        functions += "\nvoid function " + function + "()\n{\n    array<vector> ends\n" + lines +
                     "    thread ResourceMap_ShowVolume( ends, " +
                     vector_literal({(lo.x + hi.x) / 2, (lo.y + hi.y) / 2, (lo.z + hi.z) / 2}) + ", " +
                     number(half + volume_draw_reach) + ", " + squirrel_string(name) + ", " + std::to_string(color[0]) +
                     ", " + std::to_string(color[1]) + ", " + std::to_string(color[2]) + " )\n}\n";
        starts += "    AddCallback_EntitiesDidLoad( " + function + " )\n";
    }
    if (starts.empty())
        return;
    shipped_code["CLIENT"] += std::string(volume_runtime) + functions;
    shipped_start["CLIENT"] += starts;
}

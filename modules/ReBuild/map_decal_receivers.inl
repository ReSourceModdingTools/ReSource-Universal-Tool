// Included in map_editor.cpp. Query the installed full-resolution picking
// geometry once on release. No references escape synchronous projection.
// Receivers for any projection (placement, live sizing, re-projecting a placed decal): world surfaces only.
DecalQuery viewport_decal_query(State &s)
{
    return [&s](Vec3 low, Vec3 high, const DecalEmit &emit) {
        const auto &g = s.geometry();
        const auto &doc = s.editor.document();
        std::unordered_map<ObjectId, const TerrainMesh *> meshes;
        for (const auto &mesh : doc.terrains)
            meshes.emplace(mesh.id, &mesh);
        std::vector<std::size_t> candidates;
        auto visit = [&](auto &&self, std::uint32_t index) -> void {
            const auto &node = g.pick_nodes[index];
            if (node.high.x < low.x || node.high.y < low.y || node.high.z < low.z || node.low.x > high.x ||
                node.low.y > high.y || node.low.z > high.z)
                return;
            if (!node.count)
            {
                self(self, node.left);
                self(self, node.right);
                return;
            }
            for (auto i = node.begin; i < node.begin + node.count; ++i)
                candidates.push_back(g.pick_indices[i]);
        };
        if (!g.pick_nodes.empty() && g.pick_indices.size() <= g.triangles.size())
        {
            visit(visit, 0);
            // Triangles of per-object splices follow the BVH's (already ascending).
            for (auto i = g.pick_indices.size(); i < g.triangles.size(); ++i)
            {
                const auto &t = g.triangles[i];
                if (std::max({t.a.x, t.b.x, t.c.x}) >= low.x && std::min({t.a.x, t.b.x, t.c.x}) <= high.x &&
                    std::max({t.a.y, t.b.y, t.c.y}) >= low.y && std::min({t.a.y, t.b.y, t.c.y}) <= high.y &&
                    std::max({t.a.z, t.b.z, t.c.z}) >= low.z && std::min({t.a.z, t.b.z, t.c.z}) <= high.z)
                    candidates.push_back(i);
            }
            std::sort(candidates.begin(), candidates.end());
        }
        else
        {
            candidates.resize(g.triangles.size());
            std::iota(candidates.begin(), candidates.end(), std::size_t{});
        }
        for (const auto index : candidates)
        {
            const auto &t = g.triangles[index];
            if (t.trigger_volume || !g.surface_ids.contains(t.id))
                continue;
            if (auto it = meshes.find(t.id); it != meshes.end())
            {
                const auto &mesh = *it->second;
                if (!mesh.receives_decals || mesh.kind != TerrainMeshKind::Surface)
                    continue;
                const auto range =
                    std::lower_bound(g.terrain_ranges.begin(), g.terrain_ranges.end(), index,
                                     [](const TerrainRange &r, std::size_t i) { return r.first + r.count <= i; });
                if (range == g.terrain_ranges.end() || range->id != t.id || index < range->first)
                    throw std::runtime_error("Stale terrain receiver range");
                const auto &indices = mesh.triangles.at(index - range->first).indices;
                emit({mesh.vertices.at(indices[0]), mesh.vertices.at(indices[1]), mesh.vertices.at(indices[2])});
            }
            else if (t.face_index != std::numeric_limits<std::size_t>::max())
            {
                const auto n = normalized(cross(t.b - t.a, t.c - t.a));
                auto corner = [&](Vec3 p) {
                    return TerrainVertex{{p.x, p.y, p.z}, {}, {n.x, n.y, n.z}};
                };
                emit({corner(t.a), corner(t.b), corner(t.c)});
            }
        }
    };
}
// The texture's natural world size (material mapping size x texture scale); false while the material is not loaded.
bool decal_texture_size(const State &s, const std::string &material, std::array<double, 2> &size)
{
    std::lock_guard lock(map_assets_mutex());
    map_assets_request_material(material);
    const auto *binding = map_assets_get_material(material);
    DecalOptions natural;
    if (!binding || !decal_mapping_size(natural, binding->mapping_size[0], binding->mapping_size[1],
                                        float(s.decal_scale)))
        return false;
    size = {natural.width, natural.height};
    return true;
}
// Tool options for one placement: the texture repeats at its natural size. While the material size is still
// loading, the placed size is taken as one repeat so the image is never stretched by a later resize.
DecalOptions placement_decal_options(const State &s, double width, double height)
{
    auto o = s.decal;
    o.width = width;
    o.height = height;
    if (!decal_texture_size(s, o.material, o.texture_size))
        o.texture_size = {s.decal.width, s.decal.height};
    return o;
}
// Projector width axis for a new decal: the image stays upright on screen and turns continuously with the surface.
// The automatic basis alone switches by 90 degrees where a surface crosses 45 degrees of slope, so the hover ghost
// jumped between orientations from one terrain triangle to the next.
Vec3 decal_screen_axis(const State &s, Vec3 normal)
{
    DecalOptions probe;
    probe.s_axis = s.camera.right();
    if (dot(decal_axes(normal, probe)[1], s.camera.up()) > 0) // V runs toward the image bottom: point it down
        probe.s_axis = probe.s_axis * -1.;
    return probe.s_axis;
}
bool commit_viewport_decal(State &s, Vec3 position, Vec3 normal, const DecalOptions &options, ObjectId &id,
                           std::string &error)
{
    if (s.rendered_revision != s.editor.revision())
    {
        error = "Wait for current map geometry before projecting a decal.";
        return false;
    }
    return commit_decal(s.editor, position, normal, options, id, error, viewport_decal_query(s));
}
bool commit_viewport_decal(State &s, Vec3 position, ObjectId &id, std::string &error)
{
    auto options = placement_decal_options(s, s.decal.width, s.decal.height);
    options.s_axis = decal_screen_axis(s, s.authoring_normal);
    return commit_viewport_decal(s, position, s.authoring_normal, options, id, error);
}

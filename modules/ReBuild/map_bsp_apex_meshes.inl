// Resolve mutable lump-cache reads on the caller. Workers only see immutable
// spans and their own outputs. Limit speculative storage in both dimensions.
struct MeshJob
{
    Data stream;
    TerrainMesh mesh;
    std::exception_ptr failure;
    std::string validation;
    std::size_t nt{}, start{}, degenerate{};
    bool invalid_indices{}, started{}, bad{}, valid{};
};
struct Scratch
{
    std::uint32_t stamps[65536]{}, locals[65536]{}, generation{};
};
// A batch stages as many triangles as the available memory holds; a batch always takes at least 1 mesh.
const std::size_t triangle_limit = map_memory_budget(0) / (sizeof(TerrainTriangle) + 3 * sizeof(TerrainVertex));
std::vector<std::unique_ptr<Scratch>> scratch_slots;
bool stopped = false;
for (std::size_t begin = first; begin < first + count && !stopped;)
{
    std::vector<MeshJob> jobs;
    std::size_t triangles = 0;
    while (begin + jobs.size() < first + count)
    {
        const auto p = (begin + jobs.size()) * P::mesh_stride;
        const std::size_t nt = u16(meshes, p + 4);
        if (!jobs.empty() && triangles + nt > triangle_limit)
            break;
        auto &job = jobs.emplace_back();
        if (!nt)
            continue;
        job.start = u32(meshes, p);
        if (job.start > index_count || nt * 3 > index_count - job.start)
        {
            job.invalid_indices = true;
            continue;
        }
        job.nt = nt;
        if (admitted_triangles + nt > limits.triangles)
            break;
        triangles += nt;
        try
        {
            job.stream = L.get(bsp::vertex_profile47(u32(meshes, p + 24)).lump);
        }
        catch (...)
        {
            job.failure = std::current_exception();
            break;
        }
    }
    auto decode = [&](std::size_t i, Scratch &scratch) {
        auto &job = jobs[i];
        const auto m = begin + i, p = m * P::mesh_stride, nt = job.nt, start = job.start;
        const auto flags = u32(meshes, p + 24);
        const auto profile = bsp::vertex_profile(bsp_version, flags);
        const auto stream = job.stream;
        const std::size_t stride = profile.stride, stream_count = stream.size() / stride;
        const std::size_t sp = u16(meshes, p + 22);
        if (sp >= sort_count)
            return;
        const auto texture = u16(sorts, sp * P::sort_stride);
        const std::size_t base = u32(sorts, sp * P::sort_stride + 8);
        // Material sort +2 is the lightmap page (-1 none); lit vertex types carry the lightmap UV at profile.uv_offset.
        // A page without image data (its 0x53 type is not 1, or lump 0x62 is absent) lights nothing here.
        const auto lightmap_page = std::int16_t(u16(sorts, sp * P::sort_stride + 2));
        const LightmapPage *lightmap = (lightmap_page >= 0 && std::size_t(lightmap_page) < lightmap_pages.size() &&
                                        lightmap_pages[std::size_t(lightmap_page)].data && profile.uv_offset > 8 &&
                                        profile.uv_offset + 8 <= stride)
                                           ? &lightmap_pages[std::size_t(lightmap_page)]
                                           : nullptr;
        const auto material = texture < texture_count
                                  ? material_name(names, u32(textures, std::size_t(texture) * P::texdata_stride))
                                  : std::string("tools/toolsnodraw");
        // Meshes past the transparent end of lump 0x7B are the ones the game never draws (sky and light-blocker
        // tools); they stay in the sky stream. Flag 0x400 alone means unlit, and unlit meshes inside the drawn
        // ranges (TOOLS\TOOLSBLACK among them) are world geometry.
        if (m - first >= sky_first)
            return;
        // The engine maps disk bit 10 to runtime bit 0, which it rejects.
        job.started = true;
        auto &mesh = job.mesh;
        mesh.receives_decals = (flags & 0x400) == 0;
        mesh.materials.push_back(material);
        if (m - first >= decal_first && m - first < decal_end)
            mesh.kind = TerrainMeshKind::Decal;
        mesh.triangles.reserve(nt);
        auto &bad = job.bad;
        const auto stamp = ++scratch.generation;
        auto vertex = [&](std::size_t relative) -> std::uint32_t {
            if (scratch.stamps[relative] == stamp)
                return scratch.locals[relative];
            const auto index = std::uint32_t(base + relative);
            if (index >= stream_count)
            {
                bad = true;
                return 0;
            }
            const auto at = std::size_t(index) * stride;
            const auto pi = u32(stream, at), ni = u32(stream, at + 4);
            if (pi >= position_count)
            {
                bad = true;
                return 0;
            }
            TerrainVertex v;
            v.position = {f32(positions, std::size_t(pi) * 12), f32(positions, std::size_t(pi) * 12 + 4),
                          f32(positions, std::size_t(pi) * 12 + 8)};
            if (ni < normal_count)
            {
                double n[3]{f32(normals, std::size_t(ni) * 12), f32(normals, std::size_t(ni) * 12 + 4),
                            f32(normals, std::size_t(ni) * 12 + 8)};
                if (n[0] * n[0] + n[1] * n[1] + n[2] * n[2] > 1e-10)
                    v.normal = {n[0], n[1], n[2]};
            }
            // Albedo UV sits at +8 and RGBA at +16 in all 4 S3 vertex types (per the
            // engine's loaders).
            v.uv = {f32(stream, at + 8), f32(stream, at + 12)};
            std::copy_n(stream.begin() + at + 16, 4, v.color.begin());
            // Tangent word of the bump and unlit-tangent lumps: bits 0-30 a row of lump 0x1E, bit 31 the binormal
            // sign.
            if (profile.tangent_offset)
            {
                const auto word = u32(stream, at + profile.tangent_offset);
                if (const std::size_t ti = word & 0x7fffffffu; ti < normal_count)
                {
                    const double t[3]{f32(normals, ti * 12), f32(normals, ti * 12 + 4), f32(normals, ti * 12 + 8)};
                    if (t[0] * t[0] + t[1] * t[1] + t[2] * t[2] > 1e-10)
                        v.tangent = {float(t[0]), float(t[1]), float(t[2]), word >> 31 ? -1.f : 1.f};
                }
            }
            if (lightmap)
                v.lightmap_uv = {float(f32(stream, at + profile.uv_offset) * double(lightmap->width) / double(atlas_w)),
                                 float((double(lightmap->atlas_y) +
                                        f32(stream, at + profile.uv_offset + 4) * double(lightmap->height)) /
                                       double(atlas_h))};
            auto local = std::uint32_t(mesh.vertices.size());
            mesh.vertices.push_back(v);
            scratch.stamps[relative] = stamp;
            scratch.locals[relative] = local;
            return local;
        };
        for (std::size_t t = 0; t < nt && !bad; ++t)
        {
            TerrainTriangle tri;
            for (unsigned k = 0; k < 3; ++k)
                tri.indices[k] = vertex(u16(indices, (start + t * 3 + k) * 2));
            if (bad)
                break;
            auto get = [&](unsigned k) {
                auto v = mesh.vertices[tri.indices[k]].position;
                return Vec3{v.x, v.y, v.z};
            };
            if (length(cross(get(1) - get(0), get(2) - get(0))) <= 1e-10)
            {
                ++job.degenerate;
                continue;
            }
            // Respawn front faces are clockwise; editable native surfaces are CCW.
            std::swap(tri.indices[1], tri.indices[2]);
            mesh.triangles.push_back(tri);
        }
        if (!bad && !mesh.triangles.empty())
            job.valid = validate_terrain(mesh, job.validation);
    };
    const auto slots = std::min<std::size_t>(jobs.size(), std::max(1u, map_worker_hard_limit));
    scratch_slots.resize(slots);
    std::atomic_size_t cursor{};
    parallel::parallel_ranges(slots, 1, [&](std::size_t slot, std::size_t) {
        auto &scratch = scratch_slots[slot];
        for (;;)
        {
            const auto i = cursor.fetch_add(1, std::memory_order_relaxed);
            if (i >= jobs.size())
                break;
            auto &job = jobs[i];
            if (!job.nt || job.failure || admitted_triangles + job.nt > limits.triangles)
                continue;
            try
            {
                if (!scratch || scratch->generation == UINT32_MAX)
                    scratch = std::make_unique<Scratch>();
                decode(i, *scratch);
            }
            catch (...)
            {
                job.failure = std::current_exception();
            }
        }
    });
    // Publish in file order, including failures, skipped IDs and budget stops.
    for (auto &job : jobs)
    {
        const auto m = begin++;
        if (job.invalid_indices)
        {
            ++result.degenerate_triangles;
            continue;
        }
        if (!job.nt)
            continue;
        if (admitted_triangles + job.nt > limits.triangles)
        {
            warnings.push_back(
                "Triangle budget reached (RESOURCE_MAP_IMPORT_MAX_TRIANGLES); remaining world meshes skipped.");
            stopped = true;
            break;
        }
        if (job.failure)
            std::rethrow_exception(job.failure);
        if (!job.started)
            continue;
        auto &mesh = job.mesh;
        result.degenerate_triangles += job.degenerate;
        admitted_vertices += mesh.vertices.size();
        if (job.bad)
        {
            warnings.push_back("World mesh " + std::to_string(m) + " references vertices outside its stream; skipped.");
            continue;
        }
        mesh.id = next.next_id++;
        if (mesh.triangles.empty())
            continue;
        if (admitted_vertices > limits.vertices)
        {
            warnings.push_back(
                "Vertex budget reached (RESOURCE_MAP_IMPORT_MAX_VERTICES); remaining world meshes skipped.");
            stopped = true;
            break;
        }
        if (!job.valid)
        {
            warnings.push_back("World mesh " + std::to_string(m) + " skipped: " + job.validation);
            continue;
        }
        result.vertices += mesh.vertices.size();
        result.triangles += mesh.triangles.size();
        admitted_triangles += mesh.triangles.size();
        portal_meshes.emplace_back(mesh.id, std::uint32_t(m));
        next.terrains.push_back(std::move(mesh));
    }
}

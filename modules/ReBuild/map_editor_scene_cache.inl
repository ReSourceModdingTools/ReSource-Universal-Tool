// Included inside map_editor.cpp's anonymous namespace. The cache boundary
// follows filtering and LOD selection, before parallel world emission. All
// catalog, prop, sky, line overlay and GPU state stays live.
struct WorldCache
{
    struct JobDisk
    {
        uint64_t runs, sources;
        Vec3 low, high;
        uint64_t any;
    };
    struct Run
    {
        uint64_t key, first;
    };
    static_assert(sizeof(JobDisk) == 72 && sizeof(Run) == 16);
    static_assert(sizeof(Triangle) == 96 && offsetof(Triangle, trigger_volume) == 88);
    static_assert(sizeof(PickNode) == 64 && sizeof(MoveSnapBounds) == 56);
    // Hashed as raw bytes below, so the records must have no padding: 96 bytes of position, UV, normal, colour,
    // weights, lightmap UV and water depth, then the 16-byte tangent.
    static_assert(sizeof(TerrainVertex) == 112 && sizeof(TerrainTriangle) == 20);
    static_assert(sizeof(Vertex) == 64 && sizeof(NativeTangent) == 8);
    static bool available()
    {
        const char *setting = rsr::env_setting("RSR_SCENE_CACHE");
        return !setting || *setting != '0';
    }
    bool enabled = false;
    std::filesystem::path path;
    scene_cache::Digest key{};

    template <class Jobs> void identify(const Document &doc, const Geometry &g, const Jobs &jobs)
    {
        using namespace scene_cache;
        path = location(doc.entities.front().property("_resource_import_map"), build_checkpoint);
        Hash h(build_checkpoint);
        // Invalidate on a rebuild of this translation unit (including the
        // emitter and BVH). Bump the algorithm revision for external changes.
        h.range(std::string_view(__DATE__ " " __TIME__));
        h.scalar(uint32_t(3));
        h.scalar(uint32_t(_MSC_FULL_VER));
        h.range(g.solid);
        h.range(g.triangles);
        h.scalar(jobs.size());
        for (const auto &j : jobs)
        {
            const auto &t = *j.terrain;
            h.scalar(t.id);
            h.scalar(t.kind);
            h.scalar(j.active);
            for (auto *names : {&t.materials, &t.material_layers})
            {
                h.scalar(names->size());
                for (auto &name : *names)
                    h.range(name);
            }
            h.scalar(t.uv_projection.has_value());
            if (t.uv_projection)
            {
                const auto &uv = *t.uv_projection;
                for (double value : {uv.shift_u, uv.shift_v, uv.rotation, uv.scale_u, uv.scale_v})
                    h.scalar(value);
                // The emitted UVs depend on the texture sizes known at this build.
                for (const auto &size : terrain_projection_sizes(t))
                    for (double value : size)
                        h.scalar(value);
            }
            h.range(t.vertices);
            h.range(t.triangles);
            const bool different = j.rendered.data() != t.triangles.data() || j.rendered.size() != t.triangles.size();
            h.scalar(different);
            if (different)
                h.range(j.rendered);
        }
        key = h.finish();
        enabled = true;
    }

    static void validate_tree(std::span<const PickNode> nodes, std::span<const uint32_t> indices)
    {
        using scene_cache::require;
        require(indices.size() <= UINT32_MAX);
        std::vector<bool> seen(indices.size());
        size_t cursor = 0;
        auto visit = [&](auto &&self, size_t begin, size_t end) -> void {
            if (!(cursor & 16383))
                build_checkpoint();
            require(cursor < nodes.size());
            const auto &n = nodes[cursor++];
            if (end - begin <= 8)
            {
                require(n.begin == begin && n.count == end - begin);
                for (auto i = begin; i < end; ++i)
                {
                    const auto index = indices[i];
                    require(index < seen.size() && !seen[index]);
                    seen[index] = true;
                }
            }
            else
            {
                const auto mid = begin + (end - begin) / 2;
                require(!n.count && n.left == cursor);
                self(self, begin, mid);
                require(n.right == cursor);
                self(self, mid, end);
            }
        };
        if (!indices.empty())
            visit(visit, 0, indices.size());
        require(cursor == nodes.size());
    }

    template <class Jobs> bool restore(const Document &doc, Geometry &g, Jobs &jobs, size_t ns, size_t nt)
    {
        using namespace scene_cache;
        enabled = false;
        if (!available())
            return false;
        try
        {
            identify(doc, g, jobs);
            Reader r(path, key, build_checkpoint);
            auto solid = r.get<Vertex>(Solid);
            auto tris = r.get<Triangle>(Triangles);
            auto nodes = r.get<PickNode>(Nodes);
            auto indices = r.get<uint32_t>(Indices);
            auto bounds = r.get<MoveSnapBounds>(Bounds);
            auto meta = r.get<JobDisk>(scene_cache::Jobs);
            auto runs = r.get<Run>(Runs);
            auto src = r.get<uint32_t>(Sources);
            auto tangents = r.get<NativeTangent>(Tangents);
            require(solid.size() == ns && tris.size() == nt && indices.size() == nt && bounds.size() <= nt &&
                    meta.size() == jobs.size() && tangents.size() == ns);
            // A cached prefix must agree with the live brush/model pass. Check
            // the bool representation as bytes before accessing mapped records.
            require(g.triangles.size() <= nt && g.solid.size() <= ns);
            if (!g.triangles.empty())
                require(!std::memcmp(tris.data(), g.triangles.data(), g.triangles.size() * sizeof(Triangle)));
            if (!g.solid.empty())
                require(!std::memcmp(solid.data(), g.solid.data(), g.solid.size() * sizeof(Vertex)));
            validate_tree(nodes, indices);
            size_t ri = 0, si = 0, ti = g.triangles.size(), vi = g.solid.size();
            for (size_t i = 0; i < jobs.size(); ++i)
            {
                if (!(i & 4095))
                    build_checkpoint();
                const auto &j = jobs[i];
                const auto &m = meta[i];
                const auto &t = *j.terrain;
                const bool layered = !t.material_layers.empty();
                require(j.solid_first == vi && j.rendered.size() <= (ns - vi) / 3 && t.triangles.size() <= nt - ti);
                const auto count = j.rendered.size() * 3;
                vi += count;
                for (size_t end = ti + t.triangles.size(); ti < end; ++ti)
                {
                    if (!(ti & 65535))
                        build_checkpoint();
                    const auto &tri = tris[ti];
                    require(tri.id == t.id &&
                            reinterpret_cast<const unsigned char *>(&tri)[offsetof(Triangle, trigger_volume)] == 0);
                }
                require(m.runs <= runs.size() - ri && bool(m.runs) == bool(count) && m.sources <= src.size() - si &&
                        m.sources == (t.material_layers.size() > 1 ? count : 0) &&
                        m.any == uint64_t(j.active && !t.triangles.empty()));
                for (size_t k = 0; k < m.runs; ++k, ++ri)
                {
                    auto run = runs[ri];
                    require(run.key <= (layered ? 0 : t.materials.size()) &&
                            (k ? run.first > runs[ri - 1].first : run.first == j.solid_first) &&
                            run.first < j.solid_first + count && (run.first - j.solid_first) % 3 == 0);
                }
                for (size_t k = 0; k < m.sources; ++k)
                    require(src[si++] < t.vertices.size());
            }
            require(ri == runs.size() && si == src.size() && ti == nt && vi == ns);
            // Reserve all potentially throwing allocations before committing.
            g.object_bounds.reserve(bounds.size());
            g.solid_tangents.reserve(ns);
            for (size_t i = 0; i < jobs.size(); ++i)
            {
                jobs[i].runs.reserve(meta[i].runs);
                jobs[i].source_vertices.reserve(meta[i].sources);
            }
            ri = si = 0;
            for (size_t i = 0; i < jobs.size(); ++i)
            {
                auto &j = jobs[i];
                const auto &m = meta[i];
                j.low = m.low;
                j.high = m.high;
                j.any = m.any != 0;
                j.runs.clear();
                for (size_t k = 0; k < m.runs; ++k, ++ri)
                    j.runs.emplace_back(runs[ri].key, runs[ri].first);
                j.source_vertices.assign(src.begin() + si, src.begin() + si + m.sources);
                si += m.sources;
            }
            g.object_bounds.assign(bounds.begin(), bounds.end());
            g.solid_tangents.assign(tangents.begin(), tangents.end());
            g.solid_tangents_serial = g.vertex_serial;
            g.solid.map(r.owner, solid);
            g.triangles.map(r.owner, tris);
            g.pick_nodes.map(r.owner, nodes);
            g.pick_indices.map(r.owner, indices);
        }
        catch (const BuildCancelled &)
        {
            throw;
        }
        catch (...)
        {
            return false;
        }
        rsr::load_trace("editor: rutscene hit");
        return true;
    }

    template <class Jobs> void save(Geometry &g, const Jobs &jobs)
    {
        using namespace scene_cache;
        try
        {
            Writer w(path, key, build_checkpoint);
            std::vector<JobDisk> meta;
            std::vector<Run> runs;
            std::vector<uint32_t> src;
            meta.reserve(jobs.size());
            for (const auto &j : jobs)
            {
                build_checkpoint();
                meta.push_back({j.runs.size(), j.source_vertices.size(), j.low, j.high, uint64_t(j.any)});
                for (auto [k, first] : j.runs)
                    runs.push_back({k, first});
                src.insert(src.end(), j.source_vertices.begin(), j.source_vertices.end());
            }
            w.put(Solid, g.solid);
            w.put(Triangles, g.triangles);
            w.put(Nodes, g.pick_nodes);
            w.put(Indices, g.pick_indices);
            w.put(Bounds, g.object_bounds);
            w.put(scene_cache::Jobs, meta);
            w.put(Runs, runs);
            w.put(Sources, src);
            if (!g.solid.empty())
            {
                g.solid_tangents = map::native_vertex_tangents(reinterpret_cast<const float *>(g.solid.data()),
                                                               sizeof(Vertex) / sizeof(float), g.solid.size());
                g.solid_tangents_serial = g.vertex_serial;
            }
            w.put(Tangents, g.solid_tangents);
            w.publish();
            rsr::load_trace("editor: rutscene published");
        }
        catch (const BuildCancelled &)
        {
            throw;
        }
        catch (...)
        {
            rsr::load_trace("editor: rutscene write skipped");
        }
    }
};

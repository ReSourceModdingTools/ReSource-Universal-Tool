// Scene-only CSM conversion. The lighting export has no final visibility IDs.
// BSP37 node +12: u8 children, u8 own, u16 subtree. +28: u16 child, u16 first.
// S3 reads packed intervals and a separate total for accepted nodes.
namespace csm
{
using Point = std::array<double, 3>;
using Index = std::uint32_t;
constexpr Index range_limit = 1u << 22;
// Lump 127 row type (22BEE0). A world mesh row names a lump 80 row and has no triangles of its own.
enum MeshType : unsigned
{
    alpha_mesh,
    opaque_mesh,
    world_mesh
};
void word(Bytes &data, std::size_t offset, Index value)
{
    for (unsigned k = 0; k < 4; ++k)
        data[offset + k] = std::uint8_t(value >> (8 * k));
}
Point point(View data, std::size_t offset)
{
    Point result{};
    for (unsigned k = 0; k < 3; ++k)
    {
        result[k] = std::bit_cast<float>(data.u32(offset + 4 * k));
        require_lighting(std::isfinite(result[k]), "Nonfinite shadow coordinate");
    }
    return result;
}
struct Axes
{
    Point x, y, z;
    explicit Axes(Point sun)
    {
        // Preserve the stored precision of the directional axis. No translation.
        z = {-sun[0], -sun[1], -sun[2]};
        double h = std::hypot(z[0], z[1]);
        require_lighting(std::abs(std::hypot(h, z[2]) - 1.) < .001, "Invalid shadow sun normal");
        x = h > 0 ? Point{-z[1] / h, z[0] / h, 0} : Point{1, 0, 0};
        y = {-z[2] * x[1], z[2] * x[0], z[0] * x[1] - z[1] * x[0]};
    }
    Point project(Point p) const
    {
        auto dot3 = [&](const Point &a) {
            return p[0] * a[0] + p[1] * a[1] + p[2] * a[2];
        };
        return {dot3(x), dot3(y), dot3(z)};
    }
};
struct Box
{
    Point lo{}, hi{};
    bool empty = true;
    void add(Point p)
    {
        if (empty)
        {
            lo = hi = p;
            empty = false;
            return;
        }
        for (unsigned k = 0; k < 3; ++k)
        {
            lo[k] = std::min(lo[k], p[k]);
            hi[k] = std::max(hi[k], p[k]);
        }
    }
    void include(const Box &box)
    {
        if (!box.empty)
        {
            add(box.lo);
            add(box.hi);
        }
    }
    void project(const bsp::StaticPropInstance &prop, const bsp::StaticPropModelBounds &model, const Axes &axes)
    {
        // Use the serialized transform, as in map_static_prop_visibility.cpp.
        // Project the oriented corners directly to avoid bounding the box twice.
        constexpr double rad = 3.14159265358979323846 / 180.;
        const double pitch = prop.angles.x * rad, yaw = prop.angles.y * rad, roll = prop.angles.z * rad;
        const double cp = std::cos(pitch), sp = std::sin(pitch), cy = std::cos(yaw), sy = std::sin(yaw);
        const double cr = std::cos(roll), sr = std::sin(roll);
        const auto a = model.bounds.minimum, b = model.bounds.maximum;
        for (unsigned i = 0; i < 8; ++i)
        {
            const double x = prop.scale * (i & 1 ? b.x : a.x), y = prop.scale * (i & 2 ? b.y : a.y),
                         z = prop.scale * (i & 4 ? b.z : a.z);
            const double ry = cr * y - sr * z, rz = sr * y + cr * z;
            const double px = cp * x + sp * rz, pz = -sp * x + cp * rz;
            add(axes.project(
                {cy * px - sy * ry + prop.origin.x, sy * px + cy * ry + prop.origin.y, pz + prop.origin.z}));
        }
    }
};

void compose(bsp::Container &next, View level, const bsp::Container &scene, const bsp::StaticPropDictionary &props,
             std::span<const bsp::StaticPropModelBounds> providers)
{
    auto &env = next.lumps[5].bytes;
    const View nodes{next.lumps[99].bytes}, refs{next.lumps[100].bytes};
    const View meshes{next.lumps[127].bytes}, indices{next.lumps[126].bytes};
    const View opaque{next.lumps[124].bytes}, alpha{next.lumps[125].bytes};
    const View info{scene.lumps[123].bytes};
    const auto visible = level.u32(8), count = level.u32(12), base = info.u32(12);
    require_lighting(visible <= 65536 && count <= 65536 && info.u32(16) == props.instances.size(),
                     "Invalid shadow prop visibility layout");
    const auto source_base = (visible + 63u) & ~63u;
    std::vector<Index> order(count, range_limit);
    std::unordered_map<std::string_view, const bsp::StaticPropModelBounds *> models;
    for (const auto &model : providers)
        models.emplace(model.model, &model);
    for (std::size_t i = 0; i < props.instances.size(); ++i)
    {
        const auto source = props.instances[i].source_ordinal;
        require_lighting(source && *source < count && order[*source] == range_limit, "Unmapped shadow prop ordinal");
        order[*source] = Index(i);
    }

    Bytes tree, subtree, objects;
    auto reserve_nodes = [&](Index n) {
        const auto first = Index(tree.size() / 32);
        require_lighting(n <= range_limit - first, "Too many shadow nodes");
        tree.resize((first + n) * 32);
        subtree.resize((first + n) * 4);
        return first;
    };
    auto cursor = [&] {
        return Index(objects.size() / 4);
    };
    auto append = [&](Index id) {
        require_lighting(cursor() < range_limit, "Too many shadow references");
        objects.resize(objects.size() + 4);
        word(objects, objects.size() - 4, id);
    };
    auto emit = [&](Index dest, Box box, Index child, Index children, Index first, Index own) {
        require_lighting(first < range_limit && children <= 255 && own <= 255, "Invalid shadow interval");
        const auto at = dest * 32;
        word(tree, at + 12, children ? (child << 8) | children : 0);
        // Even a node with no direct references must point at its first descendant.
        word(tree, at + 28, (first << 8) | own);
        word(subtree, dest * 4, cursor() - first);
        if (box.empty)
            box.add({});
        for (unsigned k = 0; k < 3; ++k)
        {
            const float lo = std::nextafter(float(box.lo[k]), -std::numeric_limits<float>::infinity());
            const float hi = std::nextafter(float(box.hi[k]), std::numeric_limits<float>::infinity());
            require_lighting(std::isfinite(lo) && std::isfinite(hi), "Shadow bounds overflow");
            word(tree, at + 4 * k, std::bit_cast<Index>(lo));
            word(tree, at + 16 + 4 * k, std::bit_cast<Index>(hi));
            box.lo[k] = lo;
            box.hi[k] = hi;
        }
        return box;
    };

    std::vector<bool> visited(nodes.size() / 32), used(refs.size() / 4);
    std::vector<std::size_t> index_offsets;
    std::size_t index_end = 0;
    for (std::size_t at = 0; at < meshes.size(); at += 12)
    {
        index_offsets.push_back(index_end);
        const auto triangles = meshes.u32(at + 4), type = std::uint32_t(meshes.u16(at + 8));
        require_lighting(type <= world_mesh, "Unknown shadow mesh type");
        // None of the 15 TF|2 maps checked has this type, and render conversion does not report which target
        // mesh replaces a source mesh. Copying the source row number would shadow the wrong mesh.
        require_lighting(type != world_mesh, "Shadow mesh references a world mesh; its converted mesh row is unknown");
        require_lighting(triangles && triangles <= (indices.size() - index_end) / 6,
                         "Invalid shadow triangle interval");
        index_end += std::size_t(triangles) * 6;
    }
    require_lighting(index_end == indices.size(), "Unowned shadow indices");
    index_offsets.push_back(index_end);
    Index consumed = 0;
    for (std::size_t p = 0; p < env.size(); p += 36)
    {
        const View e{env};
        const auto n0 = e.u32(p), r0 = e.u32(p + 4), m0 = e.u32(p + 8);
        const auto n1 = e.u32(p + 12), r1 = e.u32(p + 16), m1 = e.u32(p + 20);
        require_lighting(n0 <= n1 && n1 <= nodes.size() / 32 && r0 <= r1 && r1 <= refs.size() / 4 && m0 == consumed &&
                             m0 <= m1 && m1 <= meshes.size() / 12,
                         "Invalid shadow environment ranges");
        consumed = m1;
        const auto start = cursor(), root = reserve_nodes(1);
        const Axes axes(point(e, p + 24));
        struct PropNode
        {
            Box box;
            Index dest{}, child{}, children{}, first{}, own{}, out_child{}, done{};
        };
        auto open_prop_node = [&](Index src, Index dest) {
            require_lighting(src >= n0 && src < n1 && !visited[src], "Invalid shadow prop tree");
            visited[src] = true;
            const auto at = src * 32;
            const Index children = nodes.u8(at + 12), own = nodes.u8(at + 13);
            const Index child = nodes.u16(at + 28), first = nodes.u16(at + 30);
            require_lighting((!children || (child > src && child + children <= n1)) &&
                                 (!own || (first >= r0 && first + own <= r1)),
                             "Invalid source shadow node");
            Box box;
            if (own || children)
            {
                box.add(point(nodes, at));
                box.add(point(nodes, at + 16));
            }
            const auto begin = cursor();
            for (Index j = first; j < first + own; ++j)
            {
                require_lighting(!used[j], "Duplicate shadow reference slot");
                used[j] = true;
                const auto ordinal = refs.u32(j * 4) - source_base;
                require_lighting(ordinal < count && order[ordinal] < props.instances.size(),
                                 "Unmapped shadow object ID");
                const auto target = order[ordinal];
                const auto &prop = props.instances[target];
                const auto model = models.find(prop.model);
                require_lighting(model != models.end(), "Missing shadow prop bounds");
                append(base + target);
                box.project(prop, *model->second, axes);
            }
            return PropNode{box, dest, child, children, begin, own, reserve_nodes(children)};
        };
        // Depth-first with its own stack: the format sets no depth limit. Child rows follow their parent row and
        // no row is visited twice, so the walk ends.
        auto props_tree = [&](Index src, Index dest) {
            std::vector<PropNode> open{open_prop_node(src, dest)};
            for (;;)
            {
                auto &node = open.back();
                if (node.done < node.children)
                {
                    const auto j = node.done++;
                    open.push_back(open_prop_node(node.child + j, node.out_child + j));
                    continue;
                }
                const Box box = emit(node.dest, node.box, node.out_child, node.children, node.first, node.own);
                open.pop_back();
                if (open.empty())
                    return box;
                open.back().box.include(box);
            }
        };
        // One leaf per shadow mesh followed by the original prop subtree. Group
        // large environments recursively to fit the 8-bit child count.
        auto build = [&](auto &&self, Index dest, Index begin, Index end) -> Box {
            const auto first = cursor();
            Box box;
            if (end - begin <= 1)
            {
                if (begin == m1 && r0 != r1)
                    return props_tree(n0, dest);
                if (begin < m1)
                {
                    const auto at = begin * 12, vertex = meshes.u32(at);
                    const bool solid = meshes.u16(at + 8) == opaque_mesh;
                    const auto vertices = solid ? opaque : alpha;
                    const auto stride = solid ? 12u : 20u;
                    for (auto i = index_offsets[begin]; i < index_offsets[begin + 1]; i += 2)
                    {
                        const auto v = std::size_t(vertex) + indices.u16(i);
                        box.add(axes.project(point(vertices, v * stride)));
                    }
                    append(begin);
                }
                return emit(dest, box, 0, 0, first, cursor() - first);
            }
            const auto group = (end - begin + 254) / 255, children = (end - begin + group - 1) / group;
            const auto child = reserve_nodes(children);
            for (Index j = 0; j < children; ++j)
            {
                const auto a = begin + j * group;
                box.include(self(self, child + j, a, std::min(end, a + group)));
            }
            return emit(dest, box, child, children, first, 0);
        };
        build(build, root, m0, m1 + Index(r0 != r1));
        require_lighting(cursor() - start == m1 - m0 + r1 - r0, "Unreachable shadow prop references");
        word(env, p, root);
        word(env, p + 4, start);
        word(env, p + 12, Index(tree.size() / 32));
        word(env, p + 16, cursor());
    }
    require_lighting(consumed == meshes.size() / 12 && std::find(used.begin(), used.end(), false) == used.end(),
                     "Unowned shadow geometry or references");
    next.lumps[38].bytes = std::move(subtree);
    next.lumps[99].bytes = std::move(tree);
    next.lumps[100].bytes = std::move(objects);
}
} // namespace csm

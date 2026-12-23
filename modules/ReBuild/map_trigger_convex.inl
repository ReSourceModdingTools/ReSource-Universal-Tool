// Rebuild the local convex in canonical ordinal order. Keep the source
// planes in the entity so publication can reproduce and compare the blob.
static Bytes convex_trigger_leaf(const std::map<unsigned, Face> &planes, CompileBounds &bounds)
{
    Brush brush;
    for (const auto &[index, face] : planes)
    {
        need(index == brush.faces.size(), "Sparse trigger plane ordinals");
        brush.faces.push_back(face);
    }
    std::vector<FacePolygon> faces;
    std::string error;
    need(polygons(brush, faces, error), error);
    std::vector<Vec3> vertices;
    std::vector<std::vector<unsigned>> loops;
    auto extent = [&]() {
        bounds = {{1e30, 1e30, 1e30}, {-1e30, -1e30, -1e30}};
        for (auto p : vertices)
        {
            bounds.minimum = {std::min(bounds.minimum.x, p.x), std::min(bounds.minimum.y, p.y),
                              std::min(bounds.minimum.z, p.z)};
            bounds.maximum = {std::max(bounds.maximum.x, p.x), std::max(bounds.maximum.y, p.y),
                              std::max(bounds.maximum.z, p.z)};
        }
    };
    for (const auto &face : faces)
    {
        auto &loop = loops.emplace_back();
        for (auto p : face.vertices)
        {
            auto it = std::find(vertices.begin(), vertices.end(), p);
            loop.push_back(unsigned(it - vertices.begin()));
            if (it == vertices.end())
                vertices.push_back(p);
        }
    }
    need(vertices.size() <= 255, "Trigger convex vertex count exceeds type 8 byte field");
    need(faces.size() <= 255, "Trigger convex face count exceeds the type 8 u8 face field");
    extent();
    auto center = (bounds.minimum + bounds.maximum) * .5;
    center = {float(center.x), float(center.y), float(center.z)};
    double radius = 0;
    for (auto p : vertices)
    {
        auto v = p - center;
        radius = std::max({radius, std::abs(v.x), std::abs(v.y), std::abs(v.z)});
    }
    need(radius > 0 && std::isfinite(radius), "Trigger radius outside collision range");
    // Match map_rebuild_collision_bvh.encode_convex_tree.
    double step = std::exp2(std::ceil(std::log2(radius / 32767)));
    Bytes leaf{std::uint8_t(vertices.size()), std::uint8_t(faces.size()), 0, 0};
    point(leaf, center);
    real(leaf, step / 65536);
    std::set<std::array<double, 3>> unique;
    auto pack = [&](double value, double origin) {
        auto q = std::lround((value - origin) / step);
        need(q >= -32768 && q <= 32767, "Trigger coordinate overflow");
        leaf.push_back(std::uint8_t(q));
        leaf.push_back(std::uint8_t(std::uint16_t(q) >> 8));
        return float(origin + q * step);
    };
    for (auto &p : vertices)
    {
        Vec3 packed{pack(p.x, center.x), pack(p.y, center.y), pack(p.z, center.z)};
        // Packing rounds each axis to the nearest step, so a vertex moves by less than one step.
        need(length(packed - p) <= step && unique.insert({packed.x, packed.y, packed.z}).second,
             "Trigger vertex collapse or displacement over one packing step");
        p = packed;
    }
    extent();
    std::vector<std::array<unsigned, 4>> triangles;
    for (const auto &loop : loops)
    {
        double largest = 0;
        std::array<unsigned, 3> plane{};
        for (std::size_t i = 1; i + 1 < loop.size(); ++i)
        {
            unsigned a = loop.front(), b = loop[i], c = loop[i + 1];
            auto normal = cross(vertices[b] - vertices[a], vertices[c] - vertices[a]);
            double area = length(normal);
            need(area > 0, "Collapsed trigger triangle");
            if (area > largest)
            {
                largest = area;
                plane = {a, b, c};
            }
            unsigned mask = 2u | (i == 1 ? 1u : 0u) | (i + 2 == loop.size() ? 4u : 0u);
            while (a > b || a > c)
            {
                auto first = a;
                a = b;
                b = c;
                c = first;
                mask = (mask >> 1) | ((mask & 1) << 2);
            }
            triangles.push_back({a, b, c, mask});
        }
        for (auto id : plane)
            leaf.push_back(std::uint8_t(id));
    }
    while (leaf.size() % 4)
        leaf.push_back(0);
    std::sort(triangles.begin(), triangles.end());
    need((triangles.size() + 15) / 16 <= 255, "Trigger convex triangle blocks exceed the type 8 u8 block count");
    leaf[2] = std::uint8_t((triangles.size() + 15) / 16);
    unsigned previous = 0;
    for (std::size_t i = 0; i < triangles.size(); ++i)
    {
        if (i % 16 == 0)
        {
            word(leaf, unsigned(std::min<std::size_t>(16, triangles.size() - i) - 1) << 12);
            previous = 0;
        }
        auto [a, b, c, mask] = triangles[i];
        word(leaf, (a - previous) | ((b - a - 1) << 11) | ((c - a - 1) << 20) | (mask << 29));
        previous = a;
    }
    return leaf;
}

static CompileBounds union_bounds(CompileBounds a, CompileBounds b)
{
    auto lo = a.minimum, hi = a.maximum;
    auto p = b.minimum, q = b.maximum;
    return {{std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)},
            {std::max(hi.x, q.x), std::max(hi.y, q.y), std::max(hi.z, q.z)}};
}

// Group count and largest per-group plane count of the *trigger_brush_<group>_plane_<ordinal> keys.
static std::pair<std::size_t, std::size_t> trigger_halfspace_extent(const Entity &entity)
{
    constexpr std::string_view prefix = "*trigger_brush_";
    std::map<unsigned, std::size_t> planes;
    for (const auto &[key, value] : entity.properties)
    {
        unsigned group{};
        if (key.starts_with(prefix) &&
            std::from_chars(key.data() + prefix.size(), key.data() + key.size(), group).ec == std::errc{})
            ++planes[group];
    }
    std::size_t most = 0;
    for (const auto &[group, count] : planes)
        most = (std::max)(most, count);
    return {planes.size(), most};
}
// The format bounds are the u8 face/vertex fields and the 24-bit BVH address; the engine's
// halfspace-key parse is only verified up to the triggers.json "halfspace_keys" counts.
static std::string trigger_halfspace_unverified(const Entity &entity)
{
    static const auto verified = [] {
        namespace P = rb_profile;
        const auto *keys = P::member(P::member(rb_profile_json("rebuild/triggers.json"), "halfspace_keys"), "verified");
        const auto *groups = P::member(keys, "brush_groups");
        const auto *planes = P::member(keys, "planes_per_group");
        need(groups && planes, "Trigger profile (foundation/profiles/rebuild/triggers.json) lacks halfspace_keys.verified");
        return std::pair{std::size_t(P::number(*groups)), std::size_t(P::number(*planes))};
    }();
    const auto [groups, planes] = trigger_halfspace_extent(entity);
    if (groups <= verified.first && planes <= verified.second)
        return {};
    return std::to_string(groups) + " brush groups with up to " + std::to_string(planes) +
           " planes each exceed the in-game verified " + std::to_string(verified.first) + " groups / " +
           std::to_string(verified.second) + " planes per group";
}
bool encode_trigger_halfspaces(const Entity &entity, Bytes &output, CompileBounds &bounds, std::string &error)
{
    try
    {
        constexpr std::string_view prefix = "*trigger_brush_";
        std::map<unsigned, std::map<unsigned, Face>> groups;
        for (const auto &[key, value] : entity.properties)
        {
            if (!key.starts_with(prefix))
                continue;
            unsigned ordinal{};
            auto end = key.data() + key.size();
            unsigned group{};
            auto index = std::from_chars(key.data() + prefix.size(), end, group);
            need(index.ec == std::errc{} &&
                     std::string_view(index.ptr, std::size_t(end - index.ptr)).starts_with("_plane_"),
                 "Malformed trigger brush index");
            auto parsed = std::from_chars(index.ptr + 7, end, ordinal);
            need(parsed.ec == std::errc{} && parsed.ptr == end, "Invalid trigger plane index");
            std::istringstream input(value);
            input.imbue(std::locale::classic());
            Vec3 n;
            double d;
            std::string tail;
            need(bool(input >> n.x >> n.y >> n.z >> d) && !(input >> tail), "Malformed trigger halfspace");
            double size = length(n);
            need(std::isfinite(size) && size > 1e-10 && std::isfinite(d), "Invalid trigger normal or distance");
            n = n * (1 / size);
            auto p = n * (d / size);
            auto u = normalized(cross(n, std::abs(n.z) < .9 ? Vec3{0, 0, 1} : Vec3{1, 0, 0}));
            Face face;
            face.points = {p, p + cross(n, u), p + u};
            need(groups[group].emplace(ordinal, face).second, "Duplicate trigger plane");
        }
        need(!groups.empty(), "Missing trigger planes");
        Bytes leaves;
        std::vector<CompileBounds> boxes;
        std::vector<unsigned> offsets;
        std::size_t plane_groups = 0;
        for (const auto &[index, planes] : groups)
        {
            need(index == boxes.size(), "Sparse trigger brush ordinals");
            offsets.push_back(unsigned(leaves.size() / 4));
            auto leaf = convex_trigger_leaf(planes, boxes.emplace_back());
            plane_groups += (std::size_t(leaf[1]) + 3) / 4;
            leaves.insert(leaves.end(), leaf.begin(), leaf.end());
            bounds = index ? union_bounds(bounds, boxes.back()) : boxes.back();
        }
        // The client turns a sound or fog volume into groups of 4 planes and marks each brush's last group in a u32[3] bit
        // set without a bound check, so a larger volume overwrites its own planes.
        constexpr std::size_t plane_group_bits = 3 * 32;
        if (rb_triggers::trigger_profile().plane_set_class(entity.property("classname")))
            need(plane_groups <= plane_group_bits,
                 "Volume has " + std::to_string(plane_groups) + " groups of 4 planes and the game holds " +
                     std::to_string(plane_group_bits) + ". Fix: use fewer or simpler brushes, or split the volume");
        Bytes result;
        wrap_trigger_leaf(bounds, entity.property("classname"), leaves, result);
        if (groups.size() > 1)
        {
            // Native four-lane BVH. Node addresses count 64-byte records,
            // convex leaf addresses count DWORDs from the shared leaf stream.
            auto start = result.size() - 64;
            result.resize(start);
            float quantum = 1;
            for (auto p : {bounds.minimum, bounds.maximum})
                while (double(quantum) * 32000 < std::max({std::abs(p.x), std::abs(p.y), std::abs(p.z)}))
                    quantum *= 2;
            auto build = [&](auto &self, unsigned first, unsigned count) -> unsigned {
                auto at = result.size();
                result.resize(at + 64);
                for (unsigned lane = 0; lane < 4; ++lane)
                {
                    unsigned kind = 1, address = 0;
                    if (lane < count)
                    {
                        unsigned begin = first + (count <= 4 ? lane : count * lane / 4);
                        unsigned end = count <= 4 ? begin + 1 : first + count * (lane + 1) / 4;
                        auto box = boxes[begin];
                        for (unsigned i = begin + 1; i < end; ++i)
                            box = union_bounds(box, boxes[i]);
                        kind = count <= 4 ? 8 : 0;
                        address = kind == 8 ? offsets[begin] : self(self, begin, end - begin);
                        need(address < (1u << 24), "Trigger BVH address exceeds the 24-bit node address field");
                        unsigned axis = 0;
                        for (auto p : {box.minimum, box.maximum})
                        {
                            for (auto value : {p.x, p.y, p.z})
                            {
                                auto pos = at + (axis % 3) * 16 + (axis / 3) * 8 + 2 * lane;
                                auto q = std::uint16_t(
                                    int(axis < 3 ? std::floor(value / quantum) : std::ceil(value / quantum)));
                                result[pos] = std::uint8_t(q);
                                result[pos + 1] = std::uint8_t(q >> 8);
                                ++axis;
                            }
                        }
                    }
                    result[at + 56 + (lane / 2) * 4] |= std::uint8_t(kind << (4 * (lane % 2)));
                    for (unsigned j = 0; j < 3; ++j)
                        result[at + 49 + 4 * lane + j] = std::uint8_t(address >> (8 * j));
                }
                return unsigned((at - start) / 64);
            };
            build(build, 0, unsigned(boxes.size()));
        }
        output = std::move(result);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}

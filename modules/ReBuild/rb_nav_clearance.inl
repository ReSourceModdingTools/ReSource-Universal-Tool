// Included in the Recast adapter. Build a temporary hierarchy over the actual
// collision triangles so a landing on the far side of a wall is not sufficient.
struct JumpClearance
{
    struct Box
    {
        using C = std::remove_cvref_t<decltype(Vec3{}.x)>;
        static constexpr C kInf = std::numeric_limits<C>::infinity(); /* empty box: any add() replaces it */
        Vec3 lo{kInf, kInf, kInf}, hi{-kInf, -kInf, -kInf};
        void add(Vec3 v)
        {
            lo = {std::min(lo.x, v.x), std::min(lo.y, v.y), std::min(lo.z, v.z)};
            hi = {std::max(hi.x, v.x), std::max(hi.y, v.y), std::max(hi.z, v.z)};
        }
        bool intersects(const Box &b) const
        {
            return lo.x <= b.hi.x && hi.x >= b.lo.x && lo.y <= b.hi.y && hi.y >= b.lo.y && lo.z <= b.hi.z &&
                   hi.z >= b.lo.z;
        }
    };
    struct Branch
    {
        Box box;
        unsigned first{}, count{}, left{}, right{};
    };
    const Geometry &mesh;
    std::vector<unsigned> order;
    std::vector<Branch> branches;
    Vec3 v(unsigned i) const
    {
        auto p = mesh.vertices[i];
        return {p.x, p.y, p.z};
    }
    struct Part
    {
        unsigned index, first, count;
    };
    static constexpr unsigned leaf = 16;
    explicit JumpClearance(const Geometry &g, const ParallelOptions &parallel) : mesh(g)
    {
        const auto n = static_cast<unsigned>(g.walkable.size());
        order.resize(n);
        for (unsigned i = 0; i < n; ++i)
            order[i] = 3 * i;
        branches.resize(nodes(n));
        // Halves share no triangle and the place of every branch follows from the counts, so the parts of a level split
        // at the same time. With a few parts per CPU, each is finished on its own.
        std::vector<Part> parts{{0, 0, n}}, next;
        const std::size_t enough = std::size_t(map_available_cpus()) * 4;
        while (parts.size() < enough && parts.front().count > leaf && parts.back().count > leaf)
        {
            next.assign(parts.size() * 2, {});
            map_parallel_for(parts.size(), parallel, [&](std::size_t i) {
                split(parts[i]);
                const auto &p = parts[i];
                const auto &branch = branches[p.index];
                next[i * 2] = {branch.left, p.first, p.count / 2};
                next[i * 2 + 1] = {branch.right, p.first + p.count / 2, p.count - p.count / 2};
            });
            cancelled();
            parts.swap(next);
        }
        map_parallel_for(parts.size(), parallel, [&](std::size_t i) { build(parts[i]); });
        cancelled();
    }
    // Branches of a part and everything below it.
    static unsigned nodes(unsigned count)
    {
        return count > leaf ? 1 + nodes(count / 2) + nodes(count - count / 2) : 1;
    }
    // Fills the branch of a part; a part with more triangles than a leaf holds is divided at its middle triangle.
    void split(const Part &part)
    {
        cancelled();
        const auto [index, first, count] = part;
        Box b;
        for (unsigned i = first; i < first + count; i++)
            for (unsigned j = 0; j < 3; j++)
                b.add(v(order[i] + j));
        branches[index] = {b, first, count};
        if (count > leaf)
        {
            Vec3 d = b.hi - b.lo;
            auto key = [&](unsigned i) {
                auto p = v(i) + v(i + 1) + v(i + 2);
                return d.x > d.y && d.x > d.z ? p.x : (d.y > d.z ? p.y : p.z);
            };
            auto mid = count / 2;
            std::nth_element(order.begin() + first, order.begin() + first + mid, order.begin() + first + count,
                             [&](unsigned a, unsigned c) { return key(a) < key(c); });
            branches[index].left = index + 1;
            branches[index].right = index + 1 + nodes(mid);
        }
    }
    void build(const Part &part)
    {
        split(part);
        if (part.count <= leaf)
            return;
        const auto mid = part.count / 2;
        build({branches[part.index].left, part.first, mid});
        build({branches[part.index].right, part.first + mid, part.count - mid});
    }
    bool blocked(const Box &b, unsigned index = 0) const
    {
        const auto &node = branches[index];
        if (!node.box.intersects(b))
            return false;
        if (node.left)
            return blocked(b, node.left) || blocked(b, node.right);
        auto center = (b.hi + b.lo) * .5, half = (b.hi - b.lo) * .5;
        for (unsigned k = node.first; k < node.first + node.count; k++)
        {
            auto i = order[k];
            Vec3 a = v(i) - center, c = v(i + 1) - center, d = v(i + 2) - center;
            auto separate = [&](Vec3 n) {
                double extent = std::abs(n.x) * half.x + std::abs(n.y) * half.y + std::abs(n.z) * half.z;
                double x = dot(n, a), y = dot(n, c), z = dot(n, d);
                return std::min({x, y, z}) > extent || std::max({x, y, z}) < -extent;
            };
            if (separate(cross(c - a, d - a)))
                continue;
            bool apart = false;
            for (Vec3 n : {Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}})
            {
                if (separate(n) || separate(cross(n, c - a)) || separate(cross(n, d - c)) || separate(cross(n, a - d)))
                {
                    apart = true;
                    break;
                }
            }
            if (!apart)
                return true;
        }
        return false;
    }
};

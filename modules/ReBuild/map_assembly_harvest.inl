// Assemblies harvest (map-harvest-presets --assemblies), included by map_editor_quick_presets.cpp inside
// rsr::map::quick_presets. Writes foundation/profiles/rebuild/assemblies.json (resource-assemblies-v1, read by
// modules/ReBuild/map_assemblies.hpp). Everything is measured on the input maps:
// - seeds: entities with a script_name, grouped by classname + script_name;
// - parts: entities (static props included) whose seed-local offset, yaw difference and identity (classname,
//   editorclass, script_name, model) repeat on at least two seeds and the coverage fraction of seeds; each
//   entity counts for the nearest seed (or end) only; seeds at the same place on 2 maps are 1 seed (map variants);
// - the end: a part the seed's parts reach through link_to_guid_* / link_guid whose offset does not repeat (a cable
//   end); its distance from the seed is the cable length, and parts nearest it anchor to it;
// - per part: measured coverage, the keyvalues that repeat, links to other parts, the trigger shape (the convex hulls
//   of its inline "*collN" collision, else its brush model bounds), and position-valued keys (rest points) per cable
//   length in the seed frame;
// - brush entities ("model" "*N") that are no triggers: found by the surface centroid of their model collision, which
//   turns with the shape, and written with that collision as an entity collision block (rsr/map_brush_collision.hpp),
//   or with the reason it cannot leave its map.
namespace assembly_harvest
{
struct Box
{
    Vec3 lo, hi;
    bool valid{};
    // Brush models with collision triangles of their own (area > 0).
    Vec3 centroid{}, surface_lo{}, surface_hi{}; // entity space
    double area{};
    std::size_t triangles{}, meshes{};
    std::string collision, why; // base64 collision block, or the reason there is none
};
struct Rec
{
    std::uint32_t sig{};
    Vec3 at{};
    double pitch{}, yaw{}, roll{};
    std::uint64_t guid{};
    std::vector<std::pair<std::uint32_t, std::uint64_t>> links; // key id -> target guid
    std::vector<std::pair<std::uint32_t, std::uint32_t>> kv;    // key id -> value id
    bool box{}, turned{}; // turned: the entity states "angles" (otherwise its orientation is not part of its identity)
    Vec3 half{};
    std::int32_t shape{-1}; // MapRecs::shapes row: convex hulls around `at`, world axes
    std::int32_t brush{-1}; // MapRecs::models row: brush entity held around its surface centroid (`at`)
};
struct MapRecs
{
    std::string name;
    std::vector<Rec> recs;
    std::vector<std::vector<bsp::TriggerHull>> shapes;
    std::vector<Box> models;
    std::unordered_map<std::uint64_t, std::uint32_t> by_guid;
    std::unordered_multimap<std::uint64_t, std::uint32_t> linked_from; // target guid -> rec that links to it
};
struct SigInfo
{
    std::string classname, script_name;
    bool is_static{}, cable{};
};
constexpr double pi = 3.14159265358979323846;
inline Vec3 turn(Vec3 v, double yaw)
{
    const double r = yaw * pi / 180, c = std::cos(r), s = std::sin(r);
    return {c * v.x - s * v.y, s * v.x + c * v.y, v.z};
}
// Source entity angles (pitch, yaw, roll in degrees) applied to a local vector.
inline Vec3 rotate(Vec3 v, double pitch, double yaw, double roll)
{
    const double p = pitch * pi / 180, y = yaw * pi / 180, r = roll * pi / 180;
    const double sp = std::sin(p), cp = std::cos(p), sy = std::sin(y), cy = std::cos(y), sr = std::sin(r),
                 cr = std::cos(r);
    return {cp * cy * v.x + (sr * sp * cy - cr * sy) * v.y + (cr * sp * cy + sr * sy) * v.z,
            cp * sy * v.x + (sr * sp * sy + cr * cy) * v.y + (cr * sp * sy - sr * cy) * v.z,
            -sp * v.x + sr * cp * v.y + cr * cp * v.z};
}
inline double wrap(double a)
{
    a = std::fmod(a, 360.0);
    if (a <= -180)
        a += 360;
    else if (a > 180)
        a -= 360;
    return a;
}
inline bool three(std::string_view text, Vec3 &v)
{
    std::array<double, 3> n{};
    std::size_t i = 0;
    const char *p = text.data(), *end = text.data() + text.size();
    while (p < end)
    {
        while (p < end && (*p == ' ' || *p == '\t'))
            ++p;
        if (p == end)
            break;
        if (i == 3)
            return false;
        auto r = std::from_chars(p, end, n[i]);
        if (r.ec != std::errc{} || !std::isfinite(n[i]))
            return false;
        p = r.ptr;
        ++i;
    }
    v = {n[0], n[1], n[2]};
    return i == 3;
}

struct Collector
{
    double coverage{}, tolerance{}, angle_tolerance{};
    std::vector<std::string> strings;
    std::unordered_map<std::string, std::uint32_t> ids;
    std::map<std::uint32_t, SigInfo> sigs;
    std::vector<MapRecs> maps;

    std::uint32_t id(std::string_view s)
    {
        auto [it, fresh] = ids.try_emplace(std::string(s), std::uint32_t(strings.size()));
        if (fresh)
            strings.emplace_back(s);
        return it->second;
    }

    // models: brush models by index ("*N"), from the BSP model and collision lumps; empty when the source has none.
    void add(std::string name, const Document &doc, const std::vector<Box> &models)
    {
        auto &m = maps.emplace_back();
        m.name = std::move(name);
        m.models = models;
        for (const auto &e : doc.entities)
        {
            const auto cls = e.property("classname");
            if (cls.empty() || rb_is_world_class_s3(cls))
                continue;
            Rec r;
            std::string model = e.property("model");
            Vec3 origin{}, angles{};
            three(e.property("origin"), origin);
            if (three(e.property("angles"), angles))
                r.pitch = angles.x, r.yaw = angles.y, r.roll = angles.z, r.turned = true;
            r.at = origin;
            if (model.starts_with("*"))
            {
                std::size_t index{};
                const auto t = std::string_view(model).substr(1);
                const auto p = std::from_chars(t.data(), t.data() + t.size(), index);
                if (p.ec == std::errc{} && index < models.size() && models[index].valid)
                {
                    const auto &b = models[index];
                    r.box = true;
                    r.at = origin + (b.lo + b.hi) * 0.5;
                    r.half = (b.hi - b.lo) * 0.5;
                    if (b.area > 0 && !find_trigger_class(cls))
                    {
                        r.brush = std::int32_t(index);
                        r.at = origin + rotate(b.centroid, r.pitch, r.yaw, r.roll);
                    }
                }
                model.clear(); // a brush model index is per map, not an identity
            }
            // Inline collision ("*coll0".."*collN", base64 chunks): the trigger's real shape. Decoded into convex
            // hulls, turned by the entity's angles and held around their vertex mean (a point that turns with them).
            std::map<unsigned, std::string_view> chunks;
            for (const auto &[raw, value] : e.properties)
            {
                const auto key = lower(raw);
                unsigned n{};
                if (key.starts_with("*coll") && key.size() > 5 &&
                    std::from_chars(key.data() + 5, key.data() + key.size(), n).ptr == key.data() + key.size())
                    chunks.emplace(n, value);
            }
            if (!chunks.empty())
            {
                std::string text, why;
                for (const auto &c : chunks)
                    text += c.second;
                std::vector<std::uint8_t> bytes;
                std::vector<bsp::TriggerHull> hulls;
                if (bsp::decode_trigger_collision_text(text, bytes, why) &&
                    bsp::decode_trigger_collision(bytes, hulls, why))
                {
                    Vec3 mean{};
                    std::size_t count = 0;
                    for (auto &h : hulls)
                        for (auto &v : h.vertices)
                            v = rotate(v, r.pitch, r.yaw, r.roll), mean = mean + v, ++count;
                    mean = mean * (1.0 / double(count));
                    for (auto &h : hulls)
                        for (auto &v : h.vertices)
                        {
                            v = v - mean;
                            r.half = {std::max(r.half.x, std::abs(v.x)), std::max(r.half.y, std::abs(v.y)),
                                      std::max(r.half.z, std::abs(v.z))};
                        }
                    r.box = true;
                    r.at = origin + mean;
                    r.shape = std::int32_t(m.shapes.size());
                    r.brush = -1;
                    m.shapes.push_back(std::move(hulls));
                }
                else
                    std::cout << m.name << ": " << cls << " collision not decoded: " << why << "\n";
            }
            for (const auto &[raw, value] : e.properties)
            {
                const auto key = lower(raw);
                // Brush model indices and inline collision are generated per map, not part of an identity.
                if (key == "origin" || key == "angles" || key.starts_with("_resource_") ||
                    (key == "model" && value.starts_with("*")) || key.starts_with("*coll"))
                    continue;
                if (key == "link_guid" || key.starts_with("link_to_guid_"))
                {
                    std::string_view hex = value;
                    if (hex.starts_with("0x") || hex.starts_with("0X"))
                        hex.remove_prefix(2);
                    std::uint64_t n{};
                    auto p = std::from_chars(hex.data(), hex.data() + hex.size(), n, 16);
                    if (p.ec != std::errc{} || p.ptr != hex.data() + hex.size() || !n)
                        continue;
                    if (key == "link_guid")
                        r.guid = n;
                    else
                        r.links.emplace_back(id(raw), n);
                    continue;
                }
                r.kv.emplace_back(id(raw), id(value));
            }
            const auto script = e.property("script_name");
            const auto sig = id(cls + '\x1f' + e.property("editorclass") + '\x1f' + script + '\x1f' + model);
            r.sig = sig;
            if (auto [it, fresh] = sigs.try_emplace(sig); fresh)
            {
                it->second.classname = cls;
                it->second.script_name = script;
                it->second.is_static = rb_class_is_s3("static_prop", cls);
                it->second.cable = rb_class_is_s3("zipline", cls);
            }
            const auto index = std::uint32_t(m.recs.size());
            if (r.guid)
                m.by_guid.emplace(r.guid, index);
            for (const auto &l : r.links)
                m.linked_from.emplace(l.second, index);
            m.recs.push_back(std::move(r));
        }
    }

    // ---- analysis ----
    struct Ref
    {
        std::uint32_t map, rec;
        bool operator<(const Ref &o) const { return map != o.map ? map < o.map : rec < o.rec; }
        bool operator==(const Ref &o) const = default;
    };
    struct Anchor
    {
        std::uint32_t seed;
        Vec3 at;
        double yaw;
        bool end;
    };
    struct Inst
    {
        std::uint32_t seed;
        Ref ref;
    };
    struct Found
    {
        std::uint32_t sig{};
        bool end{}, variable{};
        std::vector<Inst> inst; // one per seed
    };
    std::size_t need(std::size_t seeds) const
    {
        return std::max<std::size_t>(2, std::size_t(std::ceil(coverage * double(seeds) - 1e-9)));
    }
    long long q(double v, double step) const { return std::llround(v / step); }
    const Rec &rec(Ref r) const { return maps[r.map].recs[r.rec]; }

    // Parts by repeating offsets: every candidate record counts for its nearest anchor.
    struct Hit
    {
        std::uint32_t sig;
        bool end, turned;
        Vec3 local;
        std::array<double, 3> angles; // pitch, yaw from the anchor, roll
        Inst inst;
    };
    // Compared directly: rounding each offset to a step would split equal offsets that lie on a step's edge.
    bool same_place(const Hit &x, const Hit &y) const
    {
        if (x.turned != y.turned || std::abs(x.local.x - y.local.x) > tolerance ||
            std::abs(x.local.y - y.local.y) > tolerance || std::abs(x.local.z - y.local.z) > tolerance)
            return false;
        for (std::size_t i = 0; x.turned && i < x.angles.size(); ++i)
            if (std::abs(wrap(x.angles[i] - y.angles[i])) > angle_tolerance)
                return false;
        return true;
    }
    std::vector<Found> offsets(const std::vector<Ref> &seeds, const std::vector<std::vector<Anchor>> &anchors,
                               const std::set<Ref> &skip) const
    {
        std::vector<Hit> hits;
        const auto least = need(seeds.size());
        std::vector<std::size_t> of_sig(strings.size());
        for (std::uint32_t mi = 0; mi < maps.size(); ++mi)
            if (!anchors[mi].empty())
                for (const auto &r : maps[mi].recs)
                    ++of_sig[r.sig];
        for (std::uint32_t mi = 0; mi < maps.size(); ++mi)
        {
            const auto &as = anchors[mi];
            if (as.empty())
                continue;
            const auto &recs = maps[mi].recs;
            // Nearest anchor through a 2D grid whose cell holds about one anchor on average (cell size from the
            // anchors' own spread); rings widen until no closer anchor can exist. Same pick as a full scan
            // (smallest distance, lowest index on ties).
            double lo_x = as.front().at.x, hi_x = lo_x, lo_y = as.front().at.y, hi_y = lo_y;
            for (const auto &a : as)
                lo_x = std::min(lo_x, a.at.x), hi_x = std::max(hi_x, a.at.x), lo_y = std::min(lo_y, a.at.y),
                hi_y = std::max(hi_y, a.at.y);
            const double cell =
                std::max(std::sqrt(std::max(hi_x - lo_x, 1.0) * std::max(hi_y - lo_y, 1.0) / double(as.size())), 1.0);
            auto cell_of = [&](double v) { return (long long)std::floor(v / cell); };
            std::unordered_map<long long, std::vector<std::size_t>> grid;
            auto cell_key = [](long long x, long long y) { return (x << 32) ^ (y & 0xffffffffll); };
            const long long gx0 = cell_of(lo_x), gx1 = cell_of(hi_x), gy0 = cell_of(lo_y), gy1 = cell_of(hi_y);
            for (std::size_t ai = 0; ai < as.size(); ++ai)
                grid[cell_key(cell_of(as[ai].at.x), cell_of(as[ai].at.y))].push_back(ai);
            for (std::uint32_t ri = 0; ri < recs.size(); ++ri)
            {
                const auto &r = recs[ri];
                if (of_sig[r.sig] < least || skip.contains({mi, ri}))
                    continue;
                std::size_t best = 0;
                double d = std::numeric_limits<double>::infinity();
                const long long cx = cell_of(r.at.x), cy = cell_of(r.at.y);
                const long long reach = std::max({std::abs(cx - gx0), std::abs(cx - gx1), std::abs(cy - gy0),
                                                  std::abs(cy - gy1)});
                std::size_t visited = 0;
                for (long long ring = 0; ring <= reach; ++ring)
                {
                    if (ring > 0 && std::isfinite(d) && double(ring - 1) * cell * double(ring - 1) * cell > d)
                        break;
                    visited += std::size_t(8 * ring + 1);
                    if (visited > as.size())
                    {
                        // Walking further would cost more than looking at every anchor.
                        for (std::size_t ai = 0; ai < as.size(); ++ai)
                        {
                            const auto v = r.at - as[ai].at;
                            const double dd = dot(v, v);
                            if (dd < d || (dd == d && ai < best))
                                d = dd, best = ai;
                        }
                        break;
                    }
                    for (long long x = cx - ring; x <= cx + ring; ++x)
                        for (long long y = cy - ring; y <= cy + ring; y += std::abs(x - cx) == ring ? 1 : 2 * ring)
                        {
                            const auto f = grid.find(cell_key(x, y));
                            if (f == grid.end())
                                continue;
                            for (const auto ai : f->second)
                            {
                                const auto v = r.at - as[ai].at;
                                const double dd = dot(v, v);
                                if (dd < d || (dd == d && ai < best))
                                    d = dd, best = ai;
                            }
                        }
                }
                const auto &a = as[best];
                const auto local = turn(r.at - a.at, -a.yaw);
                hits.push_back({r.sig, a.end, r.turned, local, {r.pitch, r.yaw - a.yaw, r.roll}, {a.seed, {mi, ri}}});
            }
        }
        // Sorted by identity then local x, so the hits that can share a place are close together. A hit joins the
        // nearest open place that its seed does not fill yet, or opens one; a place closes once x has moved past it.
        std::sort(hits.begin(), hits.end(), [](const Hit &x, const Hit &y) {
            return std::tie(x.sig, x.end, x.local.x, x.inst.seed, x.inst.ref) <
                   std::tie(y.sig, y.end, y.local.x, y.inst.seed, y.inst.ref);
        });
        struct Place
        {
            std::size_t first; // the hit that opened it
            std::vector<Inst> inst;
            std::set<std::uint32_t> filled;
        };
        std::vector<Found> out;
        std::vector<Place> open;
        auto close = [&](Place &p) {
            if (p.inst.size() < least)
                return;
            std::sort(p.inst.begin(), p.inst.end(), [](const Inst &x, const Inst &y) { return x.seed < y.seed; });
            out.push_back({hits[p.first].sig, hits[p.first].end, false, std::move(p.inst)});
        };
        for (std::size_t at = 0; at < hits.size(); ++at)
        {
            const auto &h = hits[at];
            for (auto p = open.begin(); p != open.end();)
            {
                const auto &f = hits[p->first];
                if (f.sig == h.sig && f.end == h.end && h.local.x - f.local.x <= tolerance)
                {
                    ++p;
                    continue;
                }
                close(*p);
                p = open.erase(p);
            }
            Place *best = nullptr;
            double d = std::numeric_limits<double>::infinity();
            for (auto &p : open)
            {
                const auto &f = hits[p.first];
                if (!same_place(f, h) || p.filled.contains(h.inst.seed))
                    continue;
                const auto v = h.local - f.local;
                if (const double dd = dot(v, v); dd < d)
                    d = dd, best = &p;
            }
            if (!best)
                best = &open.emplace_back(Place{at, {}, {}});
            best->inst.push_back(h.inst);
            best->filled.insert(h.inst.seed);
        }
        for (auto &p : open)
            close(p);
        std::sort(out.begin(), out.end(), [](const Found &x, const Found &y) {
            return x.inst.size() != y.inst.size() ? x.inst.size() > y.inst.size() : x.inst.front().ref < y.inst.front().ref;
        });
        return out;
    }

    // Write one assembly; false when the seed has no repeating parts.
    template <class W> bool assembly(const std::vector<Ref> &members, W &w) const
    {
        // A group member that another member links to (one way) is a piece of that member's assembly, not an
        // assembly of its own: it must stay free to be measured as a part (a cable start and its end are built
        // alike and share a script_name). When every member is linked to that way (a ring), only differently
        // built members are pieces.
        const std::set<Ref> group_refs(members.begin(), members.end());
        const auto pieces_of = [&](bool alike) {
            std::set<Ref> pieces;
            for (const auto &from : members)
                for (const auto &[key, guid] : rec(from).links)
                {
                    const auto f = maps[from.map].by_guid.find(guid);
                    if (f == maps[from.map].by_guid.end())
                        continue;
                    const Ref to{from.map, f->second};
                    if (!group_refs.contains(to) || to == from || (!alike && rec(to).sig == rec(from).sig))
                        continue;
                    if (std::ranges::none_of(rec(to).links, [&](const auto &l) { return l.second == rec(from).guid; }))
                        pieces.insert(to);
                }
            return pieces;
        };
        auto pieces = pieces_of(true);
        if (pieces.size() == members.size())
            pieces = pieces_of(false);
        std::vector<Ref> seeds;
        // Variants of a map (a console build, a later update) hold the same thing at the same place. That is 1 seed seen
        // twice, not 2: counted as 2, everything around it would repeat and the whole map would become its parts.
        std::set<Ref> skip;
        for (const auto &m : members)
        {
            if (pieces.contains(m))
                continue;
            skip.insert(m);
            if (std::ranges::none_of(seeds, [&](const Ref &s) {
                    return s.map != m.map && length(rec(s).at - rec(m).at) <= tolerance &&
                           std::abs(wrap(rec(s).yaw - rec(m).yaw)) <= angle_tolerance;
                }))
                seeds.push_back(m);
        }
        if (seeds.empty())
            return false;
        const auto n = seeds.size();
        const auto least = need(n);
        std::vector<std::vector<Anchor>> anchors(maps.size());
        for (std::uint32_t i = 0; i < n; ++i)
            anchors[seeds[i].map].push_back({i, rec(seeds[i]).at, rec(seeds[i]).yaw, false});
        auto parts = offsets(seeds, anchors, skip);
        if (parts.empty())
            return false;
        // Linked members of the seed and its parts, by link path.
        std::map<std::string, std::vector<Inst>> linked;
        {
            std::vector<std::vector<std::pair<Ref, std::string>>> roots(n);
            for (std::uint32_t i = 0; i < n; ++i)
                roots[i].push_back({seeds[i], "0"});
            for (std::size_t p = 0; p < parts.size(); ++p)
                for (const auto &in : parts[p].inst)
                    roots[in.seed].push_back({in.ref, std::to_string(p + 1)});
            // Walked level by level over all seeds at once: a path is extended only while it reaches at least
            // `least` distinct seeds, because a longer path can never repeat on more seeds than its prefix (the
            // kept paths are exactly those of a full walk, without walking whole link networks per seed).
            struct Step
            {
                std::uint32_t seed;
                Ref ref;
                std::string path;
            };
            std::vector<std::set<Ref>> seen(n);
            std::vector<std::set<std::string>> counted(n);
            std::vector<Step> frontier;
            for (std::uint32_t i = 0; i < n; ++i)
                for (auto &r : roots[i])
                    if (seen[i].insert(r.first).second)
                        frontier.push_back({i, r.first, r.second});
            while (!frontier.empty())
            {
                std::vector<Step> next;
                for (const auto &[i, ref, path] : frontier)
                {
                    const auto &m = maps[ref.map];
                    const auto &r = m.recs[ref.rec];
                    auto visit = [&](std::uint32_t to, std::string step) {
                        const Ref t{ref.map, to};
                        if (skip.contains(t) || seen[i].contains(t))
                            return;
                        next.push_back({i, t, path + step + strings[m.recs[to].sig]});
                    };
                    // Only what the seed and its parts link to: an entity that links to them without sitting at a
                    // repeating offset belongs to another system (offset members are found by offsets()).
                    for (const auto &[key, guid] : r.links)
                        if (auto f = m.by_guid.find(guid); f != m.by_guid.end())
                            visit(f->second, "\x1e+" + strings[key] + ">");
                }
                std::unordered_map<std::string, std::set<std::uint32_t>> reach;
                for (const auto &st : next)
                    reach[st.path].insert(st.seed);
                frontier.clear();
                for (auto &st : next)
                    if (reach[st.path].size() >= least && seen[st.seed].insert(st.ref).second)
                    {
                        if (counted[st.seed].insert(st.path).second)
                            linked[st.path].push_back({st.seed, st.ref});
                        frontier.push_back(std::move(st));
                    }
            }
        }
        // Linked members whose seed-local offset does not repeat follow a cable: the farthest is the end.
        std::vector<Found> variable;
        for (auto &[path, inst] : linked)
        {
            if (inst.size() < least)
                continue;
            std::map<std::array<long long, 3>, std::size_t> bins;
            for (const auto &in : inst)
            {
                const auto local = turn(rec(in.ref).at - rec(seeds[in.seed]).at, -rec(seeds[in.seed]).yaw);
                ++bins[{q(local.x, tolerance), q(local.y, tolerance), q(local.z, tolerance)}];
            }
            std::size_t modal = 0;
            for (auto &[k, c] : bins)
                modal = std::max(modal, c);
            if (double(modal) >= coverage * double(inst.size()))
                continue;
            variable.push_back({rec(inst.front().ref).sig, false, true, inst});
        }
        long end = -1;
        std::vector<std::optional<Ref>> ends(n);
        {
            double farthest = 0;
            for (std::size_t v = 0; v < variable.size(); ++v)
            {
                std::vector<double> d;
                for (const auto &in : variable[v].inst)
                    d.push_back(length(rec(in.ref).at - rec(seeds[in.seed]).at));
                std::nth_element(d.begin(), d.begin() + d.size() / 2, d.end());
                if (d[d.size() / 2] > farthest)
                    farthest = d[d.size() / 2], end = long(v);
            }
            if (end >= 0)
                for (const auto &in : variable[std::size_t(end)].inst)
                    ends[in.seed] = in.ref;
        }
        // Cable length groups: one representative length per measured group.
        std::vector<long long> group(n, std::numeric_limits<long long>::min());
        std::map<long long, std::vector<double>> lengths;
        for (std::uint32_t i = 0; i < n; ++i)
            if (ends[i])
            {
                const double l = length(rec(*ends[i]).at - rec(seeds[i]).at);
                group[i] = q(l, tolerance);
                lengths[group[i]].push_back(l);
            }
        std::map<long long, double> length_of;
        for (auto &[g, ls] : lengths)
        {
            std::sort(ls.begin(), ls.end());
            length_of[g] = std::round(ls[ls.size() / 2] * 1000) / 1000;
        }
        // With an end, recount offsets against seeds and ends so parts near the end anchor to it.
        if (end >= 0)
        {
            for (std::uint32_t i = 0; i < n; ++i)
                if (ends[i])
                    anchors[seeds[i].map].push_back({i, rec(*ends[i]).at, rec(seeds[i]).yaw, true});
            for (const auto &v : variable)
                for (const auto &in : v.inst)
                    skip.insert(in.ref);
            parts = offsets(seeds, anchors, skip);
        }
        // Final part list: the seed, offset parts, then the parts that follow the cable.
        std::vector<Found> all;
        {
            Found s;
            s.sig = rec(seeds.front()).sig;
            for (std::uint32_t i = 0; i < n; ++i)
                s.inst.push_back({i, seeds[i]});
            all.push_back(std::move(s));
        }
        std::set<Ref> taken(seeds.begin(), seeds.end());
        for (auto &p : parts)
        {
            std::erase_if(p.inst, [&](const Inst &in) { return taken.contains(in.ref); });
            if (p.inst.size() < least)
                continue;
            for (const auto &in : p.inst)
                taken.insert(in.ref);
            all.push_back(std::move(p));
        }
        long end_part = -1;
        for (std::size_t v = 0; v < variable.size(); ++v)
        {
            auto &p = variable[v];
            std::erase_if(p.inst, [&](const Inst &in) { return taken.contains(in.ref); });
            if (p.inst.size() < least)
                continue;
            for (const auto &in : p.inst)
                taken.insert(in.ref);
            if (long(v) == end)
                end_part = long(all.size());
            all.push_back(std::move(p));
        }
        if (all.size() < 2)
            return false;
        std::map<Ref, std::pair<std::uint32_t, std::size_t>> owner; // record -> seed, part
        for (std::size_t p = 0; p < all.size(); ++p)
            for (const auto &in : all[p].inst)
                owner[in.ref] = {in.seed, p};

        std::vector<bool> cable(all.size());
        for (std::size_t p = 0; p < all.size(); ++p)
            if (sigs.at(all[p].sig).cable)
            {
                cable[p] = true;
                for (const auto &in : all[p].inst)
                    for (const auto &[key, guid] : rec(in.ref).links)
                        if (auto f = maps[in.ref.map].by_guid.find(guid); f != maps[in.ref.map].by_guid.end())
                            if (auto o = owner.find({in.ref.map, f->second}); o != owner.end() && o->second.first == in.seed)
                                cable[o->second.second] = true;
            }
        const auto &seed_info = sigs.at(rec(seeds.front()).sig);
        w.StartObject();
        w.Key("classname");
        w.String(seed_info.classname.c_str());
        w.Key("script_name");
        w.String(seed_info.script_name.c_str());
        w.Key("instances");
        w.Uint64(n);
        {
            std::set<std::uint32_t> in_maps;
            for (const auto &s : seeds)
                in_maps.insert(s.map);
            w.Key("maps");
            w.Uint64(in_maps.size());
        }
        w.Key("end_part");
        w.Int64(end_part);
        w.Key("lengths");
        w.StartArray();
        for (auto &[g, ls] : lengths)
        {
            w.StartObject();
            w.Key("length");
            w.Double(length_of[g]);
            w.Key("instances");
            w.Uint64(ls.size());
            w.EndObject();
        }
        w.EndArray();
        w.Key("parts");
        w.StartArray();
        auto vec = [&](Vec3 v) {
            w.StartArray();
            for (double c : {v.x, v.y, v.z})
                w.Double(std::abs(c) < 5e-4 ? 0.0 : std::round(c * 1000) / 1000);
            w.EndArray();
        };
        for (std::size_t p = 0; p < all.size(); ++p)
        {
            const auto &part = all[p];
            const auto &info = sigs.at(part.sig);
            const auto count = part.inst.size();
            const bool end_anchor = part.end;
            auto frame = [&](const Inst &in) -> std::pair<Vec3, double> {
                const auto &s = rec(seeds[in.seed]);
                return {end_anchor && ends[in.seed] ? rec(*ends[in.seed]).at : s.at, s.yaw};
            };
            w.StartObject();
            w.Key("anchor");
            w.String(end_anchor ? "end" : "seed");
            w.Key("coverage");
            w.Double(std::round(double(count) / double(n) * 10000) / 10000);
            w.Key("instances");
            w.Uint64(count);
            if (info.is_static)
            {
                w.Key("static");
                w.Bool(true);
            }
            if (cable[p])
            {
                w.Key("cable");
                w.Bool(true);
            }
            // Offset: mean of the instances (per cable length for parts that follow the cable).
            auto mean_offset = [&](auto &&filter) {
                Vec3 sum{};
                std::size_t c = 0;
                for (const auto &in : part.inst)
                    if (filter(in))
                    {
                        const auto [at, yaw] = frame(in);
                        sum = sum + turn(rec(in.ref).at - at, -yaw);
                        ++c;
                    }
                return c ? sum * (1.0 / double(c)) : Vec3{};
            };
            if (part.variable)
            {
                std::map<long long, std::size_t> per;
                for (const auto &in : part.inst)
                    ++per[group[in.seed]];
                const auto most = std::max_element(per.begin(), per.end(),
                                                   [](auto &x, auto &y) { return x.second < y.second; })->first;
                w.Key("offset");
                vec(mean_offset([&](const Inst &in) { return group[in.seed] == most; }));
                w.Key("offset_by_length");
                w.StartArray();
                for (auto &[g, c] : per)
                    if (length_of.contains(g))
                    {
                        w.StartObject();
                        w.Key("length");
                        w.Double(length_of[g]);
                        w.Key("offset");
                        vec(mean_offset([&](const Inst &in) { return group[in.seed] == g; }));
                        w.EndObject();
                    }
                w.EndArray();
            }
            else
            {
                w.Key("offset");
                vec(mean_offset([](const Inst &) { return true; }));
            }
            // Brush entities: the model most instances share. Its collision keeps the axes of the entity it was
            // measured on, so angles and origin come from that same entity, stated or not.
            const Inst *brush = nullptr;
            {
                std::map<std::array<long long, 3>, std::pair<std::size_t, const Inst *>> shared;
                for (const auto &in : part.inst)
                    if (const auto &r = rec(in.ref); r.brush >= 0)
                    {
                        const auto &b = maps[in.ref.map].models[std::size_t(r.brush)];
                        auto &slot = shared[{(long long)b.triangles, (long long)b.meshes,
                                             q(std::sqrt(b.area), tolerance)}];
                        if (!slot.first++)
                            slot.second = &in;
                    }
                if (!shared.empty())
                    brush = std::max_element(shared.begin(), shared.end(), [](auto &x, auto &y) {
                                return x.second.first < y.second.first;
                            })->second.second;
            }
            {
                const auto &source = brush ? *brush : part.inst.front();
                const auto &first = rec(source.ref);
                if (first.turned || brush)
                {
                    w.Key("angles");
                    vec({wrap(first.pitch), p == 0 ? 0.0 : wrap(first.yaw - rec(seeds[source.seed]).yaw),
                         wrap(first.roll)});
                }
            }
            std::size_t guids = 0;
            for (const auto &in : part.inst)
                guids += rec(in.ref).guid ? 1 : 0;
            if (double(guids) >= coverage * double(count) && guids)
            {
                w.Key("guid");
                w.Bool(true);
            }
            // Trigger shape: the hulls most instances share. They are compared in the seed frame and in the world
            // frame; the frame more instances agree in is the one the shape keeps (a tie keeps the seed frame, as
            // offsets do).
            bool shaped = false;
            if (brush)
            {
                const auto &r = rec(brush->ref);
                const auto &b = maps[brush->ref.map].models[std::size_t(r.brush)];
                const double yaw = frame(*brush).second;
                const auto local = [&](Vec3 v) { return turn(rotate(v, r.pitch, r.yaw, r.roll), -yaw); };
                Vec3 half{};
                for (unsigned c = 0; c < 8; ++c)
                {
                    const auto t = local(Vec3{c & 1 ? b.surface_hi.x : b.surface_lo.x,
                                              c & 2 ? b.surface_hi.y : b.surface_lo.y,
                                              c & 4 ? b.surface_hi.z : b.surface_lo.z} - b.centroid);
                    half = {std::max(half.x, std::abs(t.x)), std::max(half.y, std::abs(t.y)),
                            std::max(half.z, std::abs(t.z))};
                }
                shaped = true;
                w.Key("box_half");
                vec(half);
                w.Key("brush_model");
                w.StartObject();
                w.Key("triangles");
                w.Uint64(b.triangles);
                w.Key("meshes");
                w.Uint64(b.meshes);
                w.Key("origin");
                vec(local(b.centroid) * -1.0);
                w.Key(b.collision.empty() ? "left_out" : "collision");
                w.String(b.collision.empty() ? b.why.c_str() : b.collision.c_str());
                w.EndObject();
            }
            if (!shaped)
            {
                using Key = std::vector<std::array<long long, 3>>;
                std::map<Key, std::pair<std::size_t, const Inst *>> in_seed, in_world;
                for (const auto &in : part.inst)
                {
                    const auto &r = rec(in.ref);
                    if (r.shape < 0)
                        continue;
                    const double yaw = frame(in).second;
                    Key a, b;
                    for (const auto &h : maps[in.ref.map].shapes[std::size_t(r.shape)])
                        for (const auto v : h.vertices)
                        {
                            const auto t = turn(v, -yaw);
                            a.push_back({q(t.x, tolerance), q(t.y, tolerance), q(t.z, tolerance)});
                            b.push_back({q(v.x, tolerance), q(v.y, tolerance), q(v.z, tolerance)});
                        }
                    std::sort(a.begin(), a.end());
                    std::sort(b.begin(), b.end());
                    for (auto *slot : {&in_seed[a], &in_world[b]})
                        if (!slot->first++)
                            slot->second = &in;
                }
                if (!in_seed.empty())
                {
                    const auto most = [](const auto &bins) {
                        return std::max_element(bins.begin(), bins.end(), [](auto &x, auto &y) {
                                   return x.second.first < y.second.first;
                               })->second;
                    };
                    const auto seed_best = most(in_seed), world_best = most(in_world);
                    const bool world = world_best.first > seed_best.first;
                    const auto &in = *(world ? world_best : seed_best).second;
                    const double yaw = world ? 0.0 : frame(in).second;
                    const auto &hulls = maps[in.ref.map].shapes[std::size_t(rec(in.ref).shape)];
                    Vec3 half{};
                    for (const auto &h : hulls)
                        for (const auto v : h.vertices)
                        {
                            const auto t = turn(v, -yaw);
                            half = {std::max(half.x, std::abs(t.x)), std::max(half.y, std::abs(t.y)),
                                    std::max(half.z, std::abs(t.z))};
                        }
                    shaped = true;
                    w.Key("box_half");
                    vec(half);
                    if (world)
                    {
                        w.Key("hull_frame");
                        w.String("world");
                    }
                    w.Key("hulls");
                    w.StartArray();
                    for (const auto &h : hulls)
                    {
                        w.StartObject();
                        w.Key("vertices");
                        w.StartArray();
                        for (const auto v : h.vertices)
                            vec(turn(v, -yaw));
                        w.EndArray();
                        w.Key("faces");
                        w.StartArray();
                        for (const auto &f : h.faces)
                        {
                            w.StartArray();
                            for (const auto i : f)
                                w.Uint(i);
                            w.EndArray();
                        }
                        w.EndArray();
                        w.EndObject();
                    }
                    w.EndArray();
                }
            }
            // Without inline collision: the brush model half size most instances share.
            if (!shaped)
            {
                std::map<std::array<long long, 3>, std::pair<std::size_t, Vec3>> boxes;
                for (const auto &in : part.inst)
                    if (const auto &r = rec(in.ref); r.box)
                    {
                        auto &b = boxes[{q(r.half.x, tolerance), q(r.half.y, tolerance), q(r.half.z, tolerance)}];
                        ++b.first;
                        b.second = r.half;
                    }
                if (!boxes.empty())
                {
                    const auto best = std::max_element(boxes.begin(), boxes.end(), [](auto &x, auto &y) {
                        return x.second.first < y.second.first;
                    });
                    w.Key("box_half");
                    vec(best->second.second);
                }
            }
            // Keyvalues: per key, the value most instances share when it covers the coverage fraction. Keys whose
            // values are positions that repeat in the seed frame per cable length become rest tables instead.
            std::map<std::uint32_t, std::map<std::uint32_t, std::size_t>> values;
            for (const auto &in : part.inst)
                for (const auto &[k, v] : rec(in.ref).kv)
                    ++values[k][v];
            w.Key("keyvalues");
            w.StartObject();
            std::vector<std::uint32_t> positional;
            for (const auto &[k, vs] : values)
            {
                // A world position by definition: never part of the identity, stored in the part's own frame.
                if (strings[k] == "lightingorigin_position")
                {
                    positional.push_back(k);
                    continue;
                }
                const auto best = std::max_element(vs.begin(), vs.end(),
                                                   [](auto &x, auto &y) { return x.second < y.second; });
                if (double(best->second) >= coverage * double(count))
                {
                    w.Key(strings[k].c_str());
                    w.String(strings[best->first].c_str());
                }
                else
                {
                    Vec3 v;
                    if (std::all_of(vs.begin(), vs.end(), [&](auto &x) { return three(strings[x.first], v); }))
                        positional.push_back(k);
                }
            }
            w.EndObject();
            // Rest tables: positional keys whose seed-local value repeats within each cable length group.
            {
                std::map<long long, std::vector<std::pair<std::string, Vec3>>> tables;
                for (const auto k : positional)
                {
                    std::map<long long, std::map<std::array<long long, 3>, std::pair<std::size_t, Vec3>>> per;
                    std::map<long long, std::size_t> group_count;
                    for (const auto &in : part.inst)
                    {
                        const auto &r = rec(in.ref);
                        ++group_count[group[in.seed]];
                        for (const auto &[key, value] : r.kv)
                            if (key == k)
                            {
                                Vec3 v;
                                three(strings[value], v);
                                const auto &s = rec(seeds[in.seed]);
                                const bool probe = strings[k] == "lightingorigin_position";
                                const auto [at, yaw] = frame(in);
                                const auto local = probe ? turn(v - at, -yaw) : turn(v - s.at, -s.yaw);
                                auto &b = per[group[in.seed]][{q(local.x, tolerance), q(local.y, tolerance),
                                                               q(local.z, tolerance)}];
                                ++b.first;
                                b.second = b.second + local;
                            }
                    }
                    for (auto &[g, bins] : per)
                    {
                        const auto best = std::max_element(bins.begin(), bins.end(), [](auto &x, auto &y) {
                            return x.second.first < y.second.first;
                        });
                        if (strings[k] == "lightingorigin_position" ||
                            double(best->second.first) >= coverage * double(group_count[g]))
                            tables[g].emplace_back(strings[k],
                                                   best->second.second * (1.0 / double(best->second.first)));
                    }
                }
                if (!tables.empty())
                {
                    w.Key("rest");
                    w.StartArray();
                    for (auto &[g, pts] : tables)
                    {
                        w.StartObject();
                        w.Key("length");
                        w.Double(length_of.contains(g) ? length_of[g] : 0.0);
                        w.Key("points");
                        w.StartObject();
                        for (auto &[key, v] : pts)
                        {
                            w.Key(key.c_str());
                            vec(v);
                        }
                        w.EndObject();
                        w.EndObject();
                    }
                    w.EndArray();
                }
            }
            // Links to other parts of the same seed.
            {
                std::map<std::pair<std::uint32_t, std::size_t>, std::size_t> links;
                for (const auto &in : part.inst)
                {
                    const auto &m = maps[in.ref.map];
                    std::set<std::pair<std::uint32_t, std::size_t>> once;
                    for (const auto &[key, guid] : rec(in.ref).links)
                        if (auto f = m.by_guid.find(guid); f != m.by_guid.end())
                            if (auto o = owner.find({in.ref.map, f->second});
                                o != owner.end() && o->second.first == in.seed && once.insert({key, o->second.second}).second)
                                ++links[{key, o->second.second}];
                }
                w.Key("links");
                w.StartArray();
                for (auto &[l, c] : links)
                    if (double(c) >= coverage * double(count))
                    {
                        w.StartObject();
                        w.Key("key");
                        w.String(strings[l.first].c_str());
                        w.Key("part");
                        w.Uint64(l.second);
                        w.EndObject();
                    }
                w.EndArray();
            }
            w.EndObject();
        }
        w.EndArray();
        w.EndObject();
        return true;
    }

    bool write(const fs::path &path, std::size_t &written, std::string &error) const
    {
        // Seeds: classname + script_name groups with at least two instances.
        std::map<std::pair<std::string, std::string>, std::vector<Ref>> groups;
        for (std::uint32_t mi = 0; mi < maps.size(); ++mi)
            for (std::uint32_t ri = 0; ri < maps[mi].recs.size(); ++ri)
            {
                const auto &info = sigs.at(maps[mi].recs[ri].sig);
                if (!info.script_name.empty() && !maps[mi].recs[ri].box)
                    groups[{info.classname, info.script_name}].push_back({mi, ri});
            }
        rapidjson::StringBuffer buffer;
        rapidjson::PrettyWriter<rapidjson::StringBuffer> w(buffer);
        w.SetIndent(' ', 1);
        w.StartObject();
        w.Key("schema");
        w.String("resource-assemblies-v1");
        w.Key("meaning");
        w.String("Multi-part entities measured on vanilla maps by map-harvest-presets --assemblies; regenerate, do "
                 "not edit. Offsets are in the seed frame (yaw only); anchor end = from the end part; coverage = "
                 "share of seeds that carry the part; hulls = a trigger's convexes around its offset, faces as "
                 "3 vertex indices wound outward, in the seed frame unless hull_frame is world; brush_model = a "
                 "brush entity: its origin from the part offset (the surface centroid) in the seed frame, and its "
                 "collision block (base64, entity space) or why it is left out.");
        w.Key("coverage");
        w.Double(coverage);
        w.Key("tolerance");
        w.Double(tolerance);
        w.Key("angle_tolerance");
        w.Double(angle_tolerance);
        w.Key("sources");
        w.StartArray();
        for (const auto &m : maps)
            w.String(m.name.c_str());
        w.EndArray();
        w.Key("assemblies");
        w.StartArray();
        written = 0;
        // Each seed group is measured on its own worker into its own buffer; spliced in group order.
        std::vector<const std::pair<const std::pair<std::string, std::string>, std::vector<Ref>> *> jobs;
        for (const auto &g : groups)
            if (g.second.size() >= 2)
                jobs.push_back(&g);
        std::cout << "measuring " << jobs.size() << " seed groups" << std::endl;
        std::vector<std::string> json(jobs.size());
        std::vector<char> made(jobs.size());
        // Biggest groups first, so no large one starts last and runs alone on one worker.
        std::vector<std::size_t> run(jobs.size());
        std::iota(run.begin(), run.end(), std::size_t{0});
        std::stable_sort(run.begin(), run.end(),
                         [&](auto a, auto b) { return jobs[a]->second.size() > jobs[b]->second.size(); });
        rsr::map::map_parallel_for(jobs.size(), {}, [&](std::size_t next) {
            const auto at = run[next];
            rapidjson::StringBuffer one;
            rapidjson::Writer<rapidjson::StringBuffer> ow(one);
            if (assembly(jobs[at]->second, ow))
                made[at] = 1, json[at].assign(one.GetString(), one.GetSize());
        });
        for (std::size_t at = 0; at < jobs.size(); ++at)
            if (made[at])
            {
                ++written;
                w.RawValue(json[at].data(), json[at].size(), rapidjson::kObjectType);
                std::cout << jobs[at]->first.first << " " << jobs[at]->first.second << ": " << jobs[at]->second.size()
                          << " seeds\n";
            }
        w.EndArray();
        w.EndObject();
        return write_text(path, std::string(buffer.GetString(), buffer.GetSize()) + "\n", error);
    }
};

// Brush model bounds and collision of an Apex Season 3 rBSP (lump 0x0E, 64-byte rows: mins, maxs, ...), for every header
// version its loader accepts, read by the shared lump rule (rsr/map_bsp_lump_read.hpp): a <bsp>.000e.bsp_lump file
// replaces the lump inside the .bsp. Empty for other formats.
inline std::vector<Box> model_bounds(const fs::path &bsp)
{
    std::vector<Box> out;
    const auto header = rsr::map::bsp::read_file_bytes(bsp, 0, rsr::map::bsp::lump_table_bytes);
    if (header.size() != rsr::map::bsp::lump_table_bytes || !rsr::map::bsp::engine_version(header))
        return out;
    namespace hit = rsr::map::bsp::collision;
    const auto read = [&](int id) { return rsr::map::bsp::read_lump(bsp, header, id).bytes; };
    const auto lump = read(0x0e);
    const auto nodes = read(0x12), leaves = read(0x13), vertices = read(0x03), packed = read(0x14),
               masks = read(0x10), properties = read(0x11), names = read(0x0f);
    const hit::Lumps lumps{lump, nodes, leaves, vertices, packed, masks, properties, names};
    for (std::size_t p = 0; p + 64 <= lump.size(); p += 64)
    {
        float f[6];
        std::memcpy(f, lump.data() + p, sizeof f);
        Box b{{f[0], f[1], f[2]}, {f[3], f[4], f[5]}, true};
        b.valid = std::all_of(f, f + 6, [](float x) { return std::isfinite(x); }) && b.lo.x < b.hi.x &&
                  b.lo.y < b.hi.y && b.lo.z < b.hi.z;
        // Row 0 is the world, which no entity names.
        const auto index = p / 64;
        hit::Tree tree;
        hit::Surface surface;
        const auto row = *hit::read_model(lumps.models, index);
        b.meshes = row.mesh_count;
        if (index && row.has_collision() && hit::model_tree(lumps, index, tree, b.why) &&
            hit::measure(tree, surface, b.why))
        {
            b.centroid = {surface.centroid[0], surface.centroid[1], surface.centroid[2]};
            b.surface_lo = {surface.mins[0], surface.mins[1], surface.mins[2]};
            b.surface_hi = {surface.maxs[0], surface.maxs[1], surface.maxs[2]};
            b.area = surface.area;
            b.triangles = surface.triangles;
            std::vector<std::uint8_t> block;
            if (b.meshes)
                b.why = "It draws " + std::to_string(b.meshes) +
                        " meshes of its source map, and the build writes render meshes for the world model only";
            else if (hit::make_block(tree, block, b.why) && hit::check_block(block, surface, b.why))
                b.collision = hit::encode_base64(block);
        }
        out.push_back(std::move(b));
    }
    return out;
}
} // namespace assembly_harvest

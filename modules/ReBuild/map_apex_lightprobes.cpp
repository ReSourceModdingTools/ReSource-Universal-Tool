// Apex Season 3 light-probe lumps -> validated probe set, sidecar persistence, tree lookup and the
// CBufModelInstance lighting conversion. See modules/ReBuild/map_apex_lightprobes.hpp for layouts.
#include "modules/ReBuild/map_apex_lightprobes.hpp"
#include "foundation/map_apex_worldlights.hpp"
#include "modules/ReBuild/map_lightmap_format.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>

namespace rsr::map
{
namespace
{
using Data = std::span<const std::uint8_t>;
std::uint32_t u32(Data b, std::size_t p)
{
    return std::uint32_t(b[p]) | std::uint32_t(b[p + 1]) << 8 | std::uint32_t(b[p + 2]) << 16 |
           std::uint32_t(b[p + 3]) << 24;
}
std::int16_t i16(Data b, std::size_t p)
{
    return std::int16_t(std::uint16_t(b[p] | b[p + 1] << 8));
}
float f32(Data b, std::size_t p)
{
    return std::bit_cast<float>(u32(b, p));
}
constexpr std::uint32_t sidecar_magic = 0x31504c52u; // "RLP1"
// Tree rows as the game reads them: a split names 2 children inside the lump and a finite plane, a leaf a
// reference range inside 0x68 of any length (the game has no leaf size limit). From `head` no node may be its
// own ancestor, which is what makes a search end. `height` is the number of levels below and including `head`.
bool tree_shape(const std::vector<ApexLightProbeSet::Node> &tree, std::size_t refs, std::uint32_t head,
                unsigned &height)
{
    height = 0;
    for (const auto &n : tree)
    {
        const std::size_t at = n.tag >> 2;
        if ((n.tag & 3) == 3)
        {
            if (at > refs || n.value > refs - at)
                return false;
        }
        else if (at + 1 >= tree.size() || !std::isfinite(std::bit_cast<float>(n.value)))
            return false;
    }
    if (head >= tree.size())
        return false;
    enum : std::uint8_t
    {
        unseen,
        open,
        closed
    };
    struct Frame
    {
        std::uint32_t node;
        std::uint8_t next;
    };
    std::vector<std::uint8_t> state(tree.size(), unseen);
    std::vector<unsigned> levels(tree.size(), 0);
    std::vector<Frame> stack{{head, 0}};
    state[head] = open;
    while (!stack.empty())
    {
        const auto node = stack.back().node;
        const auto &n = tree[node];
        if ((n.tag & 3) != 3 && stack.back().next < 2)
        {
            const std::uint32_t child = (n.tag >> 2) + stack.back().next++;
            if (state[child] == open)
                return false;
            if (state[child] == unseen)
            {
                state[child] = open;
                stack.push_back({child, 0});
            }
            continue;
        }
        levels[node] = (n.tag & 3) == 3 ? 1 : 1 + (std::max)(levels[n.tag >> 2], levels[(n.tag >> 2) + 1]);
        state[node] = closed;
        stack.pop_back();
    }
    height = levels[head];
    return true;
}
}

bool apex_lightprobes_from_lumps(Data probes, Data prop_indices, Data tree, Data refs, Data parents, Data world_lights,
                                 std::size_t prop_rows, ApexLightProbeSet &out, std::vector<std::string> &warnings)
{
    out = {};
    if (worldlights::valid(world_lights))
    {
        out.world_light_bytes.assign(world_lights.begin(), world_lights.end());
        out.world_lights = std::uint32_t(world_lights.size() / sizeof(worldlights::Record));
    }
    else
        warnings.push_back("Invalid S3 WORLD_LIGHTS size, count or ambient prefix; t62 unavailable.");
    if (probes.empty())
        return !out.world_light_bytes.empty();
    if (probes.size() % sizeof(ApexProbe48))
    {
        warnings.push_back("Apex LIGHTPROBES (0x65) size is not a multiple of 48; probe lighting skipped.");
        return !out.world_light_bytes.empty();
    }
    const std::size_t count = probes.size() / sizeof(ApexProbe48);
    out.probes.resize(count);
    std::memcpy(out.probes.data(), probes.data(), probes.size());

    // 0x66: one probe index per sprp row. The game reads row i for prop i and lights a prop whose row is past
    // the probe count without a probe, so a bad row or a short lump costs only the props it covers.
    if (!prop_indices.empty())
    {
        const std::size_t stored = prop_indices.size() / 4, rows = (std::min)(stored, prop_rows);
        if (prop_indices.size() % 4 || stored != prop_rows)
            warnings.push_back("Apex STATIC_PROP_LIGHTPROBE_INDICES (0x66) holds " + std::to_string(stored) +
                               " rows for " + std::to_string(prop_rows) + " static props; the first " +
                               std::to_string(rows) + " rows were used.");
        out.prop_probe.resize(rows);
        std::size_t outside = 0;
        for (std::size_t i = 0; i < rows; ++i)
        {
            out.prop_probe[i] = u32(prop_indices, i * 4);
            outside += out.prop_probe[i] >= count;
        }
        if (outside)
            warnings.push_back(std::to_string(outside) +
                               " Apex STATIC_PROP_LIGHTPROBE_INDICES (0x66) rows name a probe past the " +
                               std::to_string(count) + " probes; the game lights those props without a probe.");
    }
    // 0x67/0x68 (+0x04 world record): world probe tree for moved/new props.
    if (!tree.empty() && !refs.empty())
    {
        bool ok = tree.size() % 8 == 0 && refs.size() % 20 == 0;
        std::uint32_t head = 0;
        if (ok && parents.size() >= 28 && parents.size() % 28 == 0)
        {
            // First record is the world (brush model 0); +0x10 ref count, +0x14 tree head, +0x18 node count.
            if (u32(parents, 0) == 0)
            {
                head = u32(parents, 0x14);
                ok = u32(parents, 0x10) <= refs.size() / 20 && u32(parents, 0x18) <= tree.size() / 8;
            }
        }
        if (ok)
        {
            out.tree.resize(tree.size() / 8);
            for (std::size_t i = 0; i < out.tree.size(); ++i)
                out.tree[i] = {u32(tree, i * 8), u32(tree, i * 8 + 4)};
            // A reference with a probe past the probe count or without a finite origin is kept as stored and
            // never selected by the lookup; the bytes at +0x12 are unused and hold garbage on shipped maps.
            out.refs.resize(refs.size() / 20);
            std::size_t unusable = 0;
            for (std::size_t i = 0; i < out.refs.size(); ++i)
            {
                auto &r = out.refs[i];
                bool finite = true;
                for (unsigned k = 0; k < 3; ++k)
                {
                    r.origin[k] = f32(refs, i * 20 + k * 4);
                    finite &= std::isfinite(r.origin[k]);
                }
                r.probe = u32(refs, i * 20 + 12);
                r.cubemap = i16(refs, i * 20 + 16);
                unusable += !finite || r.probe >= count;
            }
            unsigned height = 0;
            ok = tree_shape(out.tree, out.refs.size(), head, height);
            out.tree_head = head;
            if (ok && unusable)
                warnings.push_back(std::to_string(unusable) +
                                   " Apex LIGHTPROBE_REFERENCES (0x68) rows have no finite origin or name a probe "
                                   "past the probe count; the lookup skips them.");
            if (const auto depth = lightmap_format().probe_tree_depth; ok && height > depth)
                warnings.push_back("Apex LIGHTPROBE_TREE (0x67) is " + std::to_string(height) +
                                   " levels deep; the game's search stack holds " + std::to_string(depth) + ".");
        }
        if (!ok)
        {
            out.tree.clear();
            out.refs.clear();
            warnings.push_back(
                "Apex LIGHTPROBE_TREE/REFERENCES (0x67/0x68) failed validation; moved props use the default lighting.");
        }
    }
    return true;
}

bool save_apex_lightprobes(const std::filesystem::path &path, const ApexLightProbeSet &s)
{
    if (!worldlights::valid(s.world_light_bytes) ||
        (!s.world_light_bytes.empty() && s.world_light_bytes.size() / sizeof(worldlights::Record) != s.world_lights))
        return false;
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f)
        return false;
    const std::uint32_t head[8] = {sidecar_magic,
                                   std::uint32_t(s.probes.size()),
                                   std::uint32_t(s.prop_probe.size()),
                                   std::uint32_t(s.tree.size()),
                                   std::uint32_t(s.refs.size()),
                                   s.tree_head,
                                   s.world_lights,
                                   std::uint32_t(s.world_light_bytes.size())};
    f.write(reinterpret_cast<const char *>(head), sizeof head);
    f.write(reinterpret_cast<const char *>(s.probes.data()), std::streamsize(s.probes.size() * sizeof(ApexProbe48)));
    f.write(reinterpret_cast<const char *>(s.prop_probe.data()), std::streamsize(s.prop_probe.size() * 4));
    f.write(reinterpret_cast<const char *>(s.tree.data()),
            std::streamsize(s.tree.size() * sizeof(ApexLightProbeSet::Node)));
    for (const auto &r : s.refs)
    {
        f.write(reinterpret_cast<const char *>(r.origin), 12);
        f.write(reinterpret_cast<const char *>(&r.probe), 4);
        std::int32_t c = r.cubemap;
        f.write(reinterpret_cast<const char *>(&c), 4);
    }
    if (!s.world_light_bytes.empty())
        f.write(reinterpret_cast<const char *>(s.world_light_bytes.data()),
                std::streamsize(s.world_light_bytes.size()));
    return bool(f);
}

std::shared_ptr<const ApexLightProbeSet> load_apex_lightprobes(const std::string &path)
{
    if (path.empty())
        return nullptr;
    // Shared by every holder of the same sidecar, but owned by them (weak): a map switch frees the previous map's
    // probes with its document instead of keeping every probe set ever opened. Unreadable sidecars stay remembered.
    struct Cached
    {
        std::filesystem::file_time_type stamp;
        std::weak_ptr<const ApexLightProbeSet> set;
        bool failed{};
    };
    static std::mutex mutex;
    static std::map<std::string, Cached> cache;
    std::error_code ec;
    const auto stamp = std::filesystem::last_write_time(std::filesystem::path(path), ec);
    if (ec)
        return nullptr;
    std::lock_guard lock(mutex);
    if (auto it = cache.find(path); it != cache.end() && it->second.stamp == stamp)
    {
        if (it->second.failed)
            return nullptr;
        if (auto live = it->second.set.lock())
            return live;
    }
    std::erase_if(cache, [](const auto &e) { return !e.second.failed && e.second.set.expired(); });
    std::shared_ptr<const ApexLightProbeSet> result;
    try
    {
        std::ifstream f(std::filesystem::path(path), std::ios::binary);
        std::uint32_t head[8]{};
        // The counts are bounded by the file that has to hold them.
        const std::uint64_t file_bytes = std::filesystem::file_size(std::filesystem::path(path));
        if (f.read(reinterpret_cast<char *>(head), sizeof head) && head[0] == sidecar_magic && (head[1] || head[7]) &&
            sizeof head + std::uint64_t(head[1]) * sizeof(ApexProbe48) + std::uint64_t(head[2]) * 4 +
                    std::uint64_t(head[3]) * sizeof(ApexLightProbeSet::Node) + std::uint64_t(head[4]) * 20 +
                    head[7] <=
                file_bytes)
        {
            auto s = std::make_shared<ApexLightProbeSet>();
            s->probes.resize(head[1]);
            s->prop_probe.resize(head[2]);
            s->tree.resize(head[3]);
            s->refs.resize(head[4]);
            s->tree_head = head[5];
            s->world_lights = head[6];
            bool ok = bool(f.read(reinterpret_cast<char *>(s->probes.data()),
                                  std::streamsize(s->probes.size() * sizeof(ApexProbe48))));
            ok =
                ok && f.read(reinterpret_cast<char *>(s->prop_probe.data()), std::streamsize(s->prop_probe.size() * 4));
            ok = ok && f.read(reinterpret_cast<char *>(s->tree.data()),
                              std::streamsize(s->tree.size() * sizeof(ApexLightProbeSet::Node)));
            for (auto &r : s->refs)
            {
                if (!ok)
                    break;
                std::int32_t c = -1;
                ok = f.read(reinterpret_cast<char *>(r.origin), 12) && f.read(reinterpret_cast<char *>(&r.probe), 4) &&
                     f.read(reinterpret_cast<char *>(&c), 4);
                r.cubemap = std::int16_t(c);
            }
            // prop_probe rows and reference probes are kept as stored; their readers check them against the
            // probe count (apex_lightprobe_lookup, the importer and the viewport).
            if (unsigned height = 0; ok && !s->tree.empty())
                ok = tree_shape(s->tree, s->refs.size(), s->tree_head, height);
            if (ok && head[7])
            {
                ok = head[6] <= worldlights::capacity - worldlights::reserved &&
                     head[7] == head[6] * sizeof(worldlights::Record);
                if (ok)
                {
                    s->world_light_bytes.resize(head[7]);
                    ok = f.read(reinterpret_cast<char *>(s->world_light_bytes.data()), head[7]) &&
                         worldlights::valid(s->world_light_bytes);
                }
            }
            if (ok)
                result = std::move(s);
        }
    }
    catch (...)
    {
        result = nullptr;
    }
    cache[path] = {stamp, result, !result};
    return result;
}

int apex_lightprobe_lookup(const ApexLightProbeSet &s, const float pos[3])
{
    if (!s.has_tree())
        return -1;
    // Best-first over the whole tree: `bound` is the squared distance from pos to the node's region, kept per
    // axis in `off` so that a second split on the same axis replaces the first.
    struct Visit
    {
        float bound;
        std::uint32_t node;
        float off[3];
    };
    const auto later = [](const Visit &a, const Visit &b) { return a.bound > b.bound; };
    thread_local std::vector<Visit> heap;
    heap.clear();
    heap.push_back({0.f, s.tree_head, {0.f, 0.f, 0.f}});
    int best = -1;
    float dist = INFINITY;
    // A validated tree visits every node at most once; the count also ends a set that was never validated.
    std::size_t visits = 0;
    while (!heap.empty())
    {
        std::pop_heap(heap.begin(), heap.end(), later);
        Visit v = heap.back();
        heap.pop_back();
        if (!(v.bound < dist))
            break;
        for (;;)
        {
            if (v.node >= s.tree.size() || ++visits > s.tree.size())
                return best;
            const auto &node = s.tree[v.node];
            const unsigned type = node.tag & 3;
            const std::uint32_t first = node.tag >> 2;
            if (type == 3)
            {
                for (std::uint32_t i = first; i < first + node.value && i < s.refs.size(); ++i)
                {
                    const auto &r = s.refs[i];
                    if (r.probe >= s.probes.size())
                        continue;
                    float d = 0;
                    for (unsigned k = 0; k < 3; ++k)
                    {
                        const float e = r.origin[k] - pos[k];
                        d += e * e;
                    }
                    if (d < dist)
                    {
                        dist = d;
                        best = int(i);
                    }
                }
                break;
            }
            // A point exactly on the plane belongs to the low child (shipped references on a plane sit there).
            const float delta = pos[type] - std::bit_cast<float>(node.value);
            const bool high = delta > 0;
            Visit far = v;
            far.node = first + (high ? 0u : 1u);
            far.bound = v.bound - v.off[type] * v.off[type] + delta * delta;
            far.off[type] = std::abs(delta);
            if (far.bound < dist)
            {
                heap.push_back(far);
                std::push_heap(heap.begin(), heap.end(), later);
            }
            v.node = first + (high ? 1u : 0u);
        }
    }
    return best;
}

void apex_probe_lighting(const ApexProbe48 &p, ModelInstanceGpu &r)
{
    // The S3 loaders scale all 16 int16 values by 1/8192 (for
    // entities and static props) and the model pixel shader applies no further
    // factor: E(N) = max(0, sh.w + dot(N, sh.xyz)), in the unit of the decoded lightmap plane 0
    // (srgb_to_linear(rgb) * (a * 255 + 1) / 64). The ratio of probe values to lightmap texels is not a unit:
    // it differs by a factor of 4 between shipped maps.
    constexpr float sh_scale = 1.f / ApexProbeProfile::sh_unit, q = 1.f / ApexProbeProfile::sky_unit;
    for (unsigned c = 0; c < 3; ++c)
    {
        float v[3] = {float(p.sh[c][0]) * sh_scale, float(p.sh[c][1]) * sh_scale, float(p.sh[c][2]) * sh_scale};
        float w = float(p.sh[c][3]) * sh_scale;
        // A row whose direction term is longer than its average would go negative on one side, so
        // the loader reshapes it before it is published (same arithmetic as transcode_probes in
        // map_source_prop_lighting.cpp, which writes the inverse).
        if (const float length_squared = (v[0] * v[0] + v[1] * v[1]) + v[2] * v[2]; length_squared > w * w)
        {
            const float length = std::sqrt(length_squared), k = (std::min)(length / w, 2.f);
            for (auto &x : v)
                x *= k;
            w = (2.f - k) * length;
        }
        r.sh[c][0] = v[0];
        r.sh[c][1] = v[1];
        r.sh[c][2] = v[2];
        r.sh[c][3] = w;
    }
    for (unsigned k = 0; k < 3; ++k)
        r.sky_dir[k] = float(p.sky[k]) * q;
    // The PS gates on the raw bits as a float (lt 0 < x), so this must be float bits of 0..1.
    r.packed_sun = std::bit_cast<std::uint32_t>(std::clamp(float(p.sky[3]) * q, 0.f, 1.f));
    // packedLightData: x = 4 weights, y and z = 4 u16 handles, w = dynamic lights (none here). The loader keeps
    // a light only when its weight is not 0, closes the holes and adds the reserved rows of the global light
    // buffer to the row number (light = 0x36 row - ambient rows, the row order of worldlights::build).
    std::uint32_t weights = 0, handles[2]{};
    for (unsigned k = 0, kept = 0; k < 4; ++k)
        if (p.weight[k])
        {
            weights |= std::uint32_t(p.weight[k]) << (8 * kept);
            handles[kept / 2] |= std::uint32_t(std::uint16_t(int(p.light[k]) + int(worldlights::reserved)))
                                 << (16 * (kept % 2));
            ++kept;
        }
    r.packed_light[0] = weights;
    r.packed_light[1] = handles[0];
    r.packed_light[2] = handles[1];
    r.packed_light[3] = 0;
}
}

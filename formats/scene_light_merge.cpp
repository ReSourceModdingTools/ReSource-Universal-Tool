#include "formats/scene_light_merge.hpp"
#include "formats/map_realtime_lightmap.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <numeric>
#include <set>
#include <stdexcept>
#include "vendor/rapidjson/document.h"

namespace scene_light
{
namespace
{
// rBSP version 47; formats/profiles/formats/rbsp47.json has the meaning of every lump and field.
enum Lump : unsigned
{
    vertices = 0x03,
    probeParents = 0x04,
    shadowEnvironments = 0x05,
    models = 0x0e,
    bvhNodes = 0x12,
    bvhLeaves = 0x13,
    partitions = 0x18,
    archive = 0x28,
    cubemapSamples = 0x2a,
    worldLights = 0x36,
    lightParents = 0x37,
    tweakLights = 0x55,
    shadowNodes = 0x63,
    shadowObjects = 0x64,
    probes = 0x65,
    probeTree = 0x67,
    probeRefs = 0x68,
    unlitVertices = 0x47, // and the 3 other vertex types after it
    triangles = 0x4f,
    meshes = 0x50,
    materialSorts = 0x52,
    lightmapHeaders = 0x53,
    bakedLight = 0x62,
    realtimeLight = 0x69,
    lightPages = 0x7a,
    levelInfo = 0x7b,
    shadowVertices = 0x7c,
    shadowIndices = 0x7e,
    shadowMeshes = 0x7f,
    gameLump = 0x23,
    lumpCount = 128
};
constexpr std::size_t lightSize = 112, lightColour = 12, lightType = 52, probeSize = 48, probeWeights = 32,
                      probeHandles = 36, probeSlots = 4, refSize = 20, nodeSize = 8, parentSize = 28,
                      environmentSize = 36, shadowNodeSize = 32, shadowVertexSize = 12, shadowMeshSize = 12,
                      modelSize = 64, bvhNodeSize = 64, bvhLeafSize = 4, sampleSize = 16, lightParentSize = 76,
                      lightParentRow = 74, propName = 128, propSize = 64, levelModels = 32, partitionLimit = 16;
constexpr std::uint32_t ambientType = 5, sunType = 3, leafAxis = 3, maxLights = 16352, unusedHandle = 0xffff,
                        handleLimit = 0x10000 - 32, treeDepth = 64, staticProps = 0x73707270 /* sprp */, meshTypeMask = 0x600, meshTypeShift = 9,
                        cubemapFrames = 64; // the engine copies 1 value per frame to a place with room for 64

[[noreturn]] void fail(const std::string &why)
{
    throw std::runtime_error(why);
}
template <class T> T get(const Bytes &data, std::size_t at)
{
    if (at + sizeof(T) > data.size())
        fail("a record ends outside its lump");
    T value;
    std::memcpy(&value, data.data() + at, sizeof(T));
    return value;
}
template <class T> void put(Bytes &data, std::size_t at, T value)
{
    if (at + sizeof(T) > data.size())
        fail("a record ends outside its lump");
    std::memcpy(data.data() + at, &value, sizeof(T));
}
void append(Bytes &to, const Bytes &from)
{
    to.insert(to.end(), from.begin(), from.end());
}
void append(Bytes &to, const Bytes &from, std::size_t at, std::size_t size)
{
    if (at + size > from.size())
        fail("a record ends outside its lump");
    to.insert(to.end(), from.begin() + std::ptrdiff_t(at), from.begin() + std::ptrdiff_t(at + size));
}
std::string lumpName(const std::string &map, unsigned id)
{
    char text[24];
    std::snprintf(text, sizeof(text), ".%04x.bsp_lump", id);
    return map + text;
}
// The zip archive of a map. The engine reads stored entries only.
struct Zip
{
    struct Entry
    {
        std::string name;
        std::size_t record = 0, size = 0, data = 0, length = 0; // place and size of its row in the list, and its data
    };
    Bytes bytes;
    std::size_t end = 0;
    std::vector<Entry> entries;

    explicit Zip(Bytes data) : bytes(std::move(data))
    {
        if (bytes.size() < 22)
            return;
        for (end = bytes.size() - 22; get<std::uint32_t>(bytes, end) != 0x06054b50; --end)
            if (!end)
                return; // the engine mounts no archive then
        std::size_t at = get<std::uint32_t>(bytes, end + 16);
        for (unsigned left = get<std::uint16_t>(bytes, end + 10); left; --left)
        {
            if (get<std::uint32_t>(bytes, at) != 0x02014b50 || get<std::uint16_t>(bytes, at + 10))
                fail("its zip archive has an entry the engine cannot read");
            const std::size_t letters = get<std::uint16_t>(bytes, at + 28), from = get<std::uint32_t>(bytes, at + 42);
            Entry row{{}, at, 46 + letters + get<std::uint16_t>(bytes, at + 30) + get<std::uint16_t>(bytes, at + 32)};
            Bytes text;
            append(text, bytes, at + 46, letters);
            row.name.assign(text.begin(), text.end());
            row.data = from + 30 + get<std::uint16_t>(bytes, from + 26) + get<std::uint16_t>(bytes, from + 28);
            row.length = get<std::uint32_t>(bytes, at + 24);
            if (row.data + row.length > bytes.size())
                fail("its zip archive ends too early");
            at += row.size;
            entries.push_back(std::move(row));
        }
    }
    const Entry *find(const std::string &name) const
    {
        const auto same = [](char a, char b) {
            const auto plain = [](char c) { return c == '\\' ? '/' : c >= 'A' && c <= 'Z' ? char(c + 32) : c; };
            return plain(a) == plain(b);
        };
        for (const auto &row : entries)
            if (std::equal(row.name.begin(), row.name.end(), name.begin(), name.end(), same))
                return &row;
        return nullptr;
    }
    Bytes with(const Entry &changed, const Bytes &data) const
    {
        Bytes out, list;
        for (const auto &row : entries)
        {
            const auto at = out.size(), from = std::size_t(get<std::uint32_t>(bytes, row.record + 42));
            const auto record = list.size();
            append(out, bytes, from, row.data - from);
            append(list, bytes, row.record, row.size);
            put(list, record + 42, std::uint32_t(at));
            if (&row != &changed)
            {
                append(out, bytes, row.data, row.length);
                continue;
            }
            std::uint32_t sum = ~0u;
            static const auto table = [] {
                std::array<std::uint32_t, 256> t{};
                for (std::uint32_t i = 0; i < 256; ++i)
                {
                    t[i] = i;
                    for (int bit = 0; bit < 8; ++bit)
                        t[i] = t[i] >> 1 ^ (t[i] & 1 ? 0xedb88320u : 0);
                }
                return t;
            }();
            for (const auto byte : data)
                sum = sum >> 8 ^ table[(sum ^ byte) & 0xff];
            const std::uint32_t values[] = {~sum, std::uint32_t(data.size()), std::uint32_t(data.size())};
            for (std::size_t i = 0; i < 3; ++i)
                put(out, at + 14 + i * 4, values[i]), put(list, record + 16 + i * 4, values[i]);
            append(out, data);
        }
        const auto start = out.size();
        append(out, list);
        const auto last = out.size();
        append(out, bytes, end, bytes.size() - end);
        put(out, last + 12, std::uint32_t(list.size()));
        put(out, last + 16, std::uint32_t(start));
        return out;
    }
};
std::string stem(const std::string &map)
{
    return map.substr(0, map.rfind('.'));
}
std::string number(double value)
{
    char text[40];
    std::snprintf(text, sizeof(text), "%.9g", value);
    return text;
}
void lift(Bytes &data, std::size_t stride, std::size_t field, double height)
{
    for (std::size_t at = 0; at < data.size(); at += stride)
        put<float>(data, at + field, float(double(get<float>(data, at + field)) + height));
}

struct Map
{
    const std::string &name;
    const ReadBsp &bsp;
    const ReadFile &read;
    Bytes header;
    std::uint32_t version = 0;

    std::uint32_t length(unsigned id) const { return get<std::uint32_t>(header, 16 + id * 16 + 4); }
    bool inside(unsigned id) const { return !read(lumpName(name, id)); }
    // The same order as the engine's loader: the file of the lump, else its place in the BSP. The size is the header's.
    Bytes lump(unsigned id, std::size_t stride) const
    {
        const auto size = length(id);
        if (!size || id > get<std::uint32_t>(header, 12))
            return {};
        auto data = read(lumpName(name, id));
        char text[8];
        std::snprintf(text, sizeof(text), "%02x", id);
        if (const auto place = get<std::uint32_t>(header, 16 + id * 16); !data && place < headerSize)
            fail(std::string("lump ") + text + " is neither a file nor inside the map");
        else if (!data)
            data = bsp(place, size);
        if (data->size() < size)
            fail(std::string("lump ") + text + " is shorter than the header says");
        data->resize(size);
        if (size % stride)
            fail(std::string("lump ") + text + " does not hold whole records");
        return std::move(*data);
    }
};

struct Environments
{
    std::size_t count = 0;  // of the map, before the scene's
    std::size_t sky = 0;    // sky lights after the merge
    std::vector<std::uint32_t> place; // old light row to new light row
    std::uint32_t oldSky = 0, firstSpot = 0, end = 0;

    std::uint32_t now(std::size_t old) const
    {
        // Some compilers name lights the map does not have. Such a name keeps meaning no light.
        return old < place.size() ? place[old] : std::uint32_t(end + (old - place.size()));
    }
    // Light probes and pages name lights without the skies.
    std::uint16_t handle(std::uint16_t old) const
    {
        const auto value = std::int64_t(now(std::size_t(old) + oldSky)) - std::int64_t(sky);
        if (value < 0 || value >= handleLimit)
            fail("a light probe or page cannot name its light any more");
        return std::uint16_t(value);
    }
};

// Sky rows, then sun rows in the same order, then the rest: the engine takes sky N and light (sky count + N).
Environments mergeLights(const Scene &scene, const Bytes &old, std::size_t shadowRows, double height, Bytes &out)
{
    Environments e;
    const auto count = old.size() / lightSize;
    while (e.oldSky < count && get<std::uint32_t>(old, e.oldSky * lightSize + lightType) == ambientType)
        ++e.oldSky;
    for (std::size_t i = e.oldSky; i < count; ++i)
        if (get<std::uint32_t>(old, i * lightSize + lightType) == ambientType)
            fail("a sky light is not among the first lights");
    // Index 0 is the engine's choice outside all volumes, so it has to stay the map's own even when it has no sky.
    e.count = (std::max<std::size_t>)({e.oldSky, shadowRows, 1});
    e.sky = e.count + scene.environments;
    const auto &lights = scene.lumps.at(worldLights);
    auto black = [&](std::size_t row) {
        Bytes light(lights.begin() + std::ptrdiff_t(row * lightSize), lights.begin() + std::ptrdiff_t((row + 1) * lightSize));
        std::fill_n(light.begin() + lightColour, 12, std::uint8_t(0));
        return light;
    };
    const auto blackSky = black(0), blackSun = black(scene.environments);
    Bytes fixed(lights.begin(), lights.begin() + std::ptrdiff_t(2 * scene.environments * lightSize));
    lift(fixed, lightSize, 8, height);

    e.place.resize(count);
    std::uint32_t row = 0;
    const auto keep = [&](std::size_t i) {
        append(out, old, i * lightSize, lightSize);
        e.place[i] = row++;
    };
    const auto suns = (std::min<std::size_t>)(count, 2ull * e.oldSky);
    out.reserve(old.size() + lights.size() + 2 * e.count * lightSize);
    for (std::size_t i = 0; i < e.count; ++i)
        if (i < e.oldSky)
            keep(i);
        else
            append(out, blackSky), ++row;
    append(out, fixed, 0, scene.environments * lightSize), row += std::uint32_t(scene.environments);
    for (std::size_t i = 0; i < e.count; ++i)
        if (e.oldSky + i < suns)
            keep(e.oldSky + i);
        else
            append(out, blackSun), ++row;
    append(out, fixed, scene.environments * lightSize, scene.environments * lightSize);
    row += std::uint32_t(scene.environments);
    for (std::size_t i = suns; i < count; ++i)
        keep(i);
    e.firstSpot = row;
    append(out, lights, 2 * scene.environments * lightSize, scene.spots * lightSize);
    if (out.size() / lightSize > maxLights)
        fail("the map has no room for more lights");
    e.end = std::uint32_t(out.size() / lightSize);
    return e;
}

void remapProbes(Bytes &data, const Environments &e)
{
    for (std::size_t at = 0; at < data.size(); at += probeSize)
        for (std::size_t slot = 0; slot < probeSlots; ++slot)
        {
            if (!data[at + probeWeights + slot])
                continue;
            const auto field = at + probeHandles + slot * 2;
            put(data, field, e.handle(get<std::uint16_t>(data, field)));
        }
}

float highest(const Bytes &refs)
{
    auto z = -std::numeric_limits<float>::infinity();
    for (std::size_t at = 0; at < refs.size(); at += refSize)
        z = (std::max)(z, get<float>(refs, at + 8));
    return z;
}
float lowest(const Bytes &refs)
{
    auto z = std::numeric_limits<float>::infinity();
    for (std::size_t at = 0; at < refs.size(); at += refSize)
        z = (std::min)(z, get<float>(refs, at + 8));
    return z;
}
unsigned depth(const Bytes &tree, std::size_t node, unsigned at)
{
    const auto tag = get<std::uint32_t>(tree, node * nodeSize);
    if (at > treeDepth)
        fail("its light probe tree is too deep");
    if ((tag & 3) == leafAxis)
        return at;
    return (std::max)(depth(tree, tag >> 2, at + 1), depth(tree, (tag >> 2) + 1, at + 1));
}

struct Probes
{
    Bytes parents, rows, tree, refs;
};
// What the engine makes for a map without probes (0x24d970): 1 white probe at the world origin.
Probes whiteProbe(const Bytes &parents)
{
    Probes p{parents, Bytes(probeSize), Bytes(nodeSize), Bytes(refSize)};
    for (std::size_t colour = 0; colour < 3; ++colour)
        put<std::uint16_t>(p.rows, colour * 8 + 6, 8192);
    put<std::uint32_t>(p.tree, 0, leafAxis);
    put<std::uint32_t>(p.tree, 4, 1);
    p.parents.resize((std::max)(p.parents.size(), parentSize));
    std::fill_n(p.parents.begin(), parentSize, std::uint8_t(0));
    return p;
}
void mergeProbes(const Scene &scene, const Environments &e, double height, std::uint32_t cubemap, Probes &t)
{
    if (get<std::uint32_t>(t.parents, 0) || get<std::uint32_t>(t.parents, 12))
        fail("the light probes of the world do not start at the first record");
    auto head = get<std::uint32_t>(t.parents, 20);
    if (head >= t.tree.size() / nodeSize) // MRVN-Radiant writes this record in another order; its tree starts at 0
        put(t.parents, 20, head = 0);
    const auto probeBase = std::uint32_t(t.rows.size() / probeSize), refBase = std::uint32_t(t.refs.size() / refSize),
               treeBase = std::uint32_t(t.tree.size() / nodeSize);
    auto rows = scene.lumps.at(probes), refs = scene.lumps.at(probeRefs), tree = scene.lumps.at(probeTree);
    for (std::size_t at = 0; at < rows.size(); at += probeSize)
        for (std::size_t slot = 0; slot < probeSlots; ++slot)
            if (rows[at + probeWeights + slot]) // the scene names its own spots, from 0
            {
                const auto field = at + probeHandles + slot * 2;
                const auto now = get<std::uint16_t>(rows, field) + e.firstSpot - e.sky;
                if (now >= handleLimit)
                    fail("the map has no room for more lights");
                put(rows, field, std::uint16_t(now));
            }
    lift(refs, refSize, 8, height);
    for (std::size_t at = 0; at < refs.size(); at += refSize)
    {
        put(refs, at + 12, get<std::uint32_t>(refs, at + 12) + probeBase);
        put(refs, at + 16, get<std::int16_t>(refs, at + 16) >= 0 ? std::int16_t(cubemap) : std::int16_t(-1));
    }
    for (std::size_t at = 0; at < tree.size(); at += nodeSize)
    {
        const auto tag = get<std::uint32_t>(tree, at), axis = tag & 3;
        put(tree, at, (((tag >> 2) + (axis == leafAxis ? refBase : treeBase + 2)) << 2) | axis);
        if (axis == 2)
            put(tree, at + 4, float(double(get<float>(tree, at + 4)) + height));
    }
    // The old root moves behind the tree, and the new one splits between the probes of the map and those of the scene.
    // Its first branch is the lower one.
    const bool above = lowest(refs) > highest(t.refs);
    const auto top = double(highest(above ? t.refs : refs)), bottom = double(lowest(above ? refs : t.refs));
    const auto split = float((top + bottom) / 2);
    if (!(top < split && split < bottom))
        fail("the scene lies between the light probes of the map");
    Bytes oldRoot;
    append(oldRoot, t.tree, std::size_t(head) * nodeSize, nodeSize);
    if (above)
        append(t.tree, oldRoot);
    append(t.tree, tree, 0, nodeSize);
    if (!above)
        append(t.tree, oldRoot);
    append(t.tree, tree);
    put(t.tree, std::size_t(head) * nodeSize, std::uint32_t(treeBase << 2 | 2));
    put(t.tree, std::size_t(head) * nodeSize + 4, split);
    append(t.rows, rows);
    append(t.refs, refs);
    put(t.parents, 16, std::uint32_t(t.refs.size() / refSize));
    put(t.parents, 24, std::uint32_t(t.tree.size() / nodeSize));
    depth(t.tree, head, 0);
}

std::string block(const Row &row, double height, std::size_t firstTweak, std::size_t firstEnvironment,
                  std::size_t firstModel)
{
    std::string out = "{\n";
    for (const auto &[key, value] : row.keys)
    {
        out += "\"" + key + "\" \"";
        switch (value.kind)
        {
        case Value::text: out += value.words; break;
        case Value::tweak: out += std::to_string(firstTweak + value.number); break;
        case Value::environment: out += "*" + std::to_string(firstEnvironment + value.number); break;
        case Value::model: out += "*" + std::to_string(firstModel + value.number); break;
        case Value::origin:
            out += number(value.point[0]) + " " + number(value.point[1]) + " " + number(value.point[2] + height);
            break;
        }
        out += "\"\n";
    }
    return out + "}\n";
}
// The engine holds an origin between these limits. What lies beyond them comes back moved to the limit.
constexpr double worldLimit = 65536;

struct Box
{
    double low[3]{worldLimit, worldLimit, worldLimit}, high[3]{-worldLimit, -worldLimit, -worldLimit};
    void add(const Bytes &data, std::size_t at)
    {
        for (int axis = 0; axis < 3; ++axis)
        {
            const double value = get<float>(data, at + axis * 4);
            low[axis] = (std::min)(low[axis], value);
            high[axis] = (std::max)(high[axis], value);
        }
    }
};
// All of the scene, as far as its lights reach.
Box extent(const Scene &scene)
{
    Box out;
    const auto &volumes = scene.lumps.at(models), &refs = scene.lumps.at(probeRefs), &lights = scene.lumps.at(worldLights);
    for (std::size_t at = 0; at < volumes.size(); at += modelSize)
        out.add(volumes, at), out.add(volumes, at + 12);
    for (std::size_t at = 0; at < refs.size(); at += refSize)
        out.add(refs, at);
    for (std::size_t at = 2 * scene.environments * lightSize; at < lights.size(); at += lightSize)
        out.add(lights, at);
    out.low[2] = (std::min)(out.low[2], scene.bottom);
    for (int axis = 0; axis < 3; ++axis)
        out.low[axis] -= scene.clearance, out.high[axis] += scene.clearance;
    return out;
}
// The heights the world of the map takes: its triangles in the column of the scene, and the places of all its props, as
// only their models tell how wide they are.
std::vector<std::pair<double, double>> taken(const Map &map, const Box &scene)
{
    std::vector<std::pair<double, double>> out;
    const auto points = map.lump(vertices, 12), rows = map.lump(meshes, 28), corners = map.lump(triangles, 2),
               sorts = map.lump(materialSorts, 12), model = map.lump(models, modelSize);
    // Bytes of a vertex by its type; the types with a lightmap were longer before version 47.
    const std::size_t sizes[4] = {20, map.version < 47 ? 36u : 28u, map.version < 47 ? 44u : 32u,
                                  map.version < 47 ? 28u : 24u};
    // The lumps are in the order unlit, lit flat, lit bump, unlit with tangents; the mesh flags count them otherwise.
    const unsigned lumpOf[4] = {1, 2, 0, 3};
    Bytes corner[4];
    for (unsigned i = 0; i < 4; ++i)
        corner[i] = map.lump(unlitVertices + i, sizes[i]);
    const std::size_t first = model.empty() ? 0 : get<std::uint32_t>(model, 0x18),
                      count = model.empty() ? 0 : get<std::uint32_t>(model, 0x1c);
    for (std::size_t mesh = first; mesh < first + count; ++mesh)
    {
        const auto at = mesh * 28;
        const auto kind = lumpOf[(get<std::uint32_t>(rows, at + 24) & meshTypeMask) >> meshTypeShift];
        const std::size_t base = get<std::uint32_t>(sorts, get<std::uint16_t>(rows, at + 22) * std::size_t(12) + 8),
                          start = get<std::uint32_t>(rows, at);
        for (std::size_t i = 0; i < get<std::uint16_t>(rows, at + 4); ++i)
        {
            Box box;
            for (std::size_t j = 0; j < 3; ++j)
            {
                const auto vertex = base + get<std::uint16_t>(corners, (start + i * 3 + j) * 2);
                box.add(points, get<std::uint32_t>(corner[kind], vertex * sizes[kind]) * std::size_t(12));
            }
            if (box.low[0] <= scene.high[0] && box.high[0] >= scene.low[0] && box.low[1] <= scene.high[1] &&
                box.high[1] >= scene.low[1])
                out.emplace_back(box.low[2], box.high[2]);
        }
    }
    const auto game = map.lump(gameLump, 1);
    // The table names places in the file that holds the lump.
    const std::size_t place = map.inside(gameLump) ? get<std::uint32_t>(map.header, 16 + gameLump * 16) : 0;
    for (std::size_t i = 0, parts = game.size() < 4 ? 0 : get<std::uint32_t>(game, 0); i < parts; ++i)
    {
        if (get<std::uint32_t>(game, 4 + i * 16) != staticProps)
            continue;
        auto at = get<std::uint32_t>(game, 4 + i * 16 + 8) - place;
        at += 4 + get<std::uint32_t>(game, at) * propName;
        const std::size_t props = get<std::uint32_t>(game, at);
        for (std::size_t prop = 0; prop < props; ++prop)
        {
            const double z = get<float>(game, at + 12 + prop * propSize + 8);
            out.emplace_back(z, z);
        }
    }
    return out;
}
// Where the scene stands when the place above the whole map is beyond the limits of the world, as with a map inside a
// shell as large as the world: the middle of the largest free part of its column. The probe tree is split by height,
// so that part is above or below every probe.
double freeHeight(const Map &map, const Scene &scene, const Bytes &refs)
{
    const auto box = extent(scene);
    auto used = taken(map, box);
    used.emplace_back(lowest(refs), highest(refs));
    used.emplace_back(worldLimit, worldLimit);
    std::sort(used.begin(), used.end());
    double from = -worldLimit, size = 0, middle = 0;
    for (const auto &[low, high] : used)
    {
        if (low - from > size)
            size = low - from, middle = (low + from) / 2;
        from = (std::max)(from, high);
    }
    if (size < box.high[2] - box.low[2] + 2) // the height is a whole number
        fail("it has no free place for the scene inside the limits of the world");
    return std::round(middle - (box.low[2] + box.high[2]) / 2);
}

// 1 + the highest number any entity has under this key.
std::size_t after(const std::string &text, const std::string &key)
{
    std::size_t next = 0;
    const auto quoted = "\"" + key + "\"";
    for (auto at = text.find(quoted); at != text.npos; at = text.find(quoted, at + 1))
    {
        const auto from = text.find('"', at + quoted.size());
        long long value = -1;
        if (from != text.npos)
            std::from_chars(text.data() + from + 1, text.data() + text.size(), value);
        next = (std::max)(next, std::size_t(value + 1));
    }
    return next;
}
}

std::string cubemapName(const std::string &map)
{
    return "materials/" + stem(map) + "/cubemaps.hdr.vtf";
}

Scene readScene(const ReadFile &read)
{
    const auto need = [&](const std::string &name) {
        auto data = read(name);
        if (!data)
            fail("the scene has no file " + name);
        return std::move(*data);
    };
    const auto text = need("scene.json");
    rapidjson::Document json;
    json.Parse(reinterpret_cast<const char *>(text.data()), text.size());
    if (json.HasParseError() || !json.IsObject() || !json.HasMember("format") || !json["format"].IsString() ||
        std::string_view(json["format"].GetString()) != sceneFormat)
        fail(std::string("scene.json is not ") + sceneFormat);
    const auto member = [](const rapidjson::Value &from, const char *key) -> const rapidjson::Value & {
        const auto found = from.FindMember(key);
        if (found == from.MemberEnd())
            fail(std::string("scene.json has no \"") + key + "\"");
        return found->value;
    };
    const auto real = [](const rapidjson::Value &value) {
        return value.IsNumber() ? value.GetDouble() : (fail("scene.json has a wrong number"), 0.0);
    };
    const auto whole = [](const rapidjson::Value &value) {
        return value.IsUint() ? value.GetUint() : (fail("scene.json has a wrong number"), 0u);
    };
    const auto words = [](const rapidjson::Value &value) {
        return value.IsString() ? std::string(value.GetString(), value.GetStringLength())
                                : (fail("scene.json has a wrong text"), std::string());
    };
    const auto list = [](const rapidjson::Value &value) {
        return value.IsArray() ? value.GetArray() : (fail("scene.json has a wrong list"), value.GetArray());
    };
    Scene scene;
    scene.lightPrefix = words(member(json, "lightPrefix"));
    scene.clearance = real(member(json, "clearance"));
    scene.bottom = real(member(json, "bottom"));
    scene.environments = whole(member(json, "environments"));
    scene.spots = whole(member(json, "spots"));
    for (const auto &[id, stride] : std::map<unsigned, std::size_t>{
             {worldLights, lightSize}, {probes, probeSize}, {probeTree, nodeSize}, {probeRefs, refSize},
             {shadowEnvironments, environmentSize}, {shadowNodes, shadowNodeSize}, {shadowVertices, shadowVertexSize},
             {shadowIndices, 2}, {shadowMeshes, shadowMeshSize}, {models, modelSize}, {bvhNodes, bvhNodeSize},
             {bvhLeaves, bvhLeafSize}, {cubemapSamples, sampleSize}})
    {
        auto &data = scene.lumps[id] = need(lumpName("scene", id));
        if (data.size() % stride)
            fail("a lump of the scene does not hold whole records");
    }
    if (!scene.environments || scene.lumps[worldLights].size() != (2 * scene.environments + scene.spots) * lightSize ||
        scene.lumps[shadowEnvironments].size() != scene.environments * environmentSize ||
        scene.lumps[probeTree].size() < nodeSize || scene.lumps[shadowNodes].size() < shadowNodeSize)
        fail("the lumps of the scene do not fit each other");
    for (const auto &row : list(member(json, "entities")))
    {
        Row entity{words(member(row, "partition")), {}};
        for (const auto &pair : list(member(row, "keys")))
        {
            const auto two = list(pair);
            if (two.Size() != 2)
                fail("scene.json has a wrong key");
            Value value;
            if (two[1].IsString())
                value.words = words(two[1]);
            else if (two[1].IsObject() && two[1].MemberCount() == 1)
            {
                const auto &only = *two[1].MemberBegin();
                const std::string kind = only.name.GetString();
                value.kind = kind == "tweak" ? Value::tweak : kind == "environment" ? Value::environment
                           : kind == "model" ? Value::model : kind == "origin" ? Value::origin
                                             : (fail("scene.json has an unknown value"), Value::text);
                if (value.kind == Value::origin)
                    for (unsigned i = 0; i < 3; ++i)
                        value.point[i] = list(only.value).Size() == 3 ? real(only.value[i])
                                                                      : (fail("scene.json has a wrong point"), 0.0);
                else
                    value.number = whole(only.value);
            }
            else
                fail("scene.json has a wrong value");
            entity.keys.emplace_back(words(two[0]), std::move(value));
        }
        scene.rows.push_back(std::move(entity));
    }
    scene.cubemap = need("cubemaps.vtf");
    return scene;
}

namespace
{
constexpr std::uint32_t imageTag = 0x30, ambientTag = 0x414d43, checksumTag = 0x435243, inlineData = 2;
struct Texture
{
    const Bytes &data;
    std::uint32_t header = 0, frames = 0, image = 0;
    Bytes ambient;
    std::vector<std::size_t> sizes; // of 1 frame per mip, smallest first
    std::vector<std::pair<std::uint32_t, std::uint32_t>> kept;
    Bytes shape() const // what 2 textures must share
    {
        Bytes out(data.begin() + 16, data.begin() + 24);
        append(out, data, 52, 5);
        append(out, data, 63, 2);
        return out;
    }
};
Texture readTexture(const Bytes &data)
{
    Texture t{data};
    if (data.size() < 80 || std::memcmp(data.data(), "VTF", 4) || get<std::uint32_t>(data, 4) != 7 ||
        get<std::uint32_t>(data, 8) != 5 || get<std::uint32_t>(data, 52) != 66 ||
        !(get<std::uint32_t>(data, 20) & 0x4000) || get<std::uint16_t>(data, 63) != 1)
        fail("the cubemap is not a VTF 7.5 cubemap in BC6H");
    t.header = get<std::uint32_t>(data, 12);
    t.frames = get<std::uint16_t>(data, 24);
    const auto count = get<std::uint32_t>(data, 68);
    if (t.header > data.size() || 80 + 8ull * count > t.header)
        fail("the header of the cubemap is damaged");
    for (std::uint32_t i = 0; i < count; ++i)
    {
        const auto tag = get<std::uint32_t>(data, 80 + 8 * i), value = get<std::uint32_t>(data, 84 + 8 * i);
        if ((tag & 0xffffff) == imageTag)
            t.image = value;
        else if ((tag & 0xffffff) == ambientTag)
        {
            if (tag >> 24 & inlineData)
                append(t.ambient, data, 84 + 8 * i, 4);
            else
                append(t.ambient, data, value + 4, get<std::uint32_t>(data, value));
        }
        else if (!(tag >> 24 & inlineData))
            fail("the cubemap has data this merge does not know");
        else if ((tag & 0xffffff) != checksumTag) // it describes the old file
            t.kept.emplace_back(tag, value);
    }
    std::uint64_t all = 0;
    for (int mip = data[56] - 1; mip >= 0; --mip)
    {
        const auto blocks = [&](std::size_t at) {
            return (std::size_t((std::max)(1, get<std::uint16_t>(data, at) >> mip)) + 3) / 4;
        };
        t.sizes.push_back(blocks(16) * blocks(18) * 16 * 6);
        all += t.sizes.back() * std::uint64_t(t.frames);
    }
    if (!t.image || t.image + all != data.size())
        fail("the image of the cubemap has a wrong size");
    t.ambient.resize(t.frames * 4ull);
    return t;
}

// The map's cubemap texture with the frame of the scene. A map without a texture shows no reflection.
Bytes mergeTexture(const Scene &scene, const std::optional<Bytes> &original, std::uint32_t samples)
{
    const auto source = readTexture(scene.cubemap);
    std::optional<Texture> own;
    if (original)
    {
        own.emplace(readTexture(*original));
        if (own->shape() != source.shape())
            fail("the cubemap of the map has another size than the scene's");
    }
    // A map can carry more frames than samples. No sample names them, and the samples of the scene need their place.
    // Samples without a frame are black, as reflections are when the engine has no texture for a map.
    const auto keep = own ? (std::min)(samples, own->frames) : 0;
    const std::uint64_t frames = std::uint64_t(samples) + source.frames;
    if (frames > cubemapFrames)
        fail("it has " + std::to_string(samples) + " cubemaps, and the engine has no room for more");
    const auto &like = own ? *own : source;
    Bytes out(like.data.begin(), like.data.begin() + like.header);
    std::fill(out.begin() + 80, out.end(), std::uint8_t(0));
    put(out, 24, std::uint16_t(frames));
    put(out, 68, std::uint32_t(2 + like.kept.size()));
    put(out, 80, imageTag);
    put(out, 84, std::uint32_t(like.header + 4 + 4 * frames));
    put(out, 88, ambientTag);
    put(out, 92, like.header);
    for (std::size_t i = 0; i < like.kept.size(); ++i)
        put(out, 96 + 8 * i, like.kept[i].first), put(out, 100 + 8 * i, like.kept[i].second);
    out.reserve(out.size() + 4 + 4 * frames +
                std::accumulate(source.sizes.begin(), source.sizes.end(), std::size_t(0)) * std::size_t(frames));
    const std::uint32_t ambientSize = std::uint32_t(4 * frames);
    out.resize(out.size() + 4);
    put(out, like.header, ambientSize);
    if (own)
        append(out, own->ambient, 0, keep * 4ull);
    out.resize(out.size() + (samples - keep) * 4ull);
    append(out, source.ambient);
    std::size_t at = own ? own->image : 0, from = source.image;
    for (const auto size : source.sizes)
    {
        if (own)
        {
            append(out, own->data, at, size * keep);
            at += size * own->frames;
        }
        out.resize(out.size() + size * (samples - keep));
        append(out, source.data, from, size * source.frames);
        from += size * source.frames;
    }
    return out;
}
// A map keeps its cubemap as a file, or in its zip archive.
void mergeCubemap(const Scene &scene, const Map &map, Merged &out)
{
    const auto name = cubemapName(map.name);
    Bytes data;
    try
    {
        data = map.lump(archive, 1);
    }
    catch (const std::runtime_error &)
    {
        // The engine finds no archive either.
    }
    const Zip zip(std::move(data));
    const auto packed = zip.find(name);
    auto own = map.read(name);
    if (!own && packed)
        append(own.emplace(), zip.bytes, packed->data, packed->length);
    auto made = mergeTexture(scene, own, out.cubemapSamples);
    if (packed)
    {
        auto whole = zip.with(*packed, made);
        put(out.header, 16 + archive * 16, std::uint32_t(0));
        put(out.header, 16 + archive * 16 + 4, std::uint32_t(whole.size()));
        out.files[lumpName(map.name, archive)] = std::move(whole);
    }
    out.files[name] = std::move(made);
}
// The engine loads some lumps as a group, asks only 1 of them whether it is a file, and then keeps or frees the memory
// of all. A map that is 1 file therefore has to give every lump as a file as soon as it gives 1.
// A lump keeps its bytes when it leaves the BSP, with 2 exceptions: the table of the game lump, and the realtime
// lights of the lightmap pages. The engine reads those in the form that the baked light picks (file or inside the BSP,
// formats/map_realtime_lightmap.hpp), so they change form when the baked light becomes a file here.
void takeOut(const Map &map, Merged &out)
{
    const auto last = (std::min)(get<std::uint32_t>(map.header, 12), std::uint32_t(lumpCount - 1));
    const auto leaves = [&](unsigned id) {
        const auto place = get<std::uint32_t>(map.header, 16 + id * 16);
        const auto name = lumpName(map.name, id);
        return id <= last && map.length(id) && place >= headerSize && !out.files.contains(name) &&
               !map.bsp(place, 1).empty() && !map.read(name);
    };
    const bool fileForm = map.version >= 47 && leaves(bakedLight);
    const auto asFile = [&](const Bytes &whole) {
        return rsr::map::convert_realtime_lightmap(map.lump(lightmapHeaders, 8), whole, false);
    };
    // The realtime lights can be a file already while the baked light is still inside the BSP.
    if (const auto name = lumpName(map.name, realtimeLight);
        fileForm && realtimeLight <= last && map.length(realtimeLight) && !out.files.contains(name) && map.read(name))
        out.files[name] = asFile(map.lump(realtimeLight, 1));
    for (unsigned id = 0; id <= last; ++id)
    {
        if (!leaves(id))
            continue;
        const auto place = get<std::uint32_t>(map.header, 16 + id * 16);
        const auto name = lumpName(map.name, id);
        auto data = map.bsp(place, map.length(id));
        if (id == realtimeLight && fileForm)
            data = asFile(data); // the size in the header stays that of the whole form, as in the game's own maps
        if (id == gameLump && data.size() >= 4)
            // Its table names places in the file it is read from. That was the BSP and is now this lump.
            for (std::size_t row = 0, count = get<std::uint32_t>(data, 0); row < count; ++row)
            {
                const auto at = 4 + row * 16 + 8;
                if (at + 8 > data.size())
                    fail("the table of the game lump is longer than the lump");
                const auto from = get<std::uint32_t>(data, at);
                if (from < place)
                    fail("the game lump names a place outside itself");
                put(data, at, std::uint32_t(from - place));
            }
        out.files[name] = std::move(data);
        put(out.header, 16 + id * 16, std::uint32_t(0));
    }
}
}

Merged merge(const Scene &scene, const std::string &name, const ReadBsp &bsp, const ReadFile &read)
{
    Map map{name, bsp, read, bsp(0, headerSize)};
    if (map.header.size() != headerSize || std::memcmp(map.header.data(), "rBSP", 4))
        fail("it is not an rBSP file");
    map.version = get<std::uint32_t>(map.header, 4);
    if (map.version < 44 || map.version > 47)
        fail("its version " + std::to_string(map.version) + " is not one the engine loads");

    Merged out;
    std::map<unsigned, Bytes> made;
    // Entities first: they tell whether the scene is there already.
    auto listed = map.lump(partitions, 1);
    std::string list(listed.begin(), listed.end());
    while (!list.empty() && !list.back())
        list.pop_back();
    if (list.empty())
        list = map.length(0) ? "01*" : "01";
    std::vector<std::string> names;
    for (std::size_t at = 2; at < list.size();)
    {
        const auto end = (std::min)(list.find(' ', at), list.size());
        if (end > at)
            names.push_back(list.substr(at, end - at));
        at = end + 1;
    }
    const auto info = map.lump(levelInfo, 1);
    std::map<std::string, std::string> texts;
    for (const auto &row : scene.rows)
    {
        if (texts.contains(row.partition))
            continue;
        const auto file = stem(name) + "_" + row.partition + ".ent";
        auto &text = texts[row.partition];
        if (std::find(names.begin(), names.end(), row.partition) != names.end())
        {
            const auto data = read(file);
            if (!data)
                fail("it has no " + file);
            text.assign(data->begin(), data->end());
            if (text.empty() || text.back())
                fail(file + " does not end as an entity file");
            text.pop_back();
        }
        else
        {
            text = "ENTITIES02 num_models=" +
                   std::to_string(map.version >= 46 && info.size() >= levelModels + 4
                                      ? get<std::uint32_t>(info, levelModels)
                                      : std::uint32_t(map.length(models) / modelSize)) + "\n";
            names.push_back(row.partition);
            list += (list.size() > 2 ? " " : "") + row.partition;
            const auto stated = list + '\0';
            made[partitions].assign(stated.begin(), stated.end());
        }
        if (text.find("\"" + scene.lightPrefix) != text.npos)
        {
            out.present = true;
            return out;
        }
    }
    if (names.size() > partitionLimit)
        fail("it has too many entity files");

    // The place: above all geometry and probes, as far as the lights of the scene reach.
    Probes p{map.lump(probeParents, parentSize), map.lump(probes, probeSize), map.lump(probeTree, nodeSize),
             map.lump(probeRefs, refSize)};
    double top = -std::numeric_limits<double>::infinity();
    {
        const auto points = map.lump(vertices, 12);
        for (std::size_t at = 8; at < points.size(); at += 12)
            top = (std::max)(top, double(get<float>(points, at)));
    }
    if (p.parents.empty() || p.rows.empty() || p.tree.empty() || p.refs.empty())
        p = whiteProbe(p.parents);
    top = (std::max)(top, double(highest(p.refs)));
    out.height = std::ceil(top - scene.bottom + scene.clearance);
    if (const auto lowestRef = double(lowest(scene.lumps.at(probeRefs))); lowestRef + out.height <= top)
        out.height = std::ceil(top - lowestRef + scene.clearance);
    if (!std::isfinite(out.height))
        fail("it has a point without a place");
    if (out.height + extent(scene).high[2] > worldLimit)
        out.height = freeHeight(map, scene, p.refs);

    auto shadow = map.lump(shadowEnvironments, environmentSize);
    const auto e = mergeLights(scene, map.lump(worldLights, lightSize), shadow.size() / environmentSize, out.height,
                               made[worldLights]);
    remapProbes(p.rows, e);

    auto tweak = map.lump(tweakLights, 4);
    for (std::size_t at = 0; at < tweak.size(); at += 4)
        if (const auto old = get<std::int32_t>(tweak, at); old != -1)
        {
            if (old < 0)
                fail("a script light has a wrong number");
            put(tweak, at, e.now(std::size_t(old)));
        }
    std::size_t firstTweak = tweak.size() / 4;
    for (const auto &[key, text] : texts)
        firstTweak = (std::max)(firstTweak, after(text, "tweak_light_index"));
    tweak.resize(firstTweak * 4, 0xff);
    for (std::uint32_t i = 0; i < scene.spots; ++i)
    {
        const std::uint32_t row = e.firstSpot + i;
        tweak.insert(tweak.end(), reinterpret_cast<const std::uint8_t *>(&row),
                     reinterpret_cast<const std::uint8_t *>(&row) + 4);
    }
    made[tweakLights] = std::move(tweak);

    if (auto pages = map.version >= 47 ? map.lump(lightPages, 2) : Bytes(); !pages.empty())
    {
        for (std::size_t at = 0; at < pages.size(); at += 2)
            if (const auto old = get<std::uint16_t>(pages, at); old != unusedHandle)
                put(pages, at, e.handle(old));
        made[lightPages] = std::move(pages);
    }
    if (auto parents = map.lump(lightParents, lightParentSize); !parents.empty())
    {
        for (std::size_t at = lightParentRow; at < parents.size(); at += lightParentSize)
        {
            const auto now = e.now(get<std::uint16_t>(parents, at));
            if (now > 0xffff)
                fail("a moving light cannot name its light any more");
            put(parents, at, std::uint16_t(now));
        }
        made[lightParents] = std::move(parents);
    }

    auto samples = map.lump(cubemapSamples, sampleSize);
    std::int32_t used = 0; // a map without samples has 1 at the world origin
    for (std::size_t at = 0; at < p.refs.size(); at += refSize)
        used = (std::max)(used, std::int32_t(get<std::int16_t>(p.refs, at + 16)));
    out.cubemapSamples = (std::max)(std::uint32_t(samples.size() / sampleSize), std::uint32_t(used) + 1);
    if (out.cubemapSamples > std::uint32_t((std::numeric_limits<std::int16_t>::max)()))
        fail("it has too many cubemaps");
    samples.resize(out.cubemapSamples * sampleSize);
    auto more = scene.lumps.at(cubemapSamples);
    for (std::size_t at = 8; at < more.size(); at += sampleSize)
        put(more, at, std::int32_t(get<std::int32_t>(more, at) + out.height));
    append(samples, more);
    made[cubemapSamples] = std::move(samples);

    mergeProbes(scene, e, out.height, out.cubemapSamples, p);
    made[probeParents] = std::move(p.parents);
    made[probes] = std::move(p.rows);
    made[probeTree] = std::move(p.tree);
    made[probeRefs] = std::move(p.refs);

    // The engine gives a sun without shadow data no shadow. Adding the first record would change that for the sun of
    // the map too, so such a map keeps none.
    if (shadow.empty() && e.oldSky)
        out.note = "without the shadows of the scene's sun, because the map has no shadow data";
    else
    {
        auto nodes = map.lump(shadowNodes, shadowNodeSize), points = map.lump(shadowVertices, shadowVertexSize),
             indices = map.lump(shadowIndices, 2), meshes = map.lump(shadowMeshes, shadowMeshSize);
        const auto objects = std::uint32_t(map.length(shadowObjects) / 4);
        const auto &sourceNodes = scene.lumps.at(shadowNodes);
        while (shadow.size() / environmentSize < e.count) // black, so nothing is drawn with it
        {
            const std::uint32_t node = std::uint32_t(nodes.size() / shadowNodeSize),
                                mesh = std::uint32_t(meshes.size() / shadowMeshSize);
            append(nodes, sourceNodes, 0, shadowNodeSize);
            const auto at = shadow.size();
            append(shadow, scene.lumps.at(shadowEnvironments), 0, environmentSize);
            const std::uint32_t ranges[6] = {node, objects, mesh, node + 1, objects, mesh};
            std::memcpy(shadow.data() + at, ranges, sizeof(ranges));
        }
        const std::uint32_t bases[3] = {std::uint32_t(nodes.size() / shadowNodeSize), objects,
                                        std::uint32_t(meshes.size() / shadowMeshSize)};
        auto rows = scene.lumps.at(shadowEnvironments), sourcePoints = scene.lumps.at(shadowVertices),
             sourceMeshes = scene.lumps.at(shadowMeshes);
        for (std::size_t at = 0; at < rows.size(); at += environmentSize)
            for (unsigned i = 0; i < 6; ++i)
                put(rows, at + i * 4, get<std::uint32_t>(rows, at + i * 4) + bases[i % 3]);
        for (std::size_t at = 0; at < sourceMeshes.size(); at += shadowMeshSize)
            put(sourceMeshes, at,
                std::uint32_t(get<std::uint32_t>(sourceMeshes, at) + points.size() / shadowVertexSize));
        lift(sourcePoints, shadowVertexSize, 8, out.height);
        append(shadow, rows);
        append(nodes, sourceNodes);
        append(points, sourcePoints);
        append(indices, scene.lumps.at(shadowIndices));
        append(meshes, sourceMeshes);
        made[shadowEnvironments] = std::move(shadow);
        made[shadowNodes] = std::move(nodes);
        made[shadowVertices] = std::move(points);
        made[shadowIndices] = std::move(indices);
        made[shadowMeshes] = std::move(meshes);
    }

    auto model = map.lump(models, modelSize), nodes = map.lump(bvhNodes, bvhNodeSize),
         leaves = map.lump(bvhLeaves, bvhLeafSize);
    const auto firstModel = model.size() / modelSize;
    auto volumes = scene.lumps.at(models);
    for (std::size_t at = 0; at < volumes.size(); at += modelSize)
    {
        put(volumes, at + 0x20, std::uint32_t(get<std::uint32_t>(volumes, at + 0x20) + nodes.size() / bvhNodeSize));
        put(volumes, at + 0x24, std::uint32_t(get<std::uint32_t>(volumes, at + 0x24) + leaves.size() / bvhLeafSize));
    }
    append(model, volumes);
    append(nodes, scene.lumps.at(bvhNodes));
    append(leaves, scene.lumps.at(bvhLeaves));
    made[models] = std::move(model);
    made[bvhNodes] = std::move(nodes);
    made[bvhLeaves] = std::move(leaves);

    for (const auto &row : scene.rows)
        texts[row.partition] += block(row, out.height, firstTweak, e.count, firstModel);
    for (auto &[partition, text] : texts)
    {
        text += '\0';
        out.files[stem(name) + "_" + partition + ".ent"] = Bytes(text.begin(), text.end());
    }
    out.header = map.header;
    for (const auto id : {lightParents, lightPages, shadowObjects}) // an empty lump is at no place
        if (!map.length(id) && (id != lightPages || map.version >= 47))
            put(out.header, 16 + id * 16, std::uint32_t(0));
    put(out.header, 12, (std::max)(get<std::uint32_t>(out.header, 12), std::uint32_t(lumpCount - 1)));
    for (auto &[id, data] : made)
    {
        if (data.size() > std::size_t((std::numeric_limits<std::int32_t>::max)()))
            fail("a lump became too large");
        put(out.header, 16 + id * 16, std::uint32_t(0));
        put(out.header, 16 + id * 16 + 4, std::uint32_t(data.size()));
        out.files[lumpName(name, id)] = std::move(data);
    }
    mergeCubemap(scene, map, out);
    takeOut(map, out);
    return out;
}

}

// Original bounded mixed SOLID/WATER collision append. Native field contracts:
// S3 contents/property traversal and convex type8.
// Surface ID14 is the cached Season3 surface catalog's water entry; it is not
// the surface-property row index embedded in a convex leaf's triangle header.
#include "modules/ReBuild/map_water_format.hpp"
#include "foundation/core.hpp"
#include "modules/ReBuild/map_water_bsp_collision.hpp"
#include "modules/ReBuild/map_water_compile.hpp"
#include "modules/ReBuild/map_world_collision_packet.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <stdexcept>
#include <type_traits>

namespace rsr::map::bsp
{
namespace
{
using Bytes = std::vector<std::uint8_t>;
using View = std::array<std::span<const std::uint8_t>, 128>;
void require(bool v, const char *e)
{
    if (!v)
        throw std::runtime_error(e);
}
std::uint16_t u16(std::span<const std::uint8_t> b, std::size_t p)
{
    require(p <= b.size() && b.size() - p >= 2, "Truncated mixed collision uint16");
    return std::uint16_t(b[p]) | std::uint16_t(b[p + 1]) << 8;
}
std::uint32_t u32(std::span<const std::uint8_t> b, std::size_t p)
{
    return std::uint32_t(u16(b, p)) | std::uint32_t(u16(b, p + 2)) << 16;
}
void put16(Bytes &b, std::size_t p, std::uint16_t v)
{
    b.at(p) = std::uint8_t(v);
    b.at(p + 1) = std::uint8_t(v >> 8);
}
void put32(Bytes &b, std::size_t p, std::uint32_t v)
{
    put16(b, p, std::uint16_t(v));
    put16(b, p + 2, std::uint16_t(v >> 16));
}
double f32(std::span<const std::uint8_t> b, std::size_t p)
{
    float v = std::bit_cast<float>(u32(b, p));
    require(std::isfinite(v), "Invalid (not a number) mixed collision float");
    return v;
}
Vec3 point(std::span<const std::uint8_t> b, std::size_t p)
{
    return {f32(b, p), f32(b, p + 4), f32(b, p + 8)};
}
std::array<double, 3> xyz(Vec3 p)
{
    return {p.x, p.y, p.z};
}
CompileBounds empty()
{
    double inf = std::numeric_limits<double>::infinity();
    return {{inf, inf, inf}, {-inf, -inf, -inf}};
}
void extend(CompileBounds &b, Vec3 p)
{
    b.minimum = {std::min(b.minimum.x, p.x), std::min(b.minimum.y, p.y), std::min(b.minimum.z, p.z)};
    b.maximum = {std::max(b.maximum.x, p.x), std::max(b.maximum.y, p.y), std::max(b.maximum.z, p.z)};
}
bool contains(CompileBounds a, CompileBounds b)
{
    return a.minimum.x <= b.minimum.x && a.minimum.y <= b.minimum.y && a.minimum.z <= b.minimum.z &&
           a.maximum.x >= b.maximum.x && a.maximum.y >= b.maximum.y && a.maximum.z >= b.maximum.z;
}
float native(int q, float scale, float origin)
{
    volatile float local = static_cast<float>(q * 65536) * scale;
    return local + origin;
}
struct PackedBounds
{
    std::array<std::int16_t, 3> lo{}, hi{};
};
PackedBounds unite(PackedBounds a, PackedBounds b)
{
    for (unsigned axis = 0; axis < 3; ++axis)
    {
        a.lo[axis] = std::min(a.lo[axis], b.lo[axis]);
        a.hi[axis] = std::max(a.hi[axis], b.hi[axis]);
    }
    return a;
}
PackedBounds encoded_slot(std::span<const std::uint8_t> b, std::size_t node, unsigned slot)
{
    PackedBounds out;
    for (unsigned a = 0; a < 3; ++a)
    {
        out.lo[a] = static_cast<std::int16_t>(u16(b, node * 64 + a * 16 + slot * 2));
        out.hi[a] = static_cast<std::int16_t>(u16(b, node * 64 + a * 16 + 8 + slot * 2));
    }
    return out;
}
CompileBounds decoded(PackedBounds p, Vec3 origin, double scale)
{
    auto base = xyz(origin);
    std::array<double, 3> lo, hi;
    for (unsigned a = 0; a < 3; ++a)
    {
        lo[a] = native(p.lo[a], float(scale), float(base[a]));
        hi[a] = native(p.hi[a], float(scale), float(base[a]));
        require(std::isfinite(lo[a]) && std::isfinite(hi[a]), "Collision bounds decode overflow");
    }
    return {{lo[0], lo[1], lo[2]}, {hi[0], hi[1], hi[2]}};
}
PackedBounds quantize(CompileBounds b, Vec3 origin, double scale)
{
    auto lo = xyz(b.minimum), hi = xyz(b.maximum), base = xyz(origin);
    PackedBounds out;
    double step = scale * 65536.;
    for (unsigned a = 0; a < 3; ++a)
    {
        double l = std::floor((lo[a] - base[a]) / step), h = std::ceil((hi[a] - base[a]) / step);
        require(std::isfinite(l) && std::isfinite(h) && l >= water_format::s16_min && h <= water_format::s16_max &&
                    l <= h,
                "Water bounds overflow existing world collision quantization");
        out.lo[a] = static_cast<std::int16_t>(l);
        out.hi[a] = static_cast<std::int16_t>(h);
    }
    require(contains(decoded(out, origin, scale), b), "Native world quantization would shrink water bounds");
    return out;
}
std::array<unsigned, 4> types(std::span<const std::uint8_t> b, std::size_t n)
{
    auto c = u32(b, n * 64 + 56), d = u32(b, n * 64 + 60);
    return {c & 15, (c >> 4) & 15, d & 15, (d >> 4) & 15};
}
void write_slot(Bytes &b, std::size_t n, unsigned s, PackedBounds p)
{
    for (unsigned a = 0; a < 3; ++a)
    {
        put16(b, n * 64 + a * 16 + s * 2, static_cast<std::uint16_t>(p.lo[a]));
        put16(b, n * 64 + a * 16 + 8 + s * 2, static_cast<std::uint16_t>(p.hi[a]));
    }
}
void blank_node(Bytes &b, std::size_t n, unsigned contents)
{
    for (unsigned s = 0; s < 4; ++s)
        write_slot(b, n, s, {{1, 1, 1}, {-1, -1, -1}});
    put32(b, n * 64 + 48, contents);
    put32(b, n * 64 + 56, 0x11);
    put32(b, n * 64 + 60, 0x11);
}
void child(Bytes &b, std::size_t n, unsigned s, unsigned kind, std::uint32_t address, PackedBounds bounds)
{
    require(address <= collision::child_address_limit, "Mixed collision address exceeds 24 bits");
    auto at = n * 64 + 48 + s * 4;
    put32(b, at, (u32(b, at) & 255) | (address << 8));
    auto tag = n * 64 + 56 + (s / 2) * 4;
    auto shift = (s % 2) * 4;
    put32(b, tag, (u32(b, tag) & ~(15u << shift)) | (kind << shift));
    write_slot(b, n, s, bounds);
}
View view(const Container &image)
{
    View out;
    for (std::size_t i = 0; i < 128; ++i)
        out[i] = image.lumps[i].bytes;
    return out;
}
collision::Lumps lumps_of(const View &v)
{
    return {v[0x0e], v[0x12], v[0x13], v[0x03], v[0x14], v[0x10], v[0x11], v[0x0f]};
}
// Deliberately collision-only: the ordinary candidate validator admits only
// SOLID. This separate traversal does not claim that water render rows exist.
bool validate(const View &v, std::string &error)
{
    try
    {
        require(v[0xe].size() >= 64 && v[0xe].size() % 64 == 0 && v[2].size() % 16 == 0, "Invalid mixed world/material record stride");
        std::size_t materials = v[2].size() / 16;
        require(materials && materials <= 2048 && v[0x11].size() % 8 == 0, "Invalid mixed material/property count");
        auto properties = v[0x11].size() / 8;
        require(properties && properties <= 4096, "Mixed collision property count exceeds 12-bit routes");
        require(v[0x10].size() % 4 == 0 && !v[0x10].empty() && v[0x10].size() / 4 <= 256,
                "Invalid mixed contents table");
        const auto masks = v[0x10].size() / 4;
        for (std::size_t i = 0; i < properties; ++i)
        {
            auto row = i * 8;
            auto name = u32(v[0x11], row + 4);
            require(name < v[0xf].size() && (name == 0 || v[0xf][name - 1] == 0),
                    "Invalid mixed surface-name reference");
            auto end = name;
            while (end < v[0xf].size() && v[0xf][end])
            {
                require(v[0xf][end] >= 32, "Invalid mixed surface name");
                ++end;
            }
            require(end < v[0xf].size(), "Unterminated mixed surface name");
            require(v[0x11][row + 3] < masks, "Mixed property contents index outside table");
        }
        auto model = v[0xe];
        CompileBounds world{point(model, 0), point(model, 12)};
        auto nodes = v[0x12], leaves = v[0x13];
        require(nodes.size() % 64 == 0 && nodes.size() / 64 >= 3 && leaves.size() % 4 == 0 && v[3].size() % 12 == 0 &&
                    v[0x14].size() % 6 == 0,
                "Invalid mixed collision stream sizes");
        const auto lumps = lumps_of(v);
        std::string why;
        collision::Tree tree;
        if (!collision::model_tree(lumps, 0, tree, why))
            throw std::runtime_error(why);
        require(!tree.empty(), "Mixed world has no collision tree");
        const auto top = *collision::read_node(tree, 0);
        const auto waterbase = top.slots[1].child;
        require(top.slots[0].kind == collision::Kind::node && top.slots[1].kind == collision::Kind::node &&
                    top.slots[2].kind == collision::Kind::empty && top.slots[3].kind == collision::Kind::empty &&
                    top.slots[0].child == 1 && waterbase > 1,
                "Invalid mixed union-root layout");
        // Solid and water keep to their own node ranges below the union root.
        std::size_t waterleaves = 0;
        const auto partition = [&](const auto &item) {
            if constexpr (std::is_same_v<std::remove_cvref_t<decltype(item)>, collision::Leaf>)
                waterleaves += item.slot.node >= waterbase;
            else if (item.kind == collision::Kind::empty)
                require(item.child == 0, "Empty mixed collision slot has nonzero address");
            else if (item.kind == collision::Kind::node && item.node)
                require(item.child >= 1 && (item.child < waterbase) == (item.node < waterbase),
                        "Mixed subtree internal child crosses content partition");
        };
        if (!collision::walk(tree, partition, why))
            throw std::runtime_error(why);
        // Every water leaf owns 1 of the last property rows. Other rows may hold any mask, water bits included.
        require(waterleaves && waterleaves <= properties, "Mixed collision requires 1 property row per water leaf");
        const auto firstwater = properties - waterleaves;
        for (auto i = firstwater; i < properties; ++i)
        {
            require((u32(v[0x10], std::size_t(v[0x11][i * 8 + 3]) * 4) & 0x20u) && v[0x11][i * 8 + 2] == 14,
                    "Invalid water surface contents or catalog ID");
        }
        std::vector<std::uint8_t> waterused(waterleaves);
        auto water = [&](std::uint32_t address) {
            auto at = std::size_t(address) * 4;
            require(at <= tree.leaves.size() && tree.leaves.size() - at >= 140, "Truncated water convex leaf");
            auto leaf = tree.leaves.subspan(at, 140);
            require(leaf[0] == 8 && leaf[1] == 6 && leaf[2] == 1 && leaf[3] == 0, "Invalid water convex counts/flags");
            auto base = point(leaf, 4);
            double local_scale = f32(leaf, 16);
            require(local_scale > 0, "Invalid local water scale");
            auto b = empty();
            auto axes = xyz(base);
            for (unsigned i = 0; i < 8; ++i)
            {
                std::array<double, 3> p;
                for (unsigned a = 0; a < 3; ++a)
                    p[a] = native(static_cast<std::int16_t>(u16(leaf, 20 + i * 6 + a * 2)), float(local_scale),
                                  float(axes[a]));
                extend(b, {p[0], p[1], p[2]});
            }
            auto surface = u32(leaf, 88) & 4095;
            require(surface >= firstwater && surface < properties, "Water leaf property index outside water rows");
            require(!waterused[surface - firstwater]++, "Water property is reused by multiple leaves");
            WaterCollisionLeaf canonical;
            require(compile_water_collision_box(b, static_cast<std::uint16_t>(surface), canonical, why),
                    "Decoded water convex box is not exactly representable");
            require(std::equal(leaf.begin(), leaf.end(), canonical.bytes.begin(), canonical.bytes.end()),
                    "Water convex bytes differ from supported canonical box");
        };
        CollisionTreeUse use(lumps);
        for (std::size_t m = 0; m < model.size() / 64; ++m)
        {
            if (m && !collision::read_model(lumps.models, m)->has_collision())
                continue;
            const auto facts = check_collision_tree(
                lumps, m, use,
                [&](const collision::Leaf &leaf, std::uint32_t, std::span<const collision::Primitive> faces) {
                    if (!m && leaf.slot.node >= waterbase)
                    {
                        require(leaf.kind == collision::Kind::hull && !leaf.grouped,
                                "Mixed collision primitive type crosses content partition");
                        water(leaf.address);
                        return empty();
                    }
                    for (const auto &face : faces)
                        require(face.surface_property < firstwater, "Solid leaf routes into water property");
                    return empty();
                });
            // Shipped brush models miss their packed geometry by several grid steps, so only the world is held to it.
            require(m || contains({point(model, 0), point(model, 12)}, facts.bounds),
                    "Mixed collision extends outside world bounds");
        }
        require(use.complete() &&
                    std::all_of(waterused.begin(), waterused.end(), [](auto n) { return n == 1; }),
                "Unreachable mixed collision nodes/leaves/properties");
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
bool validate_mixed_water_collision(const Container &image, std::string &error)
{
    error.clear();
    if (image.version < 44 || image.version > 47 || image.max_lump != 127)
    {
        error = "Unsupported mixed collision container profile";
        return false;
    }
    std::size_t budget = 2064;
    for (auto &lump : image.lumps)
    {
        if (lump.bytes.size() > std::size_t(rsr::available_physical_memory()) - budget)
        {
            error = "Mixed collision aggregate byte budget exceeded";
            return false;
        }
        budget = (budget + lump.bytes.size() + 3) & ~std::size_t(3);
        if (budget > std::size_t(rsr::available_physical_memory()))
        {
            error = "Mixed collision aggregate byte budget exceeded";
            return false;
        }
    }
    return validate(view(image), error);
}

bool append_water_bsp_collision(Container &image, std::span<const WaterBspCollisionBox> boxes,
                                WaterBspCollisionInfo &info, std::string &error)
{
    error.clear();
    try
    {
        std::string base_error;
        if (!validate_candidate(image, base_error))
            throw std::runtime_error("Water could not be added to the compiled map: RUT's own check of the map it "
                                     "built so far failed (" + base_error +
                                     "). This is a RUT problem, not your water volume; send the build details to "
                                     "the RUT developer.");
        if (boxes.empty())
        {
            info = {};
            return true;
        }
        auto model = std::span<const std::uint8_t>(image.lumps[0xe].bytes);
        CompileBounds world{point(model, 0), point(model, 12)};
        auto origin = point(model, 48);
        double scale = f32(model, 60);
        auto materialcount = image.lumps[2].bytes.size() / 16;
        auto oldnodes = image.lumps[0x12].bytes.size() / 64;
        std::size_t budget = 2064;
        for (auto &l : image.lumps)
            budget = (budget + l.bytes.size() + 3) & ~std::size_t(3);
        std::size_t growth = (1 + boxes.size() * 2 - 1) * 64 + boxes.size() * 148 + 8;
        require(budget <= std::size_t(rsr::available_physical_memory()) &&
                    growth <= std::size_t(rsr::available_physical_memory()) - budget,
                "Mixed collision exceeds map file byte budget");
        Bytes properties = image.lumps[0x11].bytes, leaves = image.lumps[0x13].bytes, nodes((oldnodes + 1) * 64),
              contents = image.lumps[0x10].bytes;
        auto firstproperty = properties.size() / 8;
        require(firstproperty + boxes.size() <= 4096, "Water collision property index exceeds 12-bit header");
        auto intern = [&](std::uint32_t mask) {
            for (std::size_t i = 0; i < contents.size() / 4; ++i)
                if (u32(contents, i * 4) == mask)
                    return static_cast<unsigned>(i);
            require(contents.size() / 4 < 256, "Mixed contents table exceeds native byte index");
            auto i = contents.size() / 4;
            contents.resize(contents.size() + 4);
            put32(contents, i * 4, mask);
            return static_cast<unsigned>(i);
        };
        auto watercontents = intern(0x20);
        auto solidcontents = u32(image.lumps[0x12].bytes, 48) & 255;
        auto unioncontents = intern(u32(image.lumps[0x10].bytes, std::size_t(solidcontents) * 4) | 0x20);
        std::copy(image.lumps[0x12].bytes.begin(), image.lumps[0x12].bytes.end(), nodes.begin() + 64);
        // The union root goes in front of the world tree. Child addresses count from the root of their own model, so
        // only world nodes point 1 further; the trees of brush models move as a whole.
        Bytes models = image.lumps[0xe].bytes;
        require(u32(models, 32) == 0 && u32(models, 36) == 0, "World collision does not start its lumps");
        for (std::size_t row = 64; row < models.size(); row += 64)
            if (collision::read_model(models, row / 64)->has_collision())
                put32(models, row + 32, u32(models, row + 32) + 1);
        collision::Tree oldtree;
        std::string why;
        const auto relocate = [&](const auto &item) {
            if constexpr (std::is_same_v<std::remove_cvref_t<decltype(item)>, collision::Slot>)
                if (item.kind == collision::Kind::node)
                {
                    const auto at = (std::size_t(item.node) + 1) * 64 + 48 + item.index * 4;
                    require(item.child < collision::child_address_limit, "Relocated solid child exceeds 24 bits");
                    put32(nodes, at, (u32(nodes, at) & 255) | ((item.child + 1) << 8));
                }
        };
        if (!collision::model_tree(collision_lumps(image), 0, oldtree, why) ||
            !collision::walk(oldtree, relocate, why))
            throw std::runtime_error(why);
        // Property rows need not follow the material table: a water row takes the name of the row that names the same
        // surface, or the material's own name when no row does.
        const auto surface_name = [&](std::size_t material) {
            const auto &names = image.lumps[0xf].bytes;
            const auto text = [&](std::uint32_t at) {
                std::string out;
                for (std::size_t i = at; i < names.size() && names[i]; ++i)
                    out += names[i] >= 'a' && names[i] <= 'z' ? char(names[i] - 'a' + 'A') : char(names[i]);
                return out;
            };
            const auto own = u32(image.lumps[2].bytes, material * 16);
            const auto wanted = text(own);
            for (std::size_t row = 0; row < firstproperty; ++row)
            {
                const auto at = u32(image.lumps[0x11].bytes, row * 8 + 4);
                if (at == own || text(at) == wanted)
                    return at;
            }
            return own;
        };
        std::vector<PackedBounds> packed;
        std::vector<std::uint32_t> addresses;
        for (std::size_t i = 0; i < boxes.size(); ++i)
        {
            auto &box = boxes[i];
            require(box.material_index < materialcount, "Water material index outside original material table");
            require(contains(world, box.bounds), "Water collision box extends outside existing world bounds");
            WaterCollisionLeaf leaf;
            if (!compile_water_collision_box(box.bounds, static_cast<std::uint16_t>(firstproperty + i), leaf, why))
                throw std::runtime_error(why);
            packed.push_back(quantize(box.bounds, origin, scale));
            require(leaves.size() / 4 <= collision::child_address_limit, "Water leaf DWORD address exceeds 24 bits");
            addresses.push_back(static_cast<std::uint32_t>(leaves.size() / 4));
            leaves.insert(leaves.end(), leaf.bytes.begin(), leaf.bytes.end());
            auto at = properties.size();
            properties.resize(at + 8);
            put16(properties, at, box.surface_flags);
            properties[at + 2] = 14;
            properties[at + 3] = static_cast<std::uint8_t>(watercontents);
            put32(properties, at + 4, surface_name(box.material_index));
        }
        std::function<std::pair<std::uint32_t, PackedBounds>(std::size_t, std::size_t)> tree = [&](std::size_t first,
                                                                                                   std::size_t last) {
            auto index = static_cast<std::uint32_t>(nodes.size() / 64);
            nodes.resize(nodes.size() + 64);
            blank_node(nodes, index, watercontents);
            PackedBounds bounds = packed[first];
            for (std::size_t i = first + 1; i < last; ++i)
                bounds = unite(bounds, packed[i]);
            if (last - first <= 4)
            {
                for (std::size_t i = first; i < last; ++i)
                    child(nodes, index, static_cast<unsigned>(i - first), 8, addresses[i], packed[i]);
            }
            else
            {
                auto middle = first + (last - first) / 2;
                auto left = tree(first, middle), right = tree(middle, last);
                child(nodes, index, 0, 0, left.first, left.second);
                child(nodes, index, 1, 0, right.first, right.second);
            }
            return std::pair{index, bounds};
        };
        auto water = tree(0, boxes.size());
        auto oldtypes = types(nodes, 1);
        bool found = false;
        PackedBounds solidbounds;
        for (unsigned s = 0; s < 4; ++s)
            if (oldtypes[s] != 1)
            {
                auto b = encoded_slot(nodes, 1, s);
                solidbounds = found ? unite(solidbounds, b) : b;
                found = true;
            }
        require(found, "Original solid collision root has no active children");
        blank_node(nodes, 0, unioncontents);
        child(nodes, 0, 0, 0, 1, solidbounds);
        child(nodes, 0, 1, 0, water.first, water.second);
        auto staged = view(image);
        staged[0x0e] = models;
        staged[0x10] = contents;
        staged[0x11] = properties;
        staged[0x12] = nodes;
        staged[0x13] = leaves;
        require(validate(staged, error), "Produced mixed collision failed structural validation");
        WaterBspCollisionInfo result;
        result.added_nodes = nodes.size() / 64 - oldnodes;
        result.added_leaves = boxes.size();
        result.first_surface_property = firstproperty;
        result.warnings.push_back(
            "Experimental mixed water collision only: water rendering/visibility rows and in-engine acceptance remain "
            "unverified");
        image.lumps[0x0e].bytes = std::move(models);
        image.lumps[0x10].bytes = std::move(contents);
        image.lumps[0x11].bytes = std::move(properties);
        image.lumps[0x12].bytes = std::move(nodes);
        image.lumps[0x13].bytes = std::move(leaves);
        info = std::move(result);
        return true;
    }
    catch (const std::exception &e)
    {
        if (error.empty())
            error = e.what();
        return false;
    }
}
}

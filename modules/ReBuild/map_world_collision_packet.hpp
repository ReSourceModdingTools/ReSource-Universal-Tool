#pragma once
#include "formats/map_bsp.hpp"
#include "foundation/map_bsp_collision_read.hpp"
#include "formats/map_navmesh.hpp"
#include <algorithm>
#include <functional>
namespace rsr::map::bsp
{
// Lump 0x0E row (64 bytes) with render meshes or BVH data. The other rows are placeholders: bounds and at most a
// running first-mesh index (+0x18), with their collision in the *coll keys of an entity.
inline bool model_row_has_data(std::span<const std::uint8_t> models, std::size_t row)
{
    const auto bytes = models.subspan(row * 64, 64);
    return std::any_of(bytes.begin() + 0x1c, bytes.end(), [](auto b) { return b != 0; });
}
// LevelInfo model count (lump 0x7B +0x20): the leading 0x0E rows with data. Row 0 is the world and always counts.
inline std::size_t leading_model_rows(std::span<const std::uint8_t> models)
{
    const auto rows = models.size() / 64;
    std::size_t count = rows ? 1 : 0;
    while (count < rows && model_row_has_data(models, count))
        ++count;
    return count;
}
struct IndependentCollisionInfo
{
    std::size_t nodes{}, leaves{}, triangles{}, instance_leaves{}, convex_leaves{};
    bool engine_ready{};
};
inline collision::Lumps collision_lumps(const Container &image)
{
    const auto &l = image.lumps;
    return {l[0x0e].bytes, l[0x12].bytes, l[0x13].bytes, l[0x03].bytes,
            l[0x14].bytes, l[0x10].bytes, l[0x11].bytes, l[0x0f].bytes};
}
// Nodes and leaf words reached by the checked trees. A map stores no unreached and no doubly owned ones.
struct CollisionTreeUse
{
    std::vector<std::uint8_t> nodes, words; // lumps 0x12 and 0x13
    std::vector<std::uint32_t> ids;         // visiting order of each node inside its own tree
    collision::Scratch scratch;
    explicit CollisionTreeUse(const collision::Lumps &lumps)
        : nodes(lumps.nodes.size() / collision::node_bytes), words(lumps.leaves.size() / collision::leaf_word_bytes),
          ids(nodes.size())
    {
    }
    bool complete() const
    {
        const auto used = [](auto n) { return n != 0; };
        return std::all_of(nodes.begin(), nodes.end(), used) && std::all_of(words.begin(), words.end(), used);
    }
};
struct CollisionTreeFacts
{
    CompileBounds bounds; // inverted when no leaf has a known extent
    std::size_t nodes{}, primitives{};         // primitives of kinds 4 to 7
    std::array<std::size_t, 16> leaves{};      // payloads by child kind, group entries included
    std::size_t leaf_count() const
    {
        std::size_t n = 0;
        for (const auto count : leaves)
            n += count;
        return n;
    }
};
// Called once per leaf payload with its gate mask and its primitives (hull faces for kind 8, none for kind 9). A
// kind 9 call returns the prop bounds when they are known, otherwise an inverted box; other results are ignored.
using CollisionLeafReader =
    std::function<CompileBounds(const collision::Leaf &, std::uint32_t gate, std::span<const collision::Primitive>)>;
// Checks the tree of 1 model as the engine traverses it: all child kinds, shared nodes, 24-bit addresses, slot boxes
// that enclose what is below them and contents gates that let every leaf be reached. Throws std::runtime_error.
CollisionTreeFacts check_collision_tree(const collision::Lumps &, std::size_t model, CollisionTreeUse &,
                                        const CollisionLeafReader &);
// Original independent world profile. Render and collision coverage are
// deliberately unrelated. This validates structure, never engine acceptance.
bool validate_independent_world_collision(const Container &, IndependentCollisionInfo &, std::string &);
// Read the converted S3 world BVH for Recast. The result is navigation input only.
bool collect_world_navigation_geometry(const Container &, CompileResult &, std::vector<NavExclusion> &, std::string &);
// Applies a hash-bound, analysis-only packet transactionally. Existing render
// streams and material-name offsets are preserved; partial packets stay partial.
bool apply_world_collision_packet(const Container &, std::span<const std::uint8_t>,
                                  std::string_view expected_source_sha256, Container &, IndependentCollisionInfo &,
                                  std::string &);
int run_world_collision_packet_cli(const std::vector<std::string> &);
void test_world_collision_packet();
}

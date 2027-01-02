#pragma once
// The collision of a compiled map as the game reads it: the world, its static props with both collision shapes of
// their models, and its brush models. Answers the lines and bodies the game traces, so that what the game measures
// can be held against what the files say, and a map against the collision it was built into.
#include "formats/map_bsp.hpp"
#include "formats/map_document.hpp"
#include "foundation/core.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace rsr::map::collision_check
{
// 1 triangle of a shape. `gate` decides which traces test it, `contents` is what its surface names.
struct Face
{
    std::array<Vec3, 3> points{};
    std::uint32_t gate{}, contents{};
    std::uint32_t surface{}; // into Shape::surfaces
    std::int32_t hull{-1};   // faces of 1 convex hull share a number; only inside a hull a line starts solid
};
struct Box
{
    Vec3 mins{}, maxs{};
};
// Triangles with a search tree over them.
class Shape
{
  public:
    struct Node
    {
        std::array<float, 3> mins{}, maxs{};
        std::uint32_t first{}, count{}; // count 0: children are first and first + 1
    };
    std::vector<Face> faces;
    std::vector<Node> nodes;
    std::vector<std::string> surfaces;
    void build();
    bool empty() const { return faces.empty(); }
};
struct Placed
{
    enum class Kind : std::uint8_t
    {
        world,
        prop,
        entity
    } kind{};
    std::uint32_t index{}; // static prop row, or brush model
    std::shared_ptr<const Shape> low, high;
    std::array<Vec3, 3> axes{Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}};
    Vec3 origin{};
    double scale{1};
    std::uint32_t gate{0xffffffffu};
    bool always_high{};
    Box bounds{};
    std::string name; // model or classname, for reports
};
// A line (radius 0) or an upright capsule: the game traces every box as a capsule of its width and height.
struct Query
{
    Vec3 start{}, end{};
    double radius{}, half{};
    std::uint32_t mask{};
    bool high_detail{};
    bool entities{}; // also brush models placed by entities
};
struct Hit
{
    double fraction{1};
    Vec3 normal{};
    std::uint32_t gate{}, contents{};
    std::string_view surface;
    std::int32_t placed{-1}; // -1: nothing was hit
    bool starts_solid{};
};
struct Issue
{
    std::string kind, text;
    std::int64_t prop{-1};
    Vec3 at{};
};
struct Scene
{
    std::vector<Placed> placed;
    std::vector<Shape::Node> nodes; // over `order`
    std::vector<std::uint32_t> order;
    std::vector<Issue> issues; // collision that the files lose before a trace is made
    void build();
    Hit trace(const Query &) const;
    // Every distinct answer of the query and of copies moved by `slack`: on an edge the game may give any of them.
    std::vector<Hit> answers(const Query &, double slack) const;
};
// `entity_files`: the .ent files of the map. `packages`: folders with the .rpak files of the game that will run the map. `cache`: index of those, kept for the
// next run.
bool load_scene(const bsp::Container &, std::span<const std::vector<std::uint8_t>> entity_files,
                std::span<const fs::path> packages, const fs::path &cache, Scene &,
                std::vector<std::string> &notes, std::string &error);
// 1 row of the map's surface table, and the surface type its material has.
struct SurfaceRow
{
    std::string name, type;       // as the map and the material write them; no type: no package holds the material
    std::uint8_t id{}, wanted{};  // in the map now, and of the type in the game's table
    std::string game_type;        // the game's type behind `wanted`; another one than `type` when the game lacks that
};
// Every row of lump 0x11. `packages` also name the game a ported map comes from, for materials it kept by name.
std::vector<SurfaceRow> surface_rows(const bsp::Container &, std::span<const fs::path> packages, const fs::path &cache,
                                     const fs::path &game, std::vector<std::string> &notes);
int run_map_surface_types_cli(const std::vector<std::string> &);
int run_map_collision_check_cli(const std::vector<std::string> &);
void test_map_collision_check();
}

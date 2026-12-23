#pragma once
// Light that surfaces send on to other surfaces, and the shade placed models cast on the sky light.
// A map stores 2 parts of the light of a point: what lamps and surfaces send there (first lightmap plane, probe SH) and
// how much sky and sun it sees. This solves the surface part: every lit surface sends its light on in its own colour,
// as often as it bounces, until nothing changes that the map could store.
#include "formats/map_compile.hpp"
#include "foundation/map_parallel.hpp"
#include <functional>
#include <memory>
#include <mutex>
#include <span>

namespace rsr::map
{
class MapGpuSurfaceScene;
// A copy of the shape the rays of SurfaceLight are traced against, for a tracer outside it (a GPU).
struct SurfaceShape
{
    // Row of a binary tree. A leaf holds `count` entries of items from `first` on, a branch (count 0) the 2 rows from
    // `first` on. The box holds everything below the row, with room for the rounding of a float box test.
    struct Node
    {
        float low[3];
        std::uint32_t first;
        float high[3];
        std::uint32_t count;
    };
    struct Tree
    {
        std::vector<Node> nodes;
        std::vector<std::uint32_t> items;
    };
    struct Triangle
    {
        Vec3 a, e1, e2;
    };
    struct Model
    {
        Tree tree; // items: triangles of the model
        std::vector<Triangle> triangles;
    };
    // A model point p is at `at` + (axes . p) * scale; a ray is tested at axes . (point - at) / scale.
    struct Placed
    {
        std::uint32_t model{}, first_color{}; // first_color: where the colours of its skin start, 1 per model triangle
        Vec3 at;
        std::array<Vec3, 3> axes;
        double scale{1};
    };
    Tree world_tree, placed_tree; // items: world triangles, placed models
    std::vector<Triangle> world;
    std::vector<float> world_coverage;
    std::vector<std::uint8_t> world_two_sided;
    std::vector<Model> models;
    std::vector<CompileSurfaceColor> colors; // of every skin in use
    // 1 where an image decides what the triangle stops, per world triangle and per entry of colors. What a ray does
    // there is left to SurfaceLight.
    std::vector<std::uint8_t> world_see_through, colors_see_through;
    std::vector<Placed> placed;
    std::vector<Vec3> cosine, sphere; // directions of gather() and all_around(), in ray order
    double contact{};                 // hits nearer than this are the surface a ray starts on
};
class SurfaceLight
{
  public:
    using Color = std::array<double, 3>;
    static constexpr std::uint32_t none = 0xffffffffu;
    // Rays of 1 gather. The step between 1 ray more or less is 1/128 of the light, below what filtered pages show.
    static constexpr std::size_t directions = 128;
    // Cells of 1 world triangle: cell (i, j) covers the points with floor(dot(p, u) + u0) == i, the same for v and j.
    struct Grid
    {
        Vec3 u{}, v{};
        double u0{}, v0{};
        std::uint32_t first{none}, columns{}, rows{};
    };
    // A piece of surface with 1 light value.
    struct Cell
    {
        Vec3 point{}, normal{}; // point is lifted off the surface
        std::array<float, 3> albedo{}, direct{}; // direct: irradiance of lamps and sun; the solve finds the sky
    };
    struct Gathered
    {
        Color light{};       // irradiance; of all_around, the first 2 bands are in bands instead
        double nearness{};   // mean of 1 / distance over the rays
        bool inside{};       // most rays meet surfaces from behind: the point is in a solid
        std::array<std::array<double, 4>, 3> bands{}; // xyz and constant of the irradiance by normal
    };
    // Light of lamps and sun on a point of a placed model.
    using Direct = std::function<Color(Vec3 point, Vec3 normal, bool two_sided)>;
    // What 1 ray met first, as a tracer outside this class (a GPU) found it. A named triangle is checked with the test
    // of this class before it is used; unknown rays, and those whose check fails, are traced here.
    struct Met
    {
        enum : std::uint32_t
        {
            unknown,
            nothing,
            world,
            placed
        };
        std::uint32_t what{unknown}; // kind | placed model << 2
        std::uint32_t triangle{};    // of the world, or of the model
    };
    // What such a tracer knows of 1 ray of inside(): nothing, the nearest surface is met from the front or not at
    // all, it is met from behind.
    enum : std::uint8_t
    {
        side_unknown,
        side_front,
        side_behind
    };
    // The same for 1 direction of sky_shade(): nothing, the direction takes nothing from the sky vector, no solid of
    // the world lies that way (what the models hold back is still to be found), the same and the models hold all back.
    enum : std::uint8_t
    {
        shade_unknown,
        shade_none,
        shade_open,
        shade_full
    };

    // Shape only: open() and clear() work from here on.
    SurfaceLight(const CompileResult &scene, const ParallelOptions &workers);
    ~SurfaceLight();
    // True when any surface or model has a known colour, so there is something to send light on.
    bool has_color() const;
    bool has_models() const;
    // 1 ray of gather() or solve(): what closest() of it meets is what a Met names.
    struct SurfaceRay
    {
        Vec3 from, direction;
        std::uint32_t number{}, own{none}; // number: which of the directions it is; own: the placed model it skips
        bool cull{};
    };
    // A tracer of such rays outside this class (a GPU). trace fills met[i] for rays[i] where it can prove what the ray
    // meets and leaves the others unknown; false when it answered nothing, and it is not asked again in that run. It
    // is called from 1 thread at a time, not always the same one, with at most `rays` rays, what 1 call of it takes.
    struct Tracer
    {
        std::function<bool(std::span<const SurfaceRay> rays, std::span<Met> met)> trace;
        std::size_t rays{};
        explicit operator bool() const
        {
            return trace && rays >= directions;
        }
    };
    // Does `items` things of directions rays each with a tracer. A share of the things at a time has its rays listed
    // (list), sent to the tracer and is finished with what it found (finish). While the tracer is busy the workers
    // take things from the other end and do them without it (alone), so all of them work whatever the speed of the
    // tracer. Each thing is done once, by finish or by alone; without a tracer all are done alone.
    // The first share is 1 round of the workers. A share grows while that makes the tracer faster, up to what 1 call
    // takes and an eighth of the workers' memory budget for each of the 2 in memory. It never is more than the tracer
    // does in the time the workers need for the rest, as measured in this run, so they do not end up waiting for it.
    using ListRays = std::function<void(std::size_t item, std::span<SurfaceRay> rays)>;
    using UseRays = std::function<void(std::size_t item, std::span<const SurfaceRay> rays, std::span<const Met> met)>;
    using Alone = std::function<void(std::size_t item)>;
    struct Traced
    {
        std::size_t through{}, alone{}; // things finished with what the tracer found, things done without it
    };
    static Traced trace_shares(std::size_t items, const Tracer &tracer, const ParallelOptions &workers,
                               const ListRays &list, const UseRays &finish, const Alone &alone);
    // grids: 1 per world triangle. sky: linear sky colour. unit: the largest luxel edge of the bake.
    // smallest: the light step below which a change is not stored any more.
    // tracer: asked for the rays of the cells when memory keeps what they meet. The result does not depend on it.
    void solve(std::vector<Grid> grids, std::vector<Cell> cells, const Direct &direct, const Color &sky, double unit,
               double smallest, const ParallelOptions &workers, const Tracer &tracer = {});
    bool solved() const;
    std::size_t bounces() const, cells() const, model_cells() const;
    // The rays of gather() for a point, in its order: directions of them.
    void gather_rays(Vec3 point, Vec3 normal, std::span<SurfaceRay> rays) const;
    // gather() with what a tracer found for those rays, 1 Met per ray. The result does not depend on it.
    Gathered gather(Vec3 point, Vec3 normal, std::span<const Met> met) const;
    // Irradiance that surfaces send to a surface point.
    Gathered gather(Vec3 point, Vec3 normal) const;
    // The same for every direction a model there can face. The model itself is not in its own light.
    // met: 1 per direction of SurfaceShape::sphere, or none. The result does not depend on it.
    Gathered all_around(Vec3 point, std::uint32_t own_instance = none, std::span<const Met> met = {}) const;
    // all_around() and inside() of 1 point from 1 set of rays: both look the same ways, and the walk that finds what
    // sends light there passes the nearest surface of the world too.
    struct Around
    {
        Gathered light;  // all_around(); only when complete
        bool in_solid{}; // inside()
        bool complete{}; // false: the rays ended early, see around()
    };
    // stop_in_solid: end as soon as most rays have met the world from behind. No ray left can change that answer, so
    // nothing more is traced for a point whose light nobody will ask for.
    // met, known: as all_around() and inside() take them. The result does not depend on them.
    Around around(Vec3 point, std::uint32_t own_instance = none, bool stop_in_solid = false,
                  std::span<const Met> met = {}, std::span<const std::uint8_t> known = {}) const;
    // Share of the light from a direction outside the world's solids that placed models let through. width: of the ray.
    double open(Vec3 point, Vec3 direction, double distance, std::uint32_t own_instance = none,
                bool from_inside = false, LightRayWidth width = {}) const;
    // What placed models take from the sky vector of a point: 2 / directions times the sum of the sky directions that
    // no solid blocks, each by the share the models hold back. Without a normal the directions of all sides count.
    // width: edge of the piece of surface the point stands for.
    // known: 1 shade_ value per direction of sky, or none. The result does not depend on it.
    Vec3 sky_shade(Vec3 point, Vec3 normal, std::span<const Vec3> sky, std::uint32_t own_instance = none,
                   double width = 0, std::span<const std::uint8_t> known = {}) const;
    // Most directions meet the world's surfaces from behind.
    // known: 1 side_ value per direction of SurfaceShape::sphere, or none. The result does not depend on it.
    bool inside(Vec3 point, std::span<const std::uint8_t> known = {}) const;
    // No surface of the world between 2 points. For points that share gathered light: see-through ones count too, as the
    // light on their 2 sides differs.
    bool clear(Vec3 from, Vec3 to) const;
    std::uint32_t instance(ObjectId entity) const;
    // The shape the rays are traced against. It is the same before and after solve().
    SurfaceShape shape() const;
    // The copy of that shape a tracer outside this class works with (MapGpuSurfaceScene::shared). It stays with the
    // light, so the stages that trace against the same light share 1 copy.
    struct TracerScene
    {
        std::mutex lock;
        std::shared_ptr<MapGpuSurfaceScene> scene;
    };
    TracerScene &tracer_scene() const;
    // The floats the box tests of a ray work with: its origin and the reciprocal of its direction.
    struct RayFloats
    {
        std::array<float, 3> origin, inverse;
    };
    static RayFloats ray_floats(Vec3 origin, Vec3 direction);
    // Everything solve() left, as bytes. A light made from the same scene by the same build takes them back with
    // restore() and is then the solved light again, without solving (map_baked_cache.hpp keeps them with the bake).
    std::vector<std::uint8_t> kept() const;
    // False, with the light as it was, when the bytes are not the kept state of a light of this shape.
    bool restore(std::span<const std::uint8_t> bytes);

  private:
    struct State;
    // sides: whether in_solid is asked for.
    Around around(Vec3 point, std::uint32_t own_instance, bool stop_in_solid, std::span<const Met> met,
                  std::span<const std::uint8_t> known, bool sides) const;
    std::unique_ptr<State> state;
};
}

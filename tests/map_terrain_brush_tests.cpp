#include "formats/map_document.hpp"
#include <cmath>
#include <stdexcept>
namespace rsr::map
{
void test_map_terrain_brush()
{
    auto require = [](bool pass, const std::string &why) {
        if (!pass)
            throw std::runtime_error(why);
    };
    auto mesh = make_flat_terrain_grid(4, 4, 16, "terrain/authored");
    mesh.vertices[12].position.z = 128;
    TerrainSurface surface;
    std::string error;
    require(surface.reset(mesh, error), error);
    TerrainBrushOptions options;
    options.mode = TerrainBrushMode::Erode;
    options.center = {32, 32, 0};
    options.radius = 512;
    options.strength = 512;
    options.seconds = .1;
    options.talus_degrees = 0;
    TerrainEdit edit;
    require(surface.brush(options, edit, error), error);
    double sum = 0;
    for (std::size_t n = 0; n < mesh.vertices.size(); ++n)
    {
        const auto &changed = surface.mesh().vertices[n];
        sum += changed.position.z;
        require(changed.position.x == mesh.vertices[n].position.x &&
                    changed.position.y == mesh.vertices[n].position.y && changed.uv == mesh.vertices[n].uv,
                "Erosion changed XY or UVs");
    }
    require(std::abs(sum - 128) < 1e-8 && surface.mesh().vertices[12].position.z < 128 && !edit.vertices.empty(),
            "Erosion did not conserve height and reduce the unstable peak");
    require(validate_terrain(surface.mesh(), error), error);
    Editor editor;
    auto id = editor.add_terrain(make_flat_terrain_grid(4, 4, 16, "terrain/authored"), error);
    require(id != 0, error.c_str());
    editor.begin_transaction();
    options.mode = TerrainBrushMode::RaiseLower;
    options.center = {32, 32, 0};
    options.radius = 64;
    options.strength = 64;
    require(editor.terrain_brush(id, options, error), error);
    require(editor.terrain_brush(id, options, error), error);
    editor.end_transaction();
    require(editor.document().terrains[0].vertices[12].position.z > 6.4, "Continuous brush did not accumulate height");
    require(editor.undo(), "Brush stroke was not undoable");
    for (const auto &v : editor.document().terrains[0].vertices)
        require(v.position.z == 0, "One undo did not restore the whole brush stroke");
    require(editor.redo(), "Brush stroke was not redoable");
    // A top-down footprint remains usable on high, steep terrain. The existing
    // sphere retains its original depth-dependent selection for API callers.
    auto steep = make_flat_terrain_grid(64, 64, 16, "terrain/authored");
    for (auto &v : steep.vertices)
        v.position.z = 1000 + 4 * v.position.x;
    TerrainSurface spherical, projected;
    require(spherical.reset(steep, error, 32), error);
    require(projected.reset(steep, error, 32), error);
    TerrainBrushOptions raised;
    raised.center = {512, 512, 0};
    raised.radius = 48;
    raised.strength = 64;
    raised.seconds = .1;
    require(!raised.projected_xy && !raised.preserve_boundary, "Terrain brush API defaults changed");
    require(spherical.brush(raised, edit, error) && edit.vertices.empty(),
            "Spherical footprint unexpectedly reached distant height");
    raised.projected_xy = true;
    require(projected.brush(raised, edit, error), error);
    const auto middle = 32 * 65 + 32;
    require(projected.mesh().vertices[middle].position.z > steep.vertices[middle].position.z,
            "Projected brush missed a high vertex directly under its XY center");
    require(edit.work.tested_vertices < steep.vertices.size() / 4 &&
                edit.work.candidate_chunks < projected.chunks().size() / 4,
            "Projected brush scanned the whole mesh instead of pruning XY bounds");
    for (const auto &change : edit.vertices)
    {
        const double dx = change.before.x - raised.center.x, dy = change.before.y - raised.center.y;
        require(dx * dx + dy * dy < raised.radius * raised.radius && change.before.x == change.after.x &&
                    change.before.y == change.after.y,
                "Projected brush escaped its circular footprint or moved XY");
    }
    // Keep the open tile rim fixed while changing its interior, including modes
    // that consult neighbouring heights. The cache must survive position edits.
    auto tile = make_flat_terrain_grid(4, 4, 16, "terrain/authored");
    TerrainSurface rim;
    require(rim.reset(tile, error), error);
    raised.center = {32, 32, 0};
    raised.radius = 512;
    raised.preserve_boundary = true;
    require(rim.brush(raised, edit, error) && edit.vertices.size() == 9,
            "Open-rim protection did not restrict edits to the nine interior vertices");
    raised.mode = TerrainBrushMode::Smooth;
    require(rim.brush(raised, edit, error), error);
    raised.mode = TerrainBrushMode::Erode;
    raised.talus_degrees = 0;
    require(rim.brush(raised, edit, error), error);
    raised.mode = TerrainBrushMode::Flatten;
    raised.target_height = 32;
    require(rim.brush(raised, edit, error), error);
    require(edit.work.adjacency_references == 0, "Flatten rebuilt smoothing/erosion neighbours");
    for (std::size_t n = 0; n < tile.vertices.size(); ++n)
    {
        const auto &p = tile.vertices[n].position;
        if (p.x == 0 || p.y == 0 || p.x == 64 || p.y == 64)
            require(rim.mesh().vertices[n].position.z == p.z, "Terrain brush moved a protected open boundary");
    }
    // Coincident coordinates across two independently indexed tiles stay two
    // separate rims. Boundary protection must not silently weld their seam.
    auto paired = make_flat_terrain_grid(2, 2, 16, "terrain/authored"), second = paired;
    const auto first_vertices = static_cast<std::uint32_t>(paired.vertices.size());
    for (auto v : second.vertices)
    {
        v.position.x += 32;
        paired.vertices.push_back(v);
    }
    for (auto t : second.triangles)
    {
        for (auto &index : t.indices)
            index += first_vertices;
        paired.triangles.push_back(t);
    }
    TerrainSurface seams;
    require(seams.reset(paired, error), error);
    raised.mode = TerrainBrushMode::RaiseLower;
    raised.center = {32, 16, 0};
    raised.radius = 128;
    require(seams.brush(raised, edit, error) && edit.vertices.size() == 2,
            "Separate indexed tiles were welded or lost their protected seam");
    for (std::size_t n = 0; n < paired.vertices.size(); ++n)
        if (paired.vertices[n].position.x == 32)
            require(seams.mesh().vertices[n].position.z == 0, "Coincident open-tile seam moved");
    // Work counters check the expensive path is actually measured in Smooth and
    // absent in Flatten, rather than relying on machine-dependent wall timing.
    raised.preserve_boundary = false;
    raised.mode = TerrainBrushMode::Smooth;
    raised.center = {512, 512, 0};
    raised.radius = 128;
    require(projected.brush(raised, edit, error) && edit.work.adjacency_references > 0,
            "Smooth adjacency work was not recorded");
    raised.mode = TerrainBrushMode::Flatten;
    raised.target_height = 2048;
    require(projected.brush(raised, edit, error) && !edit.vertices.empty() && edit.work.adjacency_references == 0,
            "Flatten did not skip adjacency construction on a steep indexed tile");

    // World-anchored seeded noise is deterministic, independent of footprint
    // center, and additive in elapsed time rather than frame/stamp count.
    auto flat = make_flat_terrain_grid(16, 16, 16, "terrain/noise");
    TerrainSurface noise_a, noise_b, noise_other, noise_split, noise_inverse;
    for (auto *surface : {&noise_a, &noise_b, &noise_other, &noise_split, &noise_inverse})
        require(surface->reset(flat, error), error);
    TerrainBrushOptions noise;
    noise.mode = TerrainBrushMode::Noise;
    noise.center = {128, 128, 0};
    noise.radius = 512;
    noise.strength = 120;
    noise.seconds = .1;
    noise.projected_xy = true;
    noise.falloff = TerrainFalloff::Constant;
    noise.noise_seed = 12345;
    noise.noise_scale = 64;
    require(noise_a.brush(noise, edit, error) && !edit.vertices.empty() && edit.work.adjacency_references == 0,
            "Noise failed or unnecessarily built adjacency");
    noise.center = {127, 126, 0};
    require(noise_b.brush(noise, edit, error), error);
    ++noise.noise_seed;
    require(noise_other.brush(noise, edit, error), error);
    --noise.noise_seed;
    noise.seconds = .05;
    require(noise_split.brush(noise, edit, error) && noise_split.brush(noise, edit, error), error);
    noise.seconds = .1;
    noise.inverse = true;
    require(noise_inverse.brush(noise, edit, error), error);
    bool changed_seed = false;
    for (std::size_t n = 0; n < flat.vertices.size(); ++n)
    {
        const auto &a = noise_a.mesh().vertices[n];
        require(a.position.z == noise_b.mesh().vertices[n].position.z, "Noise pattern changed with its brush center");
        require(std::abs(a.position.z - noise_split.mesh().vertices[n].position.z) < 1e-12,
                "Noise strength multiplied with stamp count");
        require(std::abs(a.position.z + noise_inverse.mesh().vertices[n].position.z) < 1e-12,
                "Inverse noise did not invert the same seeded field");
        changed_seed |= a.position.z != noise_other.mesh().vertices[n].position.z;
        require(a.position.x == flat.vertices[n].position.x && a.position.y == flat.vertices[n].position.y &&
                    a.uv == flat.vertices[n].uv,
                "Noise changed XY topology or UVs");
    }
    require(changed_seed && noise_a.mesh().triangles.size() == flat.triangles.size(),
            "Noise seed had no effect or changed topology");

    // Terracing converges to height bands without overshoot and preserves the
    // same fixed topology, UVs and optional protected open boundary.
    auto terraced = make_flat_terrain_grid(4, 4, 16, "terrain/terrace");
    for (auto &vertex : terraced.vertices)
        vertex.position.z = 13 + vertex.position.x * .25 + vertex.position.y * .125;
    TerrainSurface terrace;
    require(terrace.reset(terraced, error), error);
    TerrainBrushOptions bands;
    bands.mode = TerrainBrushMode::Terrace;
    bands.center = {32, 32, 0};
    bands.radius = 512;
    bands.strength = 4096;
    bands.seconds = .1;
    bands.projected_xy = true;
    bands.falloff = TerrainFalloff::Constant;
    bands.terrace_step = 16;
    bands.terrace_offset = 3;
    bands.preserve_boundary = true;
    require(terrace.brush(bands, edit, error) && !edit.vertices.empty() && edit.work.adjacency_references == 0,
            "Terrace failed or rebuilt irrelevant adjacency");
    for (std::size_t n = 0; n < terraced.vertices.size(); ++n)
    {
        const auto before = terraced.vertices[n].position, after = terrace.mesh().vertices[n].position;
        const double target = 3 + std::round((before.z - 3) / 16) * 16;
        if (before.x == 0 || before.y == 0 || before.x == 64 || before.y == 64)
            require(after.z == before.z, "Terrace moved a protected open boundary");
        else
            require(std::abs(after.z - target) <= std::abs(before.z - target) &&
                        after.z >= std::min(before.z, target) && after.z <= std::max(before.z, target),
                    "Terrace diverged from its selected height band");
        require(after.x == before.x && after.y == before.y && terrace.mesh().vertices[n].uv == terraced.vertices[n].uv,
                "Terrace changed XY or UVs");
    }
    // Curves affect a shared footprint while preserving strength at its center.
    double curve_heights[5]{};
    for (int curve = 0; curve < 5; ++curve)
    {
        TerrainSurface fall;
        require(fall.reset(tile, error), error);
        TerrainBrushOptions choice;
        choice.center = {32, 32, 0};
        choice.radius = 32;
        choice.strength = 10;
        choice.seconds = .1;
        choice.projected_xy = true;
        choice.hardness = 0;
        choice.falloff = static_cast<TerrainFalloff>(curve);
        require(fall.brush(choice, edit, error), error);
        curve_heights[curve] = fall.mesh().vertices[13].position.z;
        require(std::abs(fall.mesh().vertices[12].position.z - 1) < 1e-12, "Falloff changed center strength");
    }
    require(std::abs(curve_heights[0] - .5) < 1e-12 && std::abs(curve_heights[1] - .5) < 1e-12 &&
                std::abs(curve_heights[2] - .25) < 1e-12 && curve_heights[3] > .7 && curve_heights[3] < .71 &&
                curve_heights[4] == 1,
            "Selectable terrain falloff curves produced incorrect weights");
    TerrainSurface guards;
    require(guards.reset(tile, error), error);
    TerrainBrushOptions invalid;
    invalid.mode = TerrainBrushMode::Noise;
    invalid.noise_octaves = terrain_noise_max_octaves(invalid.noise_scale) + 1;
    require(!guards.brush(invalid, edit, error) && !error.empty(), "Noise accepted unbounded octave count");
    invalid.noise_octaves = 3;
    invalid.mode = TerrainBrushMode::Terrace;
    invalid.terrace_step = 0;
    require(!guards.brush(invalid, edit, error) && !error.empty(), "Terrace accepted zero step");
    invalid.terrace_step = 16;
    invalid.falloff = static_cast<TerrainFalloff>(99);
    require(!guards.brush(invalid, edit, error) && !error.empty(), "Brush accepted an invalid falloff");
    std::atomic_bool cancelled{true};
    invalid.falloff = TerrainFalloff::Smooth;
    invalid.cancel = &cancelled;
    require(!guards.brush(invalid, edit, error) && error.find("cancelled") != std::string::npos,
            "Cancelled terrain operation was accepted");
    for (const auto &vertex : guards.mesh().vertices)
        require(vertex.position.z == 0, "Rejected brush settings/cancellation modified terrain");
    // Build up pushes along the surface normal: a flat tile rises, inverse carves.
    {
        auto flat = make_flat_terrain_grid(4, 4, 16, "terrain/authored");
        TerrainSurface grow;
        require(grow.reset(flat, error), error);
        TerrainBrushOptions up;
        up.mode = TerrainBrushMode::Build;
        up.center = {32, 32, 0};
        up.radius = 24;
        up.projected_xy = true; // ignored by Build
        require(grow.brush(up, edit, error) && !edit.vertices.empty(), "Build up changed nothing: " + error);
        for (const auto &c : edit.vertices)
            require(c.after.z > c.before.z && c.after.x == c.before.x && c.after.y == c.before.y,
                    "Build up did not move flat ground straight out");
    }
    // Thicken: closed solid with walls; brushing it keeps coincident rim points together.
    {
        auto thin = make_flat_terrain_grid(2, 2, 16, "terrain/authored");
        TerrainMesh solid;
        TerrainThickenStats stats;
        require(thicken_terrain(thin, 8, solid, stats, error), "Thicken refused: " + error);
        require(stats.boundary_edges == 8 && !stats.folded_triangles, "Thicken found the wrong open edges");
        require(solid.triangles.size() == thin.triangles.size() * 2 + 16, "Thicken built the wrong wall count");
        require(validate_terrain(solid, error), error);
        TerrainSurface slab;
        require(slab.reset(solid, error), error);
        for (auto mode : {TerrainBrushMode::Build, TerrainBrushMode::Smooth, TerrainBrushMode::RaiseLower})
        {
            TerrainBrushOptions o;
            o.mode = mode;
            o.center = {16, 0, 0};
            o.radius = 40;
            require(slab.brush(o, edit, error), error);
        }
        for (std::size_t a = 0; a < solid.vertices.size(); ++a)
            for (std::size_t b = a + 1; b < solid.vertices.size(); ++b)
            {
                const auto &p = solid.vertices[a].position, &q = solid.vertices[b].position;
                if (p.x == q.x && p.y == q.y && p.z == q.z)
                {
                    const auto &m = slab.mesh().vertices[a].position, &n = slab.mesh().vertices[b].position;
                    require(m.x == n.x && m.y == n.y && m.z == n.z, "Brushing a thickened rim opened a crack");
                }
            }
    }
}
}

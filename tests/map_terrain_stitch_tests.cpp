// Original regression coverage for atomic indexed tile seam reconciliation.
#include "modules/ReBuild/map_terrain_stitch.hpp"
#include "formats/map_project_io.hpp"
#include <cmath>
#include <limits>
#include <numeric>
#include <stdexcept>

namespace rsr::map
{
namespace
{
void require(bool ok, const char *why)
{
    if (!ok)
        throw std::runtime_error(why);
}
void require(bool passed, const std::string &text)
{
    if (!passed)
        require(false, text.c_str());
}
bool point(TerrainPoint a, TerrainPoint b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}
std::string snapshot(const Editor &e)
{
    std::string text, error;
    require(serialize_project(e.document(), text, error), error);
    return text;
}
TerrainMesh shifted(unsigned cells, double spacing, double x, double y = 0, double z = 0)
{
    auto tile = make_flat_terrain_grid(cells, cells, spacing, "terrain/second");
    for (auto &v : tile.vertices)
    {
        v.position.x += x;
        v.position.y += y;
        v.position.z += z;
        v.uv[0] += 8;
    }
    return tile;
}
void pair(Editor &e, TerrainMesh a, TerrainMesh b)
{
    std::string error;
    const auto first = e.add_terrain(std::move(a), error);
    require(first != 0, error.c_str());
    const auto second = e.add_terrain(std::move(b), error);
    require(second != 0, error.c_str());
    require(e.load_document(e.document(), error), error);
    e.select(first);
    e.select(second, true);
}
void refused(Editor &e, TerrainStitchOptions options, const char *match = nullptr)
{
    const auto text = snapshot(e);
    const auto revision = e.revision();
    const auto history = e.history_bytes();
    TerrainStitchStats stats{71, 72, 73, 74};
    std::string error;
    require(!stitch_selected_terrain(e, options, stats, error) && !error.empty(),
            "Unsafe stitch was accepted or omitted explanation");
    require(!match || error.find(match) != std::string::npos, error);
    require(snapshot(e) == text && e.revision() == revision && e.history_bytes() == history && !e.can_undo(),
            "Refused stitch changed the editor or undo history");
    require(stats.matched_vertices == 71 && stats.matched_edges == 72 && stats.moved_vertices == 73 &&
                stats.work_units == 74,
            "Refused stitch changed caller statistics");
}
void attributes(const TerrainMesh &old, const TerrainMesh &next)
{
    require(old.id == next.id && old.kind == next.kind && old.materials == next.materials &&
                old.vertices.size() == next.vertices.size() && old.triangles.size() == next.triangles.size(),
            "Stitch changed mesh identity or topology");
    for (std::size_t i = 0; i < old.vertices.size(); ++i)
        require(old.vertices[i].uv == next.vertices[i].uv && old.vertices[i].color == next.vertices[i].color,
                "Stitch welded or rewrote a UV/color seam");
    for (std::size_t i = 0; i < old.triangles.size(); ++i)
        require(old.triangles[i].indices == next.triangles[i].indices &&
                    old.triangles[i].material == next.triangles[i].material &&
                    old.triangles[i].gameplay_contents == next.triangles[i].gameplay_contents,
                "Stitch changed triangle indexing, materials or gameplay contents");
}
}
void test_map_terrain_stitch()
{
    TerrainStitchOptions options;
    options.tolerance = .1;
    std::string error;
    TerrainStitchStats stats;
    Editor editor;
    auto first = make_flat_terrain_grid(2, 2, 16, "terrain/first");
    first.vertices[0].normal = {1, 0, 0};
    first.materials.push_back("terrain/alternate");
    first.triangles[0].material = 1;
    pair(editor, first, shifted(2, 16, 32.05, 0, .04));
    const auto source = editor.document();
    const auto before = snapshot(editor);
    const auto revision = editor.revision();
    require(stitch_selected_terrain(editor, options, stats, error), error);
    require(stats.matched_vertices == 3 && stats.matched_edges == 2 && stats.moved_vertices == 6 &&
                stats.work_units > 0,
            "Stitch reported incorrect seam work");
    require(editor.revision() != revision && editor.can_undo(), "Stitch did not publish an undoable edit");
    for (std::size_t t = 0; t < 2; ++t)
        attributes(source.terrains[t], editor.document().terrains[t]);
    const auto &a = editor.document().terrains[0];
    const auto &b = editor.document().terrains[1];
    for (unsigned row = 0; row < 3; ++row)
    {
        const auto p = a.vertices[row * 3 + 2].position, q = b.vertices[row * 3].position;
        require(point(p, q) && p.x == std::midpoint(32., 32.05) && p.z == .02,
                "Seam endpoints did not reconcile to the same stable midpoint");
    }
    require(point(a.vertices[0].normal, {1, 0, 0}), "Stitch changed a normal outside the affected one-ring");
    const auto joined = snapshot(editor);
    require(editor.undo() && snapshot(editor) == before && !editor.can_undo(),
            "Stitch did not undo both tiles as one edit");
    require(editor.redo() && snapshot(editor) == joined, "Stitch redo lost geometry or attributes");
    // Selection order cannot change ownership, output positions or winding.
    Editor reversed;
    pair(reversed, first, shifted(2, 16, 32.05, 0, .04));
    const auto ids = reversed.selection();
    reversed.select(ids[1]);
    reversed.select(ids[0], true);
    require(stitch_selected_terrain(reversed, options, stats, error) && snapshot(reversed) == joined,
            "Stitch depends on selection order");
    // A fully aligned edge chain is a true no-op, with no history entry.
    Editor aligned;
    pair(aligned, make_flat_terrain_grid(2, 2, 16), shifted(2, 16, 32));
    const auto aligned_before = snapshot(aligned);
    stats = {71, 72, 73, 74};
    require(!stitch_selected_terrain(aligned, options, stats, error) && error.empty() &&
                snapshot(aligned) == aligned_before && !aligned.can_undo() && stats.matched_vertices == 71,
            "Aligned seam created a spurious edit");
    Editor density;
    pair(density, make_flat_terrain_grid(2, 2, 16), shifted(4, 8, 32.05));
    refused(density, options, "sampling");
    // Explicit mixed-density reconciliation splits coarse rim triangles only.
    // The fine tile contains an interior hole and independent UV/material data.
    auto coarse = make_flat_terrain_grid(2, 2, 16, "terrain/coarse");
    for (auto &t : coarse.triangles)
        t.gameplay_contents = GameplayContents::NoGrapple;
    coarse.vertices[1].color = {0, 0, 254, 1};
    coarse.vertices[2].color = {1, 255, 1, 0};
    coarse.vertices[5].color = {0, 0, 0, 0};
    auto fine = shifted(4, 8, 32.05, 0, .04);
    for (auto &v : fine.vertices)
        v.color = {7, 27, 83, 159};
    for (auto &t : fine.triangles)
        t.gameplay_contents = GameplayContents::NoClimb;
    fine.triangles.erase(fine.triangles.begin() + 10, fine.triangles.begin() + 12);
    Editor mixed;
    pair(mixed, coarse, fine);
    const auto mixed_source = mixed.document();
    const auto mixed_before = snapshot(mixed);
    auto density_options = options;
    density_options.resample_boundaries = true;
    require(stitch_selected_terrain(mixed, density_options, stats, error), error);
    require(stats.inserted_vertices == 4 && stats.added_triangles == 6 && stats.matched_vertices == 5 &&
                stats.matched_edges == 4,
            "Mixed-density stitch reported the wrong local subdivision");
    const auto &coarse_next = mixed.document().terrains[0];
    const auto &fine_next = mixed.document().terrains[1];
    attributes(mixed_source.terrains[1], fine_next);
    require(coarse_next.id == mixed_source.terrains[0].id && coarse_next.materials == coarse.materials &&
                coarse_next.vertices.size() == 13 && coarse_next.triangles.size() == 14,
            "Mixed-density stitch changed unrelated identity or topology");
    for (std::size_t i = 0; i < coarse.vertices.size(); ++i)
        require(coarse_next.vertices[i].uv == coarse.vertices[i].uv &&
                    coarse_next.vertices[i].color == coarse.vertices[i].color,
                "Mixed-density stitch rewrote an existing UV or RGBA sample");
    // The first split parent is (1,2,5). Its RGB and alpha must be averaged once,
    // not through an already rounded midpoint: channel samples (0,1,0) ->0.
    bool centroid_found = false;
    for (std::size_t i = coarse.vertices.size(); i < coarse_next.vertices.size(); ++i)
    {
        const auto &v = coarse_next.vertices[i];
        if (std::abs(v.position.x - 80. / 3) < 1e-10 && std::abs(v.position.y - 16. / 3) < 1e-10)
        {
            require(v.color == std::array<std::uint8_t, 4>{0, 85, 85, 0},
                    "Terrain centroid double-quantized RGB/alpha interpolation");
            centroid_found = true;
        }
    }
    require(centroid_found, "Mixed-density stitch omitted the expected interior color sample");
    bool edge_color_found = false;
    for (std::size_t i = coarse.vertices.size(); i < coarse_next.vertices.size(); ++i)
    {
        const auto &v = coarse_next.vertices[i];
        if (std::abs(v.position.x - 32.025) < 1e-10 && v.position.y == 8)
        {
            require(v.color == std::array<std::uint8_t, 4>{1, 128, 1, 0},
                    "Terrain edge sample lost exact local RGBA interpolation");
            edge_color_found = true;
        }
    }
    require(edge_color_found, "Mixed-density stitch omitted the expected edge color sample");
    for (const auto &t : coarse_next.triangles)
        require(t.material == 0 && t.gameplay_contents == GameplayContents::NoGrapple,
                "Subdivided terrain lost parent material or gameplay flags");
    std::size_t rim_count = 0;
    for (const auto &v : coarse_next.vertices)
        if (std::abs(v.position.x - 32.025) < 1e-10)
        {
            ++rim_count;
            require(v.uv[0] == 1 && v.uv[1] == v.position.y / 32.,
                    "New coarse rim UV was copied from the other tile instead of interpolated locally");
            bool found = false;
            for (const auto &f : fine_next.vertices)
                found |= point(v.position, f.position);
            require(found, "Resampled rim retained a geometric T-junction");
        }
    require(rim_count == 5, "Mixed-density stitch did not retain every fine seam sample");
    const auto mixed_after = snapshot(mixed);
    require(mixed.undo() && snapshot(mixed) == mixed_before && !mixed.can_undo(),
            "Mixed-density stitch did not undo both density and positions as one edit");
    require(mixed.redo() && snapshot(mixed) == mixed_after, "Mixed-density redo lost metadata or topology");
    // Undo/redo intentionally clears editor selection. Reselect the restored
    // tiles before testing idempotence; an empty selection is a valid refusal.
    mixed.select(mixed_source.terrains[0].id);
    mixed.select(mixed_source.terrains[1].id, true);
    const auto repeated_revision = mixed.revision(), repeated_history = mixed.history_bytes();
    stats = {71, 72, 73, 74};
    require(!stitch_selected_terrain(mixed, density_options, stats, error),
            "Second mixed-density stitch created another edit");
    require(error.empty(), error);
    require(snapshot(mixed) == mixed_after && mixed.revision() == repeated_revision &&
                mixed.history_bytes() == repeated_history && stats.matched_vertices == 71,
            "Idempotent mixed-density stitch modified source, history or caller statistics");
    Editor mixed_reverse;
    pair(mixed_reverse, coarse, fine);
    const auto reverse_ids = mixed_reverse.selection();
    mixed_reverse.select(reverse_ids[1]);
    mixed_reverse.select(reverse_ids[0], true);
    require(stitch_selected_terrain(mixed_reverse, density_options, stats, error) &&
                snapshot(mixed_reverse) == mixed_after,
            "Mixed-density stitch depends on selection order");
    // Exact positions still require topology repair: publish it even when no
    // position changes, then refuse ambiguous duplicate samples transactionally.
    Editor exact_density;
    pair(exact_density, make_flat_terrain_grid(2, 2, 16), shifted(4, 8, 32));
    require(stitch_selected_terrain(exact_density, density_options, stats, error) && stats.moved_vertices == 0 &&
                stats.inserted_vertices == 4,
            "Aligned mixed-density seam skipped required topology repair");
    Editor corner;
    pair(corner, make_flat_terrain_grid(2, 2, 16), shifted(2, 16, 32.05, 32.05));
    refused(corner, options);
    // Independent coincident index islands must never be welded across UV seams.
    auto islands = shifted(2, 16, 32.05);
    const auto vertices = islands.vertices;
    const auto triangles = islands.triangles;
    islands.vertices.insert(islands.vertices.end(), vertices.begin(), vertices.end());
    for (auto triangle : triangles)
    {
        for (auto &i : triangle.indices)
            i += static_cast<unsigned>(vertices.size());
        islands.triangles.push_back(triangle);
    }
    for (std::size_t i = vertices.size(); i < islands.vertices.size(); ++i)
        islands.vertices[i].uv[1] += 17;
    Editor ambiguous;
    pair(ambiguous, make_flat_terrain_grid(2, 2, 16), islands);
    refused(ambiguous, options, "Ambiguous");
    auto fine_islands = shifted(4, 8, 32.05);
    const auto fine_vertices = fine_islands.vertices;
    const auto fine_triangles = fine_islands.triangles;
    fine_islands.vertices.insert(fine_islands.vertices.end(), fine_vertices.begin(), fine_vertices.end());
    for (auto t : fine_triangles)
    {
        for (auto &i : t.indices)
            i += static_cast<unsigned>(fine_vertices.size());
        fine_islands.triangles.push_back(t);
    }
    Editor duplicate_density;
    pair(duplicate_density, make_flat_terrain_grid(2, 2, 16), fine_islands);
    refused(duplicate_density, density_options, "Ambiguous");
    Editor density_guards;
    pair(density_guards, make_flat_terrain_grid(2, 2, 16), shifted(4, 8, 32.05));
    auto density_limited = density_options;
    density_limited.work_budget = 20;
    refused(density_guards, density_limited, "work budget");
    std::atomic_bool density_cancel{true};
    density_limited = density_options;
    density_limited.cancel = &density_cancel;
    refused(density_guards, density_limited, "cancelled");
    // First tile remains valid, but the second tile would flip narrow interior
    // triangles. Neither tile nor undo state may change when that check fails.
    auto narrow = shifted(4, 16, 63.95);
    for (unsigned y = 1; y < 4; ++y)
        narrow.vertices[y * 5 + 1].position.x = 63.96;
    Editor rollback;
    pair(rollback, make_flat_terrain_grid(4, 4, 16), narrow);
    refused(rollback, options, "invert");
    auto large_first = make_flat_terrain_grid(4, 4, 16);
    for (auto &v : large_first.vertices)
        v.position.x += 8388545.;
    auto precise = shifted(4, 16, 8388607.5);
    for (unsigned y = 1; y < 4; ++y)
        precise.vertices[y * 5 + 1].position.x = 8388608.4;
    Editor native;
    pair(native, large_first, precise);
    auto wide = options;
    wide.tolerance = 2;
    refused(native, wide, "float precision");
    Editor guards;
    pair(guards, make_flat_terrain_grid(2, 2, 16), shifted(2, 16, 32.05));
    auto invalid = options;
    invalid.work_budget = 1;
    refused(guards, invalid, "work budget");
    invalid = options;
    invalid.tolerance = std::numeric_limits<double>::quiet_NaN();
    refused(guards, invalid);
    invalid = options;
    invalid.tolerance = 0;
    refused(guards, invalid);
    invalid = options;
    invalid.memory_budget = 1024u * 1024u - 1u;
    refused(guards, invalid);
    invalid = options;
    invalid.work_budget = 0;
    refused(guards, invalid);
    std::atomic_bool cancelled{true};
    invalid = options;
    invalid.cancel = &cancelled;
    refused(guards, invalid, "cancelled");
    Editor memory;
    pair(memory, make_flat_terrain_grid(64, 64, 16), shifted(64, 16, 1024.05));
    invalid = options;
    invalid.memory_budget = 1024u * 1024u;
    refused(memory, invalid, "memory budget");
    Editor decal;
    auto decal_tile = shifted(2, 16, 32.05);
    decal_tile.kind = TerrainMeshKind::Decal;
    pair(decal, make_flat_terrain_grid(2, 2, 16), decal_tile);
    refused(decal, options, "Surface");
    guards.clear_selection();
    refused(guards, options, "exactly two");
}
}

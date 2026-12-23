// Original pure-math regression checks; no renderer, document or game required.
#include "modules/ReBuild/map_move_snap.hpp"
#include "formats/map_project_io.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <vector>

namespace rsr::map
{
namespace
{
void need(bool pass, const char *why)
{
    if (!pass)
        throw std::runtime_error(why);
}
void need(bool passed, const std::string &text)
{
    if (!passed)
        need(false, text.c_str());
}
bool near(Vec3 a, Vec3 b, double epsilon = 1e-9)
{
    return length(a - b) <= epsilon;
}
void refused(const MoveSnapBounds &selected, Vec3 desired, std::span<const MoveSnapBounds> targets,
             const MoveSnapOptions &options)
{
    Vec3 result{91, 92, 93};
    std::string error;
    need(!solve_move_snap(selected, desired, targets, options, result, error) && !error.empty(),
         "Unsafe snap accepted or explanation missing");
    need(near(result, {91, 92, 93}), "Refused move snap changed output");
}
}
void test_map_move_snap()
{
    std::string error;
    Vec3 result{};
    MoveSnapBounds box{0, {3, 5, 7}, {13, 15, 17}};
    MoveSnapOptions o;
    o.objects = false;
    need(solve_move_snap(box, {2, 3, 4}, {}, o, result, error) && near(result, {-3, 11, 9}) && error.empty(),
         "Grid move did not snap aggregate minimum");
    o.axes = {true, false, true};
    need(solve_move_snap(box, {2, 3, 4}, {}, o, result, error) && near(result, {-3, 3, 9}),
         "Grid changed a frozen axis");
    o.axes = {false, false, false};
    need(solve_move_snap(box, {2, 3, 4}, {}, o, result, error) && near(result, {2, 3, 4}),
         "Frozen grid solve changed desired delta");
    box = {0, {0, 0, 0}, {10, 10, 10}};
    o = {};
    o.grid = false;
    std::vector<MoveSnapBounds> targets{{2, {30, 0, 0}, {40, 10, 10}}};
    need(solve_move_snap(box, {12, 0, 0}, targets, o, result, error) && near(result, {20, 0, 0}),
         "Object edge snap failed at exact tolerance");
    targets[0] = {2, {20, -5, -5}, {30, 15, 15}};
    need(solve_move_snap(box, {14, 0, 0}, targets, o, result, error) && near(result, {15, 0, 0}),
         "Object snap did not select closest center/min anchor");
    o.axes = {false, true, true};
    need(solve_move_snap(box, {14, 0, 0}, targets, o, result, error) && result.x == 14,
         "Object snapping changed a frozen axis");
    o.axes = {true, true, true};
    targets[0] = {2, {30, 18, 0}, {40, 28, 10}};
    need(solve_move_snap(box, {12, 0, 0}, targets, o, result, error) && result.x == 20,
         "Tolerance-expanded edge overlap excluded exact boundary");
    targets[0].minimum.y = 18.0001;
    need(solve_move_snap(box, {12, 0, 0}, targets, o, result, error) && result.x == 12,
         "Nonoverlapping target snapped across an edge");
    targets[0] = {2, {30, 100, 100}, {40, 110, 110}};
    need(solve_move_snap(box, {12, 0, 0}, targets, o, result, error) && near(result, {12, 0, 0}),
         "Remote target attracted move without other-axis overlap");
    MoveSnapBounds point{7, {0, 0, 0}, {0, 0, 0}};
    targets = {{2, {-1, 0, 0}, {-1, 0, 0}}, {1, {1, 0, 0}, {1, 0, 0}}};
    o.tolerance = 1;
    need(solve_move_snap(point, {}, targets, o, result, error) && result.x == 1,
         "Snap tie did not use stable target ID");
    std::reverse(targets.begin(), targets.end());
    Vec3 reverse{};
    need(solve_move_snap(point, {}, targets, o, reverse, error) && near(result, reverse),
         "Snap depended on target traversal order");
    targets[0].id = targets[1].id = 1;
    need(solve_move_snap(point, {}, targets, o, result, error) && result.x == -1,
         "Duplicate-ID signed tie was not deterministic");
    std::reverse(targets.begin(), targets.end());
    need(solve_move_snap(point, {}, targets, o, reverse, error) && near(result, reverse),
         "Duplicate-ID tie depended on traversal order");
    targets = {{7, {1, 0, 0}, {1, 0, 0}}};
    need(solve_move_snap(point, {}, targets, o, result, error) && near(result, {}), "Selection snapped to itself");
    // Grid is applied first; object contact can intentionally override the grid.
    o = {};
    o.axes = {true, false, false};
    targets = {{2, {34, 0, 0}, {44, 10, 10}}};
    need(solve_move_snap(box, {19, 0, 0}, targets, o, result, error) && result.x == 24,
         "Object correction did not follow grid candidate");
    o = {};
    o.objects = false;
    MoveSnapBounds negative{0, {-3, -5, -7}, {7, 5, 3}};
    need(solve_move_snap(negative, {-5, -3, -1}, {}, o, result, error) && near(result, {-13, -11, -9}),
         "Negative halfway grid rounding changed policy");
    o.grid = false;
    need(solve_move_snap(box, {1.25, 2.5, 3.75}, {}, o, result, error) && near(result, {1.25, 2.5, 3.75}),
         "Disabled snaps changed free move");
    auto bad = box;
    bad.minimum.x = std::numeric_limits<double>::quiet_NaN();
    refused(bad, {}, targets, o);
    bad = box;
    bad.maximum.y = -1;
    refused(bad, {}, targets, o);
    o.grid_size = 0;
    refused(box, {}, targets, o);
    o = {};
    o.work_budget = 1;
    refused(box, {}, targets, o);
    o = {};
    targets = {{0, {0, 0, 0}, {1, 1, 1}}};
    refused(box, {}, targets, o);
    targets[0].id = 1;
    targets[0].maximum.x = std::numeric_limits<double>::infinity();
    refused(box, {}, targets, o);
    std::vector<MoveSnapBounds> too_many(65537, {1, {0, 0, 0}, {1, 1, 1}});
    o.grid = false;
    o.objects = true;
    need(solve_move_snap(box, {}, too_many, o, result, error) && near(result, {}),
         "Maximum admitted target count failed bounded solve");
    o.work_budget = 100;
    refused(box, {}, too_many, o);
    MoveSnapBounds edge{0, {9999990, 0, 0}, {10000000, 10, 10}};
    o.grid = false;
    o.objects = false;
    need(solve_move_snap(edge, {1, 0, 0}, {}, o, result, error), "Far finite move was refused");
    // Infinite-plane support contact works for horizontal, sloped and reversed
    // planes without changing AABB extents. It is not finite-face containment.
    o = {};
    o.grid = false;
    need(align_move_to_plane(box, {3, 5, -100}, {0, 0, 2}, 40, o, result, error) && near(result, {3, 5, 20}),
         "Horizontal plane contact failed normalized support");
    need(align_move_to_plane(box, {3, 4, 0}, {1, 0, 1}, 0, o, result, error) && near(result, {1.5, 4, -1.5}),
         "Sloped plane contact did not preserve tangential movement");
    need(align_move_to_plane(box, {3, 4, 0}, {0, 0, -1}, 0, o, result, error) && near(result, {3, 4, -10}),
         "Reversed plane support used wrong AABB side");
    o.grid = true;
    need(align_move_to_plane(box, {3, 4, -2}, {0, 0, 1}, 0, o, result, error) && near(result, {11, 11, 0}),
         "Plane tangent grid changed contact or center anchors");
    o.grid = false;
    const double tiny = std::numeric_limits<double>::denorm_min();
    need(align_move_to_plane(box, {}, {0, 0, tiny}, 0, o, result, error) && near(result, {}),
         "Finite tiny plane normal overflowed normalization");
    auto plane_refusal = [&](Vec3 n, double d, MoveSnapOptions options) {
        Vec3 out{91, 92, 93};
        need(!align_move_to_plane(box, {}, n, d, options, out, error) && !error.empty() && near(out, {91, 92, 93}),
             "Refused plane snap changed output or omitted explanation");
    };
    plane_refusal({}, 0, o);
    plane_refusal({0, 0, 1}, std::numeric_limits<double>::infinity(), o);
    o.work_budget = 1;
    plane_refusal({0, 0, 1}, 0, o);
    // Commit guards validate the complete moved batch at native float precision.
    // At2^23, x coordinates separated by0.5 can round to the same float.
    auto snapshot = [](const Editor &e) {
        std::string text, why;
        need(serialize_project(e.document(), text, why), why);
        return text;
    };
    for (auto kind : {TerrainMeshKind::Surface, TerrainMeshKind::Decal})
    {
        Editor editor;
        Document document = editor.document();
        const auto brush_id = document.next_id++;
        document.entities[0].brushes.push_back(make_box(brush_id, {0, 0, -16}, {32, 32, 0}, "tools/toolsclip"));
        TerrainMesh mesh;
        mesh.id = document.next_id++;
        mesh.kind = kind;
        mesh.materials = {"terrain/move-test"};
        mesh.vertices = {
            {{0, 0, 0}, {.1, .2}, {0, 0, 1}}, {{.5, 0, 0}, {.3, .4}, {0, 0, 1}}, {{0, 1, 0}, {.5, .6}, {0, 0, 1}}};
        mesh.triangles = {{{0, 1, 2}, 0}};
        document.terrains.push_back(mesh);
        need(editor.load_document(document, error), error);
        editor.select(brush_id);
        editor.select(mesh.id, true);
        auto selection = editor.selection();
        auto before = snapshot(editor);
        auto revision = editor.revision();
        auto history = editor.history_bytes();
        need(!editor.translate_selection({8388608, 0, 0}), "Move accepted native float-collapsed mesh");
        need(snapshot(editor) == before && editor.revision() == revision && editor.selection() == selection &&
                 editor.history_bytes() == history && !editor.can_undo(),
             "Later invalid mesh move changed earlier brush/history/selection");
        need(editor.translate_selection({16, 32, 8}) && editor.revision() != revision,
             "Valid bounded mixed geometry move failed");
        const auto &moved = editor.document().terrains[0];
        need(moved.id == mesh.id && moved.kind == kind && moved.materials == mesh.materials &&
                 moved.triangles[0].indices == mesh.triangles[0].indices,
             "Move changed mesh identity or topology");
        for (std::size_t i = 0; i < mesh.vertices.size(); ++i)
        {
            const auto &a = mesh.vertices[i];
            const auto &b = moved.vertices[i];
            need(near({b.position.x, b.position.y, b.position.z},
                      Vec3{a.position.x, a.position.y, a.position.z} + Vec3{16, 32, 8}) &&
                     a.uv == b.uv && near({a.normal.x, a.normal.y, a.normal.z}, {b.normal.x, b.normal.y, b.normal.z}),
                 "Move changed vertex attributes or relative placement");
        }
        auto after = snapshot(editor);
        need(editor.undo() && snapshot(editor) == before && !editor.can_undo() && editor.can_redo(),
             "Valid move did not undo as one edit");
        revision = editor.revision();
        need(!editor.translate_selection({8388608, 0, 0}) && editor.revision() == revision && editor.can_redo() &&
                 snapshot(editor) == before,
             "Refused move discarded redo or changed revision");
        need(editor.redo() && snapshot(editor) == after, "Move redo failed");
    }
    Editor thin;
    auto thin_id = thin.add_box({0, 0, 0}, {.5, 1, 1});
    need(thin_id != 0, "Thin brush fixture failed");
    need(thin.load_document(thin.document(), error), error);
    thin.select(thin_id);
    auto thin_before = snapshot(thin);
    auto thin_revision = thin.revision();
    need(!thin.translate_selection({8388608, 0, 0}) && snapshot(thin) == thin_before &&
             thin.revision() == thin_revision && !thin.can_undo(),
         "Move accepted native float-collapsed brush or changed history");
}
}

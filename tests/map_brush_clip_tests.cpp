#include "modules/ReBuild/map_brush_clip.hpp"
#include <cmath>
#include <limits>
#include <stdexcept>
namespace rsr::map
{
void test_map_brush_clip()
{
    auto need = [](bool pass, const std::string &why) {
        if (!pass)
            throw std::runtime_error(why);
    };
    std::string error;
    auto box = make_box(17, {-32, -32, -32}, {32, 32, 32}, "world/old");
    box.faces[0].uv.shift_u = 7;
    box.faces[0].uv.rotation = 23;
    BrushClipOptions options;
    options.cap_material = "world/cut";
    Brush cut;
    need(clip_brush(box, options, cut, error), error);
    need(cut.id == 17 && cut.faces.size() == 6, "Clipping lost brush identity or retained a redundant plane");
    std::vector<FacePolygon> faces;
    need(polygons(cut, faces, error), error);
    bool cap = false, old_uv = false;
    for (const auto &face : faces)
    {
        for (auto point : face.vertices)
            need(point.x <= 1e-5 && point.x >= -32 - 1e-5, "Halfspace clipping changed retained extents");
        const auto &source = cut.faces[face.face_index];
        if (source.material == "world/cut")
        {
            cap = true;
            auto n = normalized(cross(source.points[2] - source.points[0], source.points[1] - source.points[0]));
            need(n.x > .999, "Clip cap has inward winding");
        }
        if (source.uv.shift_u == 7 && source.uv.rotation == 23)
            old_uv = true;
    }
    need(cap && old_uv, "Clipping lost cap material or retained source UVs");
    options.normal = {1, 1, 1};
    need(clip_brush(box, options, cut, error) && polygons(cut, faces, error), "Diagonal convex clip failed");
    for (const auto &face : faces)
        for (auto point : face.vertices)
            need(point.x + point.y + point.z <= 1e-4, "Diagonal clip escaped its plane");
    options.normal = {1, 0, 0};
    options.keep_negative = false;
    need(clip_brush(box, options, cut, error), "Opposite halfspace failed");
    need(polygons(cut, faces, error), error);
    for (const auto &face : faces)
        for (auto point : face.vertices)
            need(point.x >= -1e-5, "Opposite halfspace retained wrong side");
    auto untouched = cut;
    options.keep_negative = true;
    options.distance = 128;
    need(!clip_brush(box, options, cut, error) && error.empty() && cut.faces.size() == untouched.faces.size() &&
             cut.faces[0].points[0].x == untouched.faces[0].points[0].x,
         "Nonintersecting clip mutated output");
    options.distance = -128;
    need(!clip_brush(box, options, cut, error) && !error.empty(), "Complete deletion was silently admitted");
    options.normal = {0, 0, 0};
    need(!clip_brush(box, options, cut, error) && !error.empty(), "Zero clip normal admitted");
    options.normal = {1, 0, 0};
    options.distance = std::numeric_limits<double>::quiet_NaN();
    need(!clip_brush(box, options, cut, error), "Nonfinite clip admitted");
    options.distance = 0;
    auto aliased = box;
    need(clip_brush(aliased, options, aliased, error) && aliased.id == box.id, "Aliased clipping failed");
    Editor editor;
    auto id = editor.add_box({-32, -32, -32}, {32, 32, 32}, "world/old");
    editor.select(id);
    auto revision = editor.revision();
    need(clip_selected_brushes(editor, options, error) && editor.revision() != revision,
         "Selected brush did not commit");
    need(editor.undo() && editor.revision() == revision, "Brush clip did not preserve its undo boundary");
    auto second = editor.add_box({64, -32, -32}, {96, 32, 32}, "world/other");
    editor.select(id);
    editor.select(second, true);
    auto before = editor.revision();
    need(!clip_selected_brushes(editor, options, error) && !error.empty() && editor.revision() == before,
         "Partial batch clipping survived a later complete-deletion refusal");
    editor.select(editor.document().entities.front().id);
    need(!clip_selected_brushes(editor, options, error) && editor.revision() == before,
         "Entity selection was silently flattened into clipping");
}
}

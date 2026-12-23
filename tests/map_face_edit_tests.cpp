#include "modules/ReBuild/map_face_edit.hpp"
#include "formats/map_project_io.hpp"
#include <cmath>
#include <limits>
#include <stdexcept>
namespace rsr::map
{
namespace
{
void need(bool pass, const char *text)
{
    if (!pass)
        throw std::runtime_error(text);
}
void need(bool passed, const std::string &text)
{
    if (!passed)
        need(false, text.c_str());
}
std::string snapshot(const Editor &e)
{
    std::string text, error;
    need(serialize_project(e.document(), text, error), error);
    return text;
}
}
void test_map_face_edit()
{
    Editor editor;
    auto id = editor.add_box({-32, -32, 0}, {32, 32, 64}, "world/test");
    std::string error;
    need(editor.load_document(editor.document(), error), error);
    editor.select(id);
    auto before = snapshot(editor);
    auto revision = editor.revision();
    const auto &brush = editor.document().entities.front().brushes.front();
    std::size_t top = 0;
    for (std::size_t i = 0; i < brush.faces.size(); ++i)
    {
        auto &f = brush.faces[i];
        if (normalized(cross(f.points[2] - f.points[0], f.points[1] - f.points[0])).z > .9)
            top = i;
    }
    need(offset_brush_face(editor, {id, top}, revision, 16, error), error);
    std::vector<FacePolygon> faces;
    need(polygons(editor.document().entities.front().brushes.front(), faces, error), error);
    double high = -1e30;
    for (auto &f : faces)
        for (auto p : f.vertices)
            high = std::max(high, p.z);
    need(std::abs(high - 80) < 1e-8, "Positive face offset did not move outward");
    need(editor.undo() && snapshot(editor) == before && !editor.can_undo(), "Face offset did not undo as one edit");
    need(editor.redo(), "Face offset redo failed");
    revision = editor.revision();
    auto after = snapshot(editor);
    auto history = editor.history_bytes();
    need(!offset_brush_face(editor, {id, top}, revision, -1000, error) && !error.empty() && snapshot(editor) == after &&
             editor.history_bytes() == history,
         "Erasing face offset changed the map");
    need(!offset_brush_face(editor, {id, top}, revision + 1, 4, error) && snapshot(editor) == after,
         "Stale face offset was accepted");
    need(!offset_brush_face(editor, {id, top}, revision, std::numeric_limits<double>::quiet_NaN(), error) &&
             snapshot(editor) == after,
         "Nonfinite face offset was accepted");
    UVProjection uv{12, -8, 45, .25, .5};
    need(edit_brush_face_uv(editor, {id, top}, revision, uv, error), error);
    auto edited = editor.document().entities.front().brushes.front();
    need(edited.faces[top].uv.shift_u == 12 && edited.faces[top].uv.rotation == 45 &&
             edited.faces[top].material == "world/test",
         "Face UV edit lost projection/material data");
    for (std::size_t i = 0; i < edited.faces.size(); ++i)
        if (i != top)
            need(edited.faces[i].uv.shift_u == 0 && edited.faces[i].uv.scale_u == UVProjection{}.scale_u,
                 "Face UV edit modified an adjacent face");
    need(editor.undo() && snapshot(editor) == after, "Face UV edit did not undo atomically");
    revision = editor.revision();
    uv.scale_u = 0;
    need(!edit_brush_face_uv(editor, {id, top}, revision, uv, error) && snapshot(editor) == after,
         "Zero UV scale changed the map");
    {
        Editor sub;
        const auto box = sub.add_box({0, 0, 0}, {64, 64, 64}, "world/test");
        Brush source = sub.document().entities.front().brushes.front();
        Brush out;
        const std::vector<Vec3> top{{0, 0, 64}, {64, 0, 64}, {0, 64, 64}, {64, 64, 64}};
        need(move_brush_vertices(
                 source, top, [](Vec3 p) { return p + Vec3{0, 0, 16}; }, out, error) &&
                 out.faces.size() == 6 && out.id == box,
             "Face pull changed the brush plane count");
        need(move_brush_vertices(
                 source, {{64, 64, 64}}, [](Vec3 p) { return p + Vec3{0, 0, 32}; }, out, error),
             error.c_str());
        std::vector<FacePolygon> lifted;
        need(polygons(out, lifted, error) && out.faces.size() == 7, "Vertex lift did not split the non-planar face");
        for (const auto &f : out.faces)
            need(f.material == "world/test", "Vertex lift lost a face material");
        Brush unchanged;
        need(!move_brush_vertices(
                 source, {{1000, 1000, 1000}}, [](Vec3 p) { return p + Vec3{0, 0, 8}; }, unchanged, error) &&
                 error.empty(),
             "Unmatched vertex was not a no-op");
        need(sub.replace_brushes({out}, error) && sub.document().entities.front().brushes.front() == out,
             "replace_brushes did not publish the edit");
        need(sub.undo() && sub.document().entities.front().brushes.front() == source,
             "replace_brushes did not undo as one step");
    }
}
}

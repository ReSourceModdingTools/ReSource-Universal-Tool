#include "modules/ReBuild/map_cover_candidates.hpp"
#include "formats/map_project_io.hpp"
#include <algorithm>
#include <atomic>
#include <limits>
#include <stdexcept>
namespace rsr::map
{
namespace
{
void need(bool pass, const std::string &why)
{
    if (!pass)
        throw std::runtime_error(why);
}
// Editor undo deliberately preserves allocator high-water; compare source
// content with a canonical next ID rather than requiring ID reuse on undo.
std::string snapshot(const Editor &e)
{
    auto d = e.document();
    ObjectId highest = 0;
    for (const auto &entity : d.entities)
    {
        highest = std::max(highest, entity.id);
        for (const auto &brush : entity.brushes)
            highest = std::max(highest, brush.id);
    }
    for (const auto &mesh : d.terrains)
        highest = std::max(highest, mesh.id);
    d.next_id = highest + 1;
    std::string text, error;
    need(serialize_project(d, text, error), error);
    return text;
}
}
void test_map_cover_candidates()
{
    Editor editor;
    const auto floor = editor.add_box({-192, -192, -16}, {192, 192, 0}, "world/floor");
    editor.add_box({128, -192, 0}, {144, 192, 96}, "world/tall_wall");
    editor.add_box({-144, -192, 0}, {-128, 192, 48}, "world/short_wall");
    const auto original = snapshot(editor);
    const auto revision = editor.revision();
    CoverCandidateOptions o;
    o.spacing = 32;
    o.floor_objects = {floor};
    o.workers = 1;
    CoverCandidateResult result;
    std::string error;
    need(generate_cover_candidates(editor.document(), o, result, error), error);
    need(!result.candidates.empty() && !result.engine_ready && result.samples > result.candidates.size() &&
             result.missing_support > 0,
         "Cover proposal fixture did not preserve heuristic scope/edge checks");
    need(
        std::any_of(result.candidates.begin(), result.candidates.end(), [](const auto &c) { return c.crouching; }) &&
            std::any_of(result.candidates.begin(), result.candidates.end(), [](const auto &c) { return !c.crouching; }),
        "Cover proposals did not distinguish low and tall walls");
    for (const auto &c : result.candidates)
        need(c.floor == floor && c.origin.z == 0 && c.wall && c.wall_distance > o.radius + 4 &&
                 c.wall_distance < o.wall_reach,
             "Cover candidate lost source wall/floor or clearance");
    need(snapshot(editor) == original && editor.revision() == revision, "Cover analysis edited source document");
    auto parallel = o;
    parallel.workers = 4;
    CoverCandidateResult threaded;
    need(generate_cover_candidates(editor.document(), parallel, threaded, error), error);
    need(threaded.candidates.size() == result.candidates.size(), "Worker count changed cover count");
    for (std::size_t i = 0; i < result.candidates.size(); ++i)
    {
        const auto &a = result.candidates[i];
        const auto &b = threaded.candidates[i];
        need(length(a.origin - b.origin) == 0 && a.yaw == b.yaw && a.crouching == b.crouching &&
                 a.wall_distance == b.wall_distance && a.wall == b.wall,
             "Parallel cover proposals are not deterministic");
    }
    auto refused = [&](CoverCandidateOptions options) {
        CoverCandidateResult last;
        last.samples = 987;
        last.candidates.push_back({{1, 2, 3}});
        need(!generate_cover_candidates(editor.document(), options, last, error) && !error.empty() &&
                 last.samples == 987 && last.candidates.size() == 1 && last.candidates[0].origin.z == 3,
             "Refused cover analysis replaced last-good output");
    };
    auto bad = o;
    bad.spacing = NAN;
    refused(bad);
    bad = o;
    bad.sample_limit = 1;
    refused(bad);
    bad = o;
    bad.work_limit = 1;
    refused(bad);
    bad = o;
    bad.memory_budget = 1024u * 1024u;
    bad.sample_limit = 65536;
    refused(bad);
    bad = o;
    bad.sample_limit = 65536;
    bad.memory_budget = 16u * 1024u * 1024u;
    refused(bad);
    bad = o;
    bad.floor_objects = {999999};
    refused(bad);
    std::atomic_bool cancelled{true};
    bad = o;
    bad.cancel = &cancelled;
    refused(bad);
    auto limited = o;
    limited.candidate_limit = 2;
    CoverCandidateResult capped;
    need(generate_cover_candidates(editor.document(), limited, capped, error) && capped.candidates.size() == 2 &&
             capped.truncated == result.candidates.size() - 2,
         "Cover proposal output cap changed classification count");
    std::vector<ObjectId> ids{999};
    need(!place_cover_candidates(editor, std::span(result.candidates).first(2), revision + 1, ids, error) &&
             ids == std::vector<ObjectId>{999} && snapshot(editor) == original,
         "Stale cover batch edited source/output");
    auto invalid = result.candidates.front();
    invalid.origin.x = std::numeric_limits<double>::infinity();
    need(!place_cover_candidates(editor, {&invalid, 1}, revision, ids, error) && snapshot(editor) == original,
         "Cover batch admitted invalid source coordinate");
    need(place_cover_candidates(editor, std::span(result.candidates).first(2), revision, ids, error) && ids.size() == 2,
         error);
    for (auto id : ids)
    {
        auto e = std::find_if(editor.document().entities.begin(), editor.document().entities.end(),
                              [&](const auto &e) { return e.id == id; });
        need(e != editor.document().entities.end() && e->property("classname").starts_with("info_node_cover_") &&
                 !e->property("targetname").empty(),
             "Cover batch did not encode supported named profiles");
    }
    const auto placed = snapshot(editor);
    need(editor.undo() && snapshot(editor) == original && editor.redo() && snapshot(editor) == placed,
         "Cover batch did not commit exactly one undo edit");
    CoverCandidateResult subsequent;
    need(generate_cover_candidates(editor.document(), o, subsequent, error) && subsequent.existing_nearby >= 2,
         "Repeated generation ignored existing cover points");
    Editor empty;
    CoverCandidateResult unchanged;
    need(!generate_cover_candidates(empty.document(), o, unchanged, error) && error.find("floor") != std::string::npos,
         "Empty SOLID source silently generated cover");
}
}

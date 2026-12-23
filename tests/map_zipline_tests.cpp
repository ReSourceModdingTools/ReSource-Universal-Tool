// Original native zipline pair safety and publication regressions.
#include "formats/map_zipline_gameplay.hpp"
#include "modules/ReBuild/map_zipline.hpp"
#include "modules/ReBuild/map_zipline_ui.hpp"
#include "formats/map_bsp_job.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <stdexcept>
namespace rsr::map
{
namespace
{
void require(bool v, const char *why)
{
    if (!v)
        throw std::runtime_error(why);
}
void require(bool passed, const std::string &text)
{
    if (!passed)
        require(false, text.c_str());
}
std::vector<std::uint8_t> read(const std::filesystem::path &path)
{
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
const Entity &find(const Document &document, ObjectId id)
{
    auto it =
        std::find_if(document.entities.begin(), document.entities.end(), [&](const auto &e) { return e.id == id; });
    require(it != document.entities.end(), "Zipline fixture entity missing");
    return *it;
}
}
void test_map_zipline()
{
    test_zipline_gameplay();
    test_map_zipline_ui();
    std::string error;
    Editor editor;
    ZiplineDraft draft;
    ObjectId a = 999, b = 998;
    const auto initial = editor.document().next_id;
    require(place_zipline(editor, draft, a, b, error), error);
    require(a == initial && b == initial + 1 && editor.document().next_id == initial + 2,
            "Zipline placement did not reserve exactly two persistent IDs");
    std::vector<ZiplinePair> pairs;
    require(inspect_zipline_pairs(editor.document(), pairs, error) && pairs.size() == 1 && pairs[0].start == a &&
                pairs[0].end == b,
            "Placed endpoints are not a stable reciprocal pair");
    const auto guid = find(editor.document(), a).property("link_guid");
    require(find(editor.document(), a).property("_zipline_rest_point_0").empty(),
            "Authored zipline leaked generated native rest points");
    require(editor.undo() && editor.document().entities.size() == 1 && editor.redo(),
            "Zipline placement was not one reversible undo edit");
    Document runtime;
    require(prepare_zipline_runtime(editor.document(), runtime, error) && validate_runtime_ziplines(runtime, error),
            error);
    require(find(runtime, a).property("resource_zipline_schema").empty() &&
                find(runtime, a).property("_zipline_rest_point_0") == "-128 0 64" &&
                find(runtime, a).property("_zipline_rest_point_1") == "128 0 64" &&
                find(runtime, a).property("Material") == "cable/zipline.vmt",
            "Runtime serialization changed literal native material or kept authoring metadata");
    editor.select(a);
    require(editor.translate_selection({0, 32, 0}), "Generic zipline endpoint translation failed");
    require(prepare_zipline_runtime(editor.document(), runtime, error) &&
                find(runtime, a).property("_zipline_rest_point_0") == "-128 32 64" &&
                find(runtime, a).property("_zipline_rest_point_1") == "128 0 64",
            "Generic endpoint translation silently left stale rest metadata");
    {
        // Slack hangs: every rope node is written, the links are equal and as long as the length scale asks.
        auto slack = draft;
        slack.start = {-512, 0, 512}, slack.end = {512, 0, 640}, slack.length_scale = 1.25;
        const auto path = zipline_path(slack);
        const double chord = length(slack.end - slack.start), link = chord * 1.25 / double(path.size() - 1);
        require(path.size() == zipline_rest_points && path.front() == slack.start && path.back() == slack.end,
                "A slack zipline does not span its endpoints with every rope node");
        for (std::size_t n = 1; n < path.size(); ++n)
            require(std::abs(length(path[n] - path[n - 1]) - link) < link * 1e-6, "A slack zipline has uneven links");
        require(path[path.size() / 2].z < slack.start.z - chord * .2, "A slack zipline does not hang");
        Editor hanging;
        ObjectId from = 0, to = 0;
        Document compiled;
        require(place_zipline(hanging, slack, from, to, error) &&
                    prepare_zipline_runtime(hanging.document(), compiled, error),
                error);
        require(!find(compiled, from).property("_zipline_rest_point_15").empty() &&
                    find(compiled, from).property("_zipline_rest_point_16").empty(),
                "The compiled zipline does not carry its hanging shape");
        // Far more slack than the span: both strands hang plumb, and no input leaves the solver without an answer.
        for (const double scale : {1.0000001, 4., 15., 100.})
            for (const Vec3 end : {Vec3{512, 0, 512}, Vec3{-511, 0, 2048}, Vec3{512, 300, -900}})
            {
                slack.end = end, slack.length_scale = scale;
                const auto loose = zipline_path(slack);
                require(loose.size() == zipline_rest_points && loose.back() == slack.end &&
                            std::all_of(loose.begin(), loose.end(), [](const Vec3 &p) { return std::isfinite(p.z); }),
                        "A very slack zipline has no shape");
            }
        slack.vertical = true;
        require(zipline_path(slack).size() == 2, "A vertical zipline must ignore its length scale");
        // Authored points are the shape itself, up to the number of nodes a rope has.
        auto bent = draft;
        bent.length_scale = 1.25;
        bent.bends = {{0, 8, -16}, {0, 16, -32}, {0, 8, -16}};
        require(zipline_path(bent).size() == 5 && zipline_path(bent)[2] == Vec3{0, 16, 32},
                "Authored zipline points changed");
        bent.bends.assign(30, Vec3{0, 0, -8});
        const auto sampled = zipline_path(bent);
        require(sampled.size() == zipline_rest_points && sampled.front() == bent.start && sampled.back() == bent.end,
                "A path with more points than a rope has nodes was not sampled");
    }
    auto edited = draft;
    edited.start = {-256, 0, 96};
    edited.speed_scale = 1.5;
    edited.width = 3;
    require(edit_zipline(editor, a, edited, error) && find(editor.document(), a).property("link_guid") == guid,
            "Atomic pair edit changed stable identity");
    require(inspect_zipline_pairs(editor.document(), pairs, error) && pairs[0].draft.start.x == -256 &&
                pairs[0].draft.speed_scale == 1.5,
            "Typed pair edit lost native settings");
    auto invalid_runtime = runtime;
    auto i = std::find_if(invalid_runtime.entities.begin(), invalid_runtime.entities.end(),
                          [&](const auto &e) { return e.id == a; });
    i->set_property("_zipline_rest_point_1", "0 0 0");
    require(!validate_runtime_ziplines(invalid_runtime, error), "Stale runtime rest metadata accepted");
    auto orphan = editor.document();
    std::erase_if(orphan.entities, [&](const auto &e) { return e.id == b; });
    Document preserved = runtime;
    require(!prepare_zipline_runtime(orphan, preserved, error) && preserved.entities.size() == runtime.entities.size(),
            "Orphan endpoint was silently dropped or changed output on failure");
    {
        // Build path: the orphan is kept as authored and reported, never dropped or fatal.
        std::vector<std::pair<ObjectId, std::string>> warned;
        Document lenient;
        require(prepare_zipline_runtime(orphan, lenient, error, &warned) &&
                    lenient.entities.size() == orphan.entities.size() && !warned.empty() && warned[0].first == a,
                "Build path failed or silently dropped an orphan zipline endpoint");
        warned.clear();
        require(validate_runtime_ziplines(invalid_runtime, error, &warned) && !warned.empty(),
                "Build-path runtime check failed or hid stale rest metadata");
    }
    Editor collision;
    auto blocked = collision.document();
    blocked.entities[0].set_property("link_to_guid_7", guid);
    require(collision.apply_document(blocked, error), error);
    ObjectId x = 0, y = 0;
    require(place_zipline(collision, draft, x, y, error) && x == initial &&
                find(collision.document(), x).property("link_guid") != guid,
            "GUID allocator ignored a numeric reference without a definition");
    Editor repeat;
    require(repeat.apply_document(blocked, error) && place_zipline(repeat, draft, x, y, error) &&
                find(repeat.document(), x).property("link_guid") == find(collision.document(), x).property("link_guid"),
            "GUID collision recovery is nondeterministic");
    auto duplicates = blocked;
    duplicates.entities[0].set_property("link_guid", "ABC");
    Entity other;
    other.id = duplicates.next_id++;
    other.set_property("classname", "info_target");
    other.set_property("link_guid", "0000000000000abc");
    duplicates.entities.push_back(other);
    Editor ambiguous;
    require(ambiguous.load_document(duplicates, error), error);
    x = 999;
    y = 998;
    require(!place_zipline(ambiguous, draft, x, y, error) && x == 999 && y == 998,
            "Numerically identical GUID definitions aliased or changed output IDs");
    auto bad = draft;
    bad.end = bad.start;
    auto revision = editor.revision();
    require(!edit_zipline(editor, a, bad, error) && editor.revision() == revision,
            "Degenerate zipline edit changed source");
    Editor map;
    map.add_box({-512, -512, -16}, {512, 512, 0}, "world/floor");
    const auto plain_source = map.document();
    require(place_zipline(map, draft, a, b, error), error);
    std::string before, after;
    require(serialize(map.document(), before, error), error);
    auto root =
        std::filesystem::temp_directory_path() /
        ("resource-zipline-tests-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    require(std::filesystem::create_directory(root), "Cannot reserve zipline candidate output");
    bsp::CandidateJobResult result;
    require(bsp::compile_candidate(map.document(), root / "published", "mp_zipline_test", result, error), error);
    require(result.published && result.triangles == 12 && !result.engine_ready,
            "Native endpoint entities changed world geometry or overclaimed engine readiness");
    std::vector<bsp::EntitySidecar> sidecars;
    for (const auto &file : result.files)
        if (file.name.ends_with(".ent"))
            sidecars.push_back({file.name, read(root / "published" / file.name)});
    require(validate_zipline_sidecars(sidecars, error), error);
    bsp::CandidateJobResult plain_result;
    require(bsp::compile_candidate(plain_source, root / "plain", "mp_zipline_test", plain_result, error), error);
    bsp::Container plain_image, zipline_image;
    require(bsp::parse_container(read(root / "plain/mp_zipline_test.bsp"), plain_image, error) &&
                bsp::parse_container(read(root / "published/mp_zipline_test.bsp"), zipline_image, error),
            error);
    for (unsigned lump = 0; lump < 128; ++lump)
        if (lump != 0x18)
            require(plain_image.lumps[lump].bytes == zipline_image.lumps[lump].bytes,
                    "Optional native zipline entities changed unrelated compiled world output");
    require(std::none_of(plain_result.stage_timings.begin(), plain_result.stage_timings.end(),
                         [](const auto &stage) { return stage.first == "Ziplines" || stage.first == "Triggers"; }),
            "No-feature document entered optional canonicalization stages");
    auto uppercase_unknown = plain_source;
    Entity unknown;
    unknown.id = uppercase_unknown.next_id++;
    unknown.set_property("classname", "TRIGGER_MULTIPLE");
    uppercase_unknown.entities.push_back(unknown);
    // The fast path still inspects an uppercase profile trigger; without its box brush the build leaves that
    // trigger out and reports it on its own object instead of failing the map.
    bsp::CandidateJobResult refused;
    require(bsp::compile_candidate(uppercase_unknown, root / "uppercase_trigger", "mp_zipline_test", refused, error) &&
                refused.published &&
                std::any_of(refused.stage_timings.begin(), refused.stage_timings.end(),
                            [](const auto &stage) { return stage.first == "Triggers"; }) &&
                std::any_of(refused.diagnostics.begin(), refused.diagnostics.end(),
                            [&](const auto &d) {
                                return d.object == unknown.id &&
                                       d.message.find("not emitted") != std::string::npos;
                            }),
            "No-feature fast path skipped an uppercase profile trigger without its box brush");
    auto corrupted = sidecars;
    for (auto &file : corrupted)
    {
        std::string text(file.bytes.begin(), file.bytes.end());
        auto at = text.find("\"link_to_guid_0\" \"");
        if (at != text.npos)
        {
            at += 18;
            text[at] = text[at] == 'f' ? 'e' : 'f';
            file.bytes.assign(text.begin(), text.end());
            break;
        }
    }
    require(!validate_zipline_sidecars(corrupted, error), "Unresolved serialized endpoint link was accepted");
    require(serialize(map.document(), after, error) && before == after,
            "Zipline runtime regeneration modified source authoring data");
}
}

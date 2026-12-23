// Original authored graph candidate/mod integration fixtures. No game launch.
#include "formats/map_bsp_job.hpp"
#include "modules/ReBuild/map_ai_graph.hpp"
#include "modules/ReBuild/map_ai_graph_entities.hpp"
#include "formats/map_navmesh.hpp"
#include "modules/ReBuild/map_mod_package.hpp"
#include "formats/map_project_io.hpp"
#include <algorithm>
#include <chrono>
#include <fstream>
#include <stdexcept>

#include "modules/ReBuild/map_cubemap_vtf.hpp"
namespace rsr::map::bsp
{
namespace
{
using Bytes = std::vector<std::uint8_t>;
void need(bool good, const std::string &why)
{
    if (!good)
        throw std::runtime_error(why);
}
Bytes read(const std::filesystem::path &path)
{
    std::ifstream input(path, std::ios::binary);
    need(bool(input), "AI graph fixture file missing");
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}
std::string text(const std::filesystem::path &path)
{
    auto bytes = read(path);
    return {bytes.begin(), bytes.end()};
}
Document fixture()
{
    Editor editor;
    editor.add_box({-512, -512, -32}, {512, 512, 0}, "author/ground");
    for (unsigned i = 0; i < 3; ++i)
    {
        const char *names[] = {"info_node_cover_stand", "info_node_cover_crouch", "info_node_cover_vantage"};
        auto id = editor.add_point_entity(names[i], {-128. + i * 128., 0, 16});
        editor.set_entity_property(id, "angles", "0 90 0");
        editor.set_entity_property(id, "targetname", "cover_" + std::to_string(i));
    }
    return editor.document();
}
CandidateNavmeshOutput navigation_fixture(const Document &document, std::string_view mapname)
{
    CompileOptions compile;
    compile.plan_lightmap_charts = false;
    auto scene = compile_scene(document, compile);
    need(scene.success, "AI graph source compilation failed");
    NavMeshOptions options;
    options.hull_mask = 1u << unsigned(NavHull::Large);
    options.workers = 1;
    NavMeshResult generated;
    std::string error;
    auto ok = generate_map_navmeshes(scene, options, generated, error);
    need(ok, error);
    need(generated.hulls.size() == 1 && generated.hulls[0].name == "large", "Actual Large NavMesh generation missing");
    CandidateNavmeshOutput out;
    out.hulls = 1;
    out.files.push_back({"maps/navmesh/" + std::string(mapname) + "_large.nm", generated.hulls[0].bytes});
    out.manifest_json = map_navmesh_manifest(generated, mapname);
    out.backend = "original-authored-fixture";
    out.tiles = generated.hulls[0].tiles;
    out.polygons = generated.hulls[0].polygons;
    return out;
}
}
void test_map_ai_graph_candidate()
{
    constexpr std::string_view map = "mp_ai_graph_fixture";
    auto source = fixture();
    std::string error, before;
    need(serialize_project(source, before, error), error);
    // Descriptor order, not vector order, determines the native CRC stream.
    Container assembly;
    std::string body = "{\n\"classname\" \"worldspawn\"\n}\n", env = "{\"classname\" \"env_fog_controller\"}\n",
                script = "{\"classname\" \"info_node_cover_stand\" \"origin\" \"0 0 16\"}\n";
    assembly.lumps[0].bytes = {body.begin(), body.end()};
    assembly.lumps[0].bytes.push_back(0);
    std::string descriptor = "01* script env";
    assembly.lumps[0x18].bytes = {descriptor.begin(), descriptor.end()};
    assembly.lumps[0x18].bytes.push_back(0);
    auto sidecar = [](std::string suffix, const std::string &value) {
        std::string full = "ENTITIES02 num_models=1\n" + value;
        EntitySidecar result{std::move(suffix), {full.begin(), full.end()}};
        result.bytes.push_back(0);
        return result;
    };
    std::vector<EntitySidecar> shuffled{sidecar("_env.ent", env), sidecar("_script.ent", script)};
    std::string assembled;
    need(assemble_candidate_ai_graph_entities(assembly, shuffled, assembled, error) && assembled == body + script + env,
         "AI graph assembly reordered partitions, added separators or retained headers/NULs");
    auto saved = assembled;
    auto bad_sidecars = shuffled;
    bad_sidecars.push_back(shuffled[0]);
    need(!assemble_candidate_ai_graph_entities(assembly, bad_sidecars, assembled, error) && assembled == saved,
         "Duplicate AI partition changed assembled output");
    bad_sidecars = shuffled;
    bad_sidecars[0].bytes[30] = 0;
    need(!assemble_candidate_ai_graph_entities(assembly, bad_sidecars, assembled, error) && assembled == saved,
         "Embedded NUL or malformed partition header was admitted");
    // The game's header rule: ENTITIES01 without a count, or version 2 and higher with num_models 0 or higher.
    auto with_header = [&](const std::string &line) {
        auto changed = shuffled;
        const std::string full = line + "\n" + env;
        changed[0].bytes.assign(full.begin(), full.end());
        changed[0].bytes.push_back(0);
        std::string text;
        return assemble_candidate_ai_graph_entities(assembly, changed, text, error) && text == saved;
    };
    need(with_header("ENTITIES01") && with_header("ENTITIES02 num_models=77") && with_header("ENTITIES03 num_models=0"),
         "Partition header the game reads was refused");
    need(!with_header("ENTITIES02") && !with_header("ENTITIES01 num_models=1") &&
             !with_header("ENTITIES02 num_models=-1") && !with_header("ENTITIES02 num_models=" + std::string(255, '1')),
         "Partition header the game refuses was admitted");
    Container ordinary;
    std::vector<EntitySidecar> companions;
    need(!emit_entities(source, ordinary, companions, error),
         "Entity-only export admitted manual cover without graph gating");
    need(emit_entities(source, ordinary, companions, error, 1, true), error);
    auto unsupported = source;
    unsupported.entities[1].set_property("classname", "info_node_air");
    need(emit_entities(unsupported, ordinary, companions, error, 1, true), error);
    const auto nav = navigation_fixture(source, map);
    CandidateJobOptions options;
    options.navmesh = [nav](const CompileResult &, std::string_view, CandidateNavmeshOutput &out, std::string &,
                            const std::atomic_bool *) {
        out = nav;
        return true;
    };
    options.ai_graph = make_candidate_ai_graph_callback();
    const auto root = std::filesystem::absolute(
        std::filesystem::path("build") /
        ("ai-graph-candidate-tests-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())));
    need(std::filesystem::create_directory(root), "Cannot reserve AI graph fixture output root");
    {
        std::ofstream file(root / "source.rmap", std::ios::binary);
        need(bool(file), "Cannot write authored AI graph source fixture");
        file << before;
        file.close();
        need(!file.fail(), "Cannot finish authored AI graph source fixture");
    }
    CandidateJobResult result;
    auto published = compile_candidate(source, root / "candidate", map, result, error, options);
    need(published, error);
    need(result.published && result.ai_graph_ready && result.ai_graph_nodes == 3 && result.ai_graph_hints == 3 &&
             !result.engine_ready,
         "AI graph result lost bounded profile/count/readiness metadata");
    auto graph_path = result.output_dir / "mod/maps/graphs/mp_ai_graph_fixture.ain";
    auto payload = read(graph_path);
    AiGraphReadback readback;
    need(validate_ai_graph_bytes(payload, readback, error) && readback.navmesh_crc && readback.map_revision == 30,
         error);
    need(text(result.output_dir / "mod/ai-graph.json").find("\"hints\":3") != std::string::npos &&
             text(result.output_dir / "receipt.json") == result.receipt_json,
         "AI graph receipts missing or detached from candidate");
    Container disk;
    need(parse_container(read(result.output_dir / "mp_ai_graph_fixture.bsp"), disk, error), error);
    companions.clear();
    for (const auto &file : result.files)
        if (file.name.ends_with(".ent"))
            companions.push_back({file.name, read(result.output_dir / file.name)});
    CandidateAiGraphOutput checked;
    checked.bytes = payload;
    checked.profile = result.ai_graph_profile;
    checked.nodes = result.ai_graph_nodes;
    checked.links = result.ai_graph_links;
    checked.traverses = result.ai_graph_traverses;
    checked.hints = result.ai_graph_hints;
    checked.map_files_crc = result.ai_graph_map_files_crc;
    checked.navmesh_crc = result.ai_graph_navmesh_crc;
    need(validate_candidate_ai_graph(disk, companions, nav, map, checked, error), error);
    auto corrupt = checked;
    corrupt.bytes.back() ^= 1;
    need(!validate_candidate_ai_graph(disk, companions, nav, map, corrupt, error),
         "AI graph accepted detached Large NavMesh CRC footer");
    corrupt = checked;
    corrupt.bytes[4] ^= 1;
    need(!validate_candidate_ai_graph(disk, companions, nav, map, corrupt, error),
         "AI graph accepted wrong map revision");
    corrupt = checked;
    corrupt.bytes[8] ^= 1;
    need(!validate_candidate_ai_graph(disk, companions, nav, map, corrupt, error),
         "AI graph accepted wrong emitted-entity CRC");
    corrupt = checked;
    ++corrupt.hints;
    need(!validate_candidate_ai_graph(disk, companions, nav, map, corrupt, error),
         "AI graph accepted incorrect callback hint count");
    auto no_large = nav;
    no_large.files[0].path = "maps/navmesh/mp_ai_graph_fixture_small.nm";
    need(!validate_candidate_ai_graph(disk, companions, no_large, map, checked, error),
         "AI graph accepted an absent matching Large file");
    auto bad_nav = nav;
    bad_nav.files[0].bytes.back() ^= 1;
    need(!validate_candidate_ai_graph(disk, companions, bad_nav, map, checked, error),
         "AI graph accepted changed Large bytes");
    // Matching CRCs cannot authorize invalid cover semantics. Forge a new header
    // CRC for each edited emitted entity stream, exactly as an unsafe callback or
    // externally edited candidate might do. The package uses this same validator.
    auto unsafe_cover = [&](auto mutate) {
        auto changed_source = source;
        mutate(changed_source.entities[1]);
        Container changed_image = disk;
        std::vector<EntitySidecar> changed_sidecars;
        need(emit_entities(changed_source, changed_image, changed_sidecars, error, 1, true), error);
        std::string engine;
        need(assemble_candidate_ai_graph_entities(changed_image, changed_sidecars, engine, error), error);
        AiGraphEntityAudit audit;
        need(audit_ai_graph_entities({reinterpret_cast<const std::uint8_t *>(engine.data()), engine.size()}, 0, audit,
                                     error),
             error);
        auto forged = checked;
        forged.map_files_crc = audit.crc;
        for (unsigned i = 0; i < 4; ++i)
            forged.bytes[8 + i] = std::uint8_t(audit.crc >> (8 * i));
        need(!validate_candidate_ai_graph(changed_image, changed_sidecars, nav, map, forged, error) && !error.empty(),
             "Recomputed entity CRC authorized unsupported cover fields");
    };
    unsafe_cover([](Entity &entity) {
        std::erase_if(entity.properties, [](const auto &pair) { return pair.first == "origin"; });
    });
    unsafe_cover([](Entity &entity) { entity.set_property("origin", "nan 0 16"); });
    unsafe_cover([](Entity &entity) { entity.set_property("origin", "1000001 0 16"); });
    unsafe_cover([](Entity &entity) { entity.set_property("angles", "0 361 0"); });
    unsafe_cover([](Entity &entity) { entity.set_property("hinttype", "40000"); });
    unsafe_cover([](Entity &entity) { entity.set_property("nodeid", "-2"); });
    auto rejected = [&](CandidateJobOptions request, const char *leaf) {
        CandidateJobResult failed;
        need(!compile_candidate(source, root / leaf, map, failed, error, request) &&
                 !std::filesystem::exists(root / leaf) && !failed.published,
             "Invalid AI graph candidate was published");
    };
    // Lenient build: without AI graph baking the cover nodes are left out with a warning naming each one and the
    // map still publishes, without an AIN graph and without the unbaked nodes in any entity text.
    {
        auto unbaked = options;
        unbaked.ai_graph = {};
        CandidateJobResult skipped;
        need(compile_candidate(source, root / "no_graph", map, skipped, error, unbaked) && skipped.published &&
                 !skipped.ai_graph_ready &&
                 !std::filesystem::exists(skipped.output_dir / "mod/maps/graphs/mp_ai_graph_fixture.ain"),
             "Build without AI graph baking did not publish the map without its graph: " + error);
        std::size_t node_warnings = 0;
        for (const auto &diagnostic : skipped.diagnostics)
            node_warnings += diagnostic.severity == CompileDiagnostic::Severity::Warning && diagnostic.object &&
                             diagnostic.message.find("AI graph baking is off") != std::string::npos;
        need(node_warnings >= 3, "Unbaked AI nodes were not each reported by object");
        for (const auto &file : skipped.files)
            if (file.name.ends_with(".ent"))
                need(text(skipped.output_dir / file.name).find("info_node_cover") == std::string::npos,
                     "Unbaked AI node was written to the entity text");
    }
    auto no_navigation = options;
    no_navigation.navmesh = {};
    rejected(no_navigation, "no_navigation");
    auto invalid_graph = options;
    auto bake = options.ai_graph;
    invalid_graph.ai_graph = [bake](const Document &a, const Document &b, const Container &image,
                                    std::span<const EntitySidecar> sidecars, const CandidateNavmeshOutput &navigation,
                                    std::string_view name, CandidateAiGraphOutput &graph, std::string &why,
                                    const std::atomic_bool *cancel) {
        if (!bake(a, b, image, sidecars, navigation, name, graph, why, cancel))
            return false;
        graph.bytes.back() ^= 1;
        return true;
    };
    rejected(invalid_graph, "detached_graph");
    std::string after;
    need(serialize_project(source, after, error) && after == before,
         "AI graph candidate altered source authoring entities");
    MapModPackageOptions package;
    package.candidate_directory = result.output_dir;
    package.destination_parent = root;
    package.mod_folder = "ai_graph_mod";
    package.map_name = std::string(map);
    package.map_version = "0.1.0";
    MapModPackageResult packaged;
    auto packaged_ok = package_map_mod(package, packaged, error);
    need(packaged_ok, error);
    need(packaged.receipt_json.find(map_cubemap_vtf_route(map)) != std::string::npos,
         "Cubemap texture of the authored midpoint sample missing from package receipt");
    need(read(packaged.output_directory / "maps/graphs/mp_ai_graph_fixture.ain") == payload &&
             read(packaged.output_directory / "maps/navmesh/mp_ai_graph_fixture_large.nm") == nav.files[0].bytes &&
             std::filesystem::exists(packaged.output_directory / "ai-graph.json"),
         "Mod package omitted or changed canonical AIN/Large/graph receipt artifacts");
    // Fixtures/staging retained; no installation, game or antivirus operations.
}
}

// Original independent trigger isolation, byte and cross-file regressions.
#include "formats/map_trigger_compile.hpp"
#include "modules/ReBuild/map_brush_collision.hpp"
#include "formats/map_entity_output.hpp"
#include "formats/map_bsp_job.hpp"
#include <algorithm>
#include <chrono>
#include <fstream>
#include <stdexcept>
namespace rsr::map::bsp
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
std::uint32_t integer(const std::vector<std::uint8_t> &b, std::size_t p)
{
    return std::uint32_t(b.at(p)) | std::uint32_t(b.at(p + 1)) << 8 | std::uint32_t(b.at(p + 2)) << 16 |
           std::uint32_t(b.at(p + 3)) << 24;
}
void put(std::vector<std::uint8_t> &b, std::size_t p, std::uint32_t n)
{
    for (unsigned i = 0; i < 4; ++i)
        b.at(p + i) = std::uint8_t(n >> (8 * i));
}
std::vector<std::uint8_t> read(const std::filesystem::path &p)
{
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
}
void test_map_trigger_compile()
{
    Editor editor;
    editor.add_box({-256, -256, -16}, {256, 256, 0}, "world/floor");
    auto source = editor.document();
    Entity trigger;
    trigger.id = source.next_id++;
    trigger.set_property("classname", "trigger_multiple");
    trigger.set_property("targetname", "volume_touch");
    trigger.set_property("wait", "1");
    trigger.set_property("spawnflags", "1");
    trigger.brushes.push_back(make_box(source.next_id++, {-32, -48, 8}, {96, 80, 136}, "tools/toolstrigger"));
    trigger.properties.emplace_back("OnTrigger", "relay,Enable,,0,-1");
    trigger.properties.emplace_back("OnTrigger", "relay,Disable,,1,-1");
    source.entities.push_back(trigger);
    std::string error, before, after;
    require(serialize(source, before, error), error);
    TriggerCompileInput input;
    require(collect_trigger_volumes(source, input, error), error);
    require(input.volumes.size() == 1 && input.volumes[0].entity == trigger.id &&
                input.world_document.entities.size() + 1 == source.entities.size(),
            "Trigger volume lost identity or remained in world compilation");
    require(input.volumes[0].origin.x == 32 && input.volumes[0].origin.y == 16 && input.volumes[0].origin.z == 72,
            "Trigger local origin differs from exact world center");
    CompileBounds box;
    const auto &blob = input.volumes[0].collision;
    require(validate_trigger_collision_box(blob, "trigger_multiple", box, error), error);
    require(box.minimum.x == -64 && box.maximum.x == 64 && box.minimum.y == -64 && box.maximum.z == 64,
            "Trigger packed local box bounds changed");
    require(integer(blob, 0) == 56 && integer(blob, 4) == 48 && integer(blob, 8) == 60 && integer(blob, 12) == 1 &&
                integer(blob, 16) == 0 && integer(blob, 56) == 0xeb1280,
            "Trigger blob does not match independently observed stock header/contents");
    for (auto restriction : {GameplayContents::NoGrapple, GameplayContents::NoClimb,
                             GameplayContents::NoGrapple | GameplayContents::NoClimb})
    {
        auto flagged = source;
        flagged.entities.back().brushes[0].faces[0].gameplay_contents = restriction;
        auto sentinel = input;
        require(!collect_trigger_volumes(flagged, sentinel, error) &&
                    error.find("brush " + std::to_string(trigger.brushes[0].id)) != std::string::npos &&
                    error.find("gameplay contents") != std::string::npos && sentinel.volumes.size() == 1 &&
                    sentinel.volumes[0].collision == blob &&
                    sentinel.world_document.entities.size() == input.world_document.entities.size(),
                "Trigger collector silently discarded gameplay restrictions or partially published on refusal");
    }
    {
        auto ordinary = source;
        ordinary.entities.front().brushes[0].faces[0].gameplay_contents = GameplayContents::NoGrapple;
        TriggerCompileInput retained;
        require(collect_trigger_volumes(ordinary, retained, error) &&
                    retained.world_document.entities.front().brushes[0].faces[0].gameplay_contents ==
                        GameplayContents::NoGrapple,
                "Trigger collector refused or lost ordinary SOLID gameplay restrictions");
    }
    for (auto mutation : {0, 1, 2, 3, 4})
    {
        auto bad = blob;
        if (mutation == 0)
            put(bad, 56, 1);
        if (mutation == 1)
            put(bad, 20, 0xfffffff0);
        if (mutation == 2)
            bad[integer(bad, 24) + 68] = 255;
        if (mutation == 3)
            put(bad, integer(bad, 20) + 56, 0x14);
        if (mutation == 4)
            put(bad, integer(bad, 24) + 92, 0);
        CompileBounds unchanged{{1, 2, 3}, {4, 5, 6}};
        require(!validate_trigger_collision_box(bad, "trigger_multiple", unchanged, error) && unchanged.minimum.x == 1,
                "Malformed trigger blob accepted or validator output changed on error");
    }
    auto missing_feature = blob;
    const auto first_polygon = integer(blob, 24) + 92;
    put(missing_feature, first_polygon, integer(missing_feature, first_polygon) ^ (1u << 29));
    require(!validate_trigger_collision_box(missing_feature, "trigger_multiple", box, error),
            "Changed native contact feature mask was accepted");
    auto overlap = blob;
    unsigned running = 0;
    bool changed = false;
    for (unsigned t = 0; t < 12; ++t)
    {
        const auto at = first_polygon + t * 4, word = integer(blob, at);
        auto a = running + (word & 2047), b = a + ((word >> 11) & 511) + 1, c = a + ((word >> 20) & 511) + 1;
        running = a;
        if (a == 0 && b == 3 && c == 2)
        {
            put(overlap, at, (word & 2047) | (2u << 11) | (5u << 29));
            changed = true;
            break;
        }
    }
    require(changed && !validate_trigger_collision_box(overlap, "trigger_multiple", box, error),
            "Overlapping face triangles with equal summed area were accepted");
    Document generated;
    require(append_trigger_entities(input, input.world_document, generated, error), error);
    require(std::count_if(generated.entities.back().properties.begin(), generated.entities.back().properties.end(),
                          [](const auto &field) { return field.first == "OnTrigger"; }) == 2,
            "Repeated trigger outputs were lost");
    std::uint32_t slot;
    require(validate_trigger_entity(generated.entities.back(), 2, slot, error) && slot == 1,
            "Generated trigger model/chunk validation failed");
    auto bad_entity = generated.entities.back();
    bad_entity.set_property("model", "*0");
    require(!validate_trigger_entity(bad_entity, 2, slot, error), "Trigger aliased world collision");
    bad_entity = generated.entities.back();
    auto coll = std::find_if(bad_entity.properties.begin(), bad_entity.properties.end(),
                             [](auto &p) { return p.first == "*coll0"; });
    coll->first = "*coll1";
    require(!validate_trigger_entity(bad_entity, 2, slot, error), "Missing/out-of-order trigger chunk was accepted");
    auto invalid = source;
    invalid.entities.back().set_property("angles", "0 90 0");
    TriggerCompileInput preserved = input;
    require(!collect_trigger_volumes(invalid, preserved, error) && preserved.volumes.size() == 1 &&
                error.find(std::to_string(trigger.id)) != error.npos,
            "Rotated trigger was approximated or lacked source diagnostic");
    invalid = source;
    invalid.entities.back().set_property("modelindex", "1");
    require(!collect_trigger_volumes(invalid, preserved, error), "Generated trigger key admitted");
    invalid = source;
    invalid.entities.back().set_property("editorclass", "authored_script");
    {
        TriggerCompileInput passed;
        require(collect_trigger_volumes(invalid, passed, error) && passed.volumes.size() == 1 &&
                    passed.volumes[0].properties.property("editorclass") == "authored_script",
                "Authored trigger key was not passed through");
    }
    invalid = source;
    invalid.entities.back().brushes.push_back(invalid.entities.back().brushes[0]);
    invalid.entities.back().brushes.back().id = invalid.next_id++;
    {
        TriggerCompileInput exact;
        require(collect_trigger_volumes(invalid, exact, error) && exact.volumes.size() == 1 &&
                    !exact.volumes[0].properties.property("*trigger_brush_0_plane_0").empty() &&
                    !exact.volumes[0].properties.property("*trigger_brush_1_plane_0").empty(),
                "Multi-brush trigger was not compiled from every brush's planes");
    }
    {
        // Build path: findings become per-entity warnings and the trigger still compiles.
        std::vector<std::pair<ObjectId, std::string>> warned;
        TriggerCompileInput lenient;
        require(collect_trigger_volumes(invalid, lenient, error, &warned) && lenient.volumes.size() == 1 &&
                    has_trigger_planes(lenient.volumes[0].properties) && warned.empty(),
                "Build path refused or silently changed a multi-brush trigger");
        auto rotated = source;
        rotated.entities.back().set_property("angles", "0 90 0");
        rotated.entities.back().brushes[0].faces[0].gameplay_contents = GameplayContents::NoGrapple;
        warned.clear();
        require(collect_trigger_volumes(rotated, lenient, error, &warned) && lenient.volumes.size() == 1 &&
                    lenient.volumes[0].collision == blob && warned.size() == 2,
                "Build path refused or silently ignored trigger angles/gameplay contents");
    }
    {
        // Build path: a filter that lets nothing in becomes the default filter of the class, and is reported.
        std::vector<std::pair<ObjectId, std::string>> warned;
        TriggerCompileInput opened;
        auto closed = source;
        closed.entities.back().set_property("spawnflags", "0");
        closed.entities.back().set_property("triggerFilterNpc", "all");
        require(collect_trigger_volumes(closed, opened, error, &warned) && warned.size() == 1 &&
                    opened.volumes.at(0).properties.property("triggerFilterUseNew") == "1" &&
                    opened.volumes[0].properties.property("triggerFilterPlayer") == "all" &&
                    opened.volumes[0].properties.property("triggerFilterNpc") == "all",
                "Trigger that lets nothing in was not repaired");
        require(collect_trigger_volumes(closed, opened, error) &&
                    opened.volumes.at(0).properties.property("triggerFilterUseNew").empty(),
                "Editor proof changed the authored filter");
        closed.entities.back().set_property("triggerFilterUseNew", "0");
        warned.clear();
        require(collect_trigger_volumes(closed, opened, error, &warned) && warned.size() == 1 &&
                    opened.volumes.at(0).properties.property("triggerFilterUseNew") == "0",
                "Chosen old filter was replaced");
        // The class the game does nothing for is written as the one that does it.
        auto crouch = source;
        crouch.entities.back().properties.clear();
        crouch.entities.back().set_property("classname", "trigger_auto_crouch");
        crouch.entities.back().set_property("spawnflags", "1");
        Document written;
        require(collect_trigger_volumes(crouch, opened, error) &&
                    opened.volumes.at(0).properties.property("classname") == "trigger_auto_crouch" &&
                    append_trigger_entities(opened, opened.world_document, written, error) &&
                    written.entities.back().property("classname") == "trigger_playermovement" &&
                    written.entities.back().property("spawnflags") == "2049",
                "Auto crouch trigger was not written as player movement");
        // A cylinder goes to the server script, never to an entity file.
        auto round = source;
        round.entities.back().properties.clear();
        round.entities.back().set_property("classname", "trigger_cylinder");
        require(collect_trigger_volumes(round, opened, error) && opened.volumes.empty() &&
                    opened.script_volumes.size() == 1 &&
                    opened.script_volumes[0].script.find("SetRadius( 64.") != std::string::npos,
                "Cylinder trigger was not given to the server script");
    }
    for (const auto &value : {"nan 0 0", "1 2", "1 2 3 extra"})
    {
        auto malformed_origin = source;
        malformed_origin.entities.back().set_property("origin", value);
        // The box brush is world space and the compiler writes the model origin itself: a malformed authored
        // origin is ignored, never published, and the trigger compiles exactly as without it.
        TriggerCompileInput hinted;
        require(collect_trigger_volumes(malformed_origin, hinted, error) && hinted.volumes.size() == 1 &&
                    hinted.volumes[0].origin.x == input.volumes[0].origin.x &&
                    hinted.volumes[0].origin.y == input.volumes[0].origin.y &&
                    hinted.volumes[0].origin.z == input.volumes[0].origin.z &&
                    hinted.volumes[0].collision == input.volumes[0].collision &&
                    hinted.volumes[0].properties.property("origin") != value,
                "Malformed authored trigger origin blocked the trigger or reached its compiled origin");
    }
    // Staging is bounded by available memory, not by text length: long values are kept.
    auto long_text = source;
    long_text.entities[0].set_property("long_value", std::string(4097, 'x'));
    {
        TriggerCompileInput kept;
        require(collect_trigger_volumes(long_text, kept, error), error);
    }
    {
        // A brush entity with its own collision keeps its class, keys, origin and angles, gets the next model row and
        // is proven like a trigger. Rebuilding a block from its own tree changes nothing it describes.
        std::vector<collision::Tree> trees;
        std::vector<std::uint8_t> block, again;
        collision::Surface first, second;
        require(collision::block_trees(blob, trees, error) && collision::make_block(trees.at(0), block, error) &&
                    collision::check_block(block, first, error) && collision::block_trees(block, trees, error) &&
                    collision::make_block(trees.at(0), again, error) && collision::check_block(again, second, error),
                error);
        require(block == again && block.size() % 64 == 0 && first.triangles == 12 && first.mins[0] == -64 &&
                    first.maxs[2] == 64 && std::abs(first.centroid[0]) < 1e-3 && std::abs(first.area - 6 * 128 * 128) < 1,
                "Brush collision block changed its shape");
        auto brushes = source;
        Entity solid;
        solid.id = brushes.next_id++;
        solid.set_property("classname", "func_brush_lightweight");
        solid.set_property("origin", "100 200 300");
        solid.set_property("angles", "0 45 0");
        const auto text = collision::encode_base64(block);
        for (std::size_t at = 0, chunk = 0; at < text.size(); at += 160, ++chunk)
            solid.set_property("*coll" + std::to_string(chunk), text.substr(at, 160));
        require(carries_brush_collision(solid) && !carries_brush_collision(trigger), "Brush collision entity test");
        brushes.entities.push_back(solid);
        TriggerCompileInput carried;
        require(collect_trigger_volumes(brushes, carried, error) && carried.volumes.size() == 2 &&
                    carried.volumes[1].collision == block && carried.volumes[1].origin.y == 200,
                "Brush entity collision was not collected: " + error);
        Document written;
        require(append_trigger_entities(carried, carried.world_document, written, error), error);
        const auto &out = written.entities.back();
        CompileBounds local;
        require(out.property("model") == "*2" && out.property("angles") == "0 45 0" &&
                    entity_output::declared_partition(out) == "script" &&
                    validate_trigger_entity(out, 3, slot, error, &local) && slot == 2 && local.minimum.x == -64,
                "Brush entity lost its keys or its model: " + error);
        auto cut = out;
        cut.set_property("*coll0", cut.property("*coll0").substr(0, 156));
        require(!validate_trigger_entity(cut, 3, slot, error), "Cut brush collision was accepted");
        auto broken = brushes;
        broken.entities.back().set_property("*coll0", "AAAA");
        std::vector<std::pair<ObjectId, std::string>> warned;
        require(!collect_trigger_volumes(broken, carried, error) &&
                    collect_trigger_volumes(broken, carried, error, &warned) && carried.volumes.size() == 1 &&
                    warned.size() == 1 && warned[0].first == solid.id,
                "Unusable brush collision was not reported and left out");
    }
    auto scene = compile_scene(input.world_document);
    require(scene.success && scene.world_triangles.size() == 12 && scene.materials.size() == 1,
            "Trigger became solid floor, navmesh source, light blocker or material input");
    Container image;
    GeometryInfo geometry;
    require(emit_geometry(scene, image, geometry, error) && emit_single_cell_world(geometry, image, error) &&
                append_trigger_models(input, image, error),
            error);
    std::vector<EntitySidecar> sidecars;
    require(emit_entities(generated, image, sidecars, error), error);
    require(image.lumps[0x0e].bytes.size() == 128 && integer(image.lumps[0x7b].bytes, 32) == 1,
            "Native allocated collision context count confused with rendered model count");
    require(validate_candidate(image, error) && validate_trigger_sidecars(image, sidecars, error), error);
    Container normal;
    require(normalize_trigger_models(image, normal, error) && normal.lumps[0x0e].bytes.size() == 64,
            "Trigger model normalization lost world profile");
    auto malformed = image;
    malformed.lumps[0x0e].bytes[64 + 28] = 1;
    require(!validate_candidate(malformed, error), "Rendered trigger submodel was accepted by collision-only profile");
    auto absent = sidecars;
    absent.clear();
    require(!validate_trigger_sidecars(image, absent, error),
            "Collision-only model without matching sidecar was accepted");
    auto root =
        std::filesystem::temp_directory_path() /
        ("resource-trigger-compile-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    require(std::filesystem::create_directory(root), "Cannot reserve trigger candidate test output");
    CandidateJobResult result;
    require(compile_candidate(source, root / "published", "mp_trigger_test", result, error), error);
    require(result.published && result.triangles == 12 && !result.engine_ready && !result.full_physics_parity,
            "Trigger candidate publication counts/readiness invalid");
    Container disk;
    require(parse_container(read(root / "published/mp_trigger_test.bsp"), disk, error) &&
                validate_authored_candidate(disk, error),
            error);
    std::vector<EntitySidecar> disk_sidecars;
    for (const auto &file : result.files)
        if (file.name.ends_with(".ent"))
            disk_sidecars.push_back({file.name, read(root / "published" / file.name)});
    require(validate_trigger_sidecars(disk, disk_sidecars, error), error);
    // Build path: a multi-brush trigger compiles exactly from its convex brush planes, so nothing is reported.
    CandidateJobResult exact_build;
    require(compile_candidate(invalid, root / "invalid", "mp_trigger_test", exact_build, error) &&
                exact_build.published &&
                std::none_of(exact_build.diagnostics.begin(), exact_build.diagnostics.end(),
                             [&](const auto &d) { return d.object == trigger.id; }),
            "Multi-brush trigger build failed or was reported as approximated: " + error);
    // A trigger the entity writer leaves out (an indoor area without an AI graph) takes no model slot, and the
    // trigger after it still binds to its own.
    auto left_out = source;
    auto indoor = trigger;
    indoor.id = left_out.next_id++;
    indoor.set_property("classname", "trigger_indoor_area");
    for (auto &brush : indoor.brushes)
        brush.id = left_out.next_id++;
    left_out.entities.insert(left_out.entities.begin() + 1, indoor);
    CandidateJobResult partial;
    require(compile_candidate(left_out, root / "left_out", "mp_trigger_test", partial, error) && partial.published,
            "A trigger left out of the entity text blocked the build: " + error);
    require(std::any_of(partial.diagnostics.begin(), partial.diagnostics.end(),
                        [&](const auto &d) { return d.object == indoor.id; }),
            "The trigger left out of the entity text was not reported");
    Container partial_image;
    require(parse_container(read(root / "left_out/mp_trigger_test.bsp"), partial_image, error), error);
    require(partial_image.lumps[0x0e].bytes.size() == image.lumps[0x0e].bytes.size(),
            "A trigger left out of the entity text kept its model slot");
    require(serialize(source, after, error) && before == after, "Trigger compilation modified authoring document");
}
}

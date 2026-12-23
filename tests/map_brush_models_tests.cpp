// Brush entities as brush models: split, placement, tables, lighting, riding props, projection and a full build.
#include "formats/map_baked_lighting.hpp"
#include "modules/ReBuild/map_brush_groups.hpp"
#include "modules/ReBuild/map_brush_models.hpp"
#include "formats/map_trigger_compile.hpp"
#include "modules/ReBuild/map_world_collision_packet.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iterator>
#include <stdexcept>
namespace rsr::map::bsp
{
namespace
{
void require(bool passed, const std::string &why)
{
    if (!passed)
        throw std::runtime_error("Brush models: " + why);
}
std::uint32_t integer(const std::vector<std::uint8_t> &b, std::size_t p)
{
    return std::uint32_t(b.at(p)) | std::uint32_t(b.at(p + 1)) << 8 | std::uint32_t(b.at(p + 2)) << 16 |
           std::uint32_t(b.at(p + 3)) << 24;
}
bool near(Vec3 a, Vec3 b)
{
    return length(a - b) < 1e-3;
}
Entity &world_of(Document &d)
{
    for (auto &e : d.entities)
        if (e.property("classname") == "worldspawn")
            return e;
    throw std::runtime_error("Brush models: the test map has no world");
}
ObjectId take_brush(Document &d, const char *classname, const char *name, const char *origin, const char *angles)
{
    auto &world = world_of(d);
    Entity e;
    e.id = d.next_id++;
    e.properties = {{"classname", classname}, {"targetname", name}};
    if (*origin)
        e.properties.emplace_back("origin", origin);
    if (*angles)
        e.properties.emplace_back("angles", angles);
    e.brushes.push_back(std::move(world.brushes.back()));
    world.brushes.pop_back();
    const auto id = e.id;
    d.entities.push_back(std::move(e));
    return id;
}
std::vector<std::uint8_t> read(const std::filesystem::path &path)
{
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
} // namespace
void test_map_brush_models()
{
    std::string error;
    const BrushPlacement turned{{10, 20, 30}, {30, 40, 50}};
    require(near(turned.to_local(turned.to_world({1, 2, 3})), {1, 2, 3}), "a placement does not undo itself");
    require(near(BrushPlacement{{}, {0, 90, 0}}.to_world({1, 0, 0}), {0, 1, 0}), "yaw turns the wrong way");
    require(near(BrushPlacement{{}, {90, 0, 0}}.to_world({1, 0, 0}), {0, 0, -1}), "pitch turns the wrong way");

    Editor editor;
    editor.add_box({-512, -512, -16}, {512, 512, 0}, "world/test_floor");
    editor.add_box({64, 64, 32}, {192, 128, 96}, "world/test_floor");
    editor.add_box({-256, -128, 16}, {-128, 0, 48}, "world/test_mover");
    auto source = editor.document();
    const auto turned_id = take_brush(source, "func_brush_lightweight", "turned", "-192 -64 32", "0 45 0");
    const auto plain_id = take_brush(source, "func_brush", "plain", "", "");

    StaticPropDictionary props;
    props.models = {"mdl/test/rider.rmdl"};
    StaticPropInstance rider;
    rider.model = props.models[0];
    rider.origin = rider.lighting_origin = {-192, -64, 80};
    rider.solid = 6;
    rider.parent_entity = turned_id;
    props.instances.push_back(rider);
    StaticPropModelBounds provider;
    provider.model = rider.model;
    provider.bounds = {{-8, -8, 0}, {8, 8, 16}};
    provider.contents = 1;
    const std::vector providers{provider};

    BrushModelInput input;
    BrushModelWarnings warnings;
    require(split_brush_models(source, props, input, warnings) && input.models.size() == 2, "the split lost an entity");
    require(input.world_document.entities.size() + 2 == source.entities.size(), "brush entities stayed in the world");
    const auto world = compile_scene(input.world_document);
    require(world.success, "the world did not compile");
    require(compile_brush_scenes(world, {}, input, warnings, error), error);
    require(input.models.size() == 2 && input.models[0].row == 1 && input.models[1].row == 2 &&
                input.models[0].entity.id == turned_id && input.models[1].entity.id == plain_id,
            "models are not numbered from 1 in document order");
    require(near(input.models[1].placement.origin, {128, 96, 64}), "an entity without origin is not placed at its centre");
    require(input.solids.world_triangles.size() == world.world_triangles.size() + 24, "the solid scene lost a brush");

    for (const bool lit : {false, true})
    {
        std::vector<GeometryOptions::InstanceCollision> leaves{{0, {{-200, -72, 80}, {-184, -56, 96}}, 1}};
        const auto riding = split_prop_collision(input, leaves);
        require(leaves.empty() && riding[0].size() == 1, "a riding prop kept its world collision");
        Container image;
        GeometryInfo geometry;
        GeometryOptions options;
        options.native32_blend_staging = lit;
        require(emit_geometry(world, image, geometry, error, options) &&
                    emit_single_cell_world(geometry, image, error),
                error);
        std::vector<EntitySidecar> sidecars;
        Document text = input.world_document;
        require(emit_entities(text, image, sidecars, error), error);
        CandidateBakedLightingCallback lighting;
        if (lit)
        {
            lighting = make_candidate_baked_lighting_callback();
            CandidateBakedLightingOutput baked;
            require(lighting(world, image, geometry, baked, error, nullptr), error);
        }
        require(emit_static_prop_visibility(props, providers, geometry, image, error), error);
        require(validate_authored_candidate(image, error), error);
        auto out = image;
        BrushModelReport report;
        require(append_brush_models(input, props, providers, riding, lighting, out, report, error), error);
        require(report.models == 2 && report.triangles == 24 && report.props == 1, "the report miscounts");
        const auto &models = out.lumps[0x0e].bytes;
        require(models.size() == 192 && leading_model_rows(models) == 3 && integer(out.lumps[0x7b].bytes, 32) == 3,
                "the model table is wrong");
        require(integer(models, 64 + 28) > 0 && integer(models, 128 + 28) > 0, "a brush model has no render mesh");
        require(integer(models, 64 + 24) == integer(models, 28) &&
                    integer(models, 128 + 24) == integer(models, 64 + 24) + integer(models, 64 + 28),
                "brush model meshes do not follow the world's");
        // The plain box is 128 x 64 x 64 around its own centre.
        const auto real = [&](std::size_t p) { return std::bit_cast<float>(integer(models, p)); };
        require(std::abs(real(128) + 64) < 1 && std::abs(real(128 + 12) - 64) < 1 && std::abs(real(128 + 20) - 32) < 1,
                "brush model bounds are not relative to the entity");
        const auto &meshes = out.lumps[0x50].bytes;
        for (std::size_t mesh = integer(models, 28); mesh < meshes.size() / 28; ++mesh)
            require((integer(meshes, mesh * 28 + 24) & 0x100600u) == (lit ? 0x200u : 0x400u),
                    "a brush model mesh has the wrong flags");
        StaticPropDictionary written;
        require(validate_static_prop_dictionary(out.lumps[0x23].bytes, written, error), error);
        require(written.instances[0].parent_model == 1u && std::abs(written.instances[0].parent_transform[11] - 48) < 1e-3 &&
                    std::abs(written.instances[0].parent_transform[0] - std::sqrt(.5)) < 1e-4,
                "a riding prop has the wrong parent row");
        require(validate_authored_candidate(out, error), error);
        Container back;
        require(world_without_brush_models(out, back, error), error);
        for (std::size_t id = 0; id < back.lumps.size(); ++id)
        {
            const auto &a = image.lumps[id].bytes, &b = back.lumps[id].bytes;
            const bool shared = id == 0x02 || id == 0x0f || id == 0x10 || id == 0x11;
            require(shared ? b.size() >= a.size() && std::equal(a.begin(), a.end(), b.begin()) : a == b,
                    "the world changed in lump " + std::to_string(id));
        }
        auto broken = out;
        broken.lumps[0x0e].bytes[64 + 24] ^= 1;
        require(!validate_authored_candidate(broken, error), "a broken mesh range was accepted");
    }

    // The whole build, with a trigger behind the brush models: the trigger takes the row after them.
    Editor volume;
    volume.add_box({-64, 200, 8}, {64, 300, 136}, "tools/toolstrigger");
    auto trigger_source = volume.document();
    Entity trigger;
    trigger.id = source.next_id++;
    trigger.properties = {{"classname", "trigger_multiple"}, {"targetname", "after"}};
    trigger.brushes = {world_of(trigger_source).brushes.back()};
    trigger.brushes[0].id = source.next_id++;
    source.entities.push_back(trigger);
    const auto root = std::filesystem::temp_directory_path() /
                      ("resource-brush-models-" +
                       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    require(std::filesystem::create_directory(root), "no room for the build test");
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup()
        {
            std::error_code ignored;
            std::filesystem::remove_all(root, ignored);
        }
    } cleanup{root};
    CandidateJobResult built;
    require(compile_candidate(source, root / "out", "mp_brush_models", built, error), error);
    Container disk;
    require(parse_container(read(root / "out/mp_brush_models.bsp"), disk, error) &&
                validate_authored_candidate(disk, error),
            error);
    require(disk.lumps[0x0e].bytes.size() == 256 && leading_model_rows(disk.lumps[0x0e].bytes) == 3,
            "the build wrote the wrong model rows");
    std::string text;
    std::vector<EntitySidecar> sidecars;
    for (const auto &file : built.files)
        if (file.name.ends_with(".ent"))
        {
            sidecars.push_back({file.name, read(root / "out" / file.name)});
            text.append(sidecars.back().bytes.begin(), sidecars.back().bytes.end());
        }
    require(validate_trigger_sidecars(disk, sidecars, error), error);
    for (const char *key : {"\"model\" \"*1\"", "\"model\" \"*2\"", "\"model\" \"*3\"", "\"func_brush_lightweight\"",
                            "\"origin\" \"128 96 64\""})
        require(text.find(key) != std::string::npos, std::string("the entity text lacks ") + key);

    // Ungroup gives the brushes back to the world.
    Editor back;
    back.add_box({0, 0, 0}, {64, 64, 64}, "world/test_floor");
    auto grouped = back.document();
    take_brush(grouped, "func_brush", "gone", "32 32 32", "");
    const auto brush = grouped.entities.back().brushes[0].id;
    require(ungroup_brush_entities(grouped, {brush}) && world_of(grouped).brushes.size() == 1 &&
                std::none_of(grouped.entities.begin(), grouped.entities.end(),
                             [](const auto &e) { return e.property("classname") == "func_brush"; }),
            "ungroup kept the brush entity");
}
}

// Original independent static-prop byte-layout and publication regressions.
#include "formats/map_static_props.hpp"
#include "formats/map_bsp_job.hpp"
#include "formats/material.hpp"
#include "modules/ReBuild/map_tf2_s3_visibility.hpp"
#include "map_compile_visibility_tests.hpp"
#include <algorithm>
#include <chrono>
#include <fstream>
#include <bit>
#include <cmath>
#include <limits>
#include <stdexcept>
namespace rsr::map::bsp
{
namespace
{
void require_prop(bool condition, const char *why)
{
    if (!condition)
        throw std::runtime_error(why);
}
// By reference: the condition usually fills the message while the arguments are still being evaluated.
void require_prop(bool condition, const std::string &why)
{
    require_prop(condition, why.c_str());
}
std::uint32_t integer(const std::vector<std::uint8_t> &bytes, std::size_t at)
{
    require_prop(at + 4 <= bytes.size(), "Static-prop independent integer bounds");
    return std::uint32_t(bytes[at]) | (std::uint32_t(bytes[at + 1]) << 8) | (std::uint32_t(bytes[at + 2]) << 16) |
           (std::uint32_t(bytes[at + 3]) << 24);
}
float real(const std::vector<std::uint8_t> &bytes, std::size_t at)
{
    return std::bit_cast<float>(integer(bytes, at));
}
void put(std::vector<std::uint8_t> &bytes, std::size_t at, std::uint32_t value)
{
    for (unsigned n = 0; n < 4; ++n)
        bytes.at(at + n) = std::uint8_t(value >> (n * 8));
}
bool unchanged(const Container &a, const Container &b)
{
    for (unsigned i = 0; i < 128; ++i)
        if (a.lumps[i].bytes != b.lumps[i].bytes || a.lumps[i].version != b.lumps[i].version ||
            a.lumps[i].four_cc != b.lumps[i].four_cc)
            return false;
    return true;
}
}
void test_map_static_props()
{
    std::string error;
    StaticPropDictionary empty;
    std::vector<std::uint8_t> bytes;
    require_prop(encode_static_prop_dictionary(empty, bytes, error), error);
    require_prop(bytes.size() == 40 && integer(bytes, 0) == 1 && integer(bytes, 4) == 0x73707270 &&
                     integer(bytes, 8) == 0x002f0000 && integer(bytes, 12) == 20 && integer(bytes, 16) == 20,
                 "Empty static-prop dictionary compatibility changed");
    for (std::size_t i = 20; i < 40; ++i)
        require_prop(bytes[i] == 0, "Empty static-prop dictionary contains invented data");
    Editor editor;
    // The fixture needs a drawn face: the default tool surface is collision only.
    editor.add_box({-64, -64, -16}, {64, 64, 0}, "world/fixture_floor");
    auto id = editor.add_point_entity("prop_static", {100, 200, 30});
    require_prop(editor.set_entity_property(id, "model", "mdl/private/prop_test.rmdl") &&
                     editor.set_entity_property(id, "solid", "0") && editor.set_entity_property(id, "skin", "2") &&
                     editor.set_entity_property(id, "angles", "0 90 0") &&
                     editor.set_entity_property(id, "modelscale", "2") &&
                     editor.set_entity_property(id, "rendercolor", "12 34 56") &&
                     editor.set_entity_property(id, "lightingorigin", "1 2 3"),
                 "Static-prop test authoring failed");
    auto second = editor.add_point_entity("prop_static", {-100, 0, 20});
    editor.set_entity_property(second, "model", "mdl/private/prop_test.rmdl");
    editor.set_entity_property(second, "solid", "0");
    std::string source_before, source_after;
    require_prop(serialize(editor.document(), source_before, error), error);
    StaticPropDictionary dictionary;
    require_prop(collect_static_props(editor.document(), dictionary, error), error);
    require_prop(dictionary.models.size() == 1 && dictionary.instances.size() == 2 &&
                     dictionary.instances[0].entity == id,
                 "Static-prop collection lost identity or model deduplication");
    require_prop(serialize(editor.document(), source_after, error) && source_before == source_after,
                 "Static-prop collection mutated authoring source");
    {
        // Interleaved models and skins become neighbours inside each draw range, in order of first use.
        StaticPropDictionary mixed;
        const auto add = [&](ObjectId entity, const char *model, std::uint16_t skin, std::uint8_t group) {
            StaticPropInstance row;
            row.entity = entity;
            row.model = model;
            row.skin = skin;
            row.render_group = group;
            mixed.instances.push_back(row);
        };
        add(1, "mdl/test/b.rmdl", 2, 0);
        add(2, "mdl/test/a.rmdl", 0, 2);
        add(3, "mdl/test/a.rmdl", 0, 0);
        add(4, "mdl/test/b.rmdl", 0, 0);
        add(5, "mdl/test/b.rmdl", 2, 0);
        add(6, "mdl/test/a.rmdl", 0, 0);
        const auto order = [](const StaticPropDictionary &rows) {
            std::vector<ObjectId> ids;
            for (const auto &row : rows.instances)
                ids.push_back(row.entity);
            return ids;
        };
        auto stated = mixed;
        stated.first_transparent = stated.first_alpha_sorted = 6;
        order_static_prop_rows(mixed);
        order_static_prop_rows(stated);
        require_prop(order(mixed) == std::vector<ObjectId>{1, 5, 4, 3, 6, 2},
                     "Static-prop rows of 1 model and skin are not neighbours");
        require_prop(order(stated) == std::vector<ObjectId>{1, 2, 3, 4, 5, 6},
                     "Static-prop rows with stated draw ranges lost their source order");
    }
    require_prop(encode_static_prop_dictionary(dictionary, bytes, error), error);
    constexpr std::size_t counts = 24 + 128, record = counts + 12;
    require_prop(bytes.size() == 40 + 128 + 2 * 64 && integer(bytes, 16) == bytes.size() - 20 &&
                     integer(bytes, 20) == 1,
                 "Nonempty static-prop table sizes are wrong");
    require_prop(integer(bytes, counts) == 2 && integer(bytes, counts + 4) == 2 && integer(bytes, counts + 8) == 2,
                 "Static-prop opaque counts differ from the actual instance table");
    require_prop(real(bytes, record) == 100 && real(bytes, record + 4) == 200 && real(bytes, record + 8) == 30 &&
                     real(bytes, record + 16) == 90 && real(bytes, record + 24) == 2,
                 "Static-prop transform offsets do not match the independent64-byte contract");
    require_prop(bytes[record + 28] == 0 && bytes[record + 29] == 0 && bytes[record + 30] == 0 &&
                     bytes[record + 31] == 6 && bytes[record + 32] == 2 && bytes[record + 34] == 255 &&
                     bytes[record + 35] == 255,
                 "Static-prop dictionary/solid/flags/skin/cubemap byte fields mismatch");
    require_prop(real(bytes, record + 36) == -1 && real(bytes, record + 40) == 1 && real(bytes, record + 44) == 2 &&
                     real(bytes, record + 48) == 3 && bytes[record + 52] == 12 && bytes[record + 53] == 34 &&
                     bytes[record + 54] == 56 && bytes[record + 55] == 255,
                 "Static-prop lighting origin/tint metadata offsets mismatch");
    require_prop(integer(bytes, record + 56) == 0 && integer(bytes, record + 60) == 0 &&
                     integer(bytes, bytes.size() - 4) == 0,
                 "Static-prop wind/set-dressing/parent data was invented");
    StaticPropDictionary parsed;
    require_prop(validate_static_prop_dictionary(bytes, parsed, error) && parsed.models == dictionary.models &&
                     parsed.instances.size() == 2 && parsed.instances[0].skin == 2,
                 "Independent nonempty dictionary parse failed");
    auto reject = [&](auto mutation) {
        auto bad = bytes;
        mutation(bad);
        const auto previous = parsed.models;
        const auto old_count = parsed.instances.size();
        require_prop(!validate_static_prop_dictionary(bad, parsed, error) && !error.empty() &&
                         parsed.models == previous && parsed.instances.size() == old_count,
                     "Malformed static-prop dictionary accepted or parser output changed on failure");
    };
    reject([](auto &bad) { bad.pop_back(); });
    reject([](auto &bad) { put(bad, 12, 21); });
    reject([](auto &bad) { put(bad, 16, 0); });
    reject([](auto &bad) { put(bad, 20, 4097); });
    reject([](auto &bad) { put(bad, counts + 4, 3); });
    reject([](auto &bad) { bad[24 + 127] = 'x'; });
    reject([](auto &bad) { bad[record + 28] = 1; });
    reject([](auto &bad) { put(bad, record + 24, 0x7fc00000); });
    reject([](auto &bad) { put(bad, record + 24, 0); });
    reject([](auto &bad) { put(bad, bad.size() - 4, 1); });
    // Engine rules: the game-lump flags are 0 and the version word is never read; any
    // fade that is not NaN loads (0 or less is automatic; the writer replaces +infinity, which the game cannot draw); row +56 is not read; row +60 is
    // contentsRemove; a row between a larger firstAlphaSorted and firstTransparent would be drawn by neither pass.
    reject([](auto &bad) { bad[8] = 1; });
    reject([](auto &bad) { put(bad, record + 36, 0x7fc00000); });
    reject([](auto &bad) {
        put(bad, counts + 4, 1);
        put(bad, counts + 8, 2);
    });
    auto accept = [&](auto mutation, const char *why) {
        auto good = bytes;
        mutation(good);
        StaticPropDictionary read;
        require_prop(validate_static_prop_dictionary(good, read, error) && read.instances.size() == 2, why);
        return read;
    };
    for (std::uint8_t version : {std::uint8_t(48), std::uint8_t(49), std::uint8_t(51)})
        accept([&](auto &good) { good[10] = version; }, "Static-prop version word the engine never reads was refused");
    for (float fade : {0.f, -70000.f, std::numeric_limits<float>::infinity(), 1500.f})
        require_prop(accept([&](auto &good) { put(good, record + 36, std::bit_cast<std::uint32_t>(fade)); },
                            "Loadable static-prop fade distance was refused")
                             .instances[0]
                             .fade == fade,
                     "Static-prop fade distance changed on read");
    accept([](auto &good) { good[record + 56] = 1; }, "Row field the engine never reads was refused");
    require_prop(accept([](auto &good) { good[record + 63] = 1; }, "Static-prop contentsRemove mask was refused")
                         .instances[0]
                         .contents_remove == 0x01000000u,
                 "Static-prop contentsRemove mask was lost on read");
    for (const auto &[key, value] : std::vector<std::pair<std::string, std::string>>{{"solid", "256"},
                                                                                     {"modelscale", "0"},
                                                                                     {"skin", "2.5"},
                                                                                     {"renderamt", "256"}})
    {
        auto document = editor.document();
        document.entities[1].set_property(key, value);
        StaticPropDictionary previous = dictionary;
        require_prop(!collect_static_props(document, previous, error) &&
                         error.find("entity " + std::to_string(id)) != std::string::npos &&
                         previous.models == dictionary.models && previous.instances.size() == 2,
                     "Unsupported static-prop behavior was silently discarded or output was modified");
    }
    for (const auto &key : {"parentname", "targetname", "precompiledWind", "_resource_sky_pick_owner"})
    {
        auto document = editor.document();
        document.entities[1].set_property(key, "1");
        StaticPropDictionary kept;
        std::vector<std::pair<ObjectId, std::string>> warnings;
        require_prop(collect_static_props(document, kept, error, &warnings) && kept.instances.size() == 2 &&
                         warnings.size() == (std::string_view(key).starts_with("_resource_") ? 0u : 1u),
                     "Unused static-prop key blocked the build or was dropped without a warning");
    }
    {
        // The loader keeps 1 byte of the skin: the row gets what the game would show, with a warning.
        auto document = editor.document();
        document.entities[1].set_property("skin", "300");
        StaticPropDictionary wrapped;
        std::vector<std::pair<ObjectId, std::string>> warnings;
        require_prop(collect_static_props(document, wrapped, error, &warnings) && wrapped.instances[0].skin == 44 &&
                         warnings.size() == 1 && warnings[0].first == id,
                     "Skin above the byte the engine keeps was refused or changed silently");
        // Any fade that is not NaN is a row value the engine loads; "inf" is the row that never fades.
        document = editor.document();
        document.entities[1].set_property("fademaxdist", "inf");
        document.entities[2].set_property("fademaxdist", "0");
        require_prop(collect_static_props(document, wrapped, error) && std::isinf(wrapped.instances[0].fade) &&
                         wrapped.instances[0].fade > 0 && wrapped.instances[1].fade == 0,
                     "Shipped static-prop fade values were refused");
        // The engine's fade blend is a NaN for an infinite row, so no encoded row may hold one.
        require_prop(!static_prop_fade_draws(std::numeric_limits<float>::infinity()) &&
                         static_prop_fade_draws(static_prop_row_fade(std::numeric_limits<float>::infinity())) &&
                         static_prop_row_fade(std::numeric_limits<float>::infinity()) > 0 &&
                         static_prop_row_fade(1500.f) == 1500.f && static_prop_row_fade(-1.f) == -1.f,
                     "A static prop that never fades was given a distance the engine cannot draw");
        // Import provenance of any sprp version, the draw group and contentsRemove survive collection, and rows
        // are grouped by draw range so the encoder can derive both range starts.
        document = editor.document();
        for (std::size_t n = 1; n <= 2; ++n)
        {
            document.entities[n].set_property("_resource_import_partition", "sprp49");
            document.entities[n].set_property("_resource_import_ordinal", std::to_string(4 + n));
            document.entities[n].set_property("_resource_import_sha256", std::string(64, 'c'));
        }
        document.entities[1].set_property(std::string(static_prop_key_render_group), "2");
        document.entities[1].set_property(std::string(static_prop_key_contents_remove), "4096");
        document.entities[2].set_property(std::string(static_prop_key_render_group), "1");
        require_prop(collect_static_props(document, wrapped, error), error);
        require_prop(wrapped.instances.size() == 2 && wrapped.instances[0].entity == second &&
                         wrapped.instances[0].render_group == std::uint8_t(1) && wrapped.instances[1].entity == id &&
                         wrapped.instances[1].render_group == std::uint8_t(2) &&
                         wrapped.instances[1].contents_remove == 4096u && wrapped.instances[1].source_ordinal == 5u,
                     "Imported static-prop draw group, mask or provenance was lost");
        std::vector<std::uint8_t> grouped;
        require_prop(encode_static_prop_dictionary(wrapped, grouped, error), error);
        require_prop(integer(grouped, counts + 4) == 1 && integer(grouped, counts + 8) == 0 &&
                         integer(grouped, record + 64 + 60) == 4096u,
                     "Draw ranges were not derived from the rows' groups");
        // A prop that rides another entity keeps the link on its instance. Its row stays unparented until the stage
        // that writes the brush model binds it. A parent without brushes cannot carry it, reported once for the map.
        document = editor.document();
        document.entities[1].set_property(std::string(static_prop_key_parent_entity), std::to_string(second));
        document.entities[1].set_property(std::string(static_prop_key_parent_transform), "1 0 0 5 0 1 0 6 0 0 1 7");
        warnings.clear();
        require_prop(collect_static_props(document, wrapped, error, &warnings), error);
        require_prop(wrapped.instances[0].parent_entity == second && !wrapped.instances[0].parent_model &&
                         wrapped.instances[0].parent_transform[3] == 5 && warnings.size() == 1 &&
                         warnings[0].first == ObjectId{},
                     "Parented static prop lost its link, was written parented, or was not reported");
        document.entities[1].set_property(std::string(static_prop_key_parent_entity), "999999999");
        warnings.clear();
        require_prop(collect_static_props(document, wrapped, error, &warnings) && !wrapped.instances[0].parent_entity &&
                         warnings.size() == 1 && warnings[0].first == id,
                     "Static prop kept a parent that is not in the map");
    }
    {
        // Parent rows, contentsRemove and draw ranges written from the instances.
        auto extended = dictionary;
        extended.instances[0].contents_remove = 0x12345678u;
        extended.instances[1].parent_model = 3;
        extended.instances[1].parent_transform = {1, 0, 0, 10, 0, 1, 0, 20, 0, 0, 1, 30};
        extended.instances[1].render_group = std::uint8_t(2);
        std::vector<std::uint8_t> extended_bytes;
        require_prop(encode_static_prop_dictionary(extended, extended_bytes, error), error);
        const auto parents = record + 2 * 64;
        require_prop(extended_bytes.size() == bytes.size() + 64 &&
                         integer(extended_bytes, 16) == extended_bytes.size() - 20 &&
                         integer(extended_bytes, counts + 4) == 1 && integer(extended_bytes, counts + 8) == 1 &&
                         integer(extended_bytes, record + 60) == 0x12345678u && integer(extended_bytes, parents) == 1 &&
                         real(extended_bytes, parents + 4 + 12) == 10 &&
                         integer(extended_bytes, parents + 4 + 48) == 3 &&
                         integer(extended_bytes, parents + 4 + 52) == 1 &&
                         integer(extended_bytes, parents + 4 + 56) == 0 && integer(extended_bytes, parents + 4 + 60) == 0,
                     "Static-prop parent row, contentsRemove or draw ranges were not written as the engine reads them");
        StaticPropDictionary extended_read;
        require_prop(validate_static_prop_dictionary(extended_bytes, extended_read, error,
                                                     StaticPropFormatPolicy::source_render_subdivisions),
                     error);
        require_prop(extended_read.instances[0].contents_remove == 0x12345678u &&
                         !extended_read.instances[0].parent_model && extended_read.instances[1].parent_model == 3u &&
                         extended_read.instances[1].parent_transform == extended.instances[1].parent_transform &&
                         extended_read.first_transparent == 1u && extended_read.first_alpha_sorted == 1u,
                     "Static-prop parent row, contentsRemove or draw ranges were lost on read");
        auto bad_owner = extended_bytes;
        put(bad_owner, parents + 4 + 52, 2);
        require_prop(!validate_static_prop_dictionary(bad_owner, extended_read, error),
                     "Parent row naming a prop past the table was accepted");
        // The loader's merge walk takes a parent row only when its prop index is the next one: rows ascend.
        extended.instances[0].parent_model = 2;
        require_prop(encode_static_prop_dictionary(extended, extended_bytes, error), error);
        require_prop(integer(extended_bytes, parents) == 2 && integer(extended_bytes, parents + 4 + 52) == 0 &&
                         integer(extended_bytes, parents + 4 + 64 + 52) == 1,
                     "Static-prop parent rows are not in ascending prop order");
        auto swapped = extended_bytes;
        put(swapped, parents + 4 + 52, 1);
        put(swapped, parents + 4 + 64 + 52, 0);
        require_prop(validate_static_prop_dictionary(extended_bytes, extended_read, error) &&
                         !validate_static_prop_dictionary(swapped, extended_read, error),
                     "Parent rows the loader's merge walk would skip were accepted");
        // A row whose stated group is outside its draw range would be drawn in the wrong pass.
        auto ungrouped = dictionary;
        ungrouped.instances[0].render_group = std::uint8_t(2);
        ungrouped.instances[1].render_group = std::uint8_t(0);
        auto kept = bytes;
        require_prop(!encode_static_prop_dictionary(ungrouped, kept, error) && kept == bytes,
                     "Rows outside their draw range were written");
        // Node fade distances (lump 0x27, engine rule in formats/profiles/formats/rbsp47.json "static_prop_fade"): an
        // authored row keeps its distance; the others take their model's fadeDistance x scale, else 40 x half the
        // scaled diagonal and at least 400; studio flag 0x800 gives 227023.36; a provider without studio header
        // values never fades. The fixture model's diagonal is sqrt(116).
        auto faded = dictionary;
        faded.instances[0].fade = 2000;
        const StaticPropModelBounds plain{"mdl/private/prop_test.rmdl", {{-1, -2, -3}, {3, 4, 5}}, 3};
        const auto fades = [&](std::optional<std::uint32_t> flags, float distance) {
            auto provider = plain;
            provider.studio_flags = flags;
            provider.fade_distance = distance;
            return tf2_visibility::prop_fades(faded, std::span<const StaticPropModelBounds>(&provider, 1));
        };
        require_prop(fades(0u, 750.f) == std::vector<double>({2000., 750.}) &&
                         fades(0u, 0.f) == std::vector<double>({2000., 400.}) &&
                         std::abs(fades(0x800u, 750.f)[1] - 227023.36) < .01 &&
                         fades(std::nullopt, 750.f)[0] == 2000 && std::isinf(fades(std::nullopt, 750.f)[1]),
                     "Static-prop node fade distances do not follow the engine's rule");
        faded.instances[1].scale = 3;
        require_prop(fades(0u, 750.f)[1] == 2250 && std::abs(fades(0u, 0.f)[1] - std::sqrt(116.) * 60) < 1e-6,
                     "Static-prop node fade distance ignores the prop's scale");
    }
    auto minimum = dictionary;
    minimum.instances[0].scale = .0001;
    std::vector<std::uint8_t> minimum_bytes;
    require_prop(encode_static_prop_dictionary(minimum, minimum_bytes, error) &&
                     validate_static_prop_dictionary(minimum_bytes, parsed, error),
                 "Exact advertised minimum scale failed float32 readback");
    auto long_path = dictionary;
    long_path.models[0] = "mdl/" + std::string(118, 'a') + ".rmdl";
    for (auto &prop : long_path.instances)
        prop.model = long_path.models[0];
    std::vector<std::uint8_t> long_bytes;
    require_prop(encode_static_prop_dictionary(long_path, long_bytes, error) &&
                     validate_static_prop_dictionary(long_bytes, parsed, error),
                 "127-byte static-prop path was truncated or rejected");
    long_path.models[0].insert(4, "a");
    for (auto &prop : long_path.instances)
        prop.model = long_path.models[0];
    auto sentinel = bytes;
    require_prop(!encode_static_prop_dictionary(long_path, sentinel, error) && sentinel == bytes,
                 "Overlong model path was silently truncated or changed previous output");
    CompileOptions options;
    options.plan_lightmap_charts = false;
    auto scene = compile_scene(editor.document(), options);
    require_prop(scene.success, "Static-prop fixture brush compilation failed");
    Container image;
    GeometryInfo geometry;
    require_prop(emit_geometry(scene, image, geometry, error) && emit_single_cell_world(geometry, image, error),
                 error);
    const auto original = image;
    StaticPropModelBounds model{"mdl/private/prop_test.rmdl", {{-1, -2, -3}, {3, 4, 5}}, 3};
    {
        // Missing model bounds: every prop is kept and referenced as a point at its origin, with a warning.
        auto missing = image;
        auto resolved = dictionary;
        std::vector<std::pair<ObjectId, std::string>> notes;
        resolve_static_prop_providers(resolved, {}, &notes);
        require_prop(notes.size() == dictionary.instances.size() &&
                         emit_static_prop_visibility(resolved, {}, geometry, missing, error) &&
                         integer(missing.lumps[0x7b].bytes, 16) == dictionary.instances.size(),
                     "Props without native model bounds were dropped, refused or not reported");
        const auto at = geometry.meshes.size() * 32;
        const auto &prop = dictionary.instances[0];
        require_prop(std::abs(real(missing.lumps[0x79].bytes, at) - prop.origin.x) < .01 &&
                         std::abs(real(missing.lumps[0x79].bytes, at + 16) - prop.origin.x) < .01,
                     "Prop without native bounds did not use its origin as a point bound");
    }
    auto bad_skin = model;
    bad_skin.skins = 1;
    // An unresolved out-of-range skin is never encoded; resolving replaces it with skin 0 and reports it.
    require_prop(!emit_static_prop_visibility(dictionary, std::span(&bad_skin, 1), geometry, image, error) &&
                     unchanged(image, original),
                 "Unresolved out-of-range skin was encoded or modified output");
    {
        auto resolved = dictionary;
        std::vector<std::pair<ObjectId, std::string>> notes;
        resolve_static_prop_providers(resolved, std::span(&bad_skin, 1), &notes);
        std::size_t replaced = 0;
        for (std::size_t n = 0; n < dictionary.instances.size(); ++n)
        {
            replaced += dictionary.instances[n].skin >= 1;
            require_prop(resolved.instances[n].skin == (dictionary.instances[n].skin >= 1 ? 0 : dictionary.instances[n].skin),
                         "Out-of-range skin was not replaced by skin 0");
        }
        auto fallback = image;
        require_prop(notes.size() == replaced &&
                         emit_static_prop_visibility(resolved, std::span(&bad_skin, 1), geometry, fallback, error),
                     "Skin fallback was silent or still refused");
    }
    require_prop(emit_static_prop_visibility(dictionary, std::span(&model, 1), geometry, image, error), error);
    require_prop(integer(image.lumps[0x25].bytes, 0) == geometry.meshes.size() + 2 &&
                     integer(image.lumps[0x7b].bytes, 16) == 2,
                 "Native level/static-prop reference count relationship mismatch");
    // A node that holds a world mesh never fades, whatever its props' distances are.
    require_prop(image.lumps[0x27].bytes == std::vector<std::uint8_t>({255, 255}),
                 "Node fade word of a cell with world meshes is not 0xFFFF");
    const auto prop_base = (std::uint32_t(geometry.meshes.size()) + 63u) & ~63u;
    require_prop(integer(image.lumps[0x78].bytes, geometry.meshes.size() * 4) == prop_base &&
                     integer(image.lumps[0x78].bytes, (geometry.meshes.size() + 1) * 4) == prop_base + 1,
                 "Static-prop visibility IDs were not64-aligned after world mesh IDs");
    const auto bound_at = geometry.meshes.size() * 32;
    const auto &bounds = image.lumps[0x79].bytes;
    require_prop(real(bounds, bound_at) <= 92 && real(bounds, bound_at + 4) <= 198 &&
                     real(bounds, bound_at + 8) <= 24 && real(bounds, bound_at + 16) >= 104 &&
                     real(bounds, bound_at + 20) >= 206 && real(bounds, bound_at + 24) >= 40,
                 "Rotated/scaled static-prop visibility bounds fail to enclose independently calculated corners");
    require_prop(std::abs(real(bounds, bound_at) - 92) < .001 && std::abs(real(bounds, bound_at + 20) - 206) < .001,
                 "Static-prop bounds silently became an arbitrary oversized visibility box");
    Document entity_document = editor.document();
    std::erase_if(entity_document.entities,
                  [](const auto &entity) { return entity.property("classname") == "prop_static"; });
    std::vector<EntitySidecar> entity_sidecars;
    require_prop(emit_entities(entity_document, image, entity_sidecars, error), error);
    require_prop(validate_candidate(image, error), error);
    require_prop(!geometry.engine_ready, "Static-prop structural serialization incorrectly asserted engine readiness");
    auto bad_refs = image;
    put(bad_refs.lumps[0x78].bytes, geometry.meshes.size() * 4, 0);
    require_prop(!validate_candidate(bad_refs, error),
                 "Duplicate mesh ID accepted instead of a static-prop visibility reference");
    auto bad_count = image;
    put(bad_count.lumps[0x7b].bytes, 16, 1);
    require_prop(!validate_candidate(bad_count, error), "LevelInfo/static-prop dictionary count mismatch accepted");
    {
        // Cell flag bit 2 has no known engine effect: either value is valid. Any other bit is not this profile.
        auto open_cell = image;
        open_cell.lumps[0x6b].bytes.at(4) |= 4;
        require_prop(validate_candidate(open_cell, error) && validate_authored_candidate(open_cell, error), error);
        open_cell.lumps[0x6b].bytes.at(4) |= 2;
        require_prop(!validate_candidate(open_cell, error), "Unknown single-cell flag was accepted");
        // A lump 0x79 row may be inverted on an axis (shipped rows are clipped to their cell): such an axis has no
        // extent to test, for a prop row and for a mesh row. A row with an extent still has to stay inside the cell.
        const auto invert = [&](std::size_t row) {
            auto inverted = image;
            auto &rows = inverted.lumps[0x79].bytes;
            std::size_t axis = 0;
            while (axis < 3 && !(real(rows, row + axis * 4) < real(rows, row + 16 + axis * 4)))
                ++axis;
            require_prop(axis < 3, "Static-prop fixture row has no extent");
            const auto low = integer(rows, row + axis * 4), high = integer(rows, row + 16 + axis * 4);
            put(rows, row + axis * 4, high);
            put(rows, row + 16 + axis * 4, low);
            require_prop(validate_candidate(inverted, error), error);
        };
        invert(bound_at);
        invert(0);
        auto escaped = image;
        put(escaped.lumps[0x79].bytes, bound_at + 16,
            std::bit_cast<std::uint32_t>(real(image.lumps[0x77].bytes, 16) + 64));
        require_prop(!validate_candidate(escaped, error) && error == "Invalid cell object bounds",
                     "Static-prop row outside its cell was accepted");
        // The node word may be larger than its rule asks, never smaller: world meshes never fade.
        auto early = image;
        early.lumps[0x27].bytes = {254, 255};
        require_prop(!validate_candidate(early, error) && error == "Node fade distance hides objects in range",
                     "Cell that fades before its world meshes was accepted");
    }
    std::vector<std::uint8_t> file;
    require_prop(encode_container(image, file, error), error);
    const auto outer = integer(file, 16 + 0x23 * 16);
    require_prop(integer(file, outer + 12) == outer + 20, "Nonempty game-lump absolute relocation was not published");
    Container roundtrip;
    require_prop(parse_container(file, roundtrip, error) && roundtrip.lumps[0x23].bytes == bytes &&
                     validate_candidate(roundtrip, error),
                 "Nonempty game-lump relocation/readback lost canonical dictionary data");
    auto bad_file = file;
    put(bad_file, outer + 12, 20);
    require_prop(!parse_container(bad_file, roundtrip, error),
                 "Nonempty game-lump absolute offset corruption was accepted");
    require_prop(bind_static_prop_default_lighting(dictionary, image, error), error);
    for (auto lump : {4, 0x65, 0x66, 0x67, 0x68})
    {
        auto nonempty = image;
        nonempty.lumps[lump].bytes = {0, 0, 0, 0};
        const auto before = nonempty;
        require_prop(!bind_static_prop_default_lighting(dictionary, nonempty, error) && unchanged(nonempty, before),
                     "Default native lighting accepted a fabricated/populated probe table or changed output");
    }
    // Solid6 and all source flag bits are literal format fields, not proof of
    // native world type9 ownership or wind/lighting semantics. Mapping follows
    // actual serialized order even when source ordinals are deliberately shuffled.
    {
        auto source = editor.document();
        auto &a = source.entities[1];
        auto &b = source.entities[2];
        a.set_property("solid", "6");
        a.set_property("staticpropflags", "4");
        a.set_property("_resource_import_partition", "sprp13");
        a.set_property("_resource_import_ordinal", "7");
        a.set_property("_resource_import_sha256", std::string(64, 'a'));
        a.set_property("_resource_source_model", "models/source/first.mdl");
        b.set_property("staticpropflags", "84");
        b.set_property("_resource_import_partition", "sprp13");
        b.set_property("_resource_import_ordinal", "2");
        b.set_property("_resource_import_sha256", std::string(64, 'a'));
        a.set_property("_resource_source_sprp13_row", std::string(68, '0') + "0301" + std::string(56, '0'));
        StaticPropDictionary literals;
        require_prop(collect_static_props(source, literals, error), error);
        std::vector<std::uint8_t> disk;
        require_prop(encode_static_prop_dictionary(literals, disk, error), error);
        require_prop(disk[record + 30] == 6 && disk[record + 31] == 4 && disk[record + 64 + 30] == 0 &&
                         disk[record + 64 + 31] == 84,
                     "Static-prop solidity or source flag64 was normalized/discarded");
        StaticPropDictionary read;
        require_prop(validate_static_prop_dictionary(disk, read, error) && read.instances[0].solid == 6 &&
                         read.instances[0].flags == 4 && read.instances[1].flags == 84,
                     "Independent parser lost literal solid6/flags");
        auto provider = model;
        provider.provider_sha256 = std::string(64, 'b');
        StaticPropSerializationDescription mapping;
        require_prop(describe_static_prop_serialization(literals, disk, mapping, error,
                                                        std::span<const StaticPropModelBounds>(&provider, 1)),
                     error);
        require_prop(mapping.instances.size() == 2 && mapping.instances[0].target_ordinal == 0 &&
                         mapping.instances[0].source_ordinal == 7u && mapping.instances[1].target_ordinal == 1 &&
                         mapping.instances[1].source_ordinal == 2u,
                     "Static-prop type9 target ordinal was guessed from source order");
        require_prop(mapping.instances[0].source_model == "models/source/first.mdl" &&
                         mapping.instances[0].target_model == "mdl/private/prop_test.rmdl" &&
                         mapping.instances[0].provider_sha256 == std::string(64, 'b') &&
                         mapping.canonical_payload_sha256.size() == 64 && mapping.unverified_flag_instances == 2,
                     "Static-prop source/private/provider/raw-flag diagnostics lost");
        require_prop(mapping.instances[0].analysis_bounds.has_value() &&
                         mapping.instances[0].bounds_policy.find("unverified") != std::string::npos,
                     "Static-prop analysis bounds lost policy limits");
        const auto old_hash = mapping.canonical_payload_sha256;
        auto changed = disk;
        changed[record + 31] = 20;
        require_prop(!describe_static_prop_serialization(literals, changed, mapping, error) &&
                         mapping.canonical_payload_sha256 == old_hash,
                     "Ordinal mapping accepted actual dictionary drift or changed output on failure");
        // Literal native fields and render endpoints must round-trip without preset restrictions.
        auto subdivisions = literals;
        subdivisions.first_transparent = 1;
        subdivisions.first_alpha_sorted = 1;
        auto untouched = disk;
        require_prop(encode_static_prop_dictionary(subdivisions, untouched, error), "Valid subdivisions rejected");
        std::vector<std::uint8_t> segmented;
        require_prop(encode_static_prop_dictionary(subdivisions, segmented, error,
                                                   StaticPropFormatPolicy::source_render_subdivisions),
                     error);
        require_prop(integer(segmented, counts) == 2 && integer(segmented, counts + 4) == 1 &&
                         integer(segmented, counts + 8) == 1,
                     "Source render boundaries were replaced with allopaque counts");
        StaticPropDictionary segmented_read;
        require_prop(validate_static_prop_dictionary(segmented, segmented_read, error) && untouched == segmented,
                     "Render segmentation changed across writers");
        require_prop(validate_static_prop_dictionary(segmented, segmented_read, error,
                                                     StaticPropFormatPolicy::source_render_subdivisions) &&
                         segmented_read.first_transparent == 1u && segmented_read.first_alpha_sorted == 1u,
                     error);
        require_prop(segmented_read.instances[0].cubemap == 259 && segmented_read.instances[1].cubemap == 65535 &&
                         segmented[record + 34] == 3 && segmented[record + 35] == 1,
                     "Source cubemap did not survive sprp13 to sprp47 conversion");
        auto varied = subdivisions;
        auto &literal = varied.instances[0];
        literal.cubemap = 2048;
        literal.solid = 3;
        literal.skin = 257;
        literal.tint[3] = 128;
        std::vector<std::uint8_t> varied_bytes;
        StaticPropDictionary varied_read;
        require_prop(encode_static_prop_dictionary(varied, varied_bytes, error) &&
                         validate_static_prop_dictionary(varied_bytes, varied_read, error),
                     error);
        const auto &row = varied_read.instances.at(0);
        require_prop(row.cubemap == 2048 && row.solid == 3 && row.skin == 257 && row.tint[3] == 128,
                     "Static-prop fields were normalized");
        untouched = disk;
        StaticPropSerializationDescription groups;
        require_prop(describe_static_prop_serialization(subdivisions, segmented, groups, error,
                                                        std::span<const StaticPropModelBounds>(&provider, 1),
                                                        StaticPropFormatPolicy::source_render_subdivisions),
                     error);
        require_prop(groups.first_transparent == 1 && groups.first_alpha_sorted == 1 &&
                         groups.instances[0].render_group == 0 && groups.instances[1].render_group == 2,
                     "Actual target ordinal render groups were not retained");
        Container source_image;
        source_image.lumps[0x23].bytes = segmented;
        std::vector<std::uint8_t> container_bytes{99};
        require_prop(encode_container(source_image, container_bytes, error),
                     "Container rejected valid render subdivisions");
        require_prop(encode_container(source_image, container_bytes, error, ContainerProfilePolicy::source_analysis),
                     error);
        Container source_roundtrip;
        require_prop(parse_container(container_bytes, source_roundtrip, error) &&
                         source_roundtrip.lumps[0x23].bytes == segmented,
                     "Container lost render subdivisions");
        require_prop(
            parse_container(container_bytes, source_roundtrip, error, ContainerProfilePolicy::source_analysis) &&
                source_roundtrip.lumps[0x23].bytes == segmented,
            "Analysis container changed source prop render partitions");
        auto overlap = subdivisions;
        overlap.first_transparent = 2;
        overlap.first_alpha_sorted = 1;
        require_prop(encode_static_prop_dictionary(overlap, segmented, error,
                                                   StaticPropFormatPolicy::source_render_subdivisions),
                     error);
        require_prop(describe_static_prop_serialization(overlap, segmented, groups, error,
                                                        std::span<const StaticPropModelBounds>(&provider, 1),
                                                        StaticPropFormatPolicy::source_render_subdivisions) &&
                         groups.first_transparent == 2 && groups.first_alpha_sorted == 1 &&
                         groups.instances[1].render_group == 1,
                     "Mixed prop lost its overlapping render ranges");
        // A prop that states no draw range takes the one of its model and skin; a stated one is kept.
        auto drawn = literals;
        drawn.instances[0].render_group.reset();
        drawn.instances[0].skin = 1;
        drawn.instances[1].render_group = 1;
        const auto blended = drawn.instances[0].entity, stated = drawn.instances[1].entity;
        auto passes = provider;
        passes.render_groups = {0, 2, 1};
        resolve_static_prop_providers(drawn, std::span<const StaticPropModelBounds>(&passes, 1));
        require_prop(encode_static_prop_dictionary(drawn, segmented, error), error);
        require_prop(validate_static_prop_dictionary(segmented, read, error) && read.first_alpha_sorted == 0u &&
                         read.first_transparent == 1u && drawn.instances[0].entity == stated &&
                         drawn.instances[1].entity == blended && drawn.instances[1].render_group == 2,
                     "A blended model did not reach the translucent pass");
        require_prop(material_draws_translucent(0x560200a2) && !material_draws_translucent(0x3) &&
                         !material_draws_translucent(0x20),
                     "Translucent material flags changed");
        auto invalid = overlap;
        invalid.first_transparent = 3;
        require_prop(!encode_static_prop_dictionary(invalid, untouched, error,
                                                    StaticPropFormatPolicy::source_render_subdivisions) &&
                         untouched == disk,
                     "Out-of-range render boundary changed output");
        auto duplicate = literals;
        duplicate.instances[1].source_ordinal = 7;
        require_prop(!describe_static_prop_serialization(duplicate, disk, mapping, error) &&
                         mapping.canonical_payload_sha256 == old_hash,
                     "Duplicate source ordinal was accepted as unambiguous");
    }
    // Exercise the real candidate publication path after runtime private-name remapping.
    // This callback substitutes inert component bytes only; it is not an RPAK test.
    const auto output =
        std::filesystem::temp_directory_path() /
        ("resource-static-prop-tests-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    require_prop(std::filesystem::create_directory(output), "Cannot reserve owned static-prop test output");
    CandidateJobOptions job;
    job.asset_isolation = [&](const Document &source, std::string_view, CandidateAssetIsolationOutput &isolated,
                              std::string &, const std::atomic_bool *) {
        isolated.runtime_document = source;
        for (auto &entity : isolated.runtime_document.entities)
            if (entity.property("classname") == "prop_static")
                entity.set_property("model", "mdl/private_remapped/prop_test.rmdl");
        auto bounds = model;
        bounds.model = "mdl/private_remapped/prop_test.rmdl";
        isolated.static_prop_models = {bounds};
        isolated.assets = 1;
        isolated.manifest_json = "{}";
        isolated.files = {{"paks/Win64/test_fixture.rpak", {0x54}}};
        return true;
    };
    CandidateJobResult published;
    require_prop(
        compile_candidate(editor.document(), output / "published", "mp_static_props_test", published, error, job),
        error);
    require_prop(published.receipt_json.find("\"static_prop_instances\":2") != std::string::npos,
                 "Static-prop instance count absent from candidate receipt");
    require_prop(published.published && published.static_prop_instances == 2 && published.static_prop_lighting_ready &&
                     !published.engine_ready && !published.full_physics_parity,
                 "Candidate static-prop publication flags overclaimed readiness or lost instances");
    std::ifstream in(output / "published/mp_static_props_test.bsp", std::ios::binary);
    std::vector<std::uint8_t> disk{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    Container disk_image;
    StaticPropDictionary disk_props;
    require_prop(parse_container(disk, disk_image, error) &&
                     validate_static_prop_dictionary(disk_image.lumps[0x23].bytes, disk_props, error) &&
                     disk_props.models == std::vector<std::string>{"mdl/private_remapped/prop_test.rmdl"},
                 "Published static props retained original source identities after isolation");
    require_prop(disk_image.lumps[0x65].bytes.empty() && disk_image.lumps[0x66].bytes.empty(),
                 "Default lighting invented probe0 instead of native empty mapping fallback");
    require_prop(
        std::any_of(published.warnings.begin(), published.warnings.end(),
                    [](const auto &warning) { return warning.find("neutral lighting fallback") != warning.npos; }),
        "Native fallback limitation was not reported");
    CandidateJobResult failed;
    auto corrupt_job = job;
    corrupt_job.static_prop_lighting = [](const StaticPropDictionary &props, Container &target, std::string &failure,
                                          const std::atomic_bool *) {
        target.lumps[0x65].bytes = {0, 0, 0, 0};
        return bind_static_prop_default_lighting(props, target, failure);
    };
    require_prop(!compile_candidate(editor.document(), output / "invalid_probe", "mp_static_props_test", failed, error,
                                    corrupt_job) &&
                     !failed.published && !std::filesystem::exists(output / "invalid_probe"),
                 "Corrupted probe binding was published or replaced output");
    require_prop(serialize(editor.document(), source_after, error) && source_after == source_before,
                 "Static-prop publication modified the authoring document");
    test_compile_visibility(scene, geometry, image, model);
}
}

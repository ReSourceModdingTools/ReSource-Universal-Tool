// Original regression for the actual native32 ABI correction, not GPU guesses.
#include "modules/ReBuild/map_bsp_source_world_native32.hpp"
#include "foundation/core.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <stdexcept>
namespace rsr::map
{
void make_source_render_binding_test_fixture(Document &, std::shared_ptr<const BspImportRenderAttributes> &);
namespace
{
void need(bool good, const std::string &why)
{
    if (!good)
        throw std::runtime_error(why);
}
}
void test_map_source_world_native32_analysis()
{
    Document document;
    std::shared_ptr<const BspImportRenderAttributes> attrs;
    make_source_render_binding_test_fixture(document, attrs);
    BspSourceRenderBindings bindings;
    std::string error;
    need(build_bsp_source_render_bindings(document, attrs, bindings, error), error);
    SourceWorldRenderAdmission admission;
    admission.source_sha256 = attrs->source_sha256;
    admission.material_receipt_sha256 = std::string(64, 'a');
    admission.private_receipt_sha256 = std::string(64, 'b');
    admission.providers_verified = true;
    for (const auto &mesh : attrs->meshes)
        admission.materials.push_back({mesh.source_material, "test/private/shared_wldc"});
    bsp::Container base;
    bsp::GeometryInfo geometry;
    SourceWorldRenderInfo render;
    need(assemble_source_world_render_analysis(document, bindings, admission, base, geometry, render, error), error);
    // Opaque test payloads exercise ownership preservation only. Native collision
    // validity belongs to the separate collision validator and is not claimed.
    base.lumps[18].bytes = {1, 2, 3, 4};
    base.lumps[19].bytes = {5, 6, 7, 8};
    base.lumps[0].bytes = {'{', '}', 0};
    base.lumps[3].bytes.insert(base.lumps[3].bytes.end(), 12, 0);
    SourceWorldNative32Options options;
    options.wldc_native32_verified = true;
    bsp::Container target;
    SourceWorldNative32Info info;
    need(upgrade_source_world_native32_analysis(document, bindings, admission, base, target, info, error, options),
         error);
    need(info.render.meshes == 4 && info.render.materials == 1 && info.render.compared_vertices == 12 &&
             info.tangent_vertices == 12 && info.original_normals == 12 && info.collision_preserved &&
             !info.source_lighting_preserved && !info.engine_ready && target.lumps[71].bytes.empty() &&
             target.lumps[73].bytes.size() == 12 * 32 && target.lumps[30].bytes.size() == 12 * 24,
         "Native32 correction did not produce the real shader ABI or overclaimed source lighting");
    need(target.lumps[18].bytes == base.lumps[18].bytes && target.lumps[19].bytes == base.lumps[19].bytes &&
             target.lumps[0].bytes == base.lumps[0].bytes && target.lumps[3].bytes == base.lumps[3].bytes,
         "Native32 correction rewrote unrelated owned collision/entity/position data");
    std::vector<std::uint8_t> bytes;
    need(bsp::encode_container(target, bytes, error), error);
    bsp::Container readback;
    need(bsp::parse_container(bytes, readback, error), error);
    SourceWorldNative32Info proof;
    need(validate_source_world_native32_analysis(document, bindings, admission, readback, proof, error, options) &&
             proof.render.compared_vertices == 12,
         error);
    // A tangent the source vertices carry (an Apex import) is kept: it is written across the vertex normal with its
    // own binormal sign in place of the UV direction, and the check then holds the image to that same tangent.
    {
        auto u = [](const std::vector<std::uint8_t> &b, std::size_t p) {
            return std::uint32_t(b.at(p)) | std::uint32_t(b.at(p + 1)) << 8 | std::uint32_t(b.at(p + 2)) << 16 |
                   std::uint32_t(b.at(p + 3)) << 24;
        };
        auto row = [&](const bsp::Container &image, std::size_t index) {
            std::array<double, 3> out{};
            for (std::size_t n = 0; n < 3; ++n)
                out[n] = std::bit_cast<float>(u(image.lumps[30].bytes, index * 12 + n * 4));
            return Vec3{out[0], out[1], out[2]};
        };
        auto across = [](Vec3 n) {
            return normalized(cross(n, std::abs(n.z) < .9 ? Vec3{0, 0, 1} : Vec3{1, 0, 0}));
        };
        // Opposite to the sign the UVs give the first vertex, so a writer that ignores the carried sign is caught.
        const float sign = (u(target.lumps[73].bytes, 28) & 0x80000000u) ? 1.f : -1.f;
        auto carried_document = document;
        for (auto &mesh : carried_document.terrains)
            for (auto &v : mesh.vertices)
            {
                const Vec3 n{v.normal.x, v.normal.y, v.normal.z};
                const auto oblique = across(n) + n * .5;
                v.tangent = {float(oblique.x), float(oblique.y), float(oblique.z), sign};
            }
        bsp::Container carried;
        SourceWorldNative32Info carried_info;
        need(upgrade_source_world_native32_analysis(carried_document, bindings, admission, base, carried, carried_info,
                                                    error, options) &&
                 carried_info.tangent_vertices == 12 && carried.lumps[73].bytes.size() == 12 * 32,
             "Native32 correction refused source tangents: " + error);
        for (std::size_t i = 0; i < 12; ++i)
        {
            const auto packed = u(carried.lumps[73].bytes, i * 32 + 28);
            const auto expected = across(row(carried, u(carried.lumps[73].bytes, i * 32 + 4)));
            need(length(row(carried, packed & 0x7fffffffu) - expected) < 1e-5 &&
                     bool(packed & 0x80000000u) == (sign < 0),
                 "Native32 correction lost the tangent or binormal sign the source vertex carries");
        }
        need(validate_source_world_native32_analysis(carried_document, bindings, admission, carried, carried_info,
                                                     error, options),
             error);
        need(!validate_source_world_native32_analysis(document, bindings, admission, carried, carried_info, error,
                                                      options) &&
                 !validate_source_world_native32_analysis(carried_document, bindings, admission, target, carried_info,
                                                          error, options),
             "Native32 validator did not hold the image to the tangent its source carries");
    }
    auto corrupt = target;
    corrupt.lumps[73].bytes[28] ^= 1;
    proof.tangent_vertices = 777;
    need(!validate_source_world_native32_analysis(document, bindings, admission, corrupt, proof, error, options) &&
             proof.tangent_vertices == 777,
         "Native32 validator admitted escaped tangent ownership or replaced last-good receipt");
    corrupt = target;
    corrupt.lumps[73].bytes[31] ^= 0x80;
    need(!validate_source_world_native32_analysis(document, bindings, admission, corrupt, proof, error, options),
         "Native32 validator admitted wrong tangent handedness");
    corrupt = target;
    corrupt.lumps[73].bytes[20] ^= 1;
    need(!validate_source_world_native32_analysis(document, bindings, admission, corrupt, proof, error, options),
         "Native32 validator admitted wrong atlas UV");
    corrupt = target;
    corrupt.lumps[105].bytes[0] = 0;
    need(!validate_source_world_native32_analysis(document, bindings, admission, corrupt, proof, error, options),
         "Native32 validator admitted invalid realtime light sentinel");
    corrupt = target;
    corrupt.lumps[73].bytes[16] ^= 1;
    need(!validate_source_world_native32_analysis(document, bindings, admission, corrupt, proof, error, options),
         "Native32 source comparison admitted changed RGBA");
    auto declined = options;
    declined.wldc_native32_verified = false;
    info.tangent_vertices = 888;
    need(!upgrade_source_world_native32_analysis(document, bindings, admission, base, target, info, error, declined) &&
             info.tangent_vertices == 888,
         "Unverified shader ABI correction was admitted");
    std::vector<std::uint8_t> unchanged;
    need(bsp::encode_container(target, unchanged, error) && unchanged == bytes,
         "Refused native32 correction replaced last-good candidate");
    std::atomic_bool cancelled{true};
    declined = options;
    declined.cancel = &cancelled;
    need(!upgrade_source_world_native32_analysis(document, bindings, admission, base, target, info, error, declined),
         "Cancelled native32 correction published output");
    // Independent source intervals and a measured native20 sky tail must not be
    // folded into ordinary32 geometry, its atlas, or its cell-reference namespace.
    auto mixed_attrs = std::make_shared<BspImportRenderAttributes>(*attrs);
    auto &sky = mixed_attrs->meshes.back();
    const auto old_stride = sky.vertex_stride;
    std::vector<std::uint8_t> sky_records;
    for (std::size_t v = 0; v < sky.native_vertex_indices.size(); ++v)
        sky_records.insert(sky_records.end(), sky.native_vertex_records.begin() + v * old_stride,
                           sky.native_vertex_records.begin() + v * old_stride + 20);
    sky.native_vertex_records = std::move(sky_records);
    sky.vertex_lump = 71;
    sky.vertex_stride = 20;
    sky.vertex_version = 0;
    sky.mesh_flags = 0x404;
    for (unsigned k = 0; k < 4; ++k)
        sky.mesh_record[24 + k] = std::uint8_t(sky.mesh_flags >> (k * 8));
    std::vector<std::uint8_t> source(2064 + 32 + 28);
    auto put = [](auto &b, std::size_t p, std::uint32_t n) {
        for (unsigned k = 0; k < 4; ++k)
            b[p + k] = std::uint8_t(n >> (k * 8));
    };
    put(source, 0, 0x50534272);
    put(source, 4, 37);
    put(source, 8, 30);
    put(source, 12, 127);
    put(source, 16 + 14 * 16, 2064);
    put(source, 20 + 14 * 16, 32);
    put(source, 2064 + 28, 4);
    put(source, 16 + 123 * 16, 2064 + 32);
    put(source, 20 + 123 * 16, 28);
    for (unsigned i = 0; i < 3; ++i)
        put(source, 2064 + 32 + i * 4, i + 1);
    mixed_attrs->source_bytes = source.size();
    mixed_attrs->source_sha256 = sha256_hex(source);
    auto mixed_document = document;
    mixed_document.entities.front().set_property("_resource_import_sha256", mixed_attrs->source_sha256);
    BspSourceRenderBindings mixed_bindings;
    need(build_bsp_source_render_bindings(mixed_document, mixed_attrs, mixed_bindings, error), error);
    auto categories = std::make_shared<SourceWorldRenderCategories>();
    need(read_source_world_render_categories(source, mixed_bindings, *categories, error), error);
    auto forged = source;
    forged.back() ^= 1;
    SourceWorldRenderCategories ignored;
    need(!read_source_world_render_categories(forged, mixed_bindings, ignored, error),
         "Changed source category bytes escaped pinned identity");
    auto mixed_admission = admission;
    mixed_admission.source_sha256 = mixed_attrs->source_sha256;
    mixed_admission.materials.back().runtime_material = "test/private/sky_wldc";
    SourceWorldNative32Options mixed_options;
    mixed_options.wldc_native32_verified = true;
    mixed_options.special_sky_native20_verified = true;
    mixed_options.categories = categories;
    bsp::Container mixed_base, mixed_target;
    bsp::GeometryInfo mixed_geometry;
    need(assemble_source_world_render_analysis(mixed_document, mixed_bindings, mixed_admission, mixed_base,
                                               mixed_geometry, render, error, mixed_options),
         error);
    need(upgrade_source_world_native32_analysis(mixed_document, mixed_bindings, mixed_admission, mixed_base,
                                                mixed_target, info, error, mixed_options),
         error);
    need(info.tangent_vertices == 9 && mixed_target.lumps[73].bytes.size() == 9 * 32 &&
             mixed_target.lumps[71].bytes.size() == 3 * 20 && mixed_target.lumps[30].bytes.size() == 21 * 12 &&
             mixed_target.lumps[0x78].bytes.size() == 3 * 4,
         "Mixed sky stream or visible-reference ownership was lost");
    need(validate_source_world_native32_analysis(mixed_document, mixed_bindings, mixed_admission, mixed_target, proof,
                                                 error, mixed_options),
         error);
    auto invalid = mixed_target;
    invalid.lumps[71].bytes[16] ^= 1;
    need(!validate_source_world_native32_analysis(mixed_document, mixed_bindings, mixed_admission, invalid, proof,
                                                  error, mixed_options),
         "Mixed sky RGBA tamper escaped source comparison");
    mixed_options.special_sky_native20_verified = false;
    need(upgrade_source_world_native32_analysis(mixed_document, mixed_bindings, mixed_admission, mixed_base, invalid,
                                                proof, error, mixed_options) &&
             invalid.lumps[71].bytes == mixed_target.lumps[71].bytes,
         "Special-sky classification depended on a caller flag instead of source data");
}
}

// Original four-stream source fixture; no game map or third-party code bundled.
#include "modules/ReBuild/map_bsp_import.hpp"
#include "formats/map_project_io.hpp"
#include "foundation/core.hpp"
#include <bit>
#include <cmath>
#include <memory>
#include <stdexcept>
namespace rsr::map
{
namespace
{
using Bytes = std::vector<std::uint8_t>;
void need(bool good, const std::string &why)
{
    if (!good)
        throw std::runtime_error(why);
}
void word(Bytes &b, std::size_t p, std::uint32_t n)
{
    if (b.size() < p + 4)
        b.resize(p + 4);
    for (unsigned i = 0; i < 4; ++i)
        b[p + i] = std::uint8_t(n >> (i * 8));
}
void scalar(Bytes &b, std::size_t p, float n)
{
    word(b, p, std::bit_cast<std::uint32_t>(n));
}
std::uint32_t read(std::span<const std::uint8_t> b, std::size_t p)
{
    return std::uint32_t(b[p]) | std::uint32_t(b[p + 1]) << 8 | std::uint32_t(b[p + 2]) << 16 |
           std::uint32_t(b[p + 3]) << 24;
}
Bytes source_fixture()
{
    std::array<Bytes, 128> lumps;
    const std::string entities = "{\n\"classname\" \"worldspawn\"\n}\n";
    lumps[0] = {entities.begin(), entities.end()};
    lumps[3].resize(36);
    scalar(lumps[3], 12, 64);
    scalar(lumps[3], 28, 64);
    lumps[30].resize(12);
    scalar(lumps[30], 8, 1);
    lumps[14].resize(32);
    word(lumps[14], 28, 4);
    lumps[2].resize(4 * 36);
    lumps[44].resize(16);
    lumps[80].resize(4 * 28);
    lumps[82].resize(4 * 12);
    const std::array<unsigned, 4> streams = {72, 73, 71, 74}, strides = {36, 44, 20, 28};
    std::size_t index_cursor = 0;
    for (unsigned mesh = 0; mesh < 4; ++mesh)
    {
        const auto name = "world/source_" + std::to_string(mesh);
        word(lumps[44], mesh * 4, std::uint32_t(lumps[43].size()));
        lumps[43].insert(lumps[43].end(), name.begin(), name.end());
        lumps[43].push_back(0);
        word(lumps[2], mesh * 36 + 12, mesh);
        word(lumps[2], mesh * 36 + 16, 64);
        word(lumps[2], mesh * 36 + 20, 64);
        lumps[2][mesh * 36 + 35] = std::uint8_t(mesh + 90);
        const auto stride = strides[mesh];
        auto &stream = lumps[streams[mesh]];
        stream.resize(stride * 3);
        for (unsigned v = 0; v < 3; ++v)
        {
            const auto at = v * stride;
            word(stream, at, v);
            scalar(stream, at + 8, v == 1 ? .5f : 0.f);
            scalar(stream, at + 12, v == 2 ? .5f : 0.f);
            for (unsigned c = 0; c < 4; ++c)
                stream[at + 16 + c] = std::uint8_t(16 * (c + 1) + v);
            if (mesh < 2)
            {
                scalar(stream, at + 20, .125f + float(v));
                scalar(stream, at + 24, .75f + float(v));
                scalar(stream, at + 28, 2.25f);
                scalar(stream, at + 32, -3.5f);
            }
            if (mesh == 1 || mesh == 3)
            {
                const auto tangent = mesh == 1 ? 36 : 20;
                word(stream, at + tangent, 0xffffffff);
                word(stream, at + tangent + 4, 0x76543210);
            }
        }
        const auto mp = mesh * 28, sp = mesh * 12;
        word(lumps[80], mp, std::uint32_t(index_cursor));
        lumps[80][mp + 4] = mesh == 1 ? 2 : 1;
        lumps[80][mp + 22] = std::uint8_t(mesh);
        word(lumps[80], mp + 24, 0x80010000u | (mesh << 9));
        lumps[82][sp] = std::uint8_t(mesh);
        lumps[82][sp + 2] = mesh < 2 ? 7 : 255;
        lumps[82][sp + 3] = mesh < 2 ? 0 : 255;
        lumps[82][sp + 4] = lumps[82][sp + 5] = 255;
        if (mesh == 1)
        {
            lumps[79].insert(lumps[79].end(), {0, 0, 0, 0, 0, 0});
            index_cursor += 3;
        }
        lumps[79].insert(lumps[79].end(), {0, 0, 2, 0, 1, 0});
        index_cursor += 3;
    }
    Bytes out(2064);
    word(out, 0, 0x50534272);
    word(out, 4, 37);
    word(out, 8, 30);
    word(out, 12, 127);
    for (unsigned id = 0; id < 128; ++id)
    {
        word(out, 16 + id * 16, std::uint32_t(out.size()));
        word(out, 20 + id * 16, std::uint32_t(lumps[id].size()));
        if (id == 2 || id == 72 || id == 73)
            word(out, 24 + id * 16, 1);
        out.insert(out.end(), lumps[id].begin(), lumps[id].end());
    }
    return out;
}
void resign(Bytes &bytes)
{
    const auto hash = sha256_hex(std::span<const std::uint8_t>(bytes).first(bytes.size() - 32));
    auto digit = [](char c) {
        return unsigned(c >= 'a' ? c - 'a' + 10 : c - '0');
    };
    for (unsigned i = 0; i < 32; ++i)
        bytes[bytes.size() - 32 + i] = std::uint8_t(digit(hash[i * 2]) * 16 + digit(hash[i * 2 + 1]));
}
}
void test_map_bsp_import_render_attributes()
{
    const auto source = source_fixture();
    Document document;
    BspImportReport report;
    BspImportRenderAttributes attrs;
    std::string error;
    need(import_titanfall2_bsp(source, document, report, error, &attrs), error);
    need(attrs.source_sha256 == sha256_hex(source) && attrs.source_bytes == source.size() &&
             attrs.source_version == 37 && attrs.source_revision == 30 && attrs.meshes.size() == 4 &&
             report.degenerate_triangles == 1,
         "Source-render collection lost source identity or degenerate ordinal accounting");
    need(validate_bsp_import_render_document(document, attrs, error), error);
    for (unsigned mesh = 0; mesh < 4; ++mesh)
    {
        const auto &m = attrs.meshes[mesh];
        need(m.object == document.terrains[mesh].id && m.source_mesh == mesh && m.source_sort == mesh &&
                 m.source_texture == mesh && m.mesh_flags == (0x80010000u | (mesh << 9)) &&
                 m.source_material == "world/source_" + std::to_string(mesh),
             "Source-render provenance/unknown flags changed");
        need(m.source_triangle_ordinals == std::vector<std::uint32_t>{mesh == 1 ? 1u : 0u},
             "Source-render retained triangle ordinal does not address the original mesh");
        const auto stream_offset = read(source, 16 + m.vertex_lump * 16);
        for (std::size_t v = 0; v < m.native_vertex_indices.size(); ++v)
        {
            const auto index = m.native_vertex_indices[v];
            need(std::equal(m.native_vertex_records.begin() + v * m.vertex_stride,
                            m.native_vertex_records.begin() + (v + 1) * m.vertex_stride,
                            source.begin() + stream_offset + std::size_t(index) * m.vertex_stride),
                 "Source-render native record was normalized or discarded");
            BspImportRenderVertex decoded;
            need(decode_import_render_vertex(m, v, decoded, error), error);
            need(decoded.source_position == index && decoded.source_normal == 0 &&
                     decoded.color == document.terrains[mesh].vertices[v].color,
                 "Source-render local mapping/color differs from editable vertex order");
            if (mesh < 2)
                need(decoded.lightmap_uv && (*decoded.lightmap_uv)[0] == .125f + index &&
                         (*decoded.lightmap_uv)[1] == .75f + index &&
                         decoded.lightmap_step == std::optional<std::array<float, 2>>{{2.25f, -3.5f}},
                     "Lit source lightmap UV/step was omitted or altered");
            else
                need(!decoded.lightmap_uv && !decoded.lightmap_step, "Unlit source received invented lightmap UVs");
            if (mesh == 1 || mesh == 3)
                need(decoded.raw_tangent_refs == std::optional<std::array<std::int32_t, 2>>{{-1, 0x76543210}},
                     "Source tangent references changed sign or were interpreted");
            else
                need(!decoded.raw_tangent_refs, "Source tangent references were invented");
        }
    }
    Bytes encoded;
    need(encode_bsp_import_render_attributes(attrs, encoded, error), error);
    need(encoded.size() > 96 && std::string(encoded.begin(), encoded.begin() + 8) == "RSERATTR" &&
             read(encoded, 8) == 1 && read(encoded, 12) == 37 && read(encoded, 60) == 4,
         "Source-render wire header differs from the original versioned profile");
    BspImportRenderAttributes readback;
    need(parse_bsp_import_render_attributes(encoded, readback, error) &&
             validate_bsp_import_render_document(document, readback, error),
         error);
    Bytes roundtrip;
    need(encode_bsp_import_render_attributes(readback, roundtrip, error) && roundtrip == encoded,
         "Source-render independent readback is not byte-exact");
    std::string project;
    Document reopened;
    need(serialize_project(document, project, error) && parse_project(project, reopened, error) &&
             validate_bsp_import_render_document(reopened, readback, error),
         error);
    reopened.terrains[0].materials[0] = "world/private/material_remap";
    need(validate_bsp_import_render_document(reopened, readback, error),
         "Material path remapping incorrectly invalidates source render attributes");
    reopened.terrains[0].vertices[0].position.x += 1;
    need(!validate_bsp_import_render_document(reopened, readback, error),
         "Stale source lightmap UVs were admitted after geometry edits");
    // Decimal JSON must roundtrip native float32-derived doubles exactly. The
    // default fast JSON number parser may perturb tiny authored normal/UV values
    // by one double ULP, invalidating a genuine source digest without user edits.
    auto precise = document;
    auto corpus = make_flat_terrain_grid(31, 31, 16, "world/precision");
    corpus.id = document.terrains[0].id;
    std::uint32_t seed = 0x5ac37e21u;
    for (auto &v : corpus.vertices)
    {
        seed = seed * 1664525u + 1013904223u;
        v.normal = {double(std::bit_cast<float>(0xb3000000u | (seed & 0x7fffffu))), 1,
                    double(std::bit_cast<float>(0x33000000u | ((seed >> 3) & 0x7fffffu)))};
        v.uv = {double(std::bit_cast<float>(0x3e000000u | (seed & 0x7fffffu))),
                double(std::bit_cast<float>(0x41000000u | ((seed >> 5) & 0x7fffffu)))};
    }
    precise.terrains = {corpus};
    const auto exact_digest = imported_mesh_geometry_sha256(corpus);
    std::string precise_json;
    Document precise_roundtrip;
    need(serialize_project(precise, precise_json, error) && parse_project(precise_json, precise_roundtrip, error),
         error);
    need(imported_mesh_geometry_sha256(precise_roundtrip.terrains[0]) == exact_digest,
         "Project JSON precision changed source float-derived normal/UV bits");
    auto sentinel = attrs;
    sentinel.source_sha256 = std::string(64, 'a');
    const auto saved = sentinel.source_sha256;
    auto refuse = [&](Bytes bad) {
        need(!parse_bsp_import_render_attributes(bad, sentinel, error) && !error.empty() &&
                 sentinel.source_sha256 == saved && sentinel.meshes.size() == 4,
             "Refused source-render readback changed caller output");
    };
    auto bad = encoded;
    bad[encoded.size() / 2] ^= 1;
    refuse(bad);
    bad = encoded;
    word(bad, 104, 0xffffffff);
    resign(bad);
    refuse(bad);
    bad = encoded;
    word(bad, 96, 0x80010600);
    resign(bad);
    refuse(bad);
    bad = encoded;
    bad.pop_back();
    refuse(bad);
    auto malformed = attrs;
    malformed.meshes[0].vertex_stride = 44;
    Bytes output = {7, 8, 9};
    need(!encode_bsp_import_render_attributes(malformed, output, error) && output == Bytes({7, 8, 9}),
         "Invalid source-render producer partially replaced bytes");
    malformed = attrs;
    malformed.meshes[0].native_vertex_indices[1] = malformed.meshes[0].native_vertex_indices[0];
    need(!encode_bsp_import_render_attributes(malformed, output, error) && output == Bytes({7, 8, 9}),
         "Duplicate native provenance was accepted");
    auto invalid_source = source;
    word(invalid_source, 4, 47);
    const auto original_source_sha = attrs.source_sha256;
    const auto original_report_sha = report.source_sha256;
    const auto original_geometry = imported_mesh_geometry_sha256(document.terrains[0]);
    need(!import_titanfall2_bsp(invalid_source, document, report, error, &attrs) &&
             attrs.source_sha256 == original_source_sha && report.source_sha256 == original_report_sha &&
             imported_mesh_geometry_sha256(document.terrains[0]) == original_geometry,
         "Refused render-preserving import partially replaced outputs");
}
// Shared authored fixture only; keeps consumer tests tied to the real importer
// rather than constructing a second, possibly inconsistent attribute parser.
void make_source_render_binding_test_fixture(Document &document,
                                             std::shared_ptr<const BspImportRenderAttributes> &attributes)
{
    const auto source = source_fixture();
    BspImportReport report;
    auto mutable_attributes = std::make_shared<BspImportRenderAttributes>();
    std::string error;
    need(import_titanfall2_bsp(source, document, report, error, mutable_attributes.get()), error);
    attributes = std::move(mutable_attributes);
}
}

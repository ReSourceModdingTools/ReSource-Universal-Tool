#include "foundation/core.hpp"
#include "foundation/guid.hpp"
#include "formats/material.hpp"
namespace rsr
{
std::string material_report(const Package &);
ExportResult export_material(const Package &, const Asset &);
namespace
{
void write_value(Bytes &b, std::size_t at, std::uint64_t value, std::size_t n = 4)
{
    for (std::size_t i = 0; i < n; ++i)
        b.at(at + i) = static_cast<std::uint8_t>(value >> (8 * i));
}
Package material_fixture()
{
    Package p;
    p.format = "rpak";
    p.version = 8;
    p.storage = rsr::fixture_storage(512);
    p.segments.push_back({0, 512});
    auto &b = rsr::fixture_bytes(p.storage);
    Asset a;
    a.index = 0;
    a.guid = 0x777;
    a.type = "matl";
    a.version = 15;
    a.header = {16, 256};
    a.data = {272, 0};
    p.assets.push_back(a);
    write_value(b, 32, a.guid, 8);
    write_value(b, 44, 400);
    write_value(b, 104, 0x888, 8);
    write_value(b, 116, 320);
    write_value(b, 124, 336);
    write_value(b, 128, 1, 2);
    write_value(b, 258, 4, 1);
    write_value(b, 276, 300);
    write_value(b, 280, 16);
    write_value(b, 320, 0x111, 8);
    const std::string name = "material/example_sknp.rpak";
    std::copy(name.begin(), name.end(), b.begin() + 400);
    return p;
}
void demand(bool yes, const char *why)
{
    if (!yes)
        throw Error(std::string("Material selftest: ") + why);
}
}
void test_material()
{
    auto p = material_fixture();
    auto report = material_report(p);
    demand(report.find("resource-material-report-v1") != std::string::npos, "schema");
    demand(report.find("\"shader_type\":\"sknp\"") != std::string::npos, "shader family");
    demand(report.find("\"shader_set\":\"0x0000000000000888\"") != std::string::npos, "shader identity");
    demand(report.find("\"uber_bytes\":16") != std::string::npos, "Uber byte extent");
    demand(report.find("\"texture_guids\":{\"0\":\"0x0000000000000111\"}") != std::string::npos,
           "texture slot identities and holes");
    auto exported = export_material(p, p.assets[0]);
    demand(exported.files.size() == 2, "JSON plus Uber");
    demand(exported.files[0].path == "material/example_sknp.json",
           "full stored path preserved without duplicated prefix/suffix");
    demand(exported.files[1].bytes.size() == 16, "exact Uber export");
    const std::string json(exported.files[0].bytes.begin(), exported.files[0].bytes.end());
    demand(json.find("\"$textures\":{\"0\":\"0x0000000000000111\"}") != std::string::npos, "native texture identities");
    demand(json.find("\"nativeDXStates\":[") != std::string::npos, "both native render states preserved");
    auto rejects = [&](Package test) {
        bool rejected = false;
        try
        {
            (void)material_report(test);
        }
        catch (const Error &)
        {
            rejected = true;
        }
        demand(rejected, "malformed material accepted");
    };
    auto alter = [&](std::size_t at, std::uint64_t value, std::size_t n = 4) {
        auto q = material_fixture();
        write_value(rsr::fixture_bytes(q.storage), at, value, n);
        rejects(std::move(q));
    };
    alter(32, 0, 8);
    alter(258, 255, 1);
    alter(116, 504);
    alter(124, 335);
    alter(124, 312);
    alter(280, 0xffffffffU);
    alter(276, 510);
    alter(44, 512);
    alter(128, 3, 2);
    auto unsupported = material_fixture();
    unsupported.assets[0].version = 16;
    rejects(std::move(unsupported));
    // One bounded fixture per declared storage profile, with sentinel render
    // state fields to catch profile-offset or blend-target-count mistakes.
    auto native_profile = [&](unsigned version, unsigned header, bool snapshot) {
        Package q;
        q.format = "rpak";
        q.storage = rsr::fixture_storage(2048);
        q.segments.push_back({0, 2048});
        auto &b = rsr::fixture_bytes(q.storage);
        Asset a;
        a.index = 0;
        a.type = "matl";
        a.version = version;
        a.header = {16, header};
        a.data = {400, 0};
        a.guid = 0x1234;
        std::string name = "material/profile_rgbs.rpak";
        if (version == 12)
        {
            name = "legacy/paint";
            a.guid = string_to_guid("material/legacy/paint_skn.rpak");
        }
        q.assets.push_back(a);
        write_value(b, 32, a.guid, 8);
        write_value(b, 44, 1000);
        std::copy(name.begin(), name.end(), b.begin() + 1000);
        const unsigned h = 16, shader = version == 12 ? 144 : 88, handles = version == 12 ? 152 : 96,
                       streamed = version == 12 ? 160 : 104;
        write_value(b, h + shader, 0x9988, 8);
        write_value(b, h + handles + 4, 700);
        write_value(b, h + streamed + 4, 708);
        write_value(b, 700, 0x4444, 8);
        write_value(b, 404, 800);
        write_value(b, 408, 4);
        write_value(b, 800, 0xabcdef01);
        if (version == 12)
        {
            write_value(b, h + 80, 0x1111);
            write_value(b, h + 112, 0x2222);
            write_value(b, h + 80 + 16, 0xabcd);
            write_value(b, h + 200, 63, 2);
        }
        else if (!snapshot)
        {
            write_value(b, h + 144, 0x3333);
            write_value(b, h + 200 + 2, 10, 1);
            write_value(b, h + 114, 64, 2);
        }
        else
        {
            write_value(b, h + 158, 10, 1);
            write_value(b, h + 8, 0x4567, 8);
            write_value(b, h + 184 + 4, 400);
            q.assets[0].data = {};
            Asset state;
            state.index = 1;
            state.guid = 0x4567;
            state.type = "msnp";
            state.version = 1;
            state.header = {1100, 64};
            q.assets.push_back(state);
            write_value(b, 1100, 0x5555);
            write_value(b, 1132, 0x66);
        }
        return q;
    };
    {
        auto q = native_profile(12, 208, false);
        auto result = export_material(q, q.assets[0]);
        demand(result.files[0].path == "material/legacy/paint_skn.json", "legacy suffix verified against native GUID");
        std::string value(result.files[0].bytes.begin(), result.files[0].bytes.end());
        demand(value.find("\"blendStates\":[\"0x1111\",\"0x0\",\"0x0\",\"0x0\"]") != std::string::npos,
               "v12 four targets exact");
        demand(value.find("\"blendStateMask\":\"0xabcd\"") != std::string::npos, "v12 mask offset");
        demand(value.find("0x2222") != std::string::npos, "v12 second render state");
        q.assets[0].guid++;
        write_value(rsr::fixture_bytes(q.storage), 32, q.assets[0].guid, 8);
        rejects(std::move(q));
    }
    for (unsigned version = 16; version <= 23; ++version)
    {
        auto q = native_profile(version, version <= 21 ? 240 : 256, false);
        auto result = export_material(q, q.assets[0]);
        std::string value(result.files[0].bytes.begin(), result.files[0].bytes.end());
        demand(result.files[0].path == "material/profile_rgbs.json", "later full name");
        demand(value.find("\"shaderType\":\"rgbs\"") != std::string::npos, "later RGBS family");
        demand(value.find("0x3333") != std::string::npos, "later single render state");
        demand(result.files[1].bytes.size() == 4, "later exact CPU extent");
        const auto preview = material_preview_info(q, q.assets[0]);
        demand(preview.shader_family == "rgbs" && preview.shader_set == 0x9988 && preview.render_states.size() == 1 &&
                   preview.render_states[0].targets == 8 && preview.render_states[0].blend_states[0] == 0x3333 &&
                   preview.uber == result.files[1].bytes,
               "shared profile-neutral renderer values");
    }
    for (const bool whole : {true, false})
    {
        auto q = native_profile(16, 240, false);
        auto &bytes = rsr::fixture_bytes(q.storage);
        const std::string stored = "profile_rgbs", full = stored + (whole ? "" : "_rgbs");
        std::copy_n((stored + std::string(20, '\0')).begin(), stored.size() + 20, bytes.begin() + 1000);
        q.assets[0].guid = string_to_guid("material/" + full + ".rpak");
        write_value(bytes, 32, q.assets[0].guid, 8);
        demand(export_material(q, q.assets[0]).files[0].path == "material/" + full + ".json",
               "a stored name that has its suffix already gets no second one");
    }
    for (unsigned size : {192u, 200u})
    {
        auto q = native_profile(23, size, true);
        auto result = export_material(q, q.assets[0]);
        std::string value(result.files[0].bytes.begin(), result.files[0].bytes.end());
        demand(value.find("0x5555") != std::string::npos, "snapshot linked render state");
        demand(result.files[1].bytes.size() == 4, "snapshot inline CPU fallback");
        const auto snapshot_asset = q.assets.back();
        q.assets.pop_back();
        Package companion;
        companion.format = "rpak";
        companion.storage = q.storage;
        companion.segments = q.segments;
        companion.assets.push_back(snapshot_asset);
        const std::array<Package, 2> loaded = {q, companion};
        const auto preview = material_preview_info(loaded, q, q.assets[0]);
        demand(preview.render_states.size() == 1 && preview.render_states[0].blend_states[0] == 0x5555 &&
                   preview.render_states[0].blend_mask == 0x66,
               "shared facade resolves actual cross-package snapshot");
        auto unresolved = export_material(q, q.assets[0]);
        std::string absent(unresolved.files[0].bytes.begin(), unresolved.files[0].bytes.end());
        demand(absent.find("\"nativeDXStates\":[]") != std::string::npos && !unresolved.warnings.empty(),
               "unloaded snapshot remains absent and explained");
    }

    auto empty = material_fixture();
    write_value(rsr::fixture_bytes(empty.storage), 320, 0, 8);
    demand(material_report(empty).find("\"texture_guids\":{}") != std::string::npos, "required empty texture map");
}
}

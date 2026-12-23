#include "modules/ReBuild/map_tf2_s3_lighting.hpp"
#include "foundation/core.hpp"
#include "modules/ReBuild/map_lightmap_format.hpp"
#include "formats/map_worldlight_rows.hpp"
#include <array>
#include <iostream>

namespace rsr::map
{
int test_tf2_s3_lighting()
{
    Bytes source(2064);
    auto put = [&](std::size_t at, std::uint32_t n) {
        for (unsigned i = 0; i < 4; ++i)
            source.at(at + i) = std::uint8_t(n >> (8 * i));
    };
    auto add = [&](unsigned id, unsigned size, unsigned version = 0) {
        const auto start = source.size();
        put(16 + id * 16, std::uint32_t(start));
        put(20 + id * 16, size);
        put(24 + id * 16, version);
        source.resize(start + size);
        return start;
    };
    put(0, 0x50534272);
    put(4, 37);
    put(12, 127);
    const auto headers = add(83, 16, 1);
    put(headers, 1);
    put(headers + 4, 0x00040004);
    put(headers + 8, 1);
    put(headers + 12, 0x00040008);
    source.at(add(98, 48 * 8) + 383) = 77;
    const auto rt = add(105, 48 * 9);
    for (unsigned p : {0u, 16u * 9})
    {
        const unsigned n = p ? 32 : 16;
        for (unsigned i = 0; i < n; ++i)
        {
            put(rt + p + i * 4, 0x00ffffc0);
            put(rt + p + n * 4 + i * 4, 0x7f0000ff);
        }
    }
    const auto table = add(122, 126);
    put(add(54, 112, 3) + 52, 1);
    const auto sh = add(101, 48);
    put(sh, 8192);
    source.at(sh + 32) = 255;
    put(add(102, 8) + 4, 0xffffffffu);
    const auto node = add(103, 8);
    put(node, 3);
    put(node + 4, 1);
    const auto ref = add(104, 20);
    source.at(add(42, 16) + 15) = 61;
    source.at(add(5, 36) + 35) = 7;

    bsp::Container target;
    target.lumps[3].bytes = {9};
    Tf2S3LightingReport report;
    std::string error;
    constexpr std::array<std::uint32_t, 2> order{1, 0};
    if (!convert_tf2_s3_lighting(source, target, report, error, order))
        throw Error(error);
    const auto &lumps = target.lumps;
    const View result{lumps[105].bytes};
    if (report.pages != 2 || result.size() != 312 || result.u32(104) != 0x00ffffc0 || result.u8(64) != 255 ||
        result.u8(88) != 127 || result.u8(103) || lumps[83].version || lumps[98].bytes.at(383) != 0 ||
        lumps[54].version != 0 || View{lumps[102].bytes}.u32(0) != 0xffffffffu || report.transcoded_lobes != 1 ||
        View{lumps[101].bytes}.u16(0) != 4096 || lumps[42].bytes.at(15) != 61 || lumps[5].bytes.at(35) != 7 ||
        lumps[3].bytes.at(0) != 9)
        throw Error("Direct lighting conversion regression");
    put(ref + 12, 1);
    target.lumps[98].bytes = {99};
    if (convert_tf2_s3_lighting(source, target, report, error) || error.empty() || target.lumps[98].bytes != Bytes{99})
        throw Error("Invalid probe committed partial lighting");
    put(ref + 12, 0);
    for (unsigned ambient = 0; ambient <= 2; ++ambient)
    {
        const auto lights = add(54, (ambient + 4) * 112, 3);
        for (unsigned i = 0; i < ambient + 4; ++i)
            put(lights + i * 112 + 52, i < ambient ? 5 : 2);
        put(table, 0x00010000);
        put(table + 4, 0x00030002);
        constexpr unsigned selectors = (1u << 6) | (2u << 12) | (3u << 18);
        put(rt, selectors);
        if (!convert_tf2_s3_lighting(source, target, report, error, order))
            throw Error(error);
        if (View{target.lumps[105].bytes}.u32(0) != selectors || report.placeholder_slots ||
            View{target.lumps[122].bytes}.u32(4) != 0x00030002)
            throw Error("Ambient prefix changed encoded light handles");
        if (ambient)
        {
            put(lights + ambient * 112 + 52, 3);
            if (!convert_tf2_s3_lighting(source, target, report, error, order))
                throw Error(error);
            if (View{target.lumps[105].bytes}.u32(0) != (selectors | 63u) || report.placeholder_slots != 48 ||
                target.lumps[98].bytes.at(67) != 255 || target.lumps[98].bytes.at(383) != 255)
                throw Error("Sun was routed through local lighting or displaced a spotlight");
        }
        put(table + 4, 0x00040002);
        if (convert_tf2_s3_lighting(source, target, report, error, order) || error.empty())
            throw Error("Accepted realtime handle outside non-ambient light range");
        put(table + 4, 0x00030002);
    }
    // Parented lights: 1 ambient row, 1 sun row, then local rows. Identity transform at the brush model origin.
    {
        const auto lights = add(54, 4 * 112, 3);
        for (unsigned i = 0; i < 4; ++i)
            put(lights + i * 112 + 52, i == 0 ? 5 : i == 1 ? 3 : 2);
        put(table, 0);
        put(table + 4, 0);
        put(rt, 0x00ffffc0);
        add(14, 2 * 32);
        const auto parent = add(55, 76, 3);
        for (unsigned axis = 0; axis < 3; ++axis)
            put(parent + axis * 20, 0x3f800000);
        put(parent + 68, 0xbf800000);
        put(parent + 72, 0x00030001);
        // Rows that name a brush model the output does not have are left out.
        target.lumps[14].bytes.assign(64, 0);
        if (!convert_tf2_s3_lighting(source, target, report, error, order))
            throw Error(error);
        if (!target.lumps[55].bytes.empty())
            throw Error("Kept a parented world light without its brush model");
        target.lumps[14].bytes.assign(2 * 64, 0);
        if (!convert_tf2_s3_lighting(source, target, report, error, order))
            throw Error(error);
        const View row{target.lumps[55].bytes};
        if (target.lumps[55].version != 0 || row.size() != 76 || row.u32(72) != 0x00030001 ||
            !target.lumps[85].bytes.empty())
            throw Error("Parented world light conversion regression");
        // Ambient light row, missing light row, missing brush model.
        for (auto link : {0x00000001u, 0x00040001u, 0x00030002u})
        {
            put(parent + 72, link);
            if (convert_tf2_s3_lighting(source, target, report, error, order) || error.empty())
                throw Error("Accepted a parented world light with an invalid reference");
        }
        put(parent + 72, 0x00030001);
        put(parent, 0x40000000);
        if (convert_tf2_s3_lighting(source, target, report, error, order) || error.empty())
            throw Error("Accepted a scaled parented world light matrix");
        put(parent, 0x3f800000);
        // Probe light 2 is row 3; there is no light 3 after the ambient row.
        put(sh + 36, 2);
        if (!convert_tf2_s3_lighting(source, target, report, error, order))
            throw Error(error);
        put(sh + 36, 3);
        if (convert_tf2_s3_lighting(source, target, report, error, order) || error.empty())
            throw Error("Accepted a probe light past the last non-ambient row");
        put(sh + 36, 0);
    }
    // Pages of 5x3 and 8x4 texels: visibility blocks past the edge repeat the last column and row.
    {
        const auto pages = add(83, 16, 1);
        put(pages, 1);
        put(pages + 4, 0x00030005);
        put(pages + 8, 1);
        put(pages + 12, 0x00040008);
        add(98, 47 * 8);
        const auto odd = add(105, 47 * 9);
        for (unsigned i = 0; i < 15; ++i)
        {
            put(odd + i * 4, 0xffffffffu);
            put(odd + 60 + i * 4, i % 5 == 4 ? 255 : 0);
        }
        for (unsigned i = 0; i < 32; ++i)
            put(odd + 15 * 9 + i * 4, 0xffffffffu);
        if (!convert_tf2_s3_lighting(source, target, report, error, order))
            throw Error(error);
        const View out{target.lumps[105].bytes}, lists{target.lumps[122].bytes};
        if (out.size() != 15 * 4 + 32 * 5 / 2 + 32 * 13 / 2 || out.u16(60) != 0 || out.u16(76) != 0xffff ||
            out.u32(140) != 0xffffffffu)
            throw Error("Lightmap page with a partial block was not padded");
        // The source table lists light 0 only; lights 1 and 2 follow on their own page.
        if (lists.size() != 2 * 126 || lists.u32(126) != 0x00020001 || lists.u16(130))
            throw Error("Real time light pages do not list every light");
    }
    // A chain of split nodes: row 2n + 1 is a leaf and row 2n + 2 splits again.
    for (unsigned depth : {lightmap_format().probe_tree_depth, lightmap_format().probe_tree_depth + 1})
    {
        const auto chain = add(103, (2 * depth + 1) * 8);
        for (unsigned i = 0; i < 2 * depth + 1; ++i)
            put(chain + i * 8, i % 2 || i == 2 * depth ? 3 : (i + 1) << 2);
        put(chain + 2 * depth * 8 + 4, 1);
        const bool accepted = convert_tf2_s3_lighting(source, target, report, error, order);
        if (accepted != (depth == lightmap_format().probe_tree_depth))
            throw Error("Probe tree depth limit regression: " + error);
    }
    // Baked falloff equals the falloff of the realtime row the game builds.
    for (bool inverse_square : {false, true})
        for (double fraction : {0.1, 0.4, 0.5, 0.9})
        {
            const worldlights::AuthoredLight light{800, fraction, inverse_square, false};
            worldlights::Record row{};
            row.type = 1;
            worldlights::set_falloff(row, light.radius, light.half_fraction, inverse_square);
            if (!worldlights::valid_falloff(row))
                throw Error("Authored falloff was rejected");
            const auto gpu = worldlights::convert(row, 0);
            for (double d : {1., 200., 400., 799., 900.})
            {
                const double t = std::min(1., d * gpu.inverse_radius);
                const double expected = std::max(0., 1 + gpu.linear * t + gpu.quadratic * t * t);
                if (!inverse_square && std::abs(worldlights::falloff(light, d) - expected) > 1e-5)
                    throw Error("Baked and realtime light falloff differ");
            }
            if (worldlights::falloff(light, 900) != 0)
                throw Error("Light passes its range");
        }
    // A light without a readable position gets no index and does not shift the others.
    {
        Document document;
        auto light = [&](const char *origin, const char *tweakable) {
            Entity entity;
            entity.set_property("classname", "light");
            entity.set_property("origin", origin);
            entity.set_property("script_tweakable", tweakable);
            document.entities.push_back(entity);
        };
        light("0 0 0", "0");
        light("broken", "1");
        light("1 2 3", "1");
        light("4 5 6", "1");
        const auto indices = worldlights::tweak_indices(document);
        if (indices[0] || indices[1] || indices[2] != 0u || indices[3] != 1u)
            throw Error("Tweak light index differs from the light table order");
    }
    put(20 + 105 * 16, 431);
    if (convert_tf2_s3_lighting(source, target, report, error))
        throw Error("Accepted short realtime plane");
    std::cout << "{\"passed\":true}\n";
    return 0;
}
}

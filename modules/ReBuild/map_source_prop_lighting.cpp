// Original implementation of the source prop lighting.
// TF2 and S3 source prop lighting.
#include <limits>
#include "modules/ReBuild/map_source_prop_lighting.hpp"
#include "modules/ReBuild/map_tf2_s3_lighting.hpp"
#include "foundation/core.hpp"
#include "modules/ReBuild/map_apex_lightprobes.hpp"
#include "formats/map_worldlight_rows.hpp"
#include <iostream>
#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>
namespace rsr::map
{
namespace
{
using Data = std::span<const std::uint8_t>;
void need(bool value, const char *why)
{
    if (!value)
        throw std::runtime_error(why);
}
std::uint32_t u32(Data b, std::size_t p)
{
    need(p <= b.size() && b.size() - p >= 4, "Truncated source prop-lighting integer");
    return std::uint32_t(b[p]) | std::uint32_t(b[p + 1]) << 8 | std::uint32_t(b[p + 2]) << 16 |
           std::uint32_t(b[p + 3]) << 24;
}
std::int16_t i16(Data b, std::size_t p)
{
    need(p <= b.size() && b.size() - p >= 2, "Truncated source probe coefficient");
    const auto n = std::uint16_t(b[p]) | std::uint16_t(b[p + 1]) << 8;
    return std::int16_t(n);
}
void put(std::vector<std::uint8_t> &b, std::uint32_t n)
{
    for (unsigned k = 0; k < 4; ++k)
        b.push_back(std::uint8_t(n >> (k * 8)));
}
std::int16_t packed_short(double value)
{
    return std::int16_t(std::clamp(std::nearbyint(value), -32768., 32767.));
}
void store_short(std::vector<std::uint8_t> &bytes, std::size_t at, std::int16_t value)
{
    const auto bits = std::uint16_t(value);
    bytes[at] = std::uint8_t(bits);
    bytes[at + 1] = std::uint8_t(bits >> 8);
}
// TF2's loader copies signed RGB xyz/bias lobes directly. Both native pixel
// programs evaluate max(dot(normal,xyz)+bias,0). S3 instead applies
// F before publishing: q=min(length(xyz)/bias,2); xyz*=q;
// bias=(2-q)*length(xyz), when length(xyz)^2>bias^2.
// Its inverse below preserves the source lobe across that additional target
// loader transform. The common scale cancels.
void transcode_probes(std::vector<std::uint8_t> &bytes, SourcePropLightingReport &report)
{
    for (std::size_t probe = 0; probe < bytes.size() / 48; ++probe)
        for (unsigned channel = 0; channel < 3; ++channel)
        {
            const auto at = probe * 48 + channel * 8;
            std::array<double, 4> desired;
            for (unsigned lane = 0; lane < 4; ++lane)
                desired[lane] = i16(bytes, at + lane * 2);
            const double a = std::sqrt(desired[0] * desired[0] + desired[1] * desired[1] + desired[2] * desired[2]),
                         b = desired[3];
            if (a <= std::abs(b))
                continue;
            need(b >= 0,
                 "Source probe has a directional negative-bias lobe not representable by S3's native normalization");
            const double pre_length = (a + b) * .5, ratio = pre_length / a;
            for (unsigned lane = 0; lane < 3; ++lane)
                store_short(bytes, at + lane * 2, packed_short(desired[lane] * ratio));
            store_short(bytes, at + 6, packed_short(pre_length * pre_length / a));
            ++report.transcoded_lobes;
            // Measure only unavoidable signed16/native float rounding, in decoded units.
            std::array<float, 4> actual;
            for (unsigned lane = 0; lane < 4; ++lane)
                actual[lane] = float(i16(bytes, at + lane * 2)) * (1.f / float(ApexProbeProfile::sh_unit));
            const float length_squared = (actual[0] * actual[0] + actual[1] * actual[1]) + actual[2] * actual[2];
            if (length_squared > actual[3] * actual[3])
            {
                const float length = std::sqrt(length_squared), q = std::min(length / actual[3], 2.f);
                for (unsigned lane = 0; lane < 3; ++lane)
                    actual[lane] *= q;
                actual[3] = (2.f - q) * length;
            }
            for (unsigned lane = 0; lane < 4; ++lane)
            {
                const auto decoded = packed_short(double(actual[lane] * float(ApexProbeProfile::sh_unit)));
                report.maximum_coefficient_error =
                    std::max(report.maximum_coefficient_error, std::abs(double(decoded) - desired[lane]) / ApexProbeProfile::sh_unit);
            }
        }
}
struct Source
{
    Data bytes;
    Data lump(unsigned n) const
    {
        const auto h = 16 + n * 16;
        const std::size_t p = u32(bytes, h), size = u32(bytes, h + 4);
        need(p <= bytes.size() && size <= bytes.size() - p && (!size || p >= 2064) && !u32(bytes, h + 12),
             "Source lighting lump is compressed/outside BSP");
        return bytes.subspan(p, size);
    }
    std::uint32_t version(unsigned n) const { return u32(bytes, 16 + n * 16 + 8); }
};
std::size_t source_prop_count(Source s)
{
    const auto game = s.lump(35);
    need(game.size() >= 4 && game.size() <= 0x7fffffffu, "Source prop-lighting game lump exceeds profile");
    const auto count = u32(game, 0);
    need(4 + std::size_t(count) * 16 <= game.size(), "Invalid source game-lump directory");
    Data payload;
    unsigned found = 0;
    for (unsigned i = 0; i < count; ++i)
    {
        const auto at = 4 + std::size_t(i) * 16;
        if (u32(game, at) != 0x73707270u)
            continue;
        need(u32(game, at + 4) == 0x000d0000u, "Source prop-lighting requires native sprp13");
        const auto offset = u32(game, at + 8), size = u32(game, at + 12), base = u32(s.bytes, 16 + 35 * 16);
        need(offset >= base + 4 + std::size_t(count) * 16 && offset <= base + game.size() &&
                 size <= base + game.size() - offset,
             "Source sprp escapes game lump");
        payload = s.bytes.subspan(offset, size);
        ++found;
    }
    need(found == 1 && payload.size() >= 16, "Source prop-lighting needs one complete sprp13");
    const auto models = u32(payload, 0);
    need(models <= std::size_t((std::numeric_limits<std::uint16_t>::max)()) + 1 &&
             std::size_t(models) * 128 <= payload.size() - 16,
         "Source prop dictionary exceeds lighting profile");
    const auto at = 4 + std::size_t(models) * 128;
    const auto props = u32(payload, at);
    need(props <= bsp::static_prop_count_limit && std::size_t(props) * 64 <= payload.size() - at - 12,
         "Source prop rows exceed lighting profile");
    return props;
}
}
void detail::transcode_tf2_probe_lobes(std::vector<std::uint8_t> &rows, SourcePropLightingReport &report)
{
    need(rows.size() % 48 == 0, "Incomplete TF|2 probe record");
    transcode_probes(rows, report);
}
static bool bind_lighting(Data bytes, std::string_view expected, const bsp::StaticPropDictionary &dictionary,
                          bsp::Container &image, SourcePropLightingReport &output, std::size_t &dropped_parents,
                          std::string &error)
{
    error.clear();
    try
    {
        need(bytes.size() >= 2064 && bytes.size() <= 0x7fffffffu && u32(bytes, 0) == 0x50534272 &&
                 u32(bytes, 4) == 37 && u32(bytes, 12) == 127,
             "Source prop lighting requires internal TF|2 BSP37");
        const auto sha = sha256_hex(bytes);
        need(sha == expected, "Source prop lighting BSP hash differs from pinned scene source");
        need(image.version == 47, "Source prop lighting target must be S3 BSP47");
        Source s{bytes};
        SourcePropLightingReport report;
        report.source_sha256 = sha;
        report.source_props = source_prop_count(s);
        constexpr std::array<unsigned, 5> lumps{4, 0x65, 0x66, 0x67, 0x68};
        std::array<Data, 5> data;
        std::size_t budget = 0;
        for (unsigned k = 0; k < lumps.size(); ++k)
        {
            const auto n = lumps[k];
            data[k] = s.lump(n);
            need(s.version(n) == 0, "Source prop-lighting lump version is outside measured profile");
            need(data[k].size() <= 0x7fffffffu - budget, "Source prop-lighting tables exceeds signed BSP extent");
            budget += data[k].size();
            report.source_lump_bytes[k] = data[k].size();
            need(image.lumps[n].bytes.empty(), "Source prop-lighting cannot overwrite existing target probes");
        }
        const auto probes = data[1], mapping = data[2];
        need(!probes.empty() && probes.size() % 48 == 0 && mapping.size() == report.source_props * 4,
             "Source probes/mapping do not exactly cover source prop ordinals");
        report.probes = probes.size() / 48;
        need(!data[3].empty() && data[3].size() % 8 == 0 && !data[4].empty() && data[4].size() % 20 == 0 &&
                 data[0].size() % 28 == 0,
             "Source probe spatial tables would select native neutral-tree fallback");
        // Source sky/selected-light fields remain unchanged; RGB lobes are translated
        // immediately before publication to compensate S3's different loader basis.
        for (std::size_t p = 0; p < report.probes; ++p)
            need(u32(probes, p * 48 + 44) == 0,
                 "Source unweighted probe-light bytes need a separate native translation");
        const auto lights = s.lump(0x36), parents = s.lump(0x37);
        need(lights.empty() || (s.version(0x36) == 3 && lights.size() % 112 == 0),
             "Source probe worldlights require measured112-byte diskv3");
        report.world_lights = lights.size() / 112;
        need(worldlights::valid(lights), "Source worldlight count or ambient prefix is invalid");
        need(parents.empty() || s.version(0x37) == 3, "Source parented world lights require measured 76-byte disk v3");
        // Lights are copied row for row, so the absolute rows in the parent table stay valid.
        const auto *parent_error = worldlights::parent_error(parents, lights, s.lump(14).size() / 32);
        need(!parent_error, parent_error);
        std::vector<std::uint8_t> target_parents(parents.begin(), parents.end());
        dropped_parents = worldlights::drop_missing_parents(target_parents, image.lumps[0x0e].bytes.size() / 64);
        // Probes count light rows from the first one after the ambient prefix.
        const auto local_lights = report.world_lights - worldlights::ambient_rows(lights);
        need(image.lumps[0x36].bytes.empty() ||
                 image.lumps[0x36].bytes == std::vector<std::uint8_t>(lights.begin(), lights.end()),
             "Target worldlight ordinals differ from source probe references");
        need(image.lumps[0x37].bytes.empty() || image.lumps[0x37].bytes == target_parents,
             "Target parented worldlights differ from the source");
        for (std::size_t p = 0; p < report.probes; ++p)
            for (unsigned lane = 0; lane < 4; ++lane)
                if (probes[p * 48 + 32 + lane])
                {
                    const auto at = p * 48 + 36 + lane * 2;
                    const auto id = std::uint16_t(probes[at]) | std::uint16_t(probes[at + 1]) << 8;
                    need(id < local_lights, "Source probe selected-light ordinal exceeds matching worldlights");
                }
        std::vector<std::uint8_t> target_mapping;
        target_mapping.reserve(dictionary.instances.size() * 4);
        // Ordinals are bounded by source_props, so a flat bitmap replaces the ordered set.
        std::vector<bool> seen(report.source_props);
        auto first_use = [&](std::uint32_t ordinal) {
            if (seen[ordinal])
                return false;
            seen[ordinal] = true;
            return true;
        };
        for (const auto &prop : dictionary.instances)
        {
            need(prop.source_ordinal && prop.source_map_sha256 == sha && *prop.source_ordinal < report.source_props &&
                     first_use(*prop.source_ordinal),
                 "Source prop lighting requires unique pinned source ordinals");
            const auto index = u32(mapping, std::size_t(*prop.source_ordinal) * 4);
            need(index == 0xffffffffu || index < report.probes,
                 "Source prop probe mapping exceeds actual probe storage");
            put(target_mapping, index);
            if (index == 0xffffffffu)
                ++report.fallback_props;
            else
                ++report.mapped_props;
        }
        std::vector<std::uint8_t> encoded;
        if (!bsp::encode_static_prop_dictionary(dictionary, encoded, error,
                                                bsp::StaticPropFormatPolicy::source_render_subdivisions))
            return false;
        need(image.lumps[0x23].bytes == encoded,
             "Source prop-lighting target order differs from serialized dictionary");
        std::array<bsp::Lump, 5> prepared;
        for (unsigned k = 0; k < lumps.size(); ++k)
            prepared[k] = {std::vector<std::uint8_t>(data[k].begin(), data[k].end()), 0, 0};
        prepared[2].bytes = std::move(target_mapping);
        bsp::Lump target_lights{std::vector<std::uint8_t>(lights.begin(), lights.end()), 0, 0}; // S3 rows are version 0
        report.source_probe_sha256 = sha256_hex(probes);
        transcode_probes(prepared[1].bytes, report);
        report.probe_sha256 = sha256_hex(prepared[1].bytes);
        report.mapping_sha256 = sha256_hex(prepared[2].bytes);
        for (unsigned k = 0; k < lumps.size(); ++k)
            image.lumps[lumps[k]] = std::move(prepared[k]);
        image.lumps[0x36] = std::move(target_lights);
        image.lumps[0x37] = {std::move(target_parents), 0, 0}; // S3 rows are version 0
        output = std::move(report);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool bind_source_static_prop_lighting(Data bytes, std::string_view expected,
                                      const bsp::StaticPropDictionary &dictionary, bsp::Container &image,
                                      SourcePropLightingReport &output, std::string &error)
{
    std::size_t dropped_parents = 0;
    if (!bind_lighting(bytes, expected, dictionary, image, output, dropped_parents, error))
        return false;
    if (dropped_parents)
        std::cerr << "warning: " << worldlights::dropped_parents_text(dropped_parents) << '\n';
    return true;
}
bool validate_source_static_prop_lighting(Data bytes, std::string_view sha, const bsp::StaticPropDictionary &props,
                                          const bsp::Container &image, SourcePropLightingReport &output,
                                          std::string &error)
{
    error.clear();
    try
    {
        bsp::Container expected;
        expected.version = image.version;
        expected.lumps[0x23] = image.lumps[0x23];
        expected.lumps[0x0e] = image.lumps[0x0e];
        std::size_t dropped_parents = 0;
        SourcePropLightingReport report;
        if (!bind_lighting(bytes, sha, props, expected, report, dropped_parents, error))
            return false;
        for (unsigned n : {4u, 0x65u, 0x66u, 0x67u, 0x68u, 0x36u, 0x37u})
            need(expected.lumps[n].bytes == image.lumps[n].bytes &&
                     expected.lumps[n].version == image.lumps[n].version &&
                     expected.lumps[n].four_cc == image.lumps[n].four_cc,
                 "Serialized source prop-lighting table differs from pinned source/target ordinals");
        output = std::move(report);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}

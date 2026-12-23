// Independent original parser for the admitted S3 static-prop format profile.
#include "formats/map_static_props.hpp"
#include "foundation/core.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <set>
#include <map>
#include <stdexcept>
#include <string_view>
namespace rsr::map::bsp
{
bool validate_static_prop_dictionary(std::span<const std::uint8_t> bytes, StaticPropDictionary &output,
                                     std::string &error, StaticPropFormatPolicy policy)
{
    error.clear();
    try
    {
        auto need = [](bool pass, const char *why) {
            if (!pass)
                throw std::runtime_error(why);
        };
        auto u16 = [&](std::size_t at) {
            need(at <= bytes.size() && bytes.size() - at >= 2, "Truncated static-prop uint16");
            return std::uint16_t(bytes[at]) | (std::uint16_t(bytes[at + 1]) << 8);
        };
        auto u32 = [&](std::size_t at) {
            need(at <= bytes.size() && bytes.size() - at >= 4, "Truncated static-prop uint32");
            return std::uint32_t(bytes[at]) | (std::uint32_t(bytes[at + 1]) << 8) |
                   (std::uint32_t(bytes[at + 2]) << 16) | (std::uint32_t(bytes[at + 3]) << 24);
        };
        auto number = [&](std::size_t at) {
            const auto value = std::bit_cast<float>(u32(at));
            need(std::isfinite(value), "Nonfinite static-prop float");
            return double(value);
        };
        auto point = [&](std::size_t at, double bound) {
            Vec3 p{number(at), number(at + 4), number(at + 8)};
            need(std::abs(p.x) <= bound && std::abs(p.y) <= bound && std::abs(p.z) <= bound,
                 "Static-prop vector exceeds admitted bounds");
            return p;
        };
        need(bytes.size() >= 40 && bytes.size() <= static_prop_byte_limit,
             "Static-prop dictionary size is outside the 40-byte minimum and the signed 32-bit game lump length");
        // Game lump entry: id, u16 flags, u16 version, offset, length. The engine never reads the version
        // (shipped maps hold 47 to 51 with the same rows), so it is not part of the profile; flags are 0.
        need(u32(0) == 1 && u32(4) == 0x73707270 && u16(8) == 0 && u32(12) == 20 && u32(16) == bytes.size() - 20,
             "Static-prop canonical header/count/offset/length mismatch");
        const auto model_count = u32(20);
        need(model_count <= 65536 && std::size_t(model_count) * 128 <= bytes.size() - 40,
             "Excessive/truncated static-prop model dictionary");
        StaticPropDictionary next;
        std::set<std::string> unique;
        for (std::size_t i = 0; i < model_count; ++i)
        {
            const auto begin = 24 + i * 128;
            auto end = begin;
            while (end < begin + 128 && bytes[end])
                ++end;
            need(end > begin && end < begin + 128, "Empty or unterminated static-prop model path");
            std::string path(reinterpret_cast<const char *>(bytes.data() + begin), end - begin);
            need(path.starts_with("mdl/") && path.ends_with(".rmdl") && path.size() <= 127,
                 "Unsupported static-prop model path namespace/extension");
            std::size_t component = 0;
            for (std::size_t n = 0; n <= path.size(); ++n)
            {
                if (n < path.size())
                {
                    const auto c = static_cast<unsigned char>(path[n]);
                    need(c >= 33 && c <= 126 && c != '\\' && c != ':' && c != '"',
                         "Unsafe static-prop model path character");
                    if (c != '/')
                        continue;
                }
                const auto part = std::string_view(path).substr(component, n - component);
                need(!part.empty() && part != "." && part != "..", "Unsafe static-prop model path component");
                component = n + 1;
            }
            need(std::all_of(bytes.begin() + end, bytes.begin() + begin + 128, [](auto b) { return b == 0; }),
                 "Nonzero static-prop model path padding");
            need(unique.insert(path).second, "Duplicate static-prop model dictionary entry");
            next.models.push_back(std::move(path));
        }
        const auto counts = 24 + std::size_t(model_count) * 128;
        const auto count = u32(counts), first_transparent = u32(counts + 4), first_alpha_sorted = u32(counts + 8);
        need(policy == StaticPropFormatPolicy::opaque_authored ||
                 policy == StaticPropFormatPolicy::source_render_subdivisions,
             "Unknown static-prop parser policy");
        need(count <= static_prop_count_limit, "Static-prop count exceeds the 500000 props the engine loads");
        // The opaque pass draws rows [0, firstTransparent) and the translucent list takes rows
        // [firstAlphaSorted, count), so a row between a larger firstAlphaSorted and firstTransparent is never drawn.
        need(first_alpha_sorted <= first_transparent && first_transparent <= count,
             "Static-prop draw ranges must satisfy firstAlphaSorted <= firstTransparent <= prop count");
        next.first_transparent = first_transparent;
        next.first_alpha_sorted = first_alpha_sorted;
        const auto start = counts + 12;
        const auto rows_end = start + std::size_t(count) * 64;
        need(rows_end <= bytes.size() && bytes.size() - rows_end >= 4, "Truncated static-prop instance table");
        // Parent rows (64 bytes each) follow the instance rows; every prop has at most 1.
        const auto parent_count = u32(rows_end);
        need(parent_count <= count && std::size_t(parent_count) * 64 == bytes.size() - rows_end - 4,
             "Static-prop instance/parent table length mismatch");
        std::vector<bool> used(model_count);
        next.instances.reserve(count); // count is bounded by the exact table length checked above
        for (std::size_t i = 0; i < count; ++i)
        {
            const auto at = start + i * 64;
            const std::uint32_t index = u16(at + 28);
            need(index < model_count, "Static-prop model dictionary index is out of bounds");
            used[index] = true;
            StaticPropInstance prop;
            prop.model = next.models[index];
            prop.origin = point(at, 3.4028234663852886e38);
            prop.angles = point(at + 12, 3.4028234663852886e38);
            prop.scale = number(at + 24);
            need(prop.scale > 0, "Static-prop scale exceeds supported range");
            prop.solid = bytes[at + 30];
            prop.flags = bytes[at + 31];
            prop.skin = std::uint16_t(u16(at + 32));
            prop.cubemap = std::uint16_t(u16(at + 34));
            // Any fade <= 0 selects the engine's automatic distance (-1, 0 and other negatives ship) and
            // +infinity loads too, though the game draws nothing with it (static_prop_fade_draws), so only a NaN is not
            // a distance.
            prop.fade = std::bit_cast<float>(u32(at + 36));
            need(!std::isnan(prop.fade), "Static-prop fade distance is not a number");
            prop.lighting_origin = point(at + 40, 3.4028234663852886e38);
            std::copy_n(bytes.begin() + at + 52, 4, prop.tint.begin());
            // +56 is never read by the engine (0 on every version 47 row, other values on later versions) and is
            // not kept. +60 holds the contents bits the compiler removed from this prop's collision leaf.
            prop.contents_remove = u32(at + 60);
            next.instances.push_back(std::move(prop));
        }
        // The loader walks props and parent rows together and takes a parent row only when its prop index is
        // the current prop, so rows must be strictly ascending by prop index to be used. Bytes +56..+63 of a
        // parent row are uninitialised compiler memory in shipped maps and are never read.
        for (std::size_t p = 0, previous = 0; p < parent_count; ++p)
        {
            const auto at = rows_end + 4 + p * 64;
            const std::size_t owner = u32(at + 52);
            need(owner < count && (p == 0 || owner > previous),
                 "Static-prop parent rows must name existing props in ascending order");
            previous = owner;
            auto &prop = next.instances[owner];
            for (std::size_t n = 0; n < prop.parent_transform.size(); ++n)
                prop.parent_transform[n] = float(number(at + n * 4));
            prop.parent_model = u32(at + 48);
        }
        need(std::all_of(used.begin(), used.end(), [](bool value) { return value; }),
             "Static-prop dictionary contains unreferenced models");
        output = std::move(next);
        return true;
    }
    catch (const std::exception &exception)
    {
        error = exception.what();
        return false;
    }
}
bool describe_static_prop_serialization(const StaticPropDictionary &dictionary, std::span<const std::uint8_t> bytes,
                                        StaticPropSerializationDescription &output, std::string &error,
                                        std::span<const StaticPropModelBounds> providers, StaticPropFormatPolicy policy)
{
    error.clear();
    try
    {
        StaticPropDictionary parsed;
        if (!validate_static_prop_dictionary(bytes, parsed, error, policy))
            return false;
        std::vector<std::uint8_t> expected;
        if (!encode_static_prop_dictionary(dictionary, expected, error, policy))
            return false;
        if (expected.size() != bytes.size() || !std::equal(expected.begin(), expected.end(), bytes.begin()))
            throw std::runtime_error("Static-prop ordinal mapping must describe the actual serialized dictionary");
        StaticPropSerializationDescription next;
        next.canonical_payload_sha256 = sha256_hex(bytes);
        next.instances.reserve(dictionary.instances.size());
        next.first_transparent = *parsed.first_transparent;
        next.first_alpha_sorted = *parsed.first_alpha_sorted;
        std::map<std::string, std::string> provider_hashes;
        std::map<std::string, const StaticPropModelBounds *> provider_rows;
        for (const auto &provider : providers)
        {
            const auto &hash = provider.provider_sha256;
            if (hash.size() != 64 ||
                !std::all_of(hash.begin(), hash.end(),
                             [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }) ||
                !provider_hashes.emplace(provider.model, hash).second)
                throw std::runtime_error(
                    "Static-prop ordinal mapping needs unique exact model-provider SHA256 receipts");
            provider_rows.emplace(provider.model, &provider);
        }
        std::set<std::pair<std::string, std::uint32_t>> sources;
        for (std::size_t i = 0; i < dictionary.instances.size(); ++i)
        {
            const auto &prop = dictionary.instances[i];
            if (i >= 0x1000000u)
                throw std::runtime_error("Serialized static-prop ordinal exceeds native type9 low24 field");
            if (prop.source_ordinal && !sources.emplace(prop.source_map_sha256, *prop.source_ordinal).second)
                throw std::runtime_error("Duplicate source static-prop ordinal has ambiguous target mapping");
            const auto &native = parsed.instances[i];
            const auto provider = provider_hashes.find(prop.model);
            if (!providers.empty() && provider == provider_hashes.end())
                throw std::runtime_error("Static-prop ordinal mapping lacks an exact model provider");
            next.instances.push_back({prop.entity, std::uint32_t(i), prop.source_ordinal, prop.source_model, prop.model,
                                      prop.source_map_sha256, native.origin, native.angles, native.scale,
                                      provider == provider_hashes.end() ? std::string{} : provider->second,
                                      native.solid, native.flags, true});
            // Keep the 0/1/2 receipt labels for the intervals before, between and after
            // the endpoints. Group 1 is mixed when the opaque end exceeds the alpha start.
            next.instances.back().render_group =
                std::uint8_t((i >= next.first_transparent) + (i >= next.first_alpha_sorted));
            if (provider != provider_hashes.end())
            {
                CompileBounds bounds;
                if (!static_prop_transformed_bounds(native, *provider_rows.at(prop.model), bounds, error))
                    return false;
                next.instances.back().analysis_bounds = bounds;
                next.instances.back().bounds_policy =
                    "authored-double-trig-corner-union-outward-float32; native EA8/query parity unverified";
            }
            ++next.unverified_flag_instances;
        }
        output = std::move(next);
        return true;
    }
    catch (const std::exception &exception)
    {
        error = exception.what();
        return false;
    }
}

}

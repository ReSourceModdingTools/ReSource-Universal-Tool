// Original implementation from ReSource declarative catalogs 044,047,062,063.
// No upstream package-reader implementation is incorporated.
#include "formats/rpak_legacy.hpp"
#include "formats/rpak.hpp"
#include "formats/rpak_codec.hpp"
#include "formats/rpak_chain.hpp"
#include "formats/asset_profiles.hpp"
#include "formats/datatable.hpp"
#include "foundation/load_trace.hpp"
#include <limits>
namespace rsr
{
namespace
{
using U = std::uint64_t;
void put(Bytes &b, U at, U value, unsigned width)
{
    for (unsigned i = 0; i < width; ++i)
        b.at(size_t(at + i)) = std::uint8_t(value >> (8 * i));
}
void refresh_legacy_datatables(Package &package)
{
    // Inventory ran while the container was temporarily normalized to RPak8.
    // Re-evaluate the exact legacy DTBL profile after restoring source version.
    for (auto &asset : package.assets)
        if (asset.type == "dtbl" && asset.version == 0)
        {
            asset.name = datatable_name(asset);
            asset.blocker = datatable_blocker(package, asset);
            asset.native_export = asset.blocker.empty();
        }
}
}
LegacyRpakImage normalize_legacy_rpak(Bytes source)
{
    const View header{source};
    header.require(0, 88);
    const auto version = header.u16(4), flags = header.u16(6);
    if (header.u32(0) != 0x6b615052 || version != 7 || !(flags & 0x8300)) // anything else is refused or not packed
        return normalize_legacy_rpak(source, source);
    Bytes stored(source.begin(), source.begin() + 88);
    return normalize_legacy_rpak(stored, decode_rpak_storage(source));
}
LegacyRpakImage normalize_legacy_rpak(const Bytes &stored_header, std::span<const std::uint8_t> source)
{
    View initial{stored_header};
    initial.require(0, 88);
    const auto version = initial.u16(4), flags = initial.u16(6);
    if (initial.u32(0) != 0x6b615052 || (version != 6 && version != 7))
        throw Error("Legacy RPAK requires version 6 or 7");
    LegacyRpakImage result;
    result.version = version;
    result.source_header.assign(stored_header.begin(), stored_header.begin() + 88);
    result.encoding = "legacy-normalized";
    if (version == 6 && (flags & 0x8300))
        throw Error("Compressed v6 RPAK profile is not verified");
    if (flags & 0x8300)
        result.encoding = (flags & 0x8000)  ? "zstd-legacy-normalized"
                          : (flags & 0x200) ? "oodle-legacy-normalized"
                                            : "rtech-legacy-normalized";
    const View v{source};
    if (!(flags & 0x8300) && v.u64(24) != v.size())
        throw Error("The RPak version " + std::to_string(version) + " header says " + std::to_string(v.u64(24)) +
                    " bytes, the file has " + std::to_string(v.size()));
    if (version == 7 && v.u64(40) != v.size())
        throw Error("The RPak version 7 header says " + std::to_string(v.u64(40)) + " bytes unpacked, the file has " +
                    std::to_string(v.size()));
    // Padding fields are not silently discarded: nonzero values indicate an
    // auxiliary storage profile that this adapter has not established.
    if (v.u64(32) || (version == 7 ? v.u64(48) : v.u64(40)))
        throw Error("Unsupported auxiliary legacy RPAK storage");
    if (version == 7 && v.u16(62))
        throw Error("Legacy RPAK patch-chain reconstruction is not implemented");
    if (version == 6 && v.u32(84))
        throw Error("Unknown v6 RPAK metadata section");
    const U paths = version == 7 ? v.u16(56) : v.u32(48);
    const U segments = version == 7 ? v.u16(58) : v.u32(52), pages = version == 7 ? v.u16(60) : v.u32(56);
    const U countAt = version == 7 ? 64 : 60;
    const U pointers = v.u32(countAt), assets = v.u32(countAt + 4), guids = v.u32(countAt + 8),
            deps = v.u32(countAt + 12);
    const U externalCount = v.u32(countAt + 16), externalBytes = v.u32(countAt + 20);
    if (!externalCount && externalBytes) // both extents are bounds-checked by take() below
        throw Error("Invalid legacy external asset-reference metadata counts");
    if (paths > 65535 || segments > 65535 || pages > 65535)
        throw Error("Legacy RPAK exceeds normalized count representation");
    U cursor = 88;
    auto take = [&](U count, U stride) {
        if (stride && count > v.size() / stride)
            throw Error("Legacy RPAK table count overflow");
        const U at = cursor;
        v.require(at, count * stride);
        cursor += count * stride;
        return at;
    };
    take(paths, 1);
    take(segments, 16);
    take(pages, 12);
    take(pointers, 8);
    const U assetAt = take(assets, 72);
    take(guids, 8);
    take(deps, 4);
    // Alpha skips this nonpaged metadata without resolving asset ownership.
    // Preserve even unnamed/sentinel entries; optional labels are inspected by
    // the facade without making them an extra package-loading requirement.
    take(externalCount, 4);
    take(externalBytes, 1);
    if (assets > (std::numeric_limits<size_t>::max() - source.size() - 40) / 8)
        throw Error("Legacy RPAK normalized size overflow");
    auto &out = result.image;
    out.reserve(source.size() + 40 + assets * 8);
    out.resize(128);
    std::copy_n(source.begin(), 24, out.begin());
    put(out, 4, 8, 2);
    put(out, 6, flags & ~0x8300U, 2);
    put(out, 72, paths, 2);
    put(out, 76, segments, 2);
    put(out, 78, pages, 2);
    put(out, 84, pointers, 4);
    put(out, 88, assets, 4);
    put(out, 92, guids, 4);
    put(out, 96, deps, 4);
    put(out, 100, externalCount, 4);
    put(out, 104, externalBytes, 4);
    out.insert(out.end(), source.begin() + 88, source.begin() + size_t(assetAt));
    for (U i = 0; i < assets; ++i)
    {
        const U at = assetAt + i * 72;
        if (v.u32(at + 56) > 65535 || v.u32(at + 64) > 255)
            throw Error("Legacy asset version/dependency count exceeds normalized representation");
        out.insert(out.end(), source.begin() + size_t(at), source.begin() + size_t(at + 40));
        out.resize(out.size() + 8, 0xff);
        out.insert(out.end(), source.begin() + size_t(at + 40), source.begin() + size_t(at + 72));
    }
    out.insert(out.end(), source.begin() + size_t(assetAt + assets * 72), source.end());
    put(out, 24, out.size(), 8);
    put(out, 48, out.size(), 8);
    return result;
}
namespace
{
// source: the whole file when it was read already. Without it the files of the chain are read, each once.
Package open_legacy_patch(const fs::path &path, Bytes header, Bytes source)
{
    auto chain = reconstruct_rpak_chain(path, std::move(source), false);
    auto p = parse_profiled_rpak(path, chain_storage(chain));
    rsr::load_trace("rpak: " + path_text(path.filename()) + " chain parsed");
    p.version = 7;
    p.source_header = std::move(header);
    p.storage_encoding = "legacy-patch-chain";
    refresh_legacy_datatables(p);
    p.warnings.push_back(
        "Legacy patch chain reconstructed in memory; diagnostic ranges address the normalized logical image.");
    return p;
}
Package open_normalized(const fs::path &path, LegacyRpakImage logical)
{
    auto p = parse_profiled_rpak(path, std::move(logical.image));
    p.version = logical.version;
    p.source_header = std::move(logical.source_header);
    p.storage_encoding = std::move(logical.encoding);
    refresh_legacy_datatables(p);
    p.warnings.push_back(
        "Legacy container normalized in memory: diagnostic ranges address the logical image, not original file "
        "offsets. Asset versions and page-relative pointers are preserved.");
    return p;
}
bool legacy_patch(const Bytes &header)
{
    const View v{header};
    v.require(0, 88);
    return v.u16(4) == 7 && v.u16(62);
}
}
Package open_legacy_rpak(const fs::path &path, Bytes source)
{
    if (!legacy_patch(source))
        return open_normalized(path, normalize_legacy_rpak(std::move(source)));
    Bytes header(source.begin(), source.begin() + 88);
    return open_legacy_patch(path, std::move(header), std::move(source));
}
Package open_legacy_rpak(const fs::path &path)
{
    auto header = read_range(path, 0, std::min<std::uint64_t>(88, fs::file_size(path)));
    if (legacy_patch(header))
        return open_legacy_patch(path, std::move(header), {});
    if (const auto shared = shared_package_file(path))
        return open_normalized(path, normalize_legacy_rpak(header, *shared));
    auto source = read_file(path);
    count_package_read(source.size());
    return open_legacy_rpak(path, std::move(source));
}
}

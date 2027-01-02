// Original adapters from the authored Alpha container-version update and its
// native nonpaged-table schema. No unchanged stock package parser is copied.
#include "formats/asset_profiles.hpp"
#include "foundation/demand_image.hpp"
#include "formats/rpak.hpp"
namespace rsr
{
namespace
{
void put(Bytes &b, std::size_t at, std::uint64_t value, unsigned n)
{
    for (unsigned i = 0; i < n; ++i)
        b.at(at + i) = static_cast<std::uint8_t>(value >> (i * 8));
}
}
RpakExternalMetadata external_asset_metadata(std::span<const std::uint8_t> bytes)
{
    View v{bytes};
    v.require(0, 128);
    if (v.u32(0) != 0x6b615052 || v.u16(4) != 8)
        throw Error("External metadata requires a normalized v8 container");
    const std::uint64_t count = v.u32(100), size = v.u32(104);
    if (count > v.size() / 4 || size > v.size() || (!count && size))
        throw Error("Invalid external asset-reference metadata counts");
    RpakExternalMetadata result;
    std::uint64_t cursor = 128 + std::uint64_t(v.u16(72)) + v.u16(74);
    auto skip = [&](std::uint64_t count, std::uint64_t stride) {
        if (count > v.size() / stride)
            throw Error("External metadata table count overflow");
        v.require(cursor, count * stride);
        cursor += count * stride;
    };
    skip(v.u16(76), 16);
    skip(v.u16(78), 12);
    skip(v.u32(84), 8);
    skip(v.u32(88), 80);
    skip(v.u32(92), 8);
    skip(v.u32(96), 4);
    result.table_offset = cursor;
    skip(count, 4);
    result.string_offset = cursor;
    v.require(cursor, size);
    result.end_offset = cursor + size;
    if (count && !size)
        throw Error("External reference offsets have no string blob");
    auto raw = v.slice(cursor, size).bytes;
    result.string_bytes.assign(raw.begin(), raw.end());
    result.references.reserve(static_cast<std::size_t>(count));
    for (std::uint64_t i = 0; i < count; ++i)
    {
        const auto offset = v.u32(result.table_offset + i * 4);
        ExternalAssetReference reference;
        reference.offset = offset;
        if (offset < size)
            try
            {
                reference.name = v.cstring(cursor + offset, static_cast<std::size_t>(size - offset));
                reference.resolved = true;
            }
            catch (const Error &)
            {
            }
        result.references.push_back(std::move(reference));
    }
    return result;
}
Package parse_profiled_rpak(fs::path path, Bytes normalized)
{
    return parse_profiled_rpak(std::move(path), make_storage(std::move(normalized)));
}
Package parse_profiled_rpak(fs::path path, StoragePtr image)
{
    const auto normalized = image->span();
    const auto metadata = external_asset_metadata(normalized);
    if (metadata.references.empty())
        return parse_normalized_rpak(std::move(path), std::move(image));
    const auto removed = metadata.end_offset - metadata.table_offset;
    // The image without that table, for the parser only: of its contents it reads little, so the rest is not copied.
    struct Kept
    {
        Bytes header;
        StoragePtr image;
    };
    const auto kept = std::make_shared<Kept>(Kept{Bytes(normalized.begin(), normalized.begin() + 128), image});
    const auto size = normalized.size() - static_cast<std::size_t>(removed);
    put(kept->header, 100, 0, 4);
    put(kept->header, 104, 0, 4);
    put(kept->header, 24, size, 8);
    put(kept->header, 48, size, 8);
    std::vector<DemandPiece> pieces{{0, kept->header.data(), 128}};
    const auto table = static_cast<std::size_t>(metadata.table_offset), behind = static_cast<std::size_t>(metadata.end_offset);
    if (table > 128)
        pieces.push_back({128, normalized.data() + 128, table - 128});
    if (behind < normalized.size())
        pieces.push_back({table, normalized.data() + behind, normalized.size() - behind});
    const auto parts = std::make_shared<DemandImage>(size, std::move(pieces), kept);
    auto package = parse_normalized_rpak(std::move(path), std::make_shared<const ByteStorage>(parts->span().data(), size, parts));
    for (auto &page : package.segments)
        page.file_offset += removed;
    for (auto &asset : package.assets)
    {
        asset.header.offset += removed;
        if (asset.data.offset)
            asset.data.offset += removed;
        if (asset.preload.size)
            asset.preload.offset += removed;
    }
    package.storage = std::move(image);
    package.source_header.assign(package.storage->begin(), package.storage->begin() + 128);
    package.warnings.push_back(
        "Preserved " + std::to_string(metadata.references.size()) +
        " native external asset-reference strings; this global metadata has no inferred per-asset ownership.");
    return package;
}
std::span<const AssetVersionProfile> authored_asset_profiles()
{
    static const AssetVersionProfile profiles[] = {{"wrap", "Opaque wrapped payload", 1, 16},
                                                   {"wrap", "Path-identified wrapped source", 7, 40},
                                                   {"uiia", "Native tiled UI image schema", 2, 64},
                                                   {"uimg", "Native UI image atlas", 10, 64},
                                                   {"uimg", "Native UI image atlas", 11, 64},
                                                   {"mdl_", "S3 classic Studio model", 10, 120},
                                                   {"arig", "S3 classic Studio animation rig", 4, 40},
                                                   {"dtbl", "TF|2 typed datatable", 0, 32},
                                                   {"dtbl", "S3 typed datatable", 1, 40},
                                                   {"aseq", "Native RSEQ", 7, 48},
                                                   {"matl", "S3 reflected material", 15, 256},
                                                   {"txtr", "Native texture", 8, 56, 31},
                                                   {"txtr", "Native texture", 9, 56, 17},
                                                   {"txtr", "Native texture", 10, 56, 17},
                                                   {"cube", "Native environment cubemap", 3, 56},
                                                   {"shdr", "Native shader bytecode", 12, 32},
                                                   {"shds", "Native shader set", 11, 64}};
    return profiles;
}
const AssetVersionProfile *asset_version_profile(const Asset &asset)
{
    for (const auto &profile : authored_asset_profiles())
        if (profile.type == asset.type && profile.version == asset.version && profile.header_bytes == asset.header.size)
            return &profile;
    return nullptr;
}
const ModelVersionProfile *model_version_profile(std::uint32_t version)
{
    static constexpr ModelVersionProfile profiles[] = {{8, 8, ModelRecordLayout::classic, 8},
                                                       {9, 15, ModelRecordLayout::classic, 16},
                                                       {16, 21, ModelRecordLayout::compact, 8}};
    for (const auto &profile : profiles)
        if (version >= profile.first && version <= profile.last)
            return &profile;
    return nullptr;
}
std::optional<std::uint32_t> asset_name_offset(std::string_view type, std::uint32_t version)
{
    if (type == "mdl_")
    {
        if (const auto *model = model_version_profile(version))
            return model->name_offset;
        return {};
    }
    struct Row
    {
        std::string_view type;
        std::uint32_t first, last, offset;
    };
    static constexpr Row rows[] = {{"wrap", 7, 7, 0},    {"txtr", 8, 8, 8}, {"txtr", 9, 10, 0}, {"matl", 12, 12, 24},
                                   {"matl", 15, 16, 24}, {"arig", 4, 7, 8}, {"aseq", 7, 8, 8},
                                   {"stgs", 1, 1, 16},   {"stlt", 0, 0, 0}};
    for (const auto &row : rows)
        if (row.type == type && version >= row.first && version <= row.last)
            return row.offset;
    return {};
}
}

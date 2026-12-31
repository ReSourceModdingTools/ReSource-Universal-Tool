#pragma once
#include "foundation/core.hpp"
namespace rsr
{
// Why the first bytes of a file cannot be an RPak RUT reads, empty when they can.
std::string rpak_head_problem(std::span<const std::uint8_t> head);
Package open_rpak_metadata(const fs::path &path);
// Internal logical-image adapter shared by the original container profiles.
// The input is a bounded normalized v8 table/page image, not relocated pointers.
Package parse_normalized_rpak(fs::path path, Bytes image);
Package parse_normalized_rpak(fs::path path, StoragePtr image);
// Decompressed package images alive in the process: one per package file, shared by everything that has it open.
struct ExpandedImage
{
    fs::path path;
    std::uint64_t bytes = 0;
    long holders = 0;
};
std::vector<ExpandedImage> expanded_images();
// Same structural/name/table checks; skips only native export eligibility and
// its companion-file probes. Callers must separately admit typed asset bytes.
Package parse_normalized_rpak_metadata(fs::path path, Bytes image);
Package parse_normalized_rpak_metadata(fs::path path, StoragePtr image);
// Returns false only when the package table excludes the type. Unrecognized storage is left to open_rpak.
bool rpak_may_contain_type(const fs::path &path, std::string_view type);
struct RpakAssetId
{
    std::uint64_t guid = 0;
    std::string type;
};
// GUID and type of every asset, read from the package table alone where the storage allows it.
std::vector<RpakAssetId> rpak_asset_ids(const fs::path &path);
}

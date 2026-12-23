#pragma once
// First line of a .ent entity partition file, read as the S3 loader reads it:
// sscanf "ENTITIES%d num_models=%d\n" on the first 255 bytes. 1 field needs version 1; 2 fields need version 2 or
// higher and num_models 0 or higher.
#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
namespace rsr::map::bsp
{
struct EntityPartitionHeader
{
    int version{};
    std::optional<int> num_models; // absent in version 1
    std::size_t bytes{};           // length of the line, newline included
};
inline std::optional<EntityPartitionHeader> read_entity_partition_header(std::span<const std::uint8_t> file)
{
    constexpr std::size_t window = 255;
    constexpr std::string_view magic = "ENTITIES", models = " num_models=";
    const auto head = file.first(std::min(file.size(), window));
    const auto newline = std::find(head.begin(), head.end(), std::uint8_t('\n'));
    if (newline == head.end())
        return std::nullopt;
    std::string_view line(reinterpret_cast<const char *>(head.data()), std::size_t(newline - head.begin()));
    EntityPartitionHeader result;
    result.bytes = line.size() + 1;
    if (line.ends_with('\r'))
        line.remove_suffix(1);
    const auto number = [&](int &value) {
        const auto read = std::from_chars(line.data(), line.data() + line.size(), value);
        if (read.ec != std::errc{})
            return false;
        line.remove_prefix(std::size_t(read.ptr - line.data()));
        return true;
    };
    if (!line.starts_with(magic))
        return std::nullopt;
    line.remove_prefix(magic.size());
    if (!number(result.version))
        return std::nullopt;
    if (line.empty())
        return result.version == 1 ? std::optional(result) : std::nullopt;
    int count{};
    if (!line.starts_with(models))
        return std::nullopt;
    line.remove_prefix(models.size());
    if (!number(count) || !line.empty() || result.version < 2 || count < 0)
        return std::nullopt;
    result.num_models = count;
    return result;
}
// A whole .ent file as the game takes it: a header line it reads, the entity text and the terminating NUL. line and
// body are views into the file: line keeps its newline, body ends before the NUL. The model count is the map's
// business (lump 0x7B +0x20) and the game compares it with nothing, so a stage that edits one file keeps that file's
// own line and never compares files.
struct EntityPartitionFile
{
    EntityPartitionHeader header;
    std::string_view line, body;
};
inline std::optional<EntityPartitionFile> read_entity_partition_file(std::span<const std::uint8_t> file)
{
    const auto header = read_entity_partition_header(file);
    if (!header || file.size() <= header->bytes || file.back() != 0)
        return std::nullopt;
    const std::string_view text(reinterpret_cast<const char *>(file.data()), file.size());
    return EntityPartitionFile{*header, text.substr(0, header->bytes),
                               text.substr(header->bytes, file.size() - header->bytes - 1)};
}
// Header line the writer gives a new .ent file. models: lump 0x7B +0x20, the leading lump 0x0E rows with data.
inline std::string entity_partition_header_line(std::size_t models)
{
    return "ENTITIES02 num_models=" + std::to_string(models) + "\n";
}
}

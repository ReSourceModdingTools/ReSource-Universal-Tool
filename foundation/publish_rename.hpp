#pragma once
#include <filesystem>
#include <system_error>

namespace rsr
{
// Same contract as std::filesystem::rename (files replace an existing file;
// directories need a fresh target), but still publishes when another process
// (scanner, indexer, Blender) holds a handle inside the source: a directory is
// published entry by entry, a held file is copied. Errors name both full paths
// and the Win32 code.
void publish_rename(const std::filesystem::path &from, const std::filesystem::path &to);
void publish_rename(const std::filesystem::path &from, const std::filesystem::path &to,
                    std::error_code &error) noexcept;
}

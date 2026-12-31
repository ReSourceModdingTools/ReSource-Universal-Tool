#pragma once
#include <string_view>
// The archives a mod may come in, for file dialogs and dropped files. What a file really is, the worker reads from what is
// in it (foundation/scripts/rut_compressed.py).
namespace rsr
{
inline constexpr std::wstring_view kArchivePatterns = L"*.zip;*.7z;*.rar;*.tar;*.tar.gz;*.tgz;*.tar.xz;*.txz;*.tar.bz2;*.tbz2;*.tar.zst;*.cab";
// extension: with its dot, in lower case.
constexpr bool archive_extension(std::wstring_view extension)
{
    for (std::wstring_view rest = kArchivePatterns; !extension.empty() && !rest.empty();)
    {
        const auto end = rest.find(L';');
        if (rest.substr(0, end).ends_with(extension))
            return true;
        rest = end == rest.npos ? std::wstring_view() : rest.substr(end + 1);
    }
    return false;
}
} // namespace rsr

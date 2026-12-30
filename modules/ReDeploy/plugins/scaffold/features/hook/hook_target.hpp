// Finds the function to hook, or says why it cannot be trusted. Nothing here changes the game.
#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <bcrypt.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace hook_target
{
struct Target
{
    // Module that holds the function, such as gamesdk.dll. Empty for the game itself.
    const wchar_t* module = L"";
    // Bytes of the function, such as "48 89 5C 24 ?? 57". ?? matches any byte. Must occur exactly once.
    std::string_view pattern;
    // From the match to the start of the function. Without a pattern: from the start of the module.
    std::ptrdiff_t offset = 0;
    // SHA-256 of the module files this was made for, separated by spaces. Required when there is no pattern.
    std::string_view sha256;
};

struct Result
{
    std::uint8_t* address = nullptr;
    std::string reason; // why there is no address
    std::string warning;
};

constexpr int kAny = -1;

inline int hex_digit(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

inline std::vector<std::string_view> words(std::string_view text)
{
    std::vector<std::string_view> out;
    for (std::size_t at = 0; (at = text.find_first_not_of(" \t\r\n", at)) != text.npos;)
    {
        const std::size_t end = (std::min)(text.find_first_of(" \t\r\n", at), text.size());
        out.push_back(text.substr(at, end - at));
        at = end;
    }
    return out;
}

// Empty when the text is not a pattern or names no byte at all.
inline std::vector<int> parse_pattern(std::string_view text)
{
    std::vector<int> out;
    bool any_byte = false;
    for (const std::string_view word : words(text))
    {
        if (word == "?" || word == "??")
        {
            out.push_back(kAny);
            continue;
        }
        if (word.size() != 2 || hex_digit(word[0]) < 0 || hex_digit(word[1]) < 0)
            return {};
        out.push_back(hex_digit(word[0]) * 16 + hex_digit(word[1]));
        any_byte = true;
    }
    return any_byte ? out : std::vector<int>{};
}

inline void find_matches(const std::uint8_t* data, std::size_t size, const std::vector<int>& pattern,
                         std::vector<const std::uint8_t*>& found)
{
    const auto fixed = std::find_if(pattern.begin(), pattern.end(), [](int b) { return b != kAny; });
    if (fixed == pattern.end() || size < pattern.size())
        return;
    const std::size_t lead = static_cast<std::size_t>(fixed - pattern.begin());
    const std::uint8_t* at = data + lead;
    const std::uint8_t* const last = data + (size - pattern.size()) + lead;
    while (at <= last)
    {
        at = static_cast<const std::uint8_t*>(std::memchr(at, *fixed, static_cast<std::size_t>(last - at) + 1));
        if (!at)
            return;
        const std::uint8_t* const start = at - lead;
        bool same = true;
        for (std::size_t i = lead; same && i < pattern.size(); ++i)
            same = pattern[i] == kAny || pattern[i] == start[i];
        if (same)
            found.push_back(start);
        ++at;
    }
}

struct Range
{
    std::uint8_t* data;
    std::size_t size;
};

inline std::vector<Range> code_sections(HMODULE module)
{
    auto* const base = reinterpret_cast<std::uint8_t*>(module);
    const auto* const dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* const nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
    std::vector<Range> out;
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section)
        if (section->Characteristics & IMAGE_SCN_MEM_EXECUTE)
            out.push_back({base + section->VirtualAddress, section->Misc.VirtualSize});
    return out;
}

inline std::wstring module_path(HMODULE module)
{
    std::wstring path(MAX_PATH, L'\0');
    for (;;)
    {
        const DWORD size = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
        if (size < path.size())
        {
            path.resize(size);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

// Lower-case hex, or empty when the file cannot be read.
inline std::string file_sha256(const std::wstring& path)
{
    std::ifstream file(path.c_str(), std::ios::binary);
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (!file || BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
        return {};
    std::string out;
    if (BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) >= 0)
    {
        std::vector<char> block(1 << 20);
        bool good = true;
        while (good && (file.read(block.data(), static_cast<std::streamsize>(block.size())), file.gcount() > 0))
            good = BCryptHashData(hash, reinterpret_cast<PUCHAR>(block.data()), static_cast<ULONG>(file.gcount()),
                                  0) >= 0;
        std::uint8_t digest[32];
        if (good && file.eof() && BCryptFinishHash(hash, digest, sizeof(digest), 0) >= 0)
            for (const std::uint8_t byte : digest)
            {
                out += "0123456789abcdef"[byte >> 4];
                out += "0123456789abcdef"[byte & 15];
            }
        BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(algorithm, 0);
    return out;
}

// A function that starts with a jump out of itself is already hooked, usually by the SDK.
inline bool starts_with_jump(const std::uint8_t* code)
{
    return code[0] == 0xE9 || (code[0] == 0xFF && code[1] == 0x25);
}

inline Result find(const Target& target)
{
    Result out;
    const auto refuse = [&](std::string reason) {
        out.address = nullptr;
        out.reason = std::move(reason);
        return out;
    };
    const HMODULE module = GetModuleHandleW(*target.module ? target.module : nullptr);
    if (!module)
        return refuse("the module of the function is not loaded");
    if (target.pattern.empty() && target.sha256.empty())
        return refuse("no function is set, fill in kTarget in hook.cpp");

    if (!target.sha256.empty())
    {
        const std::string hash = file_sha256(module_path(module));
        if (hash.empty())
            return refuse("the file of the module could not be read");
        const auto same = [&](std::string_view word) {
            return std::equal(word.begin(), word.end(), hash.begin(), hash.end(),
                              [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == b; });
        };
        const std::vector<std::string_view> known = words(target.sha256);
        if (std::none_of(known.begin(), known.end(), same))
            return refuse("the module is another version, its SHA-256 is " + hash);
    }

    const std::vector<Range> code = code_sections(module);
    auto* start = reinterpret_cast<std::uint8_t*>(module);
    if (!target.pattern.empty())
    {
        const std::vector<int> pattern = parse_pattern(target.pattern);
        if (pattern.empty())
            return refuse("the pattern is not a list of hex bytes");
        std::vector<const std::uint8_t*> found;
        for (const Range& range : code)
            find_matches(range.data, range.size, pattern, found);
        if (found.empty())
            return refuse("the pattern matches nothing. The game is another version, or something already hooked "
                          "the function and changed its first bytes");
        if (found.size() > 1)
            return refuse("the pattern matches " + std::to_string(found.size()) + " places, make it longer");
        start = const_cast<std::uint8_t*>(found.front());
    }

    out.address = start + target.offset;
    const auto inside = [&](const Range& range) {
        return out.address >= range.data && out.address < range.data + range.size;
    };
    if (std::none_of(code.begin(), code.end(), inside))
        return refuse("the offset leads outside the code of the module");
    if (starts_with_jump(out.address))
        out.warning = "The function starts with a jump, so the SDK or another plugin already hooks it. Both hooks "
                      "will run";
    return out;
}
} // namespace hook_target

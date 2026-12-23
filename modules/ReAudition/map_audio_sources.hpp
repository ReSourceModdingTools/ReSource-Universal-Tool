#pragma once
#include "formats/map_audio_point.hpp"
#include "foundation/map_naming.hpp"
#include <fstream>
#include <sstream>

namespace rsr::map::sound_script
{
// Same CBNK v40 name table as open_audio_package (audio.cpp). Index
// without configuring a codec or retaining each bank's sample data.
// Playback still goes through the full package and event validation.
inline void index_bank(const fs::path &path, Results &out)
{
    auto header = read_range(path, 0, 200);
    View h{header};
    if (h.u32(0) != 0x43424e4b || h.u32(4) != 40)
        throw Error("Expected Miles v40");
    auto count = h.u32(0xb0);
    auto strings = h.u64(0x80);
    auto size = fs::file_size(path);
    if (count > 1000000 || strings >= size || size > 512ull * 1024 * 1024)
        throw Error("Invalid bank bounds");
    auto table = read_range(path, h.u64(0x68), 8ull * count);
    View entries{table};
    std::uint64_t end = 0;
    for (std::uint32_t i = 0; i < count; ++i)
    {
        auto offset = entries.u32(8 * i);
        if (offset >= size - strings)
            throw Error("Invalid event name offset");
        end = std::max<std::uint64_t>(end, std::uint64_t(offset) + 1024);
    }
    auto names = read_range(path, strings, std::min<std::uint64_t>(end, size - strings));
    View pool{names};
    std::set<std::uint64_t> ids;
    for (std::uint32_t i = 0; i < count; ++i)
        ids.insert(point_audio::sound_id(pool.cstring(entries.u32(8 * i), 1024)));
    for (auto id : ids)
        out.matches[id].push_back(out.banks.size());
    out.banks.push_back(path_text(path));
}

// Same name table as index_bank, keeping the names for browsing.
inline void index_bank_names(const fs::path &path, Results &out, std::vector<std::string> &names)
{
    auto header = read_range(path, 0, 200);
    View h{header};
    if (h.u32(0) != 0x43424e4b || h.u32(4) != 40)
        throw Error("Expected Miles v40");
    auto count = h.u32(0xb0);
    auto strings = h.u64(0x80);
    auto size = fs::file_size(path);
    if (count > 1000000 || strings >= size)
        throw Error("Invalid bank bounds");
    auto table = read_range(path, h.u64(0x68), 8ull * count);
    View entries{table};
    std::uint64_t end = 0;
    for (std::uint32_t i = 0; i < count; ++i)
    {
        auto offset = entries.u32(8 * i);
        if (offset >= size - strings)
            throw Error("Invalid event name offset");
        end = std::max<std::uint64_t>(end, std::uint64_t(offset) + 1024);
    }
    auto pool_bytes = read_range(path, strings, std::min<std::uint64_t>(end, size - strings));
    View pool{pool_bytes};
    const auto bank = out.banks.size();
    out.banks.push_back(path_text(path));
    for (std::uint32_t i = 0; i < count; ++i)
    {
        auto name = pool.cstring(entries.u32(8 * i), 1024);
        auto &banks = out.matches[point_audio::sound_id(name)];
        if (banks.empty())
            names.push_back(std::string(name));
        if (std::find(banks.begin(), banks.end(), bank) == banks.end())
            banks.push_back(bank);
    }
}

inline Results scan_sources(fs::path path, const std::string &pasted)
{
    Results out;
    std::uintmax_t remaining = 128ull << 20;
    auto read = [&](const fs::path &file) {
        auto size = fs::file_size(file);
        if (size > remaining || size > (8ull << 20))
            throw Error("Script scan size limit reached");
        remaining -= size;
        auto bytes = read_range(file, 0, size);
        return std::string(bytes.begin(), bytes.end());
    };
    if (!pasted.empty())
        Scanner{}.scan(pasted, "Pasted", out);
    if (path.empty())
        return out;
    if (fs::is_directory(path))
    {
        auto ship = path / fs::path(map_layout_folder("audioBanks"));
        if (fs::is_directory(ship))
        {
            for (auto &entry : fs::directory_iterator(ship))
            {
                if (lower(path_text(entry.path().extension())) != ".mbnk")
                    continue;
                try
                {
                    index_bank(entry.path(), out);
                }
                catch (const std::exception &e)
                {
                    out.errors.push_back(path_text(entry.path().filename()) + "  " + e.what());
                }
            }
        }
        const fs::path manifest = map_layout_path("scriptManifest", {});
        if (fs::is_directory(path / manifest.parent_path()))
            path /= manifest.parent_path();
        path /= manifest.filename();
        if (!fs::exists(path))
        {
            out.errors.push_back("Missing " + path_text(path));
            return out;
        }
    }
    auto script = [](const fs::path &file) {
        auto ext = lower(path_text(file.extension()));
        return ext == ".nut" || ext == ".gnut";
    };
    if (script(path))
    {
        Scanner{}.scan(read(path), path_text(path.filename()), out);
        ++out.files;
        return out;
    }
    if (lower(path_text(path.extension())) != ".rson")
        throw Error("Choose a game folder, scripts.rson, .nut or .gnut file.");
    // Supplied scripts.rson uses one path per line inside Scripts arrays.
    // Include all When branches as candidates. Do not execute VM predicates.
    auto root = fs::canonical(path).parent_path();
    std::istringstream input(read(path));
    bool block = false, pending = false, inside = false;
    std::set<fs::path> visited;
    for (std::string line; std::getline(input, line);)
    {
        std::string clean;
        for (std::size_t i = 0; i < line.size(); ++i)
        {
            auto pair = Text(line).substr(i, 2);
            if (!block && pair == "//")
                break;
            if (!block && pair == "/*")
            {
                block = true;
                ++i;
                continue;
            }
            if (block && pair == "*/")
            {
                block = false;
                ++i;
                continue;
            }
            if (!block)
                clean += line[i];
        }
        auto first = clean.find_first_not_of(" \t\r");
        if (first == clean.npos)
            continue;
        clean = clean.substr(first, clean.find_last_not_of(" \t\r") - first + 1);
        if (clean.starts_with("Scripts:"))
        {
            pending = true;
            clean.erase(0, 8);
        }
        if (pending && clean.find('[') != clean.npos)
        {
            inside = true;
            pending = false;
            continue;
        }
        if (!inside)
            continue;
        if (clean == "]")
        {
            inside = false;
            continue;
        }
        if (!script(path_utf8(clean)))
        {
            ++out.skipped;
            continue;
        }
        try
        {
            auto file = fs::weakly_canonical(root / checked_relative(clean));
            auto relative = file.lexically_relative(root);
            if (relative.empty() || *relative.begin() == "..")
                throw Error("Outside script folder");
            if (!visited.insert(file).second)
                continue;
            if (!fs::is_regular_file(file))
            {
                ++out.missing;
                continue;
            }
            Scanner{}.scan(read(file), clean, out);
            ++out.files;
        }
        catch (const std::exception &e)
        {
            out.errors.push_back(clean + "  " + e.what());
        }
    }
    return out;
}
}

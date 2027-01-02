#include "formats/rpak_resident_models.hpp"
#include "formats/scratch.hpp"
#include <algorithm>
#include <array>
#include <fstream>
#include <iostream>
#include <sstream>
#include <utility>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
namespace rsr
{
namespace
{
using U = std::uint64_t;
constexpr U file_header = 128, slab_row = 16, page_row = 12, pointer_row = 8, asset_row = 80;
constexpr unsigned slab_type = 3; // SF_CPU | SF_TEMP: the slabs of 1 type share 1 allocation; type 0 holds the headers
U aligned(U value, U alignment)
{
    if (!alignment || (alignment & (alignment - 1)))
        throw Error("RPAK alignment is not a power of 2");
    return (value + alignment - 1) & ~(alignment - 1);
}
}
std::vector<ResidentModelRoom> resident_model_room(std::span<const std::uint8_t> package, bool *readable)
{
    const View v{package};
    const bool plain = v.size() >= file_header && v.u32(0) == 0x6b615052 && v.u16(4) == 8 && v.u64(24) == v.u64(48) &&
                       v.u64(48) == v.size() && !v.u16(80);
    if (readable)
        *readable = plain;
    if (!plain)
        return {};
    const U slabs = v.u16(76), pages = v.u16(78), assets = v.u32(88);
    const U slab_table = file_header + v.u16(72) + v.u16(74), page_table = slab_table + slabs * slab_row,
            asset_table = page_table + pages * page_row + U(v.u32(84)) * pointer_row;
    v.require(slab_table, asset_table - slab_table + assets * asset_row);
    // As the loader does it (rtech/pak/pakalloc.cpp of the SDK): slabs of a type in turn, pages in turn in their slab.
    std::array<U, slab_type + 1> reserved{}, last{};
    std::vector<U> next(slabs), start(pages), at(pages);
    for (U i = 0; i < slabs; ++i)
    {
        const auto row = slab_table + i * slab_row;
        const auto type = v.u32(row) & slab_type;
        if (!type)
            continue;
        next[i] = aligned(reserved[type], v.u32(row + 4));
        reserved[type] = next[i] + v.u64(row + 8);
        last[type] = i;
    }
    U end = v.size();
    for (U i = pages; i--;)
    {
        const U size = v.u32(page_table + i * page_row + 8);
        if (size > end)
            throw Error("RPAK pages exceed the package");
        start[i] = end -= size;
    }
    for (U i = 0; i < pages; ++i)
    {
        const auto row = page_table + i * page_row;
        const U slab = v.u32(row);
        if (slab >= slabs)
            throw Error("RPAK page names a slab that does not exist");
        at[i] = aligned(next[slab], v.u32(row + 4));
        next[slab] = at[i] + v.u32(row + 8);
    }
    std::array<ResidentModelRoom, slab_type + 1> found;
    for (U i = 0; i < assets; ++i)
    {
        const auto row = asset_table + i * asset_row;
        const auto version = v.u32(row + 72) & 0xff;
        if (v.u32(row + 76) != 0x5f6c646d || (version != 9 && version != 10)) // "mdl_"
            continue;
        const auto place = [&](U field) {
            const U page = v.u32(field);
            if (page >= pages)
                throw Error("RPAK model points to a page that does not exist");
            return start[page] + v.u32(field + 4);
        };
        const auto header = place(row + 16);
        const U size = v.u32(header + 0x48);
        if (!v.u64(header + 0x30) || !size)
            continue;
        const U page = v.u32(header + 0x30);
        if (page >= pages)
            throw Error("RPAK model points to a page that does not exist");
        const auto type = v.u32(slab_table + U(v.u32(page_table + page * page_row)) * slab_row) & slab_type;
        const U stop = at[page] + v.u32(header + 0x34) + size;
        if (!type || stop <= reserved[type])
            continue;
        auto &room = found[type];
        room.field = slab_table + last[type] * slab_row + 8;
        room.size = v.u64(room.field);
        room.needed = std::max(room.needed, room.size + (stop - reserved[type]));
        std::string name;
        for (auto c = place(header + 0x10); c < v.size() && package[std::size_t(c)]; ++c)
            name += char(package[std::size_t(c)]);
        room.models.push_back(std::move(name));
    }
    std::vector<ResidentModelRoom> out;
    for (auto &room : found)
        if (room.needed)
            out.push_back(std::move(room));
    return out;
}
std::size_t give_resident_model_room(Bytes &package)
{
    const auto rooms = resident_model_room(package);
    for (const auto &room : rooms)
        for (unsigned i = 0; i < 8; ++i)
            package[std::size_t(room.field + i)] = std::uint8_t(room.needed >> (i * 8));
    return rooms.size();
}
void require_resident_model_room(std::span<const std::uint8_t> package, const std::string &name)
{
    const auto rooms = resident_model_room(package);
    if (rooms.empty())
        return;
    throw Error("The game can crash when it loads " + name + ": the vertex data of " + rooms.front().models.front() +
                " is read past the end of the package's memory. Repair it with: model-pak-check --pak FILE --repair");
}
int run_model_pak_check(std::span<const std::string> args)
{
    try
    {
        std::string pak, folder;
        bool repair = false;
        for (std::size_t i = 0; i < args.size(); ++i)
        {
            const auto &key = args[i];
            if (key == "--repair")
            {
                repair = true;
                continue;
            }
            if (key != "--pak" && key != "--folder")
                throw Error("Unknown option: " + key);
            auto &value = key == "--pak" ? pak : folder;
            if (i + 1 == args.size() || !value.empty())
                throw Error(key + " needs 1 path");
            value = args[++i];
        }
        if (pak.empty() == folder.empty())
            throw Error("Give either --pak or --folder");
        std::vector<fs::path> files;
        if (!pak.empty())
            files.push_back(path_utf8(pak));
        else
            for (const auto &item : fs::recursive_directory_iterator(path_utf8(folder)))
                if (item.is_regular_file() && lower(path_text(item.path().extension())) == ".rpak")
                    files.push_back(item.path());
        std::ranges::sort(files);
        std::size_t faulty = 0, repaired = 0, unread = 0;
        std::ostringstream rows;
        const char *comma = "";
        for (const auto &file : files)
        {
            std::string error;
            std::vector<ResidentModelRoom> rooms;
            bool fixed = false;
            try
            {
                bool readable = false;
                auto view = file_view(file);
                rooms = resident_model_room(view->span(), &readable);
                if (!readable)
                    error = "Not checked: the package is compressed or not a Season 3 RPAK";
                else if (repair && !rooms.empty())
                {
                    Bytes bytes(view->span().begin(), view->span().end());
                    view.reset();
                    give_resident_model_room(bytes);
                    // A new file takes the place of the old one, so another hard link to the old file keeps its content.
                    auto next = file;
                    next += ".repair-" + std::to_string(GetCurrentProcessId());
                    if (fs::exists(next))
                        throw Error("This file is in the way: " + path_text(next));
                    std::ofstream stream(next, std::ios::binary);
                    own_scratch(next);
                    stream.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
                    stream.close();
                    const bool same = stream && std::ranges::equal(file_view(next)->span(), bytes);
                    if (!same || !resident_model_room(bytes).empty() ||
                        !MoveFileExW(next.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                    {
                        std::error_code ec;
                        fs::remove(next, ec);
                        throw Error("The repaired package could not be written");
                    }
                    fixed = true;
                }
            }
            catch (const std::exception &problem)
            {
                error = problem.what();
            }
            unread += rooms.empty() && !error.empty();
            faulty += !rooms.empty();
            repaired += fixed;
            if (rooms.empty() && error.empty())
                continue;
            rows << std::exchange(comma, ",") << "{\"pak\":" << json_string(path_text(file))
                 << ",\"repaired\":" << (fixed ? "true" : "false") << ",\"error\":" << json_string(error)
                 << ",\"models\":[";
            const char *separator = "";
            for (const auto &room : rooms)
                for (const auto &model : room.models)
                    rows << std::exchange(separator, ",") << json_string(model);
            rows << "]}";
        }
        std::cout << "{\"packages\":" << files.size() << ",\"faulty\":" << faulty << ",\"repaired\":" << repaired
                  << ",\"not_checked\":" << unread << ",\"details\":[" << rows.str() << "]}\n";
        return faulty == repaired && !unread ? 0 : 2;
    }
    catch (const std::exception &problem)
    {
        std::cerr << "Model package check: " << problem.what() << '\n';
        return 2;
    }
}
}

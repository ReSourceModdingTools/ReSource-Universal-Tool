// Authored packages only. No game files.
#include "formats/rpak_resident_models.hpp"
#include "formats/scratch.hpp"
#include <algorithm>
#include <fstream>
#include <windows.h>
namespace rsr
{
namespace
{
void put(Bytes &to, std::size_t at, std::uint64_t value, unsigned width)
{
    for (unsigned i = 0; i < width; ++i)
        to.at(at + i) = std::uint8_t(value >> (8 * i));
}
}
// 2 static props. Their data lies in 1 slab, the first one's in front; each is copied with 4,096 bytes.
Bytes resident_model_fixture(std::uint32_t first, std::uint32_t second, std::uint64_t slab_extra)
{
    constexpr std::size_t slabs = 128, pages = slabs + 2 * 16, assets = pages + 3 * 12, data = assets + 2 * 80;
    constexpr std::uint32_t header = 0x60, names = 2 * header, name_size = 8, headers = names + 2 * name_size;
    Bytes out(data + headers + first + second);
    put(out, 0, 0x6b615052, 4), put(out, 4, 8, 2);
    put(out, 24, out.size(), 8), put(out, 48, out.size(), 8);
    put(out, 76, 2, 2), put(out, 78, 3, 2), put(out, 88, 2, 4);
    put(out, slabs + 4, 8, 4), put(out, slabs + 8, headers, 8);
    put(out, slabs + 16, 1, 4), put(out, slabs + 20, 4, 4), put(out, slabs + 24, first + second + slab_extra, 8);
    const std::uint32_t sizes[]{headers, first, second};
    for (std::uint32_t i = 0; i < 3; ++i)
    {
        put(out, pages + i * 12, i ? 1 : 0, 4), put(out, pages + i * 12 + 4, i ? 4 : 8, 4);
        put(out, pages + i * 12 + 8, sizes[i], 4);
    }
    for (std::uint32_t i = 0; i < 2; ++i)
    {
        const auto row = assets + i * 80, model = data + i * header;
        put(out, row + 20, i * header, 4), put(out, row + 72, 10, 1);
        std::copy_n("mdl_", 4, out.begin() + std::ptrdiff_t(row + 76));
        put(out, model + 0x14, names + i * name_size, 4);
        put(out, model + 0x30, i + 1, 4), put(out, model + 0x48, 4096, 4);
        std::copy_n(i ? "second" : "first", i ? 6 : 5, out.begin() + std::ptrdiff_t(data + names + i * name_size));
    }
    return out;
}
void test_rpak_resident_models()
{
    const auto need = [](bool ok, const std::string &why) {
        if (!ok)
            throw Error("Model package room test: " + why);
    };
    const auto models = [](std::uint32_t first, std::uint32_t second, std::uint64_t slab_extra = 0) {
        return resident_model_fixture(first, second, slab_extra);
    };
    const auto rejected = [](const Bytes &package) {
        try
        {
            require_resident_model_room(package, "fixture.rpak");
            return std::string();
        }
        catch (const Error &problem)
        {
            return std::string(problem.what());
        }
    };
    // Unrounded data is as the game stores it; only what reaches past the slab is a fault.
    need(rejected(models(100, 4096)).empty(), "a short model with room behind it was rejected");
    need(rejected(models(100, 100, 3996)).empty(), "a slab with room was rejected");
    const auto faulty = models(4096, 1000);
    const auto text = rejected(faulty);
    need(text.find("second") != text.npos && text.find("fixture.rpak") != text.npos, "the fault was not found: " + text);
    auto fixed = faulty;
    need(give_resident_model_room(fixed) == 1 && rejected(fixed).empty() && fixed.size() == faulty.size() &&
             std::ranges::equal(std::span(fixed).subspan(160), std::span(faulty).subspan(160)),
         "the repair failed or changed more than the slab");
    need(View{fixed}.u64(128 + 24) == 4096 + 4096 && give_resident_model_room(fixed) == 0, "wrong slab size");
    auto compressed = faulty;
    put(compressed, 48, faulty.size() + 1, 8);
    bool readable = true;
    need(resident_model_room(compressed, &readable).empty() && !readable, "a compressed package was read");

    struct Folder
    {
        fs::path path;
        ~Folder()
        {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    } folder{fs::temp_directory_path() / ("resource_model_room_test_" + std::to_string(GetCurrentProcessId()))};
    fs::create_directories(folder.path / "mod");
    const auto pak = folder.path / "mod" / "fixture.rpak", other = folder.path / "other.link";
    {
        std::ofstream file(pak, std::ios::binary);
        file.write(reinterpret_cast<const char *>(faulty.data()), std::streamsize(faulty.size()));
    }
    fs::create_hard_link(pak, other);
    const auto run = [&](std::vector<std::string> args) { return run_model_pak_check(args); };
    const auto place = path_text(folder.path);
    need(run({"--folder", place}) == 2 && read_file(pak) == faulty, "the check did not report the fault");
    need(run({"--folder", place, "--repair"}) == 0 && read_file(pak) == fixed, "the repair command failed");
    need(read_file(other) == faulty, "the repair wrote through a hard link");
    need(run({"--pak", path_text(pak)}) == 0 && run({}) == 2, "wrong exit codes");
}
}

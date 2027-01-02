#include "formats/stream_dedup.hpp"
#include <chrono>
#include <fstream>

namespace rsr
{
namespace
{
using U = std::uint64_t;
void need(bool ok, const char *why)
{
    if (!ok)
        throw Error(why);
}
void put(Bytes &b, std::size_t at, U value, unsigned n)
{
    for (unsigned i = 0; i < n; ++i)
        b.at(at + i) = std::uint8_t(value >> (i * 8));
}
void write(const fs::path &path, const Bytes &bytes)
{
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
    need(bool(out), "Cannot write a stream fixture");
}
// 1 STARPAK whose entries have the given sizes in pages, each filled from its seed.
struct Entry
{
    std::uint8_t seed;
    std::size_t pages;
};
Bytes starpak(std::initializer_list<Entry> entries)
{
    Bytes out(4096), directory;
    put(out, 0, 0x6b505253, 4);
    put(out, 4, 1, 4);
    for (const auto &entry : entries)
    {
        const auto row = directory.size();
        directory.resize(row + 16);
        put(directory, row, out.size(), 8);
        put(directory, row + 8, entry.pages * 4096, 8);
        for (std::size_t i = 0; i < entry.pages * 4096; ++i)
            out.push_back(std::uint8_t(entry.seed + i * 31 + i / 4096));
    }
    out.insert(out.end(), directory.begin(), directory.end());
    out.resize(out.size() + 8);
    put(out, out.size() - 8, entries.size(), 8);
    return out;
}
Bytes rpak(const std::string &path, std::initializer_list<U> handles)
{
    const auto list = path.size() + 1, assets = 128 + list;
    Bytes out(assets + handles.size() * 80);
    put(out, 0, 0x6b615052, 4);
    put(out, 4, 8, 2);
    put(out, 24, out.size(), 8);
    put(out, 48, out.size(), 8);
    put(out, 72, list, 2);
    put(out, 88, handles.size(), 4);
    std::copy(path.begin(), path.end(), out.begin() + 128);
    auto at = assets;
    for (const auto handle : handles)
    {
        put(out, at + 32, handle, 8);
        put(out, at + 40, UINT64_MAX, 8);
        at += 80;
    }
    return out;
}
// The package packed as Zstandard with much data behind its tables, of which the end is missing: only who reads no
// more than the start can open it.
Bytes cut_zstd(Bytes package)
{
    package.resize(std::size_t(8) << 20);
    constexpr std::size_t header = 128, block = std::size_t(1) << 17;
    Bytes out(package.begin(), package.begin() + header);
    const auto add = [&](U value, unsigned n) {
        out.resize(out.size() + n);
        put(out, out.size() - n, value, n);
    };
    add(0xFD2FB528, 4);
    add(0xA0, 1); // 1 segment, its size in 4 bytes
    add(package.size() - header, 4);
    for (std::size_t at = header; at < package.size() / 2; at += block) // stored blocks, the last one never comes
    {
        add(block << 3, 3);
        out.insert(out.end(), package.begin() + std::ptrdiff_t(at), package.begin() + std::ptrdiff_t(at + block));
    }
    put(out, 6, 0x8000, 2);
    put(out, 24, out.size(), 8);
    put(out, 48, package.size(), 8);
    return out;
}
U handle(const Bytes &package, std::size_t asset)
{
    const View v{package};
    return v.u64(128 + v.u16(72) + v.u16(74) + asset * 80 + 32);
}
struct Folder
{
    fs::path path = fs::temp_directory_path() /
                    ("rut-stream-dedup-test-" +
                     std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    ~Folder()
    {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};
}
void test_stream_dedup()
{
    const Folder root;
    const auto paks = root.path / L"paks" / L"Win64", mod = root.path / L"mods" / L"test" / L"paks" / L"Win64";
    fs::create_directories(paks);
    fs::create_directories(mod);
    const std::string names("x\0base.rpak\0%s.rpak\0", 20);
    write(root.path / L"game.exe", Bytes(names.begin(), names.end()));
    const std::string shared = "paks\\Win64\\shared.starpak";
    write(paks / L"base.rpak", rpak(shared, {4096}));
    write(paks / L"shared.starpak", starpak({{9, 1}, {1, 2}}));
    // Not named by the executable, so a player may not have it.
    write(paks / L"extra.rpak", rpak("paks\\Win64\\extra.starpak", {4096}));
    write(paks / L"extra.starpak", starpak({{2, 1}}));
    // Entries: stored by the game; own data; the same own data again; unused.
    const auto own = starpak({{1, 2}, {2, 1}, {2, 1}, {3, 1}});
    const auto package = rpak("mods/test/paks/Win64/own.starpak", {4096, 12288, 16384, UINT64_MAX});
    write(mod / L"own.rpak", package);
    write(mod / L"own.starpak", own);
    const std::vector<fs::path> packages{mod / L"own.rpak"};
    const auto report = deduplicate_stream_files(packages);
    need(report.changed && report.notes.empty() && report.game_files.size() == 1 &&
             report.game_files[0].declared == shared && report.bytes_before == own.size() &&
             report.bytes_after == 8192 + 16 + 8,
         "Stream deduplication report differs");
    need(read_file(mod / L"own.starpak") == starpak({{2, 1}}), "Deduplicated STARPAK differs");
    const auto after = read_file(mod / L"own.rpak");
    need(handle(after, 0) == (8192 | 1) && handle(after, 1) == 4096 && handle(after, 2) == 4096 &&
             handle(after, 3) == UINT64_MAX,
         "Deduplicated stream handles differ");
    const View v{after};
    need(v.u64(24) == after.size() && v.u64(48) == after.size() && v.u16(72) % 8 == 0 &&
             v.cstring(128) == "mods/test/paks/Win64/own.starpak" && v.cstring(128 + 33) == shared,
         "Deduplicated stream paths differ");
    need(!deduplicate_stream_files(packages).changed && read_file(mod / L"own.rpak") == after,
         "A deduplicated package changed again");
    // The names of the game's STARPAKs are read from the start of its packages, without unpacking the rest.
    write(paks / L"base.rpak", cut_zstd(rpak(shared, {4096})));
    write(mod / L"own.rpak", package);
    write(mod / L"own.starpak", own);
    need(deduplicate_stream_files(packages).changed && read_file(mod / L"own.rpak") == after,
         "A game package was unpacked as a whole to read its stream paths");
    // Everything is in the game's files: no STARPAK is left.
    write(mod / L"own.rpak", rpak("own.starpak", {4096}));
    write(mod / L"own.starpak", starpak({{1, 2}}));
    need(deduplicate_stream_files(packages).changed && !fs::exists(mod / L"own.starpak") &&
             handle(read_file(mod / L"own.rpak"), 0) == 8192,
         "A STARPAK the game already has was kept");
    // Another package streams from the same file.
    write(mod / L"own.rpak", package);
    write(mod / L"own.starpak", own);
    write(mod / L"second.rpak", package);
    const auto kept = deduplicate_stream_files(packages);
    need(!kept.changed && kept.notes.size() == 1 && read_file(mod / L"own.starpak") == own,
         "A STARPAK another package uses was changed");
    for (const auto &entry : fs::directory_iterator(mod))
        need(entry.path().extension() == L".rpak" || entry.path().extension() == L".starpak",
             "Stream deduplication left a work file");
    // A game inside the folder of another one: a file only the other game has is missing, not taken from there.
    const auto inner = root.path / L"inner" / L"paks" / L"Win64";
    fs::create_directories(inner);
    need(streaming_companion(inner / L"own.rpak", shared) == paks / L"shared.starpak",
         "A package outside a game no longer finds the STARPAK above it");
    write(root.path / L"inner" / L"game.exe", Bytes(names.begin(), names.end()));
    need(streaming_companion(inner / L"own.rpak", shared) == inner / L"shared.starpak",
         "A package took a STARPAK from another game");
}
}

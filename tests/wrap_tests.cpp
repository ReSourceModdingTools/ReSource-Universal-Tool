#include "formats/wrap.hpp"
#include "foundation/guid.hpp"
#include "modules/ReBuild/map_static_prop_rui.hpp"
#include <array>
#include <fstream>
#include <windows.h>
namespace rsr
{
void test_wrap()
{
    const auto need = [](bool ok, const char *why) {
        if (!ok)
            throw Error(std::string("WRAP self-test: ") + why);
    };
    Bytes binary(70001);
    for (std::size_t i = 0; i < binary.size(); ++i)
        binary[i] = std::uint8_t(i * 31 + (i >> 8));
    const std::string text = "echo packed\n";
    const std::vector<WrapSource> sources{
        {"cfg/first.cfg", Bytes(text.begin(), text.end())}, {"maps\\Second.bin", binary}, {"empty.txt", {}}};
    const auto pak = write_wrap_pak(sources, 1);
    struct Remove
    {
        fs::path path;
        ~Remove()
        {
            std::error_code ignored;
            fs::remove(path, ignored);
        }
    } file{fs::temp_directory_path() / ("resource_wrap_test_" + std::to_string(GetCurrentProcessId()) + ".rpak")};
    {
        std::ofstream out(file.path, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char *>(pak.data()), std::streamsize(pak.size()));
        need(bool(out), "the package is written");
    }
    const auto package = open_rpak(file.path);
    need(package.assets.size() == sources.size(), "1 asset per file");
    for (std::size_t i = 0; i < sources.size(); ++i)
    {
        const auto &asset = package.assets[i];
        need(asset.type == "wrap" && asset.version == 1 && asset.header.size == 16, "version 1 with a 16-byte header");
        need(asset.guid == string_to_guid(sources[i].path), "the GUID is the hash of the path");
        need(read_wrap(package, asset) == sources[i].data, "the payload reads back byte for byte");
    }
    bool rejected = false;
    try
    {
        write_wrap_pak(std::vector<WrapSource>{{"a/b.txt", {}}, {"A\\B.TXT", {}}}, 1);
    }
    catch (const Error &)
    {
        rejected = true;
    }
    need(rejected, "2 files with the same game path are rejected");

    // Appending to a package.
    const auto set = [](Bytes &to, std::size_t at, std::uint64_t value, unsigned width) {
        for (unsigned i = 0; i < width; ++i)
            to.at(at + i) = std::uint8_t(value >> (8 * i));
    };
    const auto fails = [](const auto &run, const std::string &names) {
        try
        {
            run();
        }
        catch (const Error &e)
        {
            return std::string(e.what()).find(names) != std::string::npos;
        }
        return false;
    };
    const auto save = [&](const Bytes &bytes) {
        std::ofstream out(file.path, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
        need(bool(out), "the package is written");
    };
    const auto stream = [](const WrapSource &source) {
        // In parts, as a file is read.
        return WrapStream{source.path, source.data.size(), [&source](const auto &give) {
                              const std::span<const std::uint8_t> all{source.data};
                              for (std::size_t at = 0; at < all.size(); at += 4099)
                                  give(all.subspan(at, std::min<std::size_t>(4099, all.size() - at)));
                          }};
    };
    const auto append = [&](const Bytes &base, const std::vector<WrapSource> &files) {
        std::vector<WrapStream> streams;
        for (const auto &source : files)
            streams.push_back(stream(source));
        Bytes out;
        const auto layout = write_wrap_pak(base, streams, 2, [&](std::span<const std::uint8_t> part) {
            out.insert(out.end(), part.begin(), part.end());
        });
        need(layout.bytes == out.size() && layout.added == files.size() && layout.pages == View{out}.u16(78),
             "the layout describes the package");
        return out;
    };
    // Every page, table and asset of the base is unchanged in the new package, and the new files read back.
    const auto check = [&](const Bytes &base, const std::vector<WrapSource> &files) {
        save(base);
        const auto before = open_rpak(file.path);
        const auto added = append(base, files);
        save(added);
        const auto after = open_rpak(file.path);
        const View a{base}, b{added};
        const auto tables = [](View v) {
            const auto pages = std::size_t(128) + v.u16(72) + v.u16(74) + v.u16(76) * std::size_t(16);
            const auto pointers = pages + v.u16(78) * std::size_t(12), assets = pointers + v.u32(84) * std::size_t(8);
            const auto references = assets + v.u32(88) * std::size_t(80);
            return std::array<std::size_t, 4>{pages, pointers, assets, references};
        };
        const auto from = tables(a), to = tables(b);
        const auto same = [&](std::size_t x, std::size_t y, std::size_t size) {
            return std::equal(base.begin() + std::ptrdiff_t(x), base.begin() + std::ptrdiff_t(x + size),
                              added.begin() + std::ptrdiff_t(y));
        };
        need(same(from[0], to[0], a.u16(78) * std::size_t(12)), "old page rows are unchanged");
        need(same(from[1], to[1], a.u32(84) * std::size_t(8)), "old pointers are unchanged");
        need(same(from[2], to[2], a.u32(88) * std::size_t(80)), "old asset rows are unchanged");
        need(a.u32(92) == b.u32(92) && a.u32(96) == b.u32(96) &&
                 same(from[3], to[3], a.u32(92) * std::size_t(8) + a.u32(96) * std::size_t(4)),
             "old references are unchanged");
        need(before.streaming_paths == after.streaming_paths, "streaming paths are unchanged");
        for (std::size_t i = 0; i < before.segments.size(); ++i)
            need(before.segments[i].size == after.segments[i].size &&
                     same(std::size_t(before.segments[i].file_offset), std::size_t(after.segments[i].file_offset),
                          std::size_t(before.segments[i].size)),
                 "old pages are unchanged");
        need(after.assets.size() == before.assets.size() + files.size(), "1 new asset per file");
        for (std::size_t i = 0; i < before.assets.size(); ++i)
            need(before.assets[i].guid == after.assets[i].guid && before.assets[i].type == after.assets[i].type &&
                     before.assets[i].dependencies == after.assets[i].dependencies,
                 "old assets keep their identity and references");
        for (std::size_t i = 0; i < files.size(); ++i)
        {
            const auto &asset = after.assets[before.assets.size() + i];
            need(asset.guid == string_to_guid(files[i].path) && read_wrap(after, asset) == files[i].data,
                 "a new file reads back byte for byte");
        }
        return added;
    };
    Bytes none(128, 0);
    set(none, 0, 0x6b615052, 4), set(none, 4, 8, 2), set(none, 24, 128, 8), set(none, 48, 128, 8);
    need(append(none, sources) == append({}, sources), "a package without assets is the same as no package");
    const auto twice = check(check(none, sources), {{"maps/third.ent", binary}, {"maps/fourth.txt", {}}});
    need(View{twice}.u16(76) == 2, "segments are shared");

    // 1 asset that refers to another by GUID, with a dependent row and a streaming path.
    {
        auto linked = append({}, {{"a.bin", Bytes(16)}, {"b.bin", Bytes(3)}});
        const std::string streaming = "paks/Win64/test.starpak";
        const std::size_t assets = 128 + 2 * 16 + 2 * 12 + 2 * 8, references = assets + 2 * 80;
        set(linked, references, string_to_guid("b.bin"), 8); // the first payload
        set(linked, assets + 64, 1, 2), set(linked, assets + 80 + 60, 1, 4);
        Bytes rows(12, 0); // GUID at page 0 offset 0; asset 0 depends
        linked.insert(linked.begin() + std::ptrdiff_t(references), rows.begin(), rows.end());
        linked.insert(linked.begin() + 128, streaming.size() + 1, 0);
        std::copy(streaming.begin(), streaming.end(), linked.begin() + 128);
        set(linked, 72, streaming.size() + 1, 2), set(linked, 92, 1, 4), set(linked, 96, 1, 4);
        set(linked, 24, linked.size(), 8), set(linked, 48, linked.size(), 8);
        check(linked, sources);
        save(linked);
        need(open_rpak(file.path).assets[0].dependencies == std::vector<std::uint64_t>{string_to_guid("b.bin")},
             "the test package has a GUID reference");
        need(wrap_pak_base(file.path) == linked, "an uncompressed package is its own base");
    }
    {
        map::StaticPropRuiRow row;
        row.rui = "ui/test.rpak";
        check(map::write_static_prop_rui_pak("mp_test", {row, {}}, 1), sources);
    }
    // Embedded streaming data keeps its bytes and its place inside a 4096-byte block.
    {
        auto embedded = append({}, {{"a.bin", binary}});
        embedded.resize((embedded.size() + 4095) / 4096 * 4096, 0);
        const auto at = embedded.size();
        embedded.insert(embedded.end(), binary.begin(), binary.end());
        set(embedded, 32, at, 8), set(embedded, 56, binary.size(), 8);
        set(embedded, 24, embedded.size(), 8), set(embedded, 48, embedded.size(), 8);
        const auto added = append(embedded, sources);
        const auto moved = View{added}.u64(32);
        need(moved % 4096 == 0 && moved + binary.size() == added.size() && View{added}.u64(24) == added.size() &&
                 std::equal(binary.begin(), binary.end(), added.begin() + std::ptrdiff_t(moved)),
             "embedded streaming data moves with its offset");
    }
    // Segments with other flags are not used, and the engine's segment array has 20 entries.
    {
        const auto other = [&](unsigned count) {
            auto bytes = none;
            bytes.resize(128 + count * std::size_t(16), 0);
            for (unsigned i = 0; i < count; ++i)
                set(bytes, 128 + i * std::size_t(16), 65, 4), set(bytes, 132 + i * std::size_t(16), 8, 4);
            set(bytes, 76, count, 2), set(bytes, 24, bytes.size(), 8), set(bytes, 48, bytes.size(), 8);
            return bytes;
        };
        need(View{check(other(18), sources)}.u16(76) == 20, "missing segments are added");
        need(fails([&] { append(other(19), sources); }, "segments"), "a 21st segment is refused");
    }
    need(fails([&] { append(twice, {{"MAPS/third.ent", {}}}); }, "MAPS/third.ent"),
         "a path that is already in the package is refused by name");
    for (const std::size_t declared : {std::size_t(5), std::size_t(3)})
        need(fails(
                 [&] {
                     const std::vector<WrapStream> wrong{
                         {"wrong.bin", declared, [](const auto &give) { give(Bytes(4)); }}};
                     write_wrap_pak({}, wrong, 1, [](std::span<const std::uint8_t>) {});
                 },
                 "wrong.bin"),
             "a file that differs from its declared size is refused by name");

    // Page layout by size alone: a payload that does not fit in the rest of a page starts the next one.
    {
        constexpr std::uint64_t gib = std::uint64_t(1) << 30, full = UINT32_MAX;
        const std::vector<std::uint64_t> sizes{3 * gib, gib - 32, 100, full - 1, 0, 2 * gib, 2 * gib - 64, 100};
        const auto pages = layout_wrap_pages(sizes);
        const std::vector<std::uint32_t> expected{0, 0, 1, 2, 3, 3, 3, 4};
        std::uint64_t end = 0;
        for (std::size_t i = 0; i < sizes.size(); ++i)
        {
            const auto place = pages.payloads[i];
            if (i && place.page != pages.payloads[i - 1].page)
                end = 0;
            need(place.page == expected[i], "a full page starts a new page");
            need(place.offset % 16 == 0 && place.offset >= end &&
                     place.offset + sizes[i] + 1 <= pages.sizes[place.page],
                 "payloads are aligned, apart and inside their page");
            end = place.offset + sizes[i] + 1;
        }
        need(pages.sizes.size() == 5, "no page is empty");
        need(fails([&] { layout_wrap_pages(std::vector<std::uint64_t>{full}); }, "page"),
             "a file larger than a page is refused");
        need(fails(
                 [&] {
                     const std::vector<WrapStream> large{{"large.bin", full, {}}};
                     write_wrap_pak({}, large, 1, [](std::span<const std::uint8_t>) {});
                 },
                 "large.bin"),
             "a file larger than a page is refused by name");
    }
}
}

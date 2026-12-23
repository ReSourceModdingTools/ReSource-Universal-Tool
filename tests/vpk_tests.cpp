#include "foundation/core.hpp"
#include "formats/lzham.hpp"
#include <chrono>
#include <fstream>

namespace rsr
{
namespace
{
void number(Bytes &b, std::uint64_t x, unsigned n)
{
    for (unsigned i = 0; i < n; ++i)
        b.push_back(static_cast<std::uint8_t>(x >> (i * 8)));
}
void string(Bytes &b, std::string_view s)
{
    b.insert(b.end(), s.begin(), s.end());
    b.push_back(0);
}
void save(const fs::path &p, const Bytes &b)
{
    std::ofstream f(p, std::ios::binary);
    f.write(reinterpret_cast<const char *>(b.data()), static_cast<std::streamsize>(b.size()));
    if (!f)
        throw Error("Cannot save VPK test fixture");
}
void expect(bool value, std::string_view message)
{
    if (!value)
        throw Error("VPK selftest: " + std::string(message));
}
template <class F> void rejects(F f, std::string_view message)
{
    bool fail = false;
    try
    {
        f();
    }
    catch (const Error &)
    {
        fail = true;
    }
    expect(fail, message);
}
Bytes fixture(unsigned version, std::string_view path = "dir", bool compressed = false, bool split = false)
{
    Bytes tree;
    string(tree, "txt");
    string(tree, path);
    string(tree, "asset");
    // CRC32 of abc, or abcdef for Respawn multichunk fixture.
    number(tree, version == 0x30002 ? 0x4b8e39ef : 0x352441c2, 4);
    number(tree, 1, 2);
    number(tree, split ? 0 : 0x7fff, 2);
    if (version == 0x30002)
    {
        number(tree, 0, 4);
        number(tree, 0, 2);
        number(tree, 0, 8);
        number(tree, 2, 8);
        number(tree, compressed ? 3 : 2, 8);
        number(tree, split ? 1 : 0x7fff, 2);
        number(tree, 0, 4);
        number(tree, 0, 2);
        number(tree, split ? 0 : 2, 8);
        number(tree, 3, 8);
        number(tree, 3, 8);
        number(tree, 0xffff, 2);
    }
    else
    {
        number(tree, 0, 4);
        number(tree, 2, 4);
        number(tree, 0xffff, 2);
    }
    tree.push_back('a');
    tree.insert(tree.end(), 3, 0);
    Bytes b;
    number(b, 0x55aa1234, 4);
    number(b, version, 4);
    number(b, tree.size(), 4);
    if (version == 2)
    {
        number(b, 2, 4);
        number(b, 0, 4);
        number(b, 0, 4);
        number(b, 0, 4);
    }
    if (version == 0x30002)
        number(b, 0, 4);
    b.insert(b.end(), tree.begin(), tree.end());
    if (!split)
    {
        b.push_back('b');
        b.push_back('c');
        if (version == 0x30002)
        {
            b.push_back('d');
            b.push_back('e');
            b.push_back('f');
        }
    }
    return b;
}
Bytes text_fixture(std::string_view text)
{
    Bytes payload(text.begin(), text.end()), tree;
    string(tree, "vmt");
    string(tree, "materials/test");
    string(tree, "literal");
    number(tree, std::stoul(crc32_hex(payload), nullptr, 16), 4);
    number(tree, 0, 2);
    number(tree, 0x7fff, 2);
    number(tree, 0, 4);
    number(tree, payload.size(), 4);
    number(tree, 0xffff, 2);
    tree.insert(tree.end(), 3, 0);
    Bytes b;
    number(b, 0x55aa1234, 4);
    number(b, 1, 4);
    number(b, tree.size(), 4);
    b.insert(b.end(), tree.begin(), tree.end());
    b.insert(b.end(), payload.begin(), payload.end());
    return b;
}
Bytes encoded_fixture(std::string_view text, std::string_view extension = "txt")
{
    Bytes payload(text.begin(), text.end()), encoded;
    unsigned occupied = 0;
    auto bits = [&](std::uint32_t value, unsigned count) {
        for (unsigned i = count; i > 0; --i)
        {
            if (!occupied)
                encoded.push_back(0);
            encoded.back() |= static_cast<std::uint8_t>(((value >> (i - 1)) & 1) << (7 - occupied));
            occupied = (occupied + 1) % 8;
        }
    };
    auto align = [&]() {
        if (occupied)
            bits(0, 8 - occupied);
    };
    bits(3, 2);
    bits(2, 2);
    auto n = static_cast<std::uint32_t>(payload.size() - 1);
    bits(n, 24);
    bits((n ^ (n >> 8) ^ (n >> 16)) & 255, 8);
    align();
    for (auto byte : payload)
        bits(byte, 8);
    bits(3, 2);
    align();
    bits(lzham::adler32(payload), 32);
    Bytes tree;
    string(tree, extension);
    string(tree, "dir");
    string(tree, "encoded");
    number(tree, std::stoul(crc32_hex(payload), nullptr, 16), 4);
    number(tree, 0, 2);
    number(tree, 0x7fff, 2);
    number(tree, 0, 4);
    number(tree, 0, 2);
    number(tree, 0, 8);
    number(tree, encoded.size(), 8);
    number(tree, payload.size(), 8);
    number(tree, 0xffff, 2);
    tree.insert(tree.end(), 3, 0);
    Bytes b;
    number(b, 0x55aa1234, 4);
    number(b, 0x30002, 4);
    number(b, tree.size(), 4);
    number(b, 0, 4);
    b.insert(b.end(), tree.begin(), tree.end());
    b.insert(b.end(), encoded.begin(), encoded.end());
    return b;
}
}
void test_vpk()
{
    auto dir = fs::temp_directory_path() /
               ("rsr-vpk-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directory(dir);
    struct Cleanup
    {
        fs::path p;
        ~Cleanup()
        {
            std::error_code ec;
            fs::remove_all(p, ec);
        }
    } cleanup{dir};
    auto path = dir / "test_dir.vpk";
    for (auto version : {1u, 2u, 0x30002u})
    {
        auto bytes = fixture(version);
        save(path, bytes);
        auto p = open_vpk(path);
        expect(p.assets.size() == 1, "member count");
        expect(p.assets[0].name == "dir/asset.txt", "exact member name");
        auto result = export_vpk(p, p.assets[0], false);
        auto wanted = version == 0x30002 ? Bytes{'a', 'b', 'c', 'd', 'e', 'f'} : Bytes{'a', 'b', 'c'};
        expect(result.files[0].bytes == wanted, "preload and ordered chunks");
        // Every strict prefix truncation must fail parsing or extraction.
        for (std::size_t n = 0; n < bytes.size(); ++n)
        {
            save(path, Bytes(bytes.begin(), bytes.begin() + n));
            rejects(
                [&] {
                    auto q = open_vpk(path);
                    export_vpk(q, q.assets.at(0), false);
                },
                "truncated fixture accepted");
        }
    }
    save(path, fixture(1, "../escape"));
    rejects([&] { open_vpk(path); }, "unsafe member path");
    auto bad = fixture(1);
    bad[bad.size() - 1] ^= 1;
    save(path, bad);
    rejects(
        [&] {
            auto p = open_vpk(path);
            export_vpk(p, p.assets[0], false);
        },
        "bad CRC accepted");
    bad = fixture(1);
    bad[8] = 0xff;
    bad[9] = 0xff;
    save(path, bad);
    rejects([&] { open_vpk(path); }, "tree range overflow");
    bad = fixture(1);
    bad[12 + 14 + 16] = 0;
    save(path, bad);
    rejects([&] { open_vpk(path); }, "entry terminator");
    bad = fixture(1);
    bad[12 + 14 + 4] = 0xff;
    bad[12 + 14 + 5] = 0xff;
    save(path, bad);
    rejects([&] { open_vpk(path); }, "preload tree range");
    bad = fixture(1);
    bad[12 + 14 + 8] = 0xff;
    save(path, bad);
    rejects([&] { open_vpk(path); }, "embedded chunk range");
    bad = fixture(2);
    bad[12] = 1;
    save(path, bad);
    rejects([&] { open_vpk(path); }, "Valve v2 embedded section bounds");
    auto compressed = fixture(0x30002, "dir", true);
    save(path, compressed);
    auto cp = open_vpk(path);
    expect(cp.assets[0].native_export, "admitted compressed route metadata");
    rejects([&] { export_vpk(cp, cp.assets[0], false); }, "malformed entropy must fail during actual decode");
    auto raw = export_vpk(cp, cp.assets[0], true);
    expect(raw.files.size() == 4, "raw chunk/preload/metadata export");
    save(path, encoded_fixture("actual original framed decoder"));
    auto encoded = open_vpk(path);
    auto extracted = export_vpk(encoded, encoded.assets[0], false);
    expect(extracted.files[0].bytes ==
               Bytes({'a', 'c', 't', 'u', 'a', 'l', ' ', 'o', 'r', 'i', 'g', 'i', 'n', 'a', 'l',
                      ' ', 'f', 'r', 'a', 'm', 'e', 'd', ' ', 'd', 'e', 'c', 'o', 'd', 'e', 'r'}),
           "compressed stored-block stream decoded and CRC verified");
    save(path, encoded_fixture("Shader { \"$basetexture\" \"test/compressed\" }", "vmt"));
    auto encoded_material = open_vpk(path);
    expect(encoded_material.assets[0].dependency_names == std::vector<std::string>({"materials/test/compressed.vtf"}),
           "compressed VMT literal dependency discovery");
    auto split = dir / "englishclient_map.bsp.pak000_dir.vpk";
    save(split, fixture(0x30002, "dir", false, true));
    save(dir / "client_map.bsp.pak000_000.vpk", Bytes{'b', 'c'});
    save(dir / "client_map.bsp.pak000_001.vpk", Bytes{'d', 'e', 'f'});
    auto sp = open_vpk(split);
    expect(export_vpk(sp, sp.assets[0], false).files[0].bytes == Bytes({'a', 'b', 'c', 'd', 'e', 'f'}),
           "localized multiarchive extraction");
    fs::remove(dir / "client_map.bsp.pak000_001.vpk");
    rejects([&] { export_vpk(sp, sp.assets[0], false); }, "missing archive part");
    Bytes empty;
    number(empty, 0x55aa1234, 4);
    number(empty, 0x30002, 4);
    number(empty, 1, 4);
    number(empty, 0, 4);
    empty.push_back(0);
    save(path, empty);
    expect(open_vpk(path).assets.empty(), "empty Respawn tree");
    empty.push_back(0);
    empty[8] = 2;
    save(path, empty);
    expect(open_vpk(path).assets.empty(), "canonical native two-zero empty Respawn2.3 tree");
    auto nonzero = empty;
    nonzero.back() = 1;
    save(path, nonzero);
    rejects([&] { open_vpk(path); }, "nonzero native empty-tree padding");
    auto extra = empty;
    extra.push_back(0);
    extra[8] = 3;
    save(path, extra);
    rejects([&] { open_vpk(path); }, "arbitrary third zero tree padding");
    save(
        path,
        text_fixture(
            "\"VertexLitGeneric\" { // comment\n \"$basetexture\" \"models/test/base\" \"$bumpmap\" \"models/test/normal\" \"$envmap\" \"env_cubemap\" }"));
    auto material = open_vpk(path);
    auto deps = material.assets[0].dependency_names;
    expect(deps == std::vector<std::string>({"materials/models/test/base.vtf", "materials/models/test/normal.vtf"}),
           "literal VMT dependency references");
    save(
        path,
        text_fixture(
            "UnlitTwoTexture { $Texture2 effects/second $ramptexture particle/ramp $opacitymap particle/mask Proxies { TextureScroll { texturescrollvar $texture2transform } AnimatedTexture { animatedtexturevar $texture2 } } }"));
    deps = open_vpk(path).assets[0].dependency_names;
    expect(deps == std::vector<std::string>(
                       {"materials/effects/second.vtf", "materials/particle/ramp.vtf", "materials/particle/mask.vtf"}),
           "secondary, ramp and opacity dependencies exclude proxy variable names");
}
}

#include "formats/rpak_chain.hpp"
#include "foundation/core.hpp"
#include <fstream>
#include <chrono>
#include <tuple>
namespace rsr
{
namespace
{
void put(Bytes &b, std::size_t at, std::uint64_t value, std::size_t width = 4)
{
    for (std::size_t i = 0; i < width; ++i)
        b.at(at + i) = static_cast<std::uint8_t>(value >> (8 * i));
}
Bytes fixture()
{
    // Header + segment + page + two relocation locations + asset + one page.
    constexpr std::size_t page = 252;
    Bytes b(page + 96);
    put(b, 0, 0x6b615052);
    put(b, 4, 8, 2);
    put(b, 24, b.size(), 8);
    put(b, 48, b.size(), 8);
    put(b, 76, 1, 2);
    put(b, 78, 1, 2);
    put(b, 84, 2);
    put(b, 88, 1);
    put(b, 132, 8);
    put(b, 136, 96, 8);
    put(b, 148, 8);
    put(b, 152, 96);
    put(b, 156, 0);
    put(b, 160, 0);
    put(b, 164, 0);
    put(b, 168, 8);
    const std::size_t a = 172;
    put(b, a, 0x123456789abcdef0ULL, 8);
    put(b, a + 24, 0xffffffffU);
    put(b, a + 32, ~std::uint64_t(0), 8);
    put(b, a + 40, ~std::uint64_t(0), 8);
    put(b, a + 48, 1, 2);
    put(b, a + 68, 40);
    put(b, a + 72, 7, 1);
    b[a + 76] = 'w';
    b[a + 77] = 'r';
    b[a + 78] = 'a';
    b[a + 79] = 'p';
    put(b, page + 4, 40);
    put(b, page + 12, 72);
    put(b, page + 20, 8);
    put(b, page + 24, 8);
    put(b, page + 28, 20, 2);
    put(b, page + 34, 4, 2);
    const std::string name = "scripts/example.nut";
    std::copy(name.begin(), name.end(), b.begin() + page + 40);
    const std::string text = "return 1";
    std::copy(text.begin(), text.end(), b.begin() + page + 72);
    return b;
}
void need(bool condition, const char *text)
{
    if (!condition)
        throw Error(std::string("RPAK selftest: ") + text);
}
}
void test_rpak()
{
    auto path =
        fs::temp_directory_path() /
        ("rsr-rpak-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".rpak");
    struct Cleanup
    {
        fs::path path;
        ~Cleanup()
        {
            std::error_code ec;
            fs::remove(path, ec);
        }
    } cleanup{path};
    auto load = [&](const Bytes &bytes) {
        {
            std::ofstream out(path, std::ios::binary);
            out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            if (!out)
                throw Error("Cannot write RPAK fixture");
        }
        return open_rpak(path);
    };
    auto good = fixture();
    auto p = load(good);
    need(p.assets.size() == 1, "asset count");
    // A file that is no RPak is refused with what is wrong with it.
    auto refused = [&](const Bytes &bytes, const char *reason) {
        try
        {
            load(bytes);
        }
        catch (const std::exception &e)
        {
            return std::string(e.what()).find(reason) != std::string::npos;
        }
        return false;
    };
    need(refused({}, "empty"), "empty file");
    need(refused({'h', 'e', 'l', 'l', 'o'}, "not an RPak"), "text file");
    need(refused({good.begin(), good.begin() + 64}, "cut off"), "cut header");
    auto other = good;
    other[4] = 9;
    need(refused(other, "version 9"), "other version");
    const auto &a = p.assets[0];
    need(a.guid == 0x123456789abcdef0ULL && a.version == 7 && a.type == "wrap", "exact identity");
    need(a.name == "scripts/example.nut" && a.native_export, "exact name and native route");
    auto native = export_rpak(p, a, false);
    need(native.files.size() == 1 && native.files[0].bytes == Bytes({'r', 'e', 't', 'u', 'r', 'n', ' ', '1'}),
         "exact payload");
    auto raw = export_rpak(p, a, true);
    need(raw.files.size() == 2 && raw.files[0].bytes.size() == 40, "raw fragment and manifest");
    {
        // An export of a few assets looked into every texture, model and animation of its package first.
        auto patches = good;
        std::copy_n("Ptch", 4, patches.begin() + 172 + 76);
        const auto looked = [&](std::uint64_t guid) {
            const PackageWantScope::Wanted wanted = [&](const Asset &asset) { return asset.guid == guid; };
            const PackageWantScope scope(guid ? &wanted : nullptr);
            const auto before = inspected_for_export();
            (void)load(patches);
            return inspected_for_export() - before;
        };
        need(!looked(1), "an export looked into an asset that is not wanted");
        need(looked(0x123456789abcdef0ULL) == 1 && looked(0) == 1, "a wanted asset was not looked into");
    }
    auto rejects = [&](Bytes b) {
        bool rejected = false;
        try
        {
            (void)load(b);
        }
        catch (const Error &)
        {
            rejected = true;
        }
        need(rejected, "malformed input accepted");
    };
    for (std::size_t size = 0; size < good.size(); ++size)
    {
        auto b = good;
        b.resize(size);
        rejects(std::move(b));
    }
    for (auto [at, value, width] :
         std::vector<std::tuple<std::size_t, std::uint64_t, std::size_t>>{{0, 0, 4},
                                                                          {4, 9, 2},
                                                                          {6, 0x100, 2},
                                                                          {80, 1, 2},
                                                                          {88, 0xffffffffU, 4},
                                                                          {144, 1, 4},
                                                                          {148, 3, 4},
                                                                          {152, 97, 4},
                                                                          {160, 95, 4},
                                                                          {252 + 4, 96, 4},
                                                                          {172 + 68, 97, 4},
                                                                          {172 + 64, 1, 2},
                                                                          {172 + 48, 2, 2},
                                                                          {100, 1, 4},
                                                                          {116, 1, 4}})
    {
        auto b = good;
        put(b, at, value, width);
        rejects(std::move(b));
    }
    auto effect = good;
    effect[248] = 'e';
    effect[249] = 'f';
    effect[250] = 'c';
    effect[251] = 't';
    put(effect, 244, 2, 1);
    put(effect, 240, 16);
    put(effect, 168, 40);
    std::fill(effect.begin() + 252, effect.end(), std::uint8_t(0));
    put(effect, 256, 40);
    put(effect, 260, 1, 8);
    put(effect, 296, 80);
    const std::string effectName = "known_effect";
    std::copy(effectName.begin(), effectName.end(), effect.begin() + 332);
    auto ep = load(effect);
    need(ep.assets[0].name == effectName && !ep.assets[0].native_export, "EFCT2 chained filename name-only route");
    auto badEffect = effect;
    put(badEffect, 296, 96);
    rejects(std::move(badEffect));
    badEffect = effect;
    put(badEffect, 256, 80);
    rejects(std::move(badEffect));
    auto multipleEffect = effect;
    put(multipleEffect, 260, 2, 8);
    auto mp = load(multipleEffect);
    need(mp.assets[0].name.empty(), "ambiguous multi-collection EFCT name guessed");
    auto compressed = good;
    put(compressed, 252 + 34, 5, 2);
    put(compressed, 252 + 20, 4);
    auto cp = load(compressed);
    need(!cp.assets[0].native_export, "compressed WRAP route admitted");
    bool rejected = false;
    try
    {
        (void)export_rpak(cp, cp.assets[0], false);
    }
    catch (const Error &)
    {
        rejected = true;
    }
    need(rejected, "compressed WRAP export accepted");
    auto streamed = good;
    put(streamed, 252 + 34, 0x14, 2);
    auto sp = load(streamed);
    need(!sp.assets[0].native_export, "streamed WRAP route admitted");
    auto traversal = good;
    std::fill(traversal.begin() + 292, traversal.begin() + 324, std::uint8_t(0));
    const std::string evil = "../bad.nut";
    std::copy(evil.begin(), evil.end(), traversal.begin() + 292);
    auto tp = load(traversal);
    rejected = false;
    try
    {
        (void)export_rpak(tp, tp.assets[0], false);
    }
    catch (const Error &)
    {
        rejected = true;
    }
    need(rejected, "traversal export accepted");
}
}

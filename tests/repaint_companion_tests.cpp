// RePaintCompanion: the merged camo list. Give it game files (r5apex.exe, r5apex_ds.exe) to check the patterns too.
#include <array>
#include <cstdio>
#include <cstring>
#include "foundation/guid.hpp"
#include "foundation/plugin_mods.hpp"
#include "plugins/repaint_companion/camo_list.hpp"

using namespace repaint_companion;
namespace
{
int failures = 0;
void check(bool good, const std::string &what)
{
    if (!good)
        ++failures, std::printf("FAIL %s\n", what.c_str());
}
Texture texture(const std::string &name, std::uint64_t asset)
{
    return {name, rsr::string_to_guid(texturePath(name)), asset};
}
std::uint64_t slot(const Native &list, std::ptrdiff_t number)
{
    const std::uint64_t *textures = nullptr;
    std::memcpy(&textures, list.header(), sizeof(textures));
    return textures[number];
}
std::uint64_t count(const Native &list)
{
    std::uint64_t value = 0;
    std::memcpy(&value, static_cast<const char *>(list.header()) + 0x10, sizeof(value));
    return value;
}
}

int main(int argc, char **argv)
{
    const std::vector<Texture> game{texture("models/camo_skins/stock_b_col", 1), texture("models/camo_skins/stock_a_col", 2)};
    const List one{"one", {texture("models/camo_skins/m_col", 10), texture("models/camo_skins/c_col", 11)}};
    const List two{"two", {texture("models/camo_skins/d_col", 12), texture("models/camo_skins/m_col", 10),
                           texture("models/camo_skins/stock_a_col", 2)}};

    check(nameKey("texture\\Models/X_col.rpak") == "models/x_col", "a name is compared without its path form");
    check(texturePath("models/x_col") == "texture/models/x_col.rpak", "the path of a texture");
    check(listPath("paks\\Win64\\My_Camos.rpak") == "texture_list/camo_skins/my_camos.rpak", "the path of a list");

    const auto merged = merge(game, {one, two}, nullptr);
    check(merged.entries.size() == 5, "a texture in 2 lists has 1 number");
    check(merged.find("models/camo_skins/stock_b_col") == 0 && merged.find("models/camo_skins/stock_a_col") == 1,
          "the game's numbers stay");
    check(merged.find("texture/models/camo_skins/C_COL.rpak") == 2 && merged.find("models/camo_skins/m_col") == 4,
          "the mods follow by name");
    check(merged.find("models/camo_skins/none") == -1 && merged.find("") == -1, "an unknown name has no number");
    check(merge(game, {two, one}, nullptr).sameNumbers(merged), "the order of the packages does not matter");
    check(merge(game, {{"server", {one.textures[1], two.textures[0], one.textures[0]}}}, nullptr).sameNumbers(merged),
          "the packages can be split in another way on a server");

    // A list without textures, as a server package has it, and the same names with textures.
    auto bare = one;
    for (auto &entry : bare.textures)
        entry.asset = 0;
    check(merge(game, {bare}, nullptr).missing.size() == 2, "textures that are not loaded are told");
    check(merge(game, {bare, one}, nullptr).entries[2].asset == 11, "a loaded texture wins over a missing one");

    // While a level runs.
    const auto fewer = merge(game, {two}, &merged);
    check(fewer.sameNumbers(merged) && fewer.entries[2].asset == 0 && fewer.entries[4].asset == 10,
          "a list that goes away keeps its numbers and loses its textures");
    const auto more = merge(game, {{"three", {texture("models/camo_skins/a_col", 13)}}, one, two}, &merged);
    check(more.find("models/camo_skins/a_col") == 5 && more.find("models/camo_skins/c_col") == 2,
          "a list that comes later gets the numbers at the end");
    const auto none = merge(game, {}, nullptr);
    check(none.entries.size() == 2 && none.missing.empty(), "the game's list is back when the mods are off");

    // More than the engine can take.
    List many{"many", {}};
    constexpr int first = 100000; // the same number of digits for all, so by name is by number
    for (int i = first; i < first + int(limit); ++i)
        many.textures.push_back(texture("models/camo_skins/x" + std::to_string(i), 100 + i));
    const auto full = merge(game, {many}, nullptr);
    check(full.entries.size() == limit && full.dropped.size() == 2 &&
              full.dropped[1] == "models/camo_skins/x" + std::to_string(first + int(limit) - 1) + " (many)",
          "camos without a number are told by name");

    check(merge(game, {one, two}, nullptr, 3).dropped.size() == 2, "a narrower network leaves less room");

    // What the engine reads. Too large for the stack.
    static const Native native(full);
    check(count(native) == limit && slot(native, 0) == 1 && slot(native, limit - 1) == full.entries.back().asset,
          "the engine's list");
    static Native small(merged);
    bool empty = count(small) == 5;
    for (auto i = -std::ptrdiff_t(limit); i < std::ptrdiff_t(limit); ++i)
        empty &= i >= 0 && i < 5 ? slot(small, i) != 0 : slot(small, i) == 0;
    check(empty, "every number 16 bits can carry is safe to read");
    small.set(3, 0);
    small.set(limit, 7);
    check(slot(small, 3) == 0, "a texture can be taken out");

    // The network tables: a prop in a table in a table, in an array, next to others, and a table used twice.
    using Raw = std::array<unsigned char, 0x88>;
    const auto put = [](Raw &prop, std::size_t offset, const auto &value) {
        std::memcpy(prop.data() + offset, &value, sizeof(value));
    };
    const auto bits = [](const Raw &prop) {
        int value = 0;
        std::memcpy(&value, prop.data() + 4, sizeof(value));
        return value;
    };
    const auto prop = [&](const char *name, int width) {
        Raw out{};
        put(out, 4, width);
        put(out, 0x40, name);
        return out;
    };
    struct RawTable
    {
        void *props;
        int count;
    };
    std::array<Raw, 2> inner{prop("m_nSkin", 10), prop("m_camoIndex", 10)};
    RawTable innerTable{inner.data(), 2};
    std::array<Raw, 3> outer{prop("baseclass", 0), prop("list", 0), prop("m_camoIndex", 20)};
    Raw element = prop("m_camoIndex", 10);
    put(outer[0], 0x70, static_cast<void *>(&innerTable));
    put(outer[1], 0x18, static_cast<void *>(&element));
    RawTable outerTable{outer.data(), 3};
    void *tables[]{&outerTable, &innerTable};
    const auto wide = widen(tables, 2);
    check(wide.changed == 2 && wide.bits == indexBits && bits(inner[1]) == indexBits && bits(element) == indexBits &&
              bits(inner[0]) == 10 && bits(outer[2]) == 20,
          "only camo numbers get wider, and none gets narrower");
    check(widen(tables, 2).changed == 0 && widen(nullptr, 0).bits == 0, "a second time and no tables");

    for (int i = 1; i < argc; ++i)
        for (const auto &pattern : patterns)
            check(modfiles::Code(argv[i]).find(pattern.bytes).has_value(), std::string(pattern.name) + " in " + argv[i]);
    std::printf(failures ? "%d failures\n" : "RePaintCompanion tests passed\n", failures);
    return failures != 0;
}

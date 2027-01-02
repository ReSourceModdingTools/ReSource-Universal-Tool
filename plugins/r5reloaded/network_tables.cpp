// A server tells each client how its classes lie in the network stream. The engine reads that only once per run of the game: after the
// first server (also the player's own level) it ignores what every other server says. 2 servers that differ, for example because one
// of them has a mod that gives a number more bits, were then read at the wrong place, and the game crashed at the first snapshot. Here
// each server's tables are read: when new ones arrive after a finished set, the old set is taken apart first, as the engine itself does
// when reading them fails, and the tables of the client's classes get back what the engine replaced in them.
#include "fixes.hpp"
#include "foundation/plugin_output.hpp"

#include <chrono>
#include <vector>

namespace
{
using Byte = unsigned char;
constexpr int nodeBytes = 0x10, nodeNext = 0xa, noNode = 0xffff; // list of decoders
constexpr int decoderBytes = 0x40e8;                              // starts with its class's receive table
constexpr int tableProps = 8, tablePropCount = 0x10, tableChildren = 0x4b8, tableDecoder = 0x4c0, tableCopyOf = 0x4d8, tableBytes = 0x4e0;
constexpr int propIsTable = 10, propTable = 0x20, propBytes = 0x68;

using Build = bool();
using ReadTable = bool(Byte *state, Byte *message);
Build *buildOriginal = nullptr;
ReadTable *readOriginal = nullptr;
std::ptrdiff_t builtFlag = 0;
Byte *const *nodes = nullptr;
const std::uint16_t *head = nullptr;
void (*destroyDecoder)(Byte *) = nullptr;
void (*release)(void *, std::size_t) = nullptr;
void (*emptyDecoders)() = nullptr;
void (*freeServerTables)() = nullptr;

// What the engine replaced in the tables of the client's classes: it puts copies of the nested tables into them.
struct Replaced
{
    Byte **place, *prop;
};
std::vector<Replaced> replaced;
std::vector<Byte *> classTables;
int sets = 0;

template <class Visit> void each_decoder(Visit visit)
{
    for (int at = *head; at != noNode;)
    {
        auto *node = *nodes + at * nodeBytes;
        at = fixes::read<std::uint16_t>(node + nodeNext);
        if (auto *decoder = fixes::read<Byte *>(node))
            visit(decoder);
    }
}
void free_copy(Byte *table)
{
    auto **props = fixes::read<Byte **>(table + tableProps);
    for (int i = 0; i < fixes::read<int>(table + tablePropCount); ++i)
        if (fixes::read<int>(props[i]) == propIsTable)
        {
            free_copy(fixes::read<Byte *>(props[i] + propTable));
            release(props[i], propBytes);
        }
    release(props, sizeof(*props));
    release(table, tableBytes);
}
void restore(bool freeCopies)
{
    for (const auto &[place, prop] : replaced)
    {
        auto *copy = *place;
        *place = prop;
        if (copy == prop || !freeCopies)
            continue;
        free_copy(fixes::read<Byte *>(copy + propTable));
        release(copy, propBytes);
    }
    for (auto *table : classTables)
    {
        *reinterpret_cast<int *>(table + tableChildren) = 0;
        *reinterpret_cast<Byte **>(table + tableDecoder) = nullptr;
    }
    replaced.clear();
    classTables.clear();
}

bool build()
{
    const auto begin = std::chrono::steady_clock::now();
    each_decoder([](Byte *decoder) {
        auto *table = fixes::read<Byte *>(decoder);
        classTables.push_back(table);
        auto **props = fixes::read<Byte **>(table + tableProps);
        for (int i = 0; i < fixes::read<int>(table + tablePropCount); ++i)
            if (fixes::read<int>(props[i]) == propIsTable)
                replaced.push_back({&props[i], props[i]});
    });
    const auto classes = classTables.size();
    const bool built = buildOriginal();
    if (!built)
        restore(false); // the engine takes its decoders apart after this and may still look at the copies
    plugin_output::line("network_tables",
                        {{"set", ++sets}, {"classes", classes}, {"state", built ? "built" : "failed"},
                         {"ms", std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - begin).count()}});
    return built;
}

bool read_table(Byte *state, Byte *message)
{
    if (state[builtFlag] && !classTables.empty())
    {
        std::vector<Byte *> decoders;
        each_decoder([&](Byte *decoder) { decoders.push_back(decoder); });
        for (auto *decoder : decoders)
        {
            destroyDecoder(decoder);
            release(decoder, decoderBytes);
        }
        emptyDecoders();
        freeServerTables();
        restore(true);
        state[builtFlag] = 0;
        plugin_output::line("network_tables", {{"set", sets}, {"state", "taken apart, another server sends its own"}, {"classes", decoders.size()}});
    }
    return readOriginal(state, message);
}

fixes::Result set(const fixes::Game &game)
{
    auto *reader = game.find("the reader of a server's network table",
                             "48 83 EC 28 80 B9 ?? ?? ?? ?? 00 74 07 B0 01 48 83 C4 28 C3 48 89 5C 24 30 48 8D 4A 28");
    // The end of the class list: builds once, and takes everything apart when that fails.
    auto *end = game.find("the end of a server's class list",
                          "80 BE ?? ?? ?? ?? 00 0F 85 ?? ?? ?? ?? E8 ?? ?? ?? ?? 84 C0 0F 85 ?? ?? ?? ?? 48 8B 8E ?? ?? ?? ?? 48 85 C9 74 05 "
                          "E8 ?? ?? ?? ?? 48 89 BE ?? ?? ?? ?? 89 BE ?? ?? ?? ?? 0F B7 35 ?? ?? ?? ?? 66 3B F5 74 39 0F 1F 40 00 48 8B 05 "
                          "?? ?? ?? ?? 0F B7 CE 48 03 C9 48 8B 1C C8 0F B7 74 C8 0A 48 85 DB 74 15 48 8B CB E8 ?? ?? ?? ?? BA E8 40 00 00 "
                          "48 8B CB E8 ?? ?? ?? ?? 66 3B F5 75 CB E8 ?? ?? ?? ??");
    constexpr int freeTablesCall = 0xed;
    if (end[freeTablesCall] != 0xe8)
        throw std::runtime_error("the engine's own way to take the tables apart is not as known");
    builtFlag = fixes::read<std::int32_t>(reader + 6);
    if (fixes::read<std::int32_t>(end + 2) != builtFlag)
        throw std::runtime_error("the mark of a finished set is not as known");
    head = reinterpret_cast<const std::uint16_t *>(fixes::target(end + 0x3b));
    nodes = reinterpret_cast<Byte *const *>(fixes::target(end + 0x4b));
    destroyDecoder = reinterpret_cast<void (*)(Byte *)>(fixes::target(end + 0x67));
    release = reinterpret_cast<void (*)(void *, std::size_t)>(fixes::target(end + 0x74));
    emptyDecoders = reinterpret_cast<void (*)()>(fixes::target(end + 0x7e));
    freeServerTables = reinterpret_cast<void (*)()>(fixes::target(end + freeTablesCall + 1));
    buildOriginal = reinterpret_cast<Build *>(fixes::target(end + 0xe));
    auto *builder = reinterpret_cast<Byte *>(buildOriginal);
    fixes::attach(reinterpret_cast<void **>(&buildOriginal), reinterpret_cast<void *>(build));
    plugin_output::hook_set("build of the network tables", builder);
    readOriginal = reinterpret_cast<ReadTable *>(reader);
    fixes::attach(reinterpret_cast<void **>(&readOriginal), reinterpret_cast<void *>(read_table));
    plugin_output::hook_set("reader of a server's network table", reader);
    plugin_output::value("network_tables", [] {
        return "set " + std::to_string(sets) + ", " + std::to_string(classTables.size()) + " classes";
    });
    return {fixes::Outcome::set, "a client reads each server's own network tables, not only the first one's"};
}
void remove()
{
    fixes::detach(reinterpret_cast<void **>(&readOriginal), reinterpret_cast<void *>(read_table));
    fixes::detach(reinterpret_cast<void **>(&buildOriginal), reinterpret_cast<void *>(build));
}
}

const fixes::Fix fixes::networkTables{"network_tables", set, remove};

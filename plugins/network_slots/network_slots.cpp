// How it works.
// A category (global, per player, per Titan ...) has 1 entity whose network table holds a fixed number of bools, ranges, integers,
// times and entities. The table is part of the network protocol, so it stays. A category that needs more gets further entities of the
// same class, here called pages: page 1 holds the slots that did not fit into the category's own entity, page 2 those that did not fit
// into page 1. The owner of a page is the entity before it, which is how the client finds out what a page belongs to.
//
// The engine keeps the default of a slot in an array of the category and addresses it as array + slot * size, in many places.
// A slot on a page gets a number for which that address lies in our own memory, so all those places work as they are. The same is done
// with the names: the engine addresses a name's entry as table + index * size.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <detours.h>

#include "network_slots.hpp"
#include "foundation/plugin_mods.hpp"
#include "foundation/plugin_output.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace
{
using Byte = unsigned char;
using Handle = std::uint32_t;
constexpr Handle noHandle = 0xffffffff;
constexpr int categories = 5, kinds = 5;
enum Kind
{
    bools,
    ranges,
    ints,
    times,
    entities
};
constexpr const char *kindNames[] = {"bools", "ranges", "ints", "times", "entities"};
constexpr int valueSize[] = {1, 2, 4, 4, 4};
// Where the defaults stand in a category's block. Entities have none; their numbers only have to be different from all others.
constexpr int defaultsAt[] = {0x28, 0x38, 0x78, 0xa8, 0};
constexpr int usedAt = 0x14; // behind the room per kind

// A name's entry, the same start on both sides.
constexpr int entryCategory = 8, entryType = 0xc, entrySlot = 0x10, entryCallback = 0x30;
enum Type
{
    typeBool,
    typeInt,
    typeUnsigned,
    typeBigInt,
    typeFloat,
    typeFloatOverTime,
    typeTime,
    typeEntity
};

// The holder entity.
constexpr int handleAt = 8, clientOwnerAt = 0x43c, serverOwnerAt = 0x3a0, edictAt = 0x58;
constexpr int clientValuesAt = 0xa00, clientRunningAt = 0xc00; // the last values of the variables with a callback, and "has run"
constexpr int callbacksAt = 0x108, callbackCountAt = 0x208, callbackRoom = (clientRunningAt - clientValuesAt) / 8;
constexpr int networkableAt = 0x40;
constexpr std::size_t networkEntities = 0x3fff; // the engine's own bound, the entity numbers that go over the network
// Places in its table of functions.
constexpr int serverMask = 0xb0, serverOnRemove = 0x430, serverValues = 0x8c8, clientValues = 0x748, clientCategory = 0x718, clientThink = 0x3a0;
constexpr float thinkNow = -1293.0f, thinkNever = -1.0f;
constexpr std::uint16_t onlyForOwner = 2; // edict flag
constexpr int playerExclusive = 2;        // the category whose entity the engine sends to its owner only

constexpr std::size_t poolBytes = 1 << 20, nameBytes = 1 << 20; // address space, memory is taken as it is needed

template <class Value> Value read(const void *address)
{
    Value value;
    std::memcpy(&value, address, sizeof(value));
    return value;
}
template <class Value> void put(void *address, Value value)
{
    std::memcpy(address, &value, sizeof(value));
}
Byte *target(Byte *distance)
{
    return distance + 4 + read<std::int32_t>(distance);
}

struct Lock
{
    SRWLOCK lock = SRWLOCK_INIT;
};
struct Reading
{
    explicit Reading(Lock &lock) : lock_(lock) { AcquireSRWLockShared(&lock_.lock); }
    ~Reading() { ReleaseSRWLockShared(&lock_.lock); }
    Lock &lock_;
};
struct Writing
{
    explicit Writing(Lock &lock) : lock_(lock) { AcquireSRWLockExclusive(&lock_.lock); }
    ~Writing() { ReleaseSRWLockExclusive(&lock_.lock); }
    Lock &lock_;
};

struct Pool // the slots of 1 kind in 1 category that are on pages
{
    Byte *memory = nullptr; // their defaults
    std::int32_t first = 0; // the number of the first one
    int stock = 0;          // on each page
    int used = 0;
};

using Allocate = int(Byte *block, int kind, const char *kindName);
using Register = int(Byte *vm);
using Find = int(const char *name, std::uint64_t hash, int category, int other, bool *own);

struct Side
{
    const char *name = "";
    Byte *blocks = nullptr, *table = nullptr, *entityList = nullptr;
    int blockSize = 0, entrySize = 0, listEntry = 0, ownerAt = 0;
    std::uint32_t tableRoom = 0;
    const char *const *categoryNames = nullptr;
    Pool pools[categories][kinds];
    // A float that runs over time takes 2 ranges, and the engine remembers the first one's number only: both have to come from the same place.
    enum Pair
    {
        single,
        pairStarts,
        pairInEngine,
        pairInPool
    } pair = single;
    std::uint32_t lowest = 0; // slots below are the engine's own
    bool fitted = false;      // the room of the holders has been looked up in this level
    bool roomKnown = false;   // without it nothing goes on pages, and the engine reports a variable that has no room
    Byte *names = nullptr;    // entries that have no room in the table
    std::unordered_map<std::uint64_t, int> nameIndex;
    std::vector<Byte **> tables; // the holder classes' tables of functions
    Allocate *allocate = nullptr;
    Register *registerName = nullptr;
    Find *find = nullptr;
    Lock lock; // of pages
    std::unordered_map<Handle, std::vector<Handle>> pages;

    Byte *entity(Handle handle) const
    {
        if (handle == noHandle)
            return nullptr;
        const auto *entry = entityList + (handle & 0xffff) * static_cast<std::size_t>(listEntry);
        return read<std::uint32_t>(entry + 8) == handle >> 16 ? read<Byte *>(entry) : nullptr;
    }
    bool holder(const Byte *entity) const
    {
        const auto *functions = read<Byte *>(entity);
        return std::any_of(tables.begin(), tables.end(), [functions](Byte **table) { return reinterpret_cast<Byte *>(table) == functions; });
    }
    Byte *owner(const Byte *entity) const { return this->entity(read<Handle>(entity + ownerAt)); }
    // The category's own entity of a page, and how many pages lie between; itself and 0 when it is that entity.
    Byte *root(Byte *entity, int &depth) const
    {
        depth = 0;
        for (Byte *before = owner(entity); before && holder(before); before = owner(entity))
        {
            entity = before;
            ++depth;
        }
        return entity;
    }
    bool locate(int kind, int slot, int &category, int &index) const
    {
        for (category = 0; category < categories; ++category)
        {
            const auto &pool = pools[category][kind];
            index = slot - pool.first;
            if (slot >= pool.first && index < pool.used)
                return true;
        }
        return false;
    }
    int pagesNeeded(int category) const
    {
        int most = 0;
        for (const auto &pool : pools[category])
            if (pool.used)
                most = std::max(most, (pool.used + pool.stock - 1) / pool.stock);
        return most;
    }
    Handle page(Handle root, int number)
    {
        Reading reading(lock);
        const auto found = pages.find(root);
        return found == pages.end() || static_cast<std::size_t>(number) >= found->second.size() ? noHandle : found->second[number];
    }
    void clear()
    {
        for (auto &category : pools)
            for (int kind = 0; kind < kinds; ++kind)
            {
                auto &pool = category[kind];
                if (pool.used && kind != entities)
                    std::memset(pool.memory, 0, static_cast<std::size_t>(pool.used) * valueSize[kind]);
                pool.used = 0;
            }
        fitted = false;
        nameIndex.clear();
        Writing writing(lock);
        pages.clear();
    }
    Byte *entry(int index) const { return table + static_cast<std::int64_t>(index) * entrySize; }
};
Side server, client;

struct SetValues
{
    void (*flag)(void *, int, std::uint32_t) = nullptr;
    void (*range)(void *, int, std::uint32_t) = nullptr;
    void (*number)(void *, int, std::int32_t) = nullptr;
    void (*time)(void *, int, float) = nullptr;
    void (*entity)(void *, int, const Handle *) = nullptr;
};

struct GetValues
{
    std::uint32_t (*flag)(void *, int) = nullptr;
    std::uint32_t (*range)(void *, int) = nullptr;
    std::int32_t (*number)(void *, int) = nullptr;
    float (*time)(void *, int) = nullptr;
    Handle *(*entity)(void *, Handle *, int) = nullptr;
};

// Each holder class has room for just its category's slots, so each has its own places and functions for them, on both sides.
struct HolderClass
{
    Byte **table = nullptr;
    GetValues get;
    SetValues set; // the server's only
};
template <Side &side> std::vector<HolderClass> holderClasses;
template <Side &side> const HolderClass &classOf(const Byte *holder)
{
    const auto *functions = read<Byte *>(holder);
    for (const auto &known : holderClasses<side>)
        if (reinterpret_cast<Byte *>(known.table) == functions)
            return known;
    return holderClasses<side>.front(); // only these classes' tables lead here
}
template <Side &side> const GetValues &valuesOf(const Byte *holder)
{
    return classOf<side>(holder).get;
}

using Initialize = void(Byte *holder, Byte *owner, int category);
using LevelStart = std::int64_t(void *self, void *b, void *c, void *d);
using Mask = void *(Byte *holder, void *b, void *c, void *d);
using OnRemove = void(Byte *holder);
using Update = void(Byte *holder);
using Notify = void(Byte *holder, Byte *entry, std::uint64_t *before, std::uint64_t *now, bool changed);
using Refer = void(Byte *entity, Byte *holder, int name);
using ReadValue = void(Byte *holder, std::uint64_t *value, Byte *entry);
using Factories = Byte *();
using Spawn = void(void *unused, Byte *entity);
using Remove = void(Byte *networkable);
Initialize *initialize = nullptr;
LevelStart *serverStart = nullptr, *clientStart = nullptr;
Mask *mask = nullptr;
OnRemove *onRemove = nullptr;
Update *update = nullptr, *leave = nullptr;
Notify *notify = nullptr;
Refer *refer = nullptr, *unrefer = nullptr;
Update *referredGoes = nullptr;
ReadValue *readValue = nullptr;
Factories *factories = nullptr;
Spawn *spawn = nullptr;
Remove *removeEntity = nullptr;
std::uint16_t *wantedEdict = nullptr;
Byte **globals = nullptr;
const int *registering = nullptr; // 1 or 3 while variables may be registered

// The client's variables with a callback that have no room in the category's list.
std::vector<int> callbacks[categories];
std::unordered_map<int, std::pair<int, int>> callbackPlace;
std::unordered_map<Handle, std::vector<std::uint64_t>> lastValues;
bool clientRan = false;
std::unordered_set<Handle> clientPages;
Handle arrivingRoot = noHandle;
int arrivingPage = 0;

// Who has to be told when an entity goes: the holders of variables with a callback that name it, and those that belong to it (no name).
// The engine has a fixed number of such entities and of places for each, in the same order as here.
struct Reference
{
    Handle holder;
    int name;
};
std::unordered_map<Handle, std::vector<Reference>> references;
constexpr int referredAt = 0x9c8; // in the entity: not null while it is in the list
constexpr std::size_t referredStock = 256, referencesStock = 16;

Byte *memory = nullptr;
std::vector<std::pair<void **, void *>> attached;
std::vector<std::pair<Byte **, Byte *>> replaced; // place, the function that was there

plugin_output::Counter &pagesMade()
{
    static plugin_output::Counter counter("network_pages_made");
    return counter;
}
plugin_output::Counter &pagesFailed()
{
    static plugin_output::Counter counter("network_pages_failed");
    return counter;
}
plugin_output::Counter &pagesArrived()
{
    static plugin_output::Counter counter("network_pages_arrived");
    return counter;
}

bool commit(void *address, std::size_t bytes)
{
    return VirtualAlloc(address, bytes, MEM_COMMIT, PAGE_READWRITE) != nullptr;
}

// ---- registration, both sides ----

// How many values of each kind a holder has room for, from its class's network table. The numbers that the registration compares with
// stand elsewhere, and a game can have them higher than that (R5 Valkyrie has): a value behind the room lies in the values of the
// next kind, or behind the entity in the memory of something else.
struct Room
{
    std::string table;
    int count[kinds]{};
};
constexpr int functionOfClass = 3, classTable = 8; // server entity; its class record
constexpr int tableCount = 8, tableName = 0x4b8, propBytes = 0x88, propCount = 0x28, propIsArray = 5; // network table and its parts
const Byte *tableOf(Byte **functions) // the network table of a holder's class
{
    auto *code = functions[functionOfClass];
    if (!std::equal(code, code + 3, std::initializer_list<Byte>{0x48, 0x8d, 0x05}.begin()) || code[7] != 0xc3)
        throw std::runtime_error("the class of a holder cannot be read at " + plugin_output::place(code));
    return read<const Byte *>(target(code + 3) + classTable);
}
Room roomOf(const Byte *table)
{
    Room room{read<const char *>(table + tableName)};
    int kind = 0;
    const auto *prop = read<const Byte *>(table);
    for (int i = 0; i < read<std::int32_t>(table + tableCount); ++i, prop += propBytes)
        if (read<std::int32_t>(prop) == propIsArray)
        {
            if (kind == kinds)
                throw std::runtime_error("the network table " + room.table + " has more lists than is known");
            room.count[kind++] = read<std::int32_t>(prop + propCount);
        }
    if (kind != kinds || std::any_of(room.count, room.count + kinds, [](int count) { return count <= 0; }))
        throw std::runtime_error("the lists of the network table " + room.table + " are not as known");
    return room;
}

// The engine sets its numbers anew at each level start, before the scripts register. Both sides get theirs from the same tables, so they stay alike.
void fitToRoom(Side &side)
{
    side.fitted = true;
    try
    {
        std::vector<Room> rooms;
        for (auto **functions : server.tables)
            if (const auto *table = tableOf(functions); read<std::int32_t>(table + tableCount) > 1) // 1: only the table it builds on
                rooms.push_back(roomOf(table));
        for (int category = 0; category < categories; ++category)
        {
            const std::string name = side.categoryNames[category];
            const auto room = std::find_if(rooms.begin(), rooms.end(), [&name](const Room &one) { return one.table.ends_with("_" + name); });
            if (room == rooms.end())
                throw std::runtime_error("no network table belongs to " + name);
            for (int kind = 0; kind < kinds; ++kind)
            {
                auto *place = side.blocks + category * side.blockSize + kind * 4;
                const auto said = read<std::int32_t>(place);
                if (said <= room->count[kind])
                    continue;
                put<std::int32_t>(place, room->count[kind]);
                plugin_output::line("network_room", {{"side", side.name}, {"category", name}, {"kind", kindNames[kind]}, {"game_says", said}, {"holder_has", room->count[kind]}});
            }
        }
        side.roomKnown = true;
    }
    catch (const std::exception &error)
    {
        side.roomKnown = false;
        plugin_output::warn("the room of the network variables is not known, no pages are made: %s", error.what());
    }
}

template <Side &side> int allocateSlot(Byte *block, int kind, const char *kindName)
{
    if (!side.fitted)
        fitToRoom(side);
    const auto stock = read<std::int32_t>(block + kind * 4);
    const auto category = static_cast<int>((block - side.blocks) / side.blockSize);
    const auto engineUsed = read<std::int32_t>(block + usedAt + kind * 4);
    if (kind == ranges && side.pair == Side::pairStarts)
        side.pair = engineUsed + 1 < stock ? Side::pairInEngine : Side::pairInPool;
    if (stock <= 0 || (engineUsed < stock && (kind != ranges || side.pair != Side::pairInPool)))
        return side.allocate(block, kind, kindName);
    if (!side.roomKnown)
        return side.allocate(block, kind, kindName); // reports that there is no room
    auto &pool = side.pools[category][kind];
    const auto at = static_cast<std::size_t>(pool.used) * valueSize[kind];
    // Keeps 1 block's distance to the next pool, so that no number can mean 2 slots.
    if (at + valueSize[kind] + side.blockSize * categories > poolBytes || (kind != entities && !commit(pool.memory + at, valueSize[kind])))
        return side.allocate(block, kind, kindName); // reports that there is no room
    pool.stock = stock;
    if (!pool.used)
        plugin_output::line("network_slots_more", {{"side", side.name}, {"category", side.categoryNames[category]}, {"kind", kindNames[kind]}, {"stock", stock}});
    return pool.first + pool.used++;
}

template <Side &side> Byte *freeEntry(std::uint64_t hash) // null when the name is in the table
{
    for (auto at = hash;; ++at)
    {
        auto *entry = side.entry(static_cast<int>(at % side.tableRoom));
        const auto there = read<std::uint64_t>(entry);
        if (!there)
            return entry;
        if (there == hash)
            return nullptr;
    }
}
template <Side &side> Byte *tableEntry(std::uint64_t hash)
{
    for (auto at = hash;; ++at)
    {
        auto *entry = side.entry(static_cast<int>(at % side.tableRoom));
        if (read<std::uint64_t>(entry) == hash)
            return entry;
        if (!read<std::uint64_t>(entry))
            return nullptr;
    }
}
// Lets the engine's own code see an entry that is not in its table, for its checks and its messages.
template <Side &side, class Call> auto withEntry(int index, Call call)
{
    auto *entry = side.entry(index);
    auto *free = freeEntry<side>(read<std::uint64_t>(entry));
    std::memcpy(free, entry, side.entrySize);
    const auto result = call();
    std::memset(free, 0, side.entrySize);
    return result;
}

template <Side &side> int registerVariable(Byte *vm)
{
    constexpr std::uint32_t stringType = 0x8000010, intType = 0x5000002;
    const auto *arguments = read<Byte *>(vm + 0x58);
    const auto hash = read<std::uint32_t>(arguments + 0x10) == stringType ? read<std::uint64_t>(read<Byte *>(arguments + 0x18) + 0x38) : 0;
    if (const auto known = side.nameIndex.find(hash); known != side.nameIndex.end())
        return withEntry<side>(known->second, [vm] { return side.registerName(vm); });
    const auto type = read<std::uint32_t>(arguments + 0x30) == intType ? read<std::int32_t>(arguments + 0x38) : static_cast<std::int32_t>(read<float>(arguments + 0x38));
    side.pair = type == typeFloatOverTime ? Side::pairStarts : Side::single;
    const auto result = side.registerName(vm);
    side.pair = Side::single;
    std::uint32_t used = 0;
    for (std::uint32_t i = 0; i < side.tableRoom; ++i)
        used += read<std::uint64_t>(side.entry(static_cast<int>(i))) != 0;
    // The engine's search ends at a free entry, so 1 has to stay. The entry made last can go: no search passes over it.
    if (used < side.tableRoom || !hash)
        return result;
    auto *entry = tableEntry<side>(hash);
    auto *own = side.names + side.nameIndex.size() * side.entrySize;
    if (!entry || own + side.entrySize > side.names + nameBytes - 64 || !commit(own, side.entrySize))
    {
        plugin_output::warn("No memory for 1 more network variable name on the %s", side.name);
        return result;
    }
    if (side.nameIndex.empty())
        plugin_output::line("network_names_more", {{"side", side.name}, {"stock", side.tableRoom}});
    std::memcpy(own, entry, side.entrySize);
    std::memset(entry, 0, side.entrySize);
    side.nameIndex.emplace(hash, static_cast<int>((own - side.table) / side.entrySize));
    return result;
}

Byte *block(int category)
{
    return client.blocks + category * client.blockSize;
}

// The category's list is kept 1 short of full once there are more, so that the engine always finds room in it for the next one, and
// the last place of a holder's values is free: the engine writes there when an entity of one of ours goes.
void makeRoom(int category, bool always)
{
    auto *list = block(category);
    if (read<std::int32_t>(list + callbackCountAt) != callbackRoom || (!always && callbacks[category].empty()))
        return;
    const auto id = read<std::int32_t>(list + callbacksAt + (callbackRoom - 1) * 4);
    put(list + callbackCountAt, callbackRoom - 1);
    if (callbacks[category].empty())
        plugin_output::line("network_callbacks_more", {{"category", client.categoryNames[category]}, {"stock", callbackRoom}});
    callbackPlace[id] = {category, static_cast<int>(callbacks[category].size())};
    callbacks[category].push_back(id);
}

template <Side &side> int findVariable(const char *name, std::uint64_t hash, int category, int other, bool *own)
{
    if constexpr (&side == &client)
        if (!clientRan && (*registering == 1 || *registering == 3))
            for (int i = 0; i < categories; ++i)
                makeRoom(i, true);
    if (!side.nameIndex.empty())
        if (const auto known = side.nameIndex.find(hash); known != side.nameIndex.end())
        {
            const auto is = read<std::int32_t>(side.entry(known->second) + entryCategory);
            if (is != category && category != -1 && is != other)
                return withEntry<side>(known->second, [&] { return side.find(name, hash, category, other, own); });
            if (own)
                *own = is == category || category == -1;
            return known->second;
        }
    return side.find(name, hash, category, other, own);
}

// ---- server ----

void fill(Byte *page, int category, int number)
{
    const auto &set = classOf<server>(page).set;
    for (int kind = 0; kind < kinds; ++kind)
    {
        const auto &pool = server.pools[category][kind];
        for (int index = number * pool.stock; index < std::min(pool.used, (number + 1) * pool.stock); ++index)
        {
            const auto *value = pool.memory + static_cast<std::size_t>(index) * valueSize[kind];
            const int slot = index % pool.stock;
            switch (kind)
            {
            case bools: set.flag(page, slot, *value); break;
            case ranges: set.range(page, slot, read<std::uint16_t>(value)); break;
            case ints: break; // the engine gives a holder no defaults of these, so a slot of its own starts as 0 too
            case times: set.time(page, slot, read<float>(value)); break;
            case entities: set.entity(page, slot, &noHandle); break;
            }
        }
    }
}

// All pages that the category needs now, for 1 holder.
void grow(Byte *holder, int category)
{
    const auto root = read<Handle>(holder + handleAt);
    for (int number = 0; number < server.pagesNeeded(category); ++number)
    {
        if (server.entity(server.page(root, number)))
            continue;
        const auto className = std::string("script_net_data_") + server.categoryNames[category];
        auto *all = factories();
        auto *networkable = reinterpret_cast<Byte *(*)(Byte *, const char *)>(read<Byte *>(read<Byte *>(all) + 8))(all, className.c_str());
        *wantedEdict = 0xffff;
        auto *page = networkable ? read<Byte *>(networkable + 8) : nullptr;
        if (!page)
        {
            if (pagesFailed().hit())
                plugin_output::warn("The entity %s for more network variables could not be made", className.c_str());
            return;
        }
        spawn(nullptr, page);
        initialize(page, number ? server.entity(server.page(root, number - 1)) : holder, category);
        const auto edict = read<std::int16_t>(page + edictAt);
        if (category == playerExclusive && edict != -1)
            InterlockedOr16(reinterpret_cast<short *>(read<Byte *>(*globals + 0x78) + edict * 2 + 0x40), onlyForOwner);
        {
            Writing writing(server.lock);
            auto &list = server.pages[root];
            list.resize(std::max(list.size(), static_cast<std::size_t>(number) + 1), noHandle);
            list[number] = read<Handle>(page + handleAt);
        }
        fill(page, category, number);
        if (pagesMade().hit())
            plugin_output::line("network_page", {{"category", server.categoryNames[category]}, {"page", number + 1}, {"edict", edict}, {"count", pagesMade().count()}});
    }
}

void initializeHolder(Byte *holder, Byte *owner, int category)
{
    initialize(holder, owner, category);
    if (category >= 0 && category < categories)
        grow(holder, category);
}

void *holderMask(Byte *holder, void *b, void *c, void *d)
{
    int depth = 0;
    return mask(server.root(holder, depth), b, c, d); // a page goes to whom its category's own entity goes
}

void holderRemoved(Byte *holder)
{
    std::vector<Handle> gone;
    {
        Writing writing(server.lock);
        if (const auto found = server.pages.find(read<Handle>(holder + handleAt)); found != server.pages.end())
        {
            gone = std::move(found->second);
            server.pages.erase(found);
        }
    }
    for (auto page = gone.rbegin(); page != gone.rend(); ++page)
        if (auto *entity = server.entity(*page))
            removeEntity(entity + networkableAt);
    onRemove(holder);
}

// The page entity and the slot there of a slot that is not the engine's own; null when there is no such page (yet).
template <Side &side> Byte *pageOf(Byte *holder, int kind, int &slot, const Byte *&byDefault)
{
    int category = 0, index = 0;
    byDefault = nullptr;
    if (!side.locate(kind, slot, category, index))
        return nullptr;
    const auto &pool = side.pools[category][kind];
    byDefault = pool.memory + static_cast<std::size_t>(index) * valueSize[kind];
    slot = index % pool.stock;
    const auto root = read<Handle>(holder + handleAt);
    auto *page = side.entity(side.page(root, index / pool.stock));
    if constexpr (&side == &server)
        if (!page)
        {
            grow(holder, category);
            page = side.entity(side.page(root, index / pool.stock));
        }
    return page;
}

template <Side &side> struct Getters
{
    static std::uint32_t flag(Byte *holder, int slot)
    {
        if (static_cast<std::uint32_t>(slot) < side.lowest)
            return valuesOf<side>(holder).flag(holder, slot);
        const Byte *byDefault;
        auto *page = pageOf<side>(holder, bools, slot, byDefault);
        return page ? valuesOf<side>(page).flag(page, slot) : byDefault ? *byDefault : 0;
    }
    static std::uint32_t range(Byte *holder, int slot)
    {
        if (static_cast<std::uint32_t>(slot) < side.lowest)
            return valuesOf<side>(holder).range(holder, slot);
        const Byte *byDefault;
        auto *page = pageOf<side>(holder, ranges, slot, byDefault);
        return page ? valuesOf<side>(page).range(page, slot) : byDefault ? read<std::uint16_t>(byDefault) : 0;
    }
    static std::int32_t number(Byte *holder, int slot)
    {
        if (static_cast<std::uint32_t>(slot) < side.lowest)
            return valuesOf<side>(holder).number(holder, slot);
        const Byte *byDefault;
        auto *page = pageOf<side>(holder, ints, slot, byDefault);
        return page ? valuesOf<side>(page).number(page, slot) : 0;
    }
    static float time(Byte *holder, int slot)
    {
        if (static_cast<std::uint32_t>(slot) < side.lowest)
            return valuesOf<side>(holder).time(holder, slot);
        const Byte *byDefault;
        auto *page = pageOf<side>(holder, times, slot, byDefault);
        return page ? valuesOf<side>(page).time(page, slot) : byDefault ? read<float>(byDefault) : 0;
    }
    static Handle *entity(Byte *holder, Handle *result, int slot)
    {
        if (static_cast<std::uint32_t>(slot) < side.lowest)
            return valuesOf<side>(holder).entity(holder, result, slot);
        const Byte *byDefault;
        if (auto *page = pageOf<side>(holder, entities, slot, byDefault))
            return valuesOf<side>(page).entity(page, result, slot);
        *result = noHandle;
        return result;
    }
};

template <auto SetValues::*how, int kind, class Value> void setHolderValue(Byte *holder, int slot, Value value)
{
    if (static_cast<std::uint32_t>(slot) >= server.lowest)
    {
        const Byte *byDefault;
        holder = pageOf<server>(holder, kind, slot, byDefault);
        if (!holder)
            return; // reported where the page could not be made
    }
    (classOf<server>(holder).set.*how)(holder, slot, value);
}

// ---- client ----

int categoryOf(Byte *holder)
{
    return reinterpret_cast<int (*)(Byte *)>(read<Byte *>(read<Byte *>(holder) + clientCategory))(holder);
}
void think(Byte *holder, float when)
{
    reinterpret_cast<void (*)(Byte *, float)>(read<Byte *>(read<Byte *>(holder) + clientThink))(holder, when);
}
std::uint64_t defaultOf(const Byte *list, const Byte *entry)
{
    const auto slot = static_cast<std::int64_t>(read<std::int32_t>(entry + entrySlot));
    switch (read<std::int32_t>(entry + entryType))
    {
    case typeBool: return list[defaultsAt[bools] + slot];
    case typeBigInt: return read<std::uint32_t>(list + defaultsAt[ints] + slot * 4);
    case typeTime: return read<std::uint32_t>(list + defaultsAt[times] + slot * 4);
    case typeEntity: return noHandle;
    default: return read<std::uint16_t>(list + defaultsAt[ranges] + slot * 2);
    }
}

void tell(Byte *holder, Byte *entry, std::uint64_t *before, std::uint64_t *now, bool changed)
{
    const auto value = *now;
    const auto root = read<Handle>(holder + handleAt);
    if (root == arrivingRoot)
    {
        // The value came with a new page: to the scripts that is the first value, as with the category's own entity.
        static constexpr int kindOf[] = {bools, ranges, ranges, ints, ranges, ranges, times, entities};
        const auto slot = read<std::int32_t>(entry + entrySlot);
        const auto type = read<std::uint32_t>(entry + entryType);
        int category = 0, index = 0;
        if (type < std::size(kindOf) && static_cast<std::uint32_t>(slot) >= client.lowest && client.locate(kindOf[type], slot, category, index) &&
            index / client.pools[category][kindOf[type]].stock == arrivingPage)
            changed = false;
    }
    notify(holder, entry, before, now, changed);
    if (callbackPlace.empty())
        return;
    const auto place = callbackPlace.find(static_cast<int>((entry - client.table) / client.entrySize));
    if (place == callbackPlace.end())
        return;
    auto &last = lastValues[root];
    if (static_cast<std::size_t>(place->second.second) < last.size())
        last[place->second.second] = value;
}

// What the engine does for the callbacks in its list, for those that are not in it.
void updateMore(Byte *holder, bool first)
{
    const int category = categoryOf(holder);
    const auto &list = callbacks[category];
    if (list.empty())
        return;
    auto &last = lastValues[read<Handle>(holder + handleAt)];
    last.resize(list.size());
    bool waiting = false;
    for (std::size_t i = 0; i < list.size(); ++i)
    {
        auto *entry = client.entry(list[i]);
        std::uint64_t now = 0;
        readValue(holder, &now, entry);
        auto before = first ? defaultOf(block(category), entry) : last[i];
        const auto value = now;
        if (value != before)
            tell(holder, entry, &before, &now, !first);
        else if (read<std::int32_t>(entry + entryType) == typeEntity && (category == 1 || category == 2) && static_cast<Handle>(value) == noHandle)
        {
            Handle raw = noHandle;
            waiting |= *Getters<client>::entity(holder, &raw, read<std::int32_t>(entry + entrySlot)) != noHandle;
        }
        last[i] = value;
    }
    if (waiting)
        think(holder, thinkNow); // an entity that the client does not have yet
}

plugin_output::Counter &entitiesOver()
{
    static plugin_output::Counter counter("network_referenced_entities_over_stock");
    return counter;
}
plugin_output::Counter &referencesOver()
{
    static plugin_output::Counter counter("network_references_to_an_entity_over_stock");
    return counter;
}

void addReference(Byte *entity, Byte *holder, int name)
{
    static Byte marked = 1; // the engine only looks whether there is something
    auto &list = references[read<Handle>(entity + handleAt)];
    list.push_back({holder ? read<Handle>(holder + handleAt) : noHandle, name});
    put(entity + referredAt, &marked);
    if (references.size() > referredStock && entitiesOver().hit())
        plugin_output::line("network_references_more", {{"entities", references.size()}, {"stock", referredStock}});
    if (list.size() > referencesStock && referencesOver().hit())
        plugin_output::line("network_references_more", {{"to_1_entity", list.size()}, {"stock", referencesStock}});
}

void dropReference(Byte *entity, Byte *holder, int name)
{
    const auto known = references.find(read<Handle>(entity + handleAt));
    if (known == references.end())
        return;
    auto &list = known->second;
    const auto at = std::find_if(list.begin(), list.end(), [&](const Reference &one) { return one.name == name && client.entity(one.holder) == holder; });
    if (at != list.end())
    {
        *at = list.back();
        list.pop_back();
    }
    if (list.empty())
    {
        references.erase(known);
        put<Byte *>(entity + referredAt, nullptr);
    }
}

void holderLeaves(Byte *holder);
void referencedGoes(Byte *entity)
{
    const auto handle = read<Handle>(entity + handleAt);
    // Every call can change the list, so it is looked up again each time.
    const auto list = [handle] { const auto known = references.find(handle); return known == references.end() ? nullptr : &known->second; };
    for (auto i = list() ? list()->size() : 0; i-- > 0;)
        if (const auto *now = list(); now && i < now->size() && (*now)[i].name < 0)
            if (auto *holder = client.entity((*now)[i].holder))
                holderLeaves(holder);
    while (auto *now = list())
    {
        const auto first = now->front();
        const auto count = now->size();
        if (auto *holder = first.name < 0 ? nullptr : client.entity(first.holder))
        {
            auto *entry = client.entry(first.name);
            std::uint64_t before = handle, value = noHandle;
            tell(holder, entry, &before, &value, true);
            put(holder + clientValuesAt + read<std::int32_t>(entry + entryCallback) * 8, static_cast<std::uint64_t>(noHandle));
        }
        if (now = list(); now && now->size() == count) // nobody took it off
        {
            now->front() = now->back();
            now->pop_back();
        }
        if (now && now->empty())
            references.erase(handle);
    }
    put<Byte *>(entity + referredAt, nullptr);
}

void updateRoot(Byte *holder)
{
    clientRan = true;
    for (int i = 0; i < categories; ++i)
        makeRoom(i, false);
    const bool first = !holder[clientRunningAt];
    update(holder);
    if (holder[clientRunningAt])
        updateMore(holder, first);
}

void updateHolder(Byte *holder)
{
    int depth = 0;
    auto *root = client.root(holder, depth);
    const auto handle = read<Handle>(holder + handleAt), before = read<Handle>(root + clientOwnerAt);
    if (!depth && before == noHandle)
        return updateRoot(holder);
    if (before != noHandle && !client.entity(before))
        return think(holder, thinkNow); // what it belongs to has not arrived yet
    if (!depth)
        return updateRoot(holder);
    const auto rootHandle = read<Handle>(root + handleAt);
    bool arrived = false;
    {
        Writing writing(client.lock);
        if (!client.pages.contains(rootHandle)) // those of players who left go when the next one comes
        {
            std::erase_if(client.pages, [](const auto &known) { return !client.entity(known.first); });
            std::erase_if(clientPages, [](Handle page) { return !client.entity(page); });
        }
        auto &list = client.pages[rootHandle];
        list.resize(std::max(list.size(), static_cast<std::size_t>(depth)), noHandle);
        arrived = list[depth - 1] != handle;
        list[depth - 1] = handle;
        clientPages.insert(handle);
    }
    if (arrived && pagesArrived().hit())
        plugin_output::line("network_page_arrived", {{"category", client.categoryNames[categoryOf(holder)]}, {"page", depth}, {"count", pagesArrived().count()}});
    if (root[clientRunningAt])
    {
        if (arrived)
        {
            arrivingRoot = rootHandle;
            arrivingPage = depth - 1;
        }
        updateRoot(root);
        arrivingRoot = noHandle;
    }
    think(holder, thinkNever);
}

void holderLeaves(Byte *holder)
{
    int depth = 0;
    client.root(holder, depth);
    const auto handle = read<Handle>(holder + handleAt);
    if (depth || clientPages.contains(handle))
        return think(holder, thinkNever); // its values are told to the scripts by the category's own entity
    if (holder[clientRunningAt])
        if (const auto known = lastValues.find(handle); known != lastValues.end())
        {
            const int category = categoryOf(holder);
            for (std::size_t i = 0; i < std::min(callbacks[category].size(), known->second.size()); ++i)
            {
                auto *entry = client.entry(callbacks[category][i]);
                auto before = lastValues[handle][i], now = defaultOf(block(category), entry);
                if (before != now)
                    tell(holder, entry, &before, &now, false);
            }
            lastValues.erase(handle);
        }
    leave(holder);
}

std::int64_t serverLevel(void *self, void *b, void *c, void *d)
{
    server.clear();
    return serverStart(self, b, c, d);
}

std::int64_t clientLevel(void *self, void *b, void *c, void *d)
{
    client.clear();
    for (auto &list : callbacks)
        list.clear();
    callbackPlace.clear();
    lastValues.clear();
    clientPages.clear();
    references.clear();
    clientRan = false;
    return clientStart(self, b, c, d);
}

// ---- finding and setting ----

struct Game
{
    explicit Game(const std::filesystem::path &executable) : code(executable), image(reinterpret_cast<Byte *>(GetModuleHandleW(nullptr))) {}
    Byte *find(const char *what, const char *pattern) const
    {
        const auto found = code.find(pattern);
        if (!found)
            throw std::runtime_error(std::string("the code of ") + what + " is not in this game exactly once");
        return image + *found;
    }
    modfiles::Code code;
    Byte *image;
};

// The place that an instruction in a function points at, after a look that the instruction is there.
Byte *points(Byte *function, int at, std::initializer_list<Byte> instruction)
{
    if (!std::equal(instruction.begin(), instruction.end(), function + at))
        throw std::runtime_error("the code at " + plugin_output::place(function + at) + " is different from what is known");
    return target(function + at + instruction.size());
}

// Every table in the image that has these functions in a row.
std::vector<Byte **> tablesWith(Byte *image, const std::vector<Byte *> &functions, int at)
{
    std::vector<Byte **> found;
    const auto *headers = reinterpret_cast<const IMAGE_NT_HEADERS *>(image + reinterpret_cast<const IMAGE_DOS_HEADER *>(image)->e_lfanew);
    const auto *section = IMAGE_FIRST_SECTION(headers);
    for (unsigned i = 0; i < headers->FileHeader.NumberOfSections; ++i, ++section)
    {
        if ((section->Characteristics & (IMAGE_SCN_MEM_WRITE | IMAGE_SCN_MEM_EXECUTE)) || !(section->Characteristics & IMAGE_SCN_MEM_READ))
            continue;
        auto **begin = reinterpret_cast<Byte **>(image + section->VirtualAddress);
        auto **end = begin + section->Misc.VirtualSize / sizeof(Byte *);
        for (auto **place = begin; (place = std::search(place, end, functions.begin(), functions.end())) != end; ++place)
            found.push_back(place - at / sizeof(Byte *));
    }
    return found;
}

void replace(Byte **place, void *function)
{
    DWORD before = 0;
    if (!VirtualProtect(place, sizeof(*place), PAGE_READWRITE, &before))
        throw std::runtime_error("a table of functions cannot be made writable, Windows error " + std::to_string(GetLastError()));
    replaced.emplace_back(place, *place);
    InterlockedExchangePointer(reinterpret_cast<void **>(place), function);
    VirtualProtect(place, sizeof(*place), before, &before);
}

// Address space above the image: the numbers of slots and names are positive and have 31 bits.
Byte *reserveAbove(Byte *image, std::size_t bytes)
{
    const auto *headers = reinterpret_cast<const IMAGE_NT_HEADERS *>(image + reinterpret_cast<const IMAGE_DOS_HEADER *>(image)->e_lfanew);
    SYSTEM_INFO system;
    GetSystemInfo(&system);
    const auto step = static_cast<std::uintptr_t>(system.dwAllocationGranularity);
    auto at = reinterpret_cast<std::uintptr_t>(image) + headers->OptionalHeader.SizeOfImage;
    const auto last = reinterpret_cast<std::uintptr_t>(image) + 0x7fffffff - bytes;
    MEMORY_BASIC_INFORMATION region;
    while ((at = (at + step - 1) / step * step) < last && VirtualQuery(reinterpret_cast<void *>(at), &region, sizeof(region)))
    {
        const auto end = reinterpret_cast<std::uintptr_t>(region.BaseAddress) + region.RegionSize;
        if (region.State == MEM_FREE && end - at >= bytes)
            if (auto *got = VirtualAlloc(reinterpret_cast<void *>(at), bytes, MEM_RESERVE, PAGE_READWRITE))
                return static_cast<Byte *>(got);
        at = end;
    }
    throw std::runtime_error("no free addresses near the game's image");
}

Byte *divideMemory(Side &side, Byte *at)
{
    side.lowest = 0xffffffff;
    for (int kind = 0; kind < kinds; ++kind)
        for (int category = 0; category < categories; ++category, at += poolBytes)
        {
            auto &pool = side.pools[category][kind];
            const auto *defaults = side.blocks + category * side.blockSize + defaultsAt[kind];
            pool.memory = at + (defaults - at) % valueSize[kind];
            if (pool.memory < at)
                pool.memory += valueSize[kind];
            pool.first = static_cast<std::int32_t>((pool.memory - defaults) / valueSize[kind]);
            side.lowest = std::min(side.lowest, static_cast<std::uint32_t>(pool.first));
        }
    side.names = side.table + ((at - side.table) / side.entrySize + 1) * side.entrySize;
    return at + nameBytes;
}

void attach(void *original, void *replacement, const char *what)
{
    auto **place = static_cast<void **>(original);
    auto *function = *place;
    if (const auto error = DetourAttach(place, replacement); error != NO_ERROR)
        throw std::runtime_error(std::string("Detours error ") + std::to_string(error) + " at " + what);
    attached.emplace_back(place, replacement);
    plugin_output::hook_set(what, function);
}

template <class Function> void set(Function *&place, Byte *function)
{
    place = reinterpret_cast<Function *>(function);
}
}

namespace network_slots
{
Result start(const std::filesystem::path &executable)
{
    const Game game(executable);
    auto *const clientFind = game.find("the client's search for a network variable", "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 30 4C 8B D2 49 63 D9 48 BE 77 BE 9F 1A 2F DD 24 06");
    auto *const serverFind = game.find("the server's search for a network variable", "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 30 4C 8B D2 49 63 D9 48 8B F9");
    auto *const clientAllocate = game.find("the client's slots", "48 83 EC 28 48 63 C2 4D 8B D8 8B 54 81 14 44 8B 14 81 4C 8D 0C 81 41 3B D2 7C 4C 48 8D 05 ?? ?? ?? ?? 45 8B CA 48 2B C8 4C 8D 05 ?? ?? ?? ?? 48 B8 2B 4E 48 C9 B3 8C E8 03");
    auto *const serverAllocate = game.find("the server's slots", "48 83 EC 28 48 63 C2 4D 8B D8 8B 54 81 14 44 8B 14 81 4C 8D 0C 81 41 3B D2 7C 4C 48 8D 05 ?? ?? ?? ?? 45 8B CA 48 2B C8 4C 8D 05 ?? ?? ?? ?? 48 B8 E1 83 0F 3E F8 E0 83 0F");
    constexpr auto registerStart = "41 56 48 83 EC 70 8B 05 ?? ?? ?? ?? 4C 8B F1 83 F8 01 7D 18 48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? B8 FF FF FF FF 48 83 C4 70 41 5E C3 7E 1D 83 F8 03 74 18 48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? B8 FF FF FF FF 48 83 C4 70 41 5E C3 ";
    auto *const clientRegister = game.find("the client's registration", (std::string(registerStart) + "4C 8B 59 58").c_str());
    auto *const serverRegister = game.find("the server's registration", (std::string(registerStart) + "48 8B 49 58").c_str());
    auto *const updateCode = game.find("the client's update of a holder", "40 55 57 48 83 EC 78");
    auto *const leaveCode = game.find("the end of a holder on the client", "40 56 48 83 EC 60 80 B9 00 0C 00 00 00");
    auto *const initializeCode = game.find("the start of a holder", "48 89 5C 24 20 56 57 41 57 48 83 EC 20 48 8B 05 ?? ?? ?? ??");
    auto *const maskCode = game.find("the receivers of a holder", "44 8B 81 A0 03 00 00 4C 8B CA");
    auto *const clientStartCode = game.find("the client's level start", "48 89 5C 24 08 57 48 83 EC 20 C6 41 18 00 33 FF");
    auto *const serverStartCode = game.find("the server's level start", "40 53 48 83 EC 20 48 8B 15 ?? ?? ?? ?? 48 8B 1D ?? ?? ?? ??");
    auto *const global = game.find("the global holder", "40 57 48 83 EC 20 48 8B 05 ?? ?? ?? ?? 48 8B F9 83 78 70 01");
    auto *const removeNow = game.find("the removal of an entity", "48 85 C9 74 4B 53 48 83 EC 20 F6 81 30 02 00 00 01");

    // Another plugin of this game may have set this already; its hook is the jump at the start of the function.
    if (!std::equal(serverAllocate, serverAllocate + 4, std::initializer_list<Byte>{0x48, 0x83, 0xec, 0x28}.begin()))
        return {false, "the slots are handled already, the code goes elsewhere"};

    server.name = "server";
    client.name = "client";
    set(client.find, clientFind);
    set(server.find, serverFind);
    set(client.allocate, clientAllocate);
    set(server.allocate, serverAllocate);
    set(client.registerName, clientRegister);
    set(server.registerName, serverRegister);
    set(update, updateCode);
    set(leave, leaveCode);
    set(initialize, initializeCode);
    set(mask, maskCode);
    set(clientStart, clientStartCode);
    set(serverStart, serverStartCode);

    client.blocks = points(clientAllocate, 0x1b, {0x48, 0x8d, 0x05});
    server.blocks = points(serverAllocate, 0x1b, {0x48, 0x8d, 0x05});
    client.blockSize = 0x20c;
    server.blockSize = 0x108;
    client.categoryNames = reinterpret_cast<const char *const *>(points(clientAllocate, 0x28, {0x4c, 0x8d, 0x05}));
    server.categoryNames = reinterpret_cast<const char *const *>(points(serverAllocate, 0x28, {0x4c, 0x8d, 0x05}));
    client.table = points(clientFind, 0x25, {0x4c, 0x8d, 0x0d});
    server.table = points(serverFind, 0x25, {0x4c, 0x8d, 0x0d});
    client.entrySize = 0x38;
    server.entrySize = 0x20;
    client.tableRoom = read<std::uint32_t>(clientFind + 0x48);
    server.tableRoom = read<std::uint32_t>(serverFind + 0x48);
    client.entityList = points(updateCode, 0x26, {0x48, 0x8d, 0x05});
    server.entityList = points(maskCode, 0x14, {0x48, 0x8d, 0x0d});
    client.listEntry = 32;
    server.listEntry = 48;
    client.ownerAt = clientOwnerAt;
    server.ownerAt = serverOwnerAt;
    registering = reinterpret_cast<const int *>(points(clientRegister, 6, {0x8b, 0x05}));
    set(refer, game.find("the note of an entity that a network variable names", "48 89 5C 24 20 55 56 41 57 48 83 EC 20 48 8B 99 C8 09 00 00"));
    set(unrefer, game.find("the end of such a note", "48 89 5C 24 10 57 4C 8B 91 C8 09 00 00"));
    set(referredGoes, game.find("the end of an entity that network variables name", "40 53 57 41 54 41 56 41 57 48 83 EC 40 8B 41 08"));
    set(readValue, points(updateCode, 0x125, {0xe8}));
    set(notify, points(updateCode, 0x202, {0xe8}));
    globals = reinterpret_cast<Byte **>(points(initializeCode, 0xd, {0x48, 0x8b, 0x05}));
    set(factories, points(global, 0x1b, {0xe8}));
    wantedEdict = reinterpret_cast<std::uint16_t *>(points(global, 0x36, {0x66, 0x89, 0x0d}));
    set(spawn, points(global, 0x4d, {0xe8}));
    set(removeEntity, points(removeNow, 0x28, {0xe9}));
    for (auto *side : {&client, &server})
        if (side->tableRoom < 2 || side->tableRoom > 0x10000)
            throw std::runtime_error("the room for names of the " + std::string(side->name) + " cannot be read");

    const auto bytes = [](auto *function) { return reinterpret_cast<Byte *>(function); };
    client.tables = tablesWith(game.image, {game.find("a holder's flags on the client", "48 63 C2 0F B6 84 08 40 0C 00 00")}, clientValues); // the one value all have at the same place
    server.tables = tablesWith(game.image, {maskCode}, serverMask); // only the holders have receivers of their own kind
    if (client.tables.empty() || server.tables.empty())
        throw std::runtime_error("the classes of the holders are not as known, or another plugin changed them");
    // Each of these functions begins by widening the slot's number.
    const auto checked = [](const char *whose, Byte **values, int count) {
        for (int i = 0; i < count; ++i)
            if (!(values[i][1] == 0x63 && (values[i][0] & 0xf0) == 0x40))
                throw std::runtime_error(std::string("a value function of the ") + whose + "'s holders is different from what is known: " + plugin_output::place(values[i]));
    };
    const auto getters = [](GetValues &get, Byte **values) {
        set(get.flag, values[0]);
        set(get.range, values[1]);
        set(get.number, values[2]);
        set(get.time, values[3]);
        set(get.entity, values[4]);
    };
    holderClasses<client>.clear();
    holderClasses<server>.clear();
    for (auto **table : client.tables)
    {
        checked("client", table + clientValues / 8, kinds);
        auto &known = holderClasses<client>.emplace_back();
        known.table = table;
        getters(known.get, table + clientValues / 8);
    }
    set(onRemove, server.tables.front()[serverOnRemove / 8]);
    for (auto **table : server.tables)
    {
        if (table[serverOnRemove / 8] != bytes(onRemove))
            throw std::runtime_error("the classes of the server's holders are not as known, or another plugin changed them");
        auto **values = table + serverValues / 8;
        checked("server", values, 2 * kinds);
        auto &known = holderClasses<server>.emplace_back();
        known.table = table;
        getters(known.get, values);
        set(known.set.flag, values[5]);
        set(known.set.range, values[6]);
        set(known.set.number, values[7]);
        set(known.set.time, values[8]);
        set(known.set.entity, values[9]);
    }

    memory = reserveAbove(game.image, 2 * (categories * kinds * poolBytes + nameBytes));
    divideMemory(server, divideMemory(client, memory));

    LONG error = DetourTransactionBegin();
    if (error == NO_ERROR)
        error = DetourUpdateThread(GetCurrentThread());
    try
    {
        if (error != NO_ERROR)
            throw std::runtime_error("Detours error " + std::to_string(error));
        attach(&client.allocate, reinterpret_cast<void *>(allocateSlot<client>), "client_slots");
        attach(&server.allocate, reinterpret_cast<void *>(allocateSlot<server>), "server_slots");
        attach(&client.registerName, reinterpret_cast<void *>(registerVariable<client>), "client_registration");
        attach(&server.registerName, reinterpret_cast<void *>(registerVariable<server>), "server_registration");
        attach(&client.find, reinterpret_cast<void *>(findVariable<client>), "client_search");
        attach(&server.find, reinterpret_cast<void *>(findVariable<server>), "server_search");
        attach(&initialize, reinterpret_cast<void *>(initializeHolder), "server_holder_start");
        attach(&update, reinterpret_cast<void *>(updateHolder), "client_holder_update");
        attach(&leave, reinterpret_cast<void *>(holderLeaves), "client_holder_end");
        attach(&notify, reinterpret_cast<void *>(tell), "client_callbacks");
        attach(&refer, reinterpret_cast<void *>(addReference), "client_references");
        attach(&unrefer, reinterpret_cast<void *>(dropReference), "client_references_end");
        attach(&referredGoes, reinterpret_cast<void *>(referencedGoes), "client_referenced_entity_end");
        attach(&clientStart, reinterpret_cast<void *>(clientLevel), "client_level_start");
        attach(&serverStart, reinterpret_cast<void *>(serverLevel), "server_level_start");
        if (error = DetourTransactionCommit(); error != NO_ERROR)
            throw std::runtime_error("Detours error " + std::to_string(error));
    }
    catch (...)
    {
        DetourTransactionAbort();
        attached.clear();
        VirtualFree(memory, 0, MEM_RELEASE);
        memory = nullptr;
        throw;
    }
    using ClientGet = Getters<client>;
    using ServerGet = Getters<server>;
    void *const clientNow[] = {reinterpret_cast<void *>(ClientGet::flag), reinterpret_cast<void *>(ClientGet::range), reinterpret_cast<void *>(ClientGet::number),
                               reinterpret_cast<void *>(ClientGet::time), reinterpret_cast<void *>(ClientGet::entity)};
    void *const serverNow[] = {reinterpret_cast<void *>(ServerGet::flag),
                               reinterpret_cast<void *>(ServerGet::range),
                               reinterpret_cast<void *>(ServerGet::number),
                               reinterpret_cast<void *>(ServerGet::time),
                               reinterpret_cast<void *>(ServerGet::entity),
                               reinterpret_cast<void *>(setHolderValue<&SetValues::flag, bools, std::uint32_t>),
                               reinterpret_cast<void *>(setHolderValue<&SetValues::range, ranges, std::uint32_t>),
                               reinterpret_cast<void *>(setHolderValue<&SetValues::number, ints, std::int32_t>),
                               reinterpret_cast<void *>(setHolderValue<&SetValues::time, times, float>),
                               reinterpret_cast<void *>(setHolderValue<&SetValues::entity, entities, const Handle *>)};
    try
    {
        for (auto **table : client.tables)
            for (std::size_t i = 0; i < std::size(clientNow); ++i)
                replace(table + clientValues / 8 + i, clientNow[i]);
        for (auto **table : server.tables)
        {
            for (std::size_t i = 0; i < std::size(serverNow); ++i)
                replace(table + serverValues / 8 + i, serverNow[i]);
            replace(table + serverMask / 8, reinterpret_cast<void *>(holderMask));
            replace(table + serverOnRemove / 8, reinterpret_cast<void *>(holderRemoved));
        }
    }
    catch (...)
    {
        stop();
        throw;
    }
    plugin_output::value("network_slots", state);
    plugin_output::line("network_slots", {{"marker", marker}, {"client_classes", client.tables.size()}, {"server_classes", server.tables.size()}, {"names", client.tableRoom}});
    return {true, "slots, names and callbacks of script network variables grow with what the scripts register"};
}

std::string state()
{
    std::string text;
    for (auto *side : {&server, &client})
    {
        if (!side->blocks)
            return "not set";
        std::uint32_t names = 0;
        for (std::uint32_t i = 0; i < side->tableRoom; ++i)
            names += read<std::uint64_t>(side->entry(static_cast<int>(i))) != 0;
        text += std::string(text.empty() ? "" : "; ") + side->name + " names " + std::to_string(names) + "+" + std::to_string(side->nameIndex.size()) + " of " + std::to_string(side->tableRoom);
        for (int category = 0; category < categories; ++category)
        {
            const auto *list = side->blocks + category * side->blockSize;
            text += std::string(", ") + side->categoryNames[category];
            for (int kind = 0; kind < kinds; ++kind)
            {
                const auto more = side->pools[category][kind].used;
                text += std::string(" ") + kindNames[kind] + " " + std::to_string(read<std::int32_t>(list + usedAt + kind * 4)) + (more ? "+" + std::to_string(more) : "") + "/" +
                        std::to_string(read<std::int32_t>(list + kind * 4));
            }
            if (side == &client)
                text += " callbacks " + std::to_string(read<std::int32_t>(list + callbackCountAt) + callbacks[category].size()) + "/" + std::to_string(callbackRoom);
            text += " pages " + std::to_string(side->pagesNeeded(category));
        }
        Reading reading(side->lock);
        std::size_t here = 0;
        for (const auto &[root, pages] : side->pages)
            here += static_cast<std::size_t>(std::count_if(pages.begin(), pages.end(), [side](Handle page) { return side->entity(page) != nullptr; }));
        text += ", page entities " + std::to_string(here) + " of " + std::to_string(side->pages.size()) + " holders";
    }
    std::size_t most = 0;
    for (const auto &[entity, list] : references)
        most = std::max(most, list.size());
    text += "; entities named by variables with callbacks " + std::to_string(references.size()) + ", most often " + std::to_string(most) + " times";
    // Each page on the server is an entity of the network, and the engine has a fixed room for those.
    std::size_t used = 0;
    for (std::size_t i = 0; i < networkEntities; ++i)
        used += read<Byte *>(server.entityList + i * server.listEntry) != nullptr;
    text += "; server network entities " + std::to_string(used) + " of " + std::to_string(networkEntities);
    return text;
}

void stop()
{
    for (; !replaced.empty(); replaced.pop_back())
    {
        const auto [place, function] = replaced.back();
        DWORD before = 0;
        if (VirtualProtect(place, sizeof(*place), PAGE_READWRITE, &before))
        {
            InterlockedExchangePointer(reinterpret_cast<void **>(place), function);
            VirtualProtect(place, sizeof(*place), before, &before);
        }
    }
    if (DetourTransactionBegin() == NO_ERROR)
    {
        DetourUpdateThread(GetCurrentThread());
        for (const auto &[place, replacement] : attached)
            DetourDetach(place, replacement);
        DetourTransactionCommit();
    }
    attached.clear();
    if (memory)
        VirtualFree(memory, 0, MEM_RELEASE);
    memory = nullptr;
}
}

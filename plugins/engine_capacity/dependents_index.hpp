#pragma once
#include "native_patch.hpp"
#include <algorithm>
#include <bit>
#include <cstddef>

namespace resource::assettracker
{
// When a pak is unloaded or replaces assets of another one, the game lists the assets it touches and counts for each
// what must be handled before it. Its function for that (0x43d760) walks the whole list again for every single
// dependent, so the time grows with the square of the number of assets in a pak, and searches the tables of all loaded
// paks for every asset. The same list is kept here, in the same order and with the same counts; an asset is found by its
// GUID, in the list and, once the searches have cost as much as an index of them, in the tables.
class DependentsIndex
{
  public:
    using Patch = native::Patch;
    struct Pair
    {
        std::uint64_t guid, dependent;
    };
    // The dependents of a loaded pak, sorted by GUID.
    struct Table
    {
        std::uint32_t count, sorted;
        Pair pairs[1];
    };
    struct Affected
    {
        std::uint64_t guid;
        std::int64_t waits;
    };
    // The game's work buffer.
    struct Context
    {
        std::uint32_t slots, tables, affected, unloading;
        const Table *table[512];
        // The rest of the buffer. The slot numbers of a loading pak begin after 40000 assets; the game reads them only
        // while it loads, and the longer lists seen are those of unloaded paks.
        Affected asset[72768];
    };
    static_assert(offsetof(Context, asset) == 0x1010 && sizeof(Context) == 0x11d410);

    // A new list: the assets of the pak itself, each waiting for nothing yet. The tables stay as they are until the list
    // is worked off.
    void Start(const Context &context)
    {
        std::fill(places_.begin(), places_.end(), 0u);
        used_ = 0;
        for (std::uint32_t i = 0; i < context.affected; ++i)
            Remember(context, i);
        indexed_ = false;
        searched_ = pairs_ = 0;
        for (std::uint32_t t = 0; t < context.tables; ++t)
            pairs_ += context.table[t]->count;
    }
    // What 0x43d760 does: `delta` for every dependent of `guid` in every loaded pak, a new entry for a new one.
    void Adjust(Context &context, std::uint64_t guid, std::int64_t delta)
    {
        if (!indexed_ && searched_ > pairs_)
            IndexTables(context);
        if (indexed_)
        {
            for (auto r = runs_.empty() ? 0 : heads_[Head(guid)]; r; r = runs_[r - 1].next)
                Count(context, *context.table[runs_[r - 1].table], runs_[r - 1].row, guid, delta);
            return;
        }
        for (std::uint32_t t = 0; t < context.tables; ++t)
        {
            const Table &table = *context.table[t];
            const auto *first = std::lower_bound(table.pairs, table.pairs + table.count, guid,
                                                 [](const Pair &p, std::uint64_t value) { return p.guid < value; });
            searched_ += std::bit_width(table.count);
            Count(context, table, std::uint32_t(first - table.pairs), guid, delta);
        }
    }

    std::vector<Patch> Prepare(std::uintptr_t host)
    {
        using namespace native;
        static constexpr const char *differs = "Pak dependents code differs";
        // The loop that counts the dependents of every asset in the new list, which grows while it runs. The number of
        // assets has just been written, r14 is the work buffer, and the registers used here are restored right after.
        auto build = Expect(host + 0x43dafb,
                            {0x49, 0x8d, 0x9e, 0x10, 0x10, 0x00, 0x00, // lea rbx,[r14+1010]
                             0x48, 0x8b, 0x13,                         // mov rdx,[rbx]
                             0x41, 0xb8, 0x01, 0x00, 0x00, 0x00,       // mov r8d,1
                             0x49, 0x8b, 0xce,                         // mov rcx,r14
                             0xe8, 0x4d, 0xfc, 0xff, 0xff,             // call 43d760
                             0x41, 0x8b, 0x46, 0x08,                   // mov eax,[r14+8]
                             0x48, 0x8d, 0x5b, 0x10,                   // lea rbx,[rbx+10]
                             0x48, 0xff, 0xc7,                         // inc rdi
                             0x48, 0x3b, 0xf8,                         // cmp rdi,rax
                             0x72, 0xdf, 0xeb, 0x00},                  // jb 43db02; jmp 43db25
                            differs);
        // The start of the function itself, which is also called for every asset that is done.
        auto adjust = Expect(host + 0x43d760,
                             {0x48, 0x89, 0x6c, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x57, 0x33, 0xed}, differs);
        // The offsets of the work buffer and the order of the pairs, as this code reads them.
        Expect(host + 0x43d789, {0x4c, 0x8d, 0x71, 0x10}, differs);
        Expect(host + 0x43d7ed, {0x49, 0x8d, 0x89, 0x10, 0x10, 0x00, 0x00, 0x4c, 0x39, 0x11}, differs);
        Expect(host + 0x43d812, {0x49, 0xc7, 0x84, 0xd1, 0x18, 0x10, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00}, differs);
        Expect(host + 0x43d85b, {0x49, 0x01, 0xb4, 0xc1, 0x18, 0x10, 0x00, 0x00}, differs);
        Far(build, {0x49, 0x8b, 0xce}, reinterpret_cast<std::uint64_t>(&Build), 0xd0); // mov rcx,r14; call
        Far(adjust, {}, reinterpret_cast<std::uint64_t>(&AdjustOne), 0xe0);            // jmp
        patches_ = {build, adjust};
        return patches_;
    }
    void Publish() { published_ = true; }
    bool Active() const
    {
        return published_ && std::all_of(patches_.begin(), patches_.end(), [](const Patch &patch) {
                   return !std::memcmp(reinterpret_cast<const void *>(patch.address), patch.after.data(),
                                       patch.after.size());
               });
    }

  private:
    // The pairs of 1 GUID in 1 table, and the run of the same GUID in a later table.
    struct Run
    {
        std::uint64_t guid;
        std::uint32_t table, row, next; // next: index + 1
    };
    void Count(Context &context, const Table &table, std::uint32_t row, std::uint64_t guid, std::int64_t delta)
    {
        for (; row < table.count && table.pairs[row].guid == guid; ++row)
        {
            const auto dependent = table.pairs[row].dependent;
            if (const auto place = Find(context, dependent))
            {
                context.asset[place - 1].waits += delta;
                continue;
            }
            context.asset[context.affected] = {dependent, 1};
            Remember(context, context.affected++);
        }
    }
    std::size_t Head(std::uint64_t guid) const
    {
        auto at = Hash(guid) & (heads_.size() - 1);
        while (heads_[at] && runs_[heads_[at] - 1].guid != guid)
            at = (at + 1) & (heads_.size() - 1);
        return at;
    }
    void IndexTables(const Context &context)
    {
        runs_.clear();
        // From the last table to the first, each run in front of the ones already there: the order of the tables.
        for (auto t = context.tables; t-- > 0;)
        {
            const Table &table = *context.table[t];
            for (std::uint32_t row = 0; row < table.count; ++row)
                if (!row || table.pairs[row].guid != table.pairs[row - 1].guid)
                    runs_.push_back({table.pairs[row].guid, t, row, 0});
        }
        heads_.assign(std::bit_ceil(runs_.size() * 2 + 1), 0);
        for (std::uint32_t r = 0; r < runs_.size(); ++r)
        {
            auto &head = heads_[Head(runs_[r].guid)];
            runs_[r].next = head;
            head = r + 1;
        }
        indexed_ = true;
    }
    // `first`, then a call or jump through rax; the rest becomes no-operations.
    static void Far(Patch &patch, std::vector<unsigned char> first, std::uint64_t target, unsigned char through)
    {
        first.insert(first.end(), {0x48, 0xb8});
        const auto *raw = reinterpret_cast<const unsigned char *>(&target);
        first.insert(first.end(), raw, raw + sizeof(target));
        first.insert(first.end(), {0xff, through});
        native::Need(first.size() <= patch.before.size(), "Pak dependents patch does not fit");
        first.resize(patch.before.size(), 0x90);
        patch.after = std::move(first);
    }
    // The game has 1 work buffer and handles 1 pak at a time: the list is built first and worked off afterwards.
    static void Build(Context *context)
    {
        index_.Start(*context);
        for (std::uint32_t i = 0; i < context->affected; ++i)
            index_.Adjust(*context, context->asset[i].guid, 1);
    }
    static void AdjustOne(Context *context, std::uint64_t guid, std::int64_t delta)
    {
        index_.Adjust(*context, guid, delta);
    }
    static std::size_t Hash(std::uint64_t guid) { return std::size_t((guid * 0x9e3779b97f4a7c15ull) >> 32); }
    std::uint32_t Find(const Context &context, std::uint64_t guid) const
    {
        if (places_.empty())
            return 0;
        for (auto at = Hash(guid) & (places_.size() - 1);; at = (at + 1) & (places_.size() - 1))
            if (!places_[at] || context.asset[places_[at] - 1].guid == guid)
                return places_[at];
    }
    // The first entry of a GUID is the one that counts, as in the game's search from the front.
    void Remember(const Context &context, std::uint32_t index)
    {
        if ((std::size_t(used_) + 1) * 2 > places_.size())
        {
            places_.assign((std::max)(std::size_t(1024), places_.size() * 2), 0);
            used_ = 0;
            for (std::uint32_t i = 0; i < index; ++i)
                Insert(context, i);
        }
        Insert(context, index);
    }
    void Insert(const Context &context, std::uint32_t index)
    {
        const auto guid = context.asset[index].guid;
        auto at = Hash(guid) & (places_.size() - 1);
        for (; places_[at]; at = (at + 1) & (places_.size() - 1))
            if (context.asset[places_[at] - 1].guid == guid)
                return;
        places_[at] = index + 1;
        ++used_;
    }
    std::vector<std::uint32_t> places_; // index in the list + 1, by GUID; at most half full
    std::uint32_t used_{};
    std::vector<Run> runs_;
    std::vector<std::uint32_t> heads_; // first run + 1, by GUID; at most half full
    std::uint64_t pairs_{}, searched_{}; // pairs in all tables, and steps of the searches so far
    bool indexed_ = false;
    std::vector<Patch> patches_;
    bool published_ = false;
    static DependentsIndex index_;
};
inline DependentsIndex DependentsIndex::index_;
} // namespace resource::assettracker

// Who owns an image name: the game's own change callback of an atlas, called through the plugin and once without it.
// The executable is mapped, never started.
// Usage: atlas_names_tests <r5apex.exe>
#include "../plugins/engine_capacity/atlas_metadata.hpp"
#include "../plugins/engine_capacity/native_patch.hpp"
#include <cstdio>
#include <random>
#include <string>
namespace native = resource::assettracker::native;
int failures = 0;
void check(bool ok, const std::string &what)
{
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    failures += !ok;
}
void write(std::uintptr_t address, const void *data, std::size_t size)
{
    DWORD old;
    native::Need(VirtualProtect(reinterpret_cast<void *>(address), size, PAGE_EXECUTE_READWRITE, &old) != 0,
                 "VirtualProtect");
    std::memcpy(reinterpret_cast<void *>(address), data, size);
}
struct Atlas
{
    std::array<unsigned char, 0x48> header{};
    std::vector<std::uint64_t> names;
    explicit Atlas(std::initializer_list<std::uint32_t> hashes) : Atlas(std::vector<std::uint32_t>(hashes)) {}
    explicit Atlas(const std::vector<std::uint32_t> &hashes)
    {
        for (const auto hash : hashes)
            names.push_back(hash | std::uint64_t(hash & 1) << 32);
        const auto count = std::uint16_t(names.size());
        std::memcpy(header.data() + 0xc, &count, 2);
    }
    const void *Header()
    {
        const auto *data = names.data();
        std::memcpy(header.data() + 0x28, &data, 8);
        return header.data();
    }
};
namespace resource::assettracker
{
struct AtlasMetadataLifetimeTest
{
    using Lifetime = AtlasMetadataLifetime;
    static constexpr std::uint32_t slots = 0x400;
    std::uintptr_t host;
    Lifetime life;
    Lifetime::Allocator allocator{};
    std::vector<std::uint32_t> items = std::vector<std::uint32_t>(slots * 2);
    std::vector<std::int32_t> buckets = std::vector<std::int32_t>(slots);
    NativeHash &registry;

    explicit AtlasMetadataLifetimeTest(std::uintptr_t image)
        : host(image), registry(*reinterpret_cast<NativeHash *>(image + Lifetime::registryRva))
    {
        // The callback as shipped computes the index of an atlas from the game's own pool.
        life.host_ = host;
        life.original_ = reinterpret_cast<Lifetime::ChangeFn>(host + Lifetime::callbackRva);
        life.storage_ = reinterpret_cast<unsigned char *>(host + Lifetime::backingRva);
        life.capacity_ = Lifetime::nativeCapacity;
        life.allocator_ = &allocator;
        allocator.pool.buffer = life.storage_;
        allocator.pool.capacity = life.capacity_;
        allocator.pool.stride = Lifetime::atlasStride;
        Reset();
    }
    void Reset()
    {
        std::fill(buckets.begin(), buckets.end(), -1);
        NativeHash empty{};
        empty.capacity = slots / 2;
        empty.items = items.data();
        empty.buckets = buckets.data();
        empty.bucketMask = slots - 1;
        write(reinterpret_cast<std::uintptr_t>(&registry), &empty, sizeof(empty));
        for (auto &snapshot : life.snapshots_)
            snapshot = {};
    }
    void *Slot(int slot) const { return life.storage_ + slot * Lifetime::atlasStride; }
    void Load(int slot, Atlas &atlas, bool replaces = false)
    {
        life.Apply(Slot(slot), atlas.Header(), replaces ? Slot(slot) : nullptr);
    }
    void Unload(int slot) { life.Apply(Slot(slot), nullptr, Slot(slot)); }
    // The owner of a name as slot * 100 + image, or -1.
    int Owner(std::uint32_t hash) const
    {
        const auto *record = life.Find(hash);
        return record && record->flags == (hash & 1) ? record->atlas * 100 + record->image : -1;
    }
    bool Empty() const
    {
        return !registry.count && std::all_of(buckets.begin(), buckets.end(), [](int b) { return b < 0; });
    }
    static bool Reviewed(std::uintptr_t host)
    {
        return std::ranges::all_of(Lifetime::registryCode,
                                   [&](const auto &code) { return Lifetime::Matches(host + code.rva, code.bytes); });
    }
};
} // namespace resource::assettracker
using Test = resource::assettracker::AtlasMetadataLifetimeTest;

void names(Test &t)
{
    Atlas a{10, 11, 12}, b{20, 11, 21, 12}, c{12, 30};
    t.Load(0, a);
    check(t.Owner(10) == 0 && t.Owner(12) == 2 && t.registry.count == 3, "an atlas registers its names");
    t.Unload(0);
    check(t.Empty(), "and takes them along");

    t.Load(0, a);
    t.Load(1, b);
    check(t.Owner(11) == 101 && t.Owner(12) == 103 && t.registry.count == 5, "the later atlas overrides a name, once");
    t.Unload(1);
    check(t.Owner(11) == 1 && t.Owner(12) == 2 && t.Owner(20) == -1 && t.registry.count == 3,
          "the name goes back when it unloads");
    t.Unload(0);
    check(t.Empty(), "unloading in reverse order ends, nothing is left");

    t.Load(0, a);
    t.Load(1, b);
    t.Unload(0);
    check(t.Owner(10) == -1 && t.Owner(11) == 101 && t.Owner(12) == 103 && t.registry.count == 4,
          "the wrong atlas does not remove a name");
    t.Unload(1);
    check(t.Empty(), "unloading in load order ends, nothing is left");

    t.Load(5, a);
    t.Load(1, b);
    t.Load(3, c);
    t.Unload(3);
    check(t.Owner(12) == 103, "of 3 atlases the last one before it gets the name back");
    t.Unload(1);
    check(t.Owner(12) == 502, "then the first");
    t.Unload(5);
    check(t.Empty(), "3 atlases leave nothing");

    // The case that hung: a package replaces the atlas of another one with the same asset name, and unloads again.
    Atlas large{1, 2, 3, 4, 5, 6}, second{4, 6}, small{2, 3};
    t.Load(0, large);
    t.Load(1, second);
    t.Load(0, small, true);
    check(t.Owner(1) == -1 && t.Owner(2) == 0 && t.Owner(4) == 100, "a replaced atlas gives up only its own names");
    t.Load(0, large, true);
    check(t.Owner(4) == 3 && t.registry.count == 6, "the first version comes back with all its names");
    t.Unload(1);
    check(t.Owner(4) == 3 && t.Owner(6) == 5 && t.registry.count == 6, "the other atlas leaves them alone");
    t.Unload(0);
    check(t.Empty(), "the exit that hung ends");

    Atlas twice{7, 8, 7};
    t.Load(0, twice);
    t.Unload(0);
    check(t.Owner(7) == -1 && t.Owner(8) == -1, "a name twice in 1 atlas is removed once");
    t.Reset();
}

// Any order of loads, replacements and unloads against a plain model of what each name should show.
void anyOrder(Test &t)
{
    std::mt19937 random(1);
    std::vector<Atlas> atlases;
    for (int i = 0; i < 12; ++i)
    {
        std::vector<std::uint32_t> hashes;
        for (std::uint32_t h = 0; h < 40; ++h)
            if (random() % 3 == 0)
                hashes.push_back(h * 0x401 + h % 3); // some share a bucket
        std::shuffle(hashes.begin(), hashes.end(), random);
        atlases.emplace_back(hashes);
    }
    std::vector<std::pair<int, int>> live; // slot, atlas; in the order they were applied
    int wrong = 0;
    for (int step = 0; step < 20000; ++step)
    {
        const int slot = int(random() % 8), atlas = int(random() % atlases.size());
        const auto at = std::find_if(live.begin(), live.end(), [&](auto &l) { return l.first == slot; });
        const bool held = at != live.end();
        if (held)
            live.erase(at);
        if (held && random() % 2)
            t.Unload(slot);
        else
        {
            t.Load(slot, atlases[atlas], held);
            live.push_back({slot, atlas});
        }
        std::uint32_t shown = 0;
        for (std::uint32_t h = 0; h < 40; ++h)
        {
            const auto hash = h * 0x401 + h % 3;
            int expected = -1;
            for (const auto &[s, a] : live)
                for (std::size_t i = 0; i < atlases[a].names.size(); ++i)
                    if (std::uint32_t(atlases[a].names[i]) == hash)
                        expected = s * 100 + int(i);
            shown += expected >= 0;
            wrong += t.Owner(hash) != expected;
        }
        wrong += t.registry.count != shown;
    }
    check(!wrong, "20000 changes in any order: every name shows the last atlas that holds it");
    for (const auto &[slot, atlas] : live)
        t.Unload(slot);
    check(t.Empty(), "nothing is left after them");
    t.Reset();
}

// The callback alone, as the game runs it without the plugin.
struct Bare
{
    Test *test;
    Atlas *a, *b;
};
DWORD WINAPI bare(void *context)
{
    auto &[t, a, b] = *static_cast<Bare *>(context);
    const auto change = reinterpret_cast<void (*)(void *, const void *, const void *)>(
        t->host + resource::assettracker::AtlasMetadataLifetime::callbackRva);
    change(t->Slot(0), a->Header(), nullptr);
    change(t->Slot(1), b->Header(), nullptr);
    change(t->Slot(1), nullptr, b->Header());
    change(t->Slot(0), nullptr, a->Header());
    return 0;
}
int main(int argc, char **argv)
try
{
    if (argc < 2)
        return 2;
    const auto host = native::Address(LoadLibraryExA(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES));
    native::Need(host != 0, "cannot map the executable");
    // The 2 imports the callback calls.
    const auto lock = &AcquireSRWLockExclusive;
    const auto unlock = &ReleaseSRWLockExclusive;
    write(host + 0x1296960, &lock, 8);
    write(host + 0x1296968, &unlock, 8);
    check(Test::Reviewed(host), "the code around the names is the reviewed one");
    static Test test(host);
    names(test);
    anyOrder(test);

    static Atlas a{10, 11}, b{20, 21}, c{11, 21};
    static Bare apart{&test, &a, &b}, shared{&test, &a, &c};
    const auto ends = [](Bare &pair) {
        return WaitForSingleObject(CreateThread(nullptr, 0, bare, &pair, 0, nullptr), 2000) == WAIT_OBJECT_0;
    };
    check(ends(apart), "without the plugin: 2 atlases without a shared name unload");
    check(!ends(shared), "without the plugin: a shared name never ends");
    std::printf(failures ? "%d failed\n" : "all passed\n", failures);
    std::fflush(stdout);
    TerminateProcess(GetCurrentProcess(), failures != 0); // 1 thread still searches
}
catch (const std::exception &e)
{
    std::printf("FAIL %s\n", e.what());
    return 1;
}

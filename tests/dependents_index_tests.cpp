// The list of assets a pak touches, with what each waits for: the game's own code against the index that replaces it,
// on made-up paks. The executable is mapped, never started.
// Usage: dependents_index_tests <r5apex.exe>
#include "../plugins/engine_capacity/dependents_index.hpp"
#include <chrono>
#include <cstdio>
#include <memory>
#include <random>
#include <string>
using resource::assettracker::DependentsIndex;
namespace native = resource::assettracker::native;
namespace
{
using Context = DependentsIndex::Context;
int failures = 0;
void check(bool ok, const std::string &what)
{
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    failures += !ok;
}
void write(std::uintptr_t address, const void *data, std::size_t size)
{
    DWORD old = 0;
    native::Need(VirtualProtect(reinterpret_cast<void *>(address), size, PAGE_EXECUTE_READWRITE, &old) != 0,
                 "cannot write to the mapped code");
    std::memcpy(reinterpret_cast<void *>(address), data, size);
    VirtualProtect(reinterpret_cast<void *>(address), size, old, &old);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void *>(address), size);
}
// Loaded paks and the assets of the pak that is unloaded.
struct Paks
{
    std::vector<std::vector<std::uint64_t>> tables; // the header and the pairs, as in the game's memory
    std::vector<std::uint64_t> own;
};
Paks make(std::mt19937_64 &random, std::uint32_t paks, std::uint32_t assets, std::uint32_t own, std::uint32_t links)
{
    std::vector<std::uint64_t> guids(assets);
    for (auto &guid : guids)
        guid = random();
    Paks result;
    for (std::uint32_t p = 0; p < paks; ++p)
    {
        std::vector<DependentsIndex::Pair> pairs(random() % (links + 1));
        for (auto &pair : pairs)
            pair = {guids[random() % assets], guids[random() % assets]};
        std::sort(pairs.begin(), pairs.end(), [](const auto &a, const auto &b) { return a.guid < b.guid; });
        std::vector<std::uint64_t> table{pairs.size() | std::uint64_t(1) << 32};
        for (const auto &pair : pairs)
            table.insert(table.end(), {pair.guid, pair.dependent});
        result.tables.push_back(std::move(table));
    }
    // The same asset can be in the list twice.
    for (std::uint32_t i = 0; i < own; ++i)
        result.own.push_back(guids[random() % assets]);
    return result;
}
struct Run
{
    std::vector<DependentsIndex::Affected> built, done;
    double seconds;
};
// Builds the list with the code at 0x43dafb, then works some of it off with the function at 0x43d760.
Run run(std::uintptr_t host, void (*build)(Context *), const Paks &paks)
{
    auto context = std::make_unique<Context>();
    context->slots = context->affected = std::uint32_t(paks.own.size());
    context->tables = std::uint32_t(paks.tables.size());
    for (std::size_t t = 0; t < paks.tables.size(); ++t)
        context->table[t] = reinterpret_cast<const DependentsIndex::Table *>(paks.tables[t].data());
    for (std::size_t i = 0; i < paks.own.size(); ++i)
        context->asset[i] = {paks.own[i], 0};
    Run result;
    const auto adjust = reinterpret_cast<void (*)(Context *, std::uint64_t, std::int64_t)>(host + 0x43d760);
    const auto start = std::chrono::steady_clock::now();
    build(context.get());
    result.built.assign(context->asset, context->asset + context->affected);
    for (std::uint32_t i = 0; i < context->affected; i += 3)
    {
        context->asset[i].waits = std::int64_t(0xfffffffffffffb2e); // what the game writes for an asset that is done
        adjust(context.get(), context->asset[i].guid, -1);
    }
    result.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    result.done.assign(context->asset, context->asset + context->affected);
    return result;
}
bool same(const std::vector<DependentsIndex::Affected> &a, const std::vector<DependentsIndex::Affected> &b)
{
    return a.size() == b.size() && (a.empty() || !std::memcmp(a.data(), b.data(), a.size() * sizeof(a[0])));
}
} // namespace
int main(int argc, char **argv)
try
{
    if (argc < 2)
        return 2;
    const auto host = native::Address(LoadLibraryExA(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES));
    native::Need(host != 0, "cannot map the executable");
    // Enters the game's code at the loop, whose function then returns to the caller.
    auto *entry = native::AllocateNear(host, 0x1000);
    native::Need(entry != nullptr, "no memory near the executable");
    native::Code code(entry, 0x1000);
    code.Bytes({0x53, 0x57, 0x41, 0x56, 0x48, 0x83, 0xec, 0x30}); // push rbx; push rdi; push r14; sub rsp,30
    code.Bytes({0x4c, 0x8b, 0xf1, 0x33, 0xff});                   // mov r14,rcx; xor edi,edi
    code.JumpTo(host + 0x43dafb);
    DWORD old = 0;
    VirtualProtect(entry, 0x1000, PAGE_EXECUTE_READ, &old);
    const auto build = reinterpret_cast<void (*)(Context *)>(entry);

    std::mt19937_64 random(20261226);
    std::vector<Paks> cases;
    cases.push_back(make(random, 0, 10, 5, 0));  // no other pak
    cases.push_back(make(random, 1, 10, 1, 0));  // a pak without dependents
    cases.push_back(make(random, 4, 6, 6, 40));  // the same dependents again and again
    for (int i = 0; i < 300; ++i)
        cases.push_back(make(random, 1 + random() % 40, 1 + random() % 3000, 1 + random() % 200, random() % 400));
    cases.push_back(make(random, 512, 30000, 2000, 300)); // as many paks as the game can hold
    std::vector<Run> before, after;
    for (const auto &paks : cases)
        before.push_back(run(host, build, paks));

    static DependentsIndex index;
    // Another executable: one changed byte is enough, and nothing is written.
    const unsigned char original = *reinterpret_cast<const unsigned char *>(host + 0x43d85b), other = original ^ 1;
    write(host + 0x43d85b, &other, 1);
    bool refused = false;
    try
    {
        index.Prepare(host);
    }
    catch (const std::exception &)
    {
        refused = true;
    }
    check(refused && !index.Active(), "an executable with other code is refused");
    write(host + 0x43d85b, &original, 1);
    for (const auto &patch : index.Prepare(host))
        write(patch.address, patch.after.data(), patch.after.size());
    index.Publish();
    check(index.Active(), "the patch is active");

    for (const auto &paks : cases)
        after.push_back(run(host, build, paks));
    std::size_t lists = 0, counts = 0, most = 0;
    for (std::size_t i = 0; i < cases.size(); ++i)
    {
        lists += same(before[i].built, after[i].built);
        counts += same(before[i].done, after[i].done);
        most = (std::max)(most, before[i].built.size());
    }
    check(lists == cases.size(), "same list, order and counts in " + std::to_string(lists) + " of " +
                                     std::to_string(cases.size()) + " lists, the longest with " + std::to_string(most));
    check(counts == cases.size(), "same after assets are done: " + std::to_string(counts));
    std::printf("longest list: %.3f s before, %.3f s after\n", before.back().seconds, after.back().seconds);
    return failures != 0;
}
catch (const std::exception &e)
{
    std::printf("FAIL %s\n", e.what());
    return 1;
}

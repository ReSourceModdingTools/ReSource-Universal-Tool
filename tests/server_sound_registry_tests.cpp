// Runs the game's own bank loader and sound lookup, unchanged except for the patches of ServerSoundRegistry, on real
// sound banks. The executable is mapped, never started.
// Usage: server_sound_registry_tests <r5apex.exe> <folder with .mbnk_digest files> [stock]
#include "../plugins/engine_capacity/server_sound_registry.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
using resource::assettracker::ServerSoundRegistry;
namespace
{
unsigned char *host;
std::vector<std::string> banks;
std::vector<std::vector<unsigned char>> digests;
std::size_t nextBank = 0;
int failures = 0;
void check(bool ok, const std::string &what)
{
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    failures += !ok;
}
template <class T> T &at(std::uintptr_t rva) { return *reinterpret_cast<T *>(host + rva); }
void write(std::uintptr_t address, const void *data, std::size_t size)
{
    DWORD old;
    if (!VirtualProtect(reinterpret_cast<void *>(address), size, PAGE_EXECUTE_READWRITE, &old))
        throw std::runtime_error("VirtualProtect");
    std::memcpy(reinterpret_cast<void *>(address), data, size);
}
// The project reader of the game: only its result matters here, the number of banks.
void fakeProject(unsigned char *names) { *reinterpret_cast<int *>(names + 0x400) = int(digests.size()); }
struct Buffer
{
    unsigned char *data;
    std::uint64_t size;
    std::int64_t owned;
};
bool fakeReadFile(void *, const char *, const char *, Buffer *out)
{
    auto &d = digests[nextBank++];
    *out = {d.data(), d.size() + 1, -1};
    return true;
}
std::int64_t fakePath(char *out)
{
    *out = 0;
    return 0;
}
int fakeFlag(void *, const char *) { return 0; }
std::uint32_t events(const std::vector<unsigned char> &d) { return *reinterpret_cast<const std::uint32_t *>(d.data() + 8); }
std::vector<std::string> names(const std::vector<unsigned char> &d)
{
    const auto *h = reinterpret_cast<const std::uint32_t *>(d.data());
    const auto *pool = d.data() + 24 + 2 * (h[4] + 2 * (std::size_t(h[2]) * 5 + h[3]));
    std::vector<std::string> out;
    for (std::uint32_t i = 0; i < h[2]; ++i)
        out.push_back(reinterpret_cast<const char *>(pool + *reinterpret_cast<const std::uint32_t *>(d.data() + 24 + 20 * i)));
    return out;
}
void setup()
{
    static void *flagTable[0x20], *fileTable[0x20], *flagObject = flagTable, *fileObject[2] = {nullptr, fileTable};
    flagTable[0x58 / 8] = reinterpret_cast<void *>(&fakeFlag);
    fileTable[0x70 / 8] = reinterpret_cast<void *>(&fakeReadFile);
    // The system functions of a mapped executable are not linked, so the two calls that need them are replaced.
    auto replace = [](std::uintptr_t rva, void *target) {
        unsigned char jump[12] = {0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xe0};
        std::memcpy(jump + 2, &target, 8);
        write(reinterpret_cast<std::uintptr_t>(host) + rva, jump, sizeof(jump));
    };
    replace(0xbbfdf0, reinterpret_cast<void *>(&fakeProject));
    replace(0x22f1c0, reinterpret_cast<void *>(&fakePath));
    at<unsigned char>(0x27208b0d) = 1;
    write(reinterpret_cast<std::uintptr_t>(host) + 0x1f07600, &flagObject, 8);
    at<void *>(0xd40b390) = fileObject;
}
int where(EXCEPTION_POINTERS *e)
{
    std::printf("     exception %08lx at r5apex+%llx\n", e->ExceptionRecord->ExceptionCode,
                static_cast<unsigned long long>(static_cast<unsigned char *>(e->ExceptionRecord->ExceptionAddress) - host));
    return EXCEPTION_EXECUTE_HANDLER;
}
bool guarded(bool (*body)())
{
    __try
    {
        return body();
    }
    __except (where(GetExceptionInformation()))
    {
        return false;
    }
}
bool load()
{
    nextBank = 0;
    return reinterpret_cast<bool (*)()>(host + 0x103ddf0)();
}
bool probesRun()
{
    // 0x103e210(name, hash*, duration*) walks the bucket of the name exactly like the script call does.
    auto lookup = reinterpret_cast<void (*)(const char *, std::uint64_t *, float *)>(host + 0x103e210);
    char name[32];
    for (int i = 0; i < 200000; ++i)
    {
        std::snprintf(name, sizeof(name), "no_such_sound_%d", i);
        float value = 1;
        lookup(name, nullptr, &value);
    }
    return true;
}
}
int main(int argc, char **argv)
try
{
    const bool stock = argc > 3;
    if (argc < 3)
        return 2;
    host = reinterpret_cast<unsigned char *>(LoadLibraryExA(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES));
    if (!host)
        throw std::runtime_error("cannot map the executable");
    std::vector<std::filesystem::path> files;
    for (auto &e : std::filesystem::directory_iterator(argv[2]))
        if (e.path().extension() == ".mbnk_digest")
            files.push_back(e.path());
    std::sort(files.begin(), files.end());
    std::size_t total = 0;
    for (auto &f : files)
    {
        std::ifstream in(f, std::ios::binary);
        digests.emplace_back(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        total += events(digests.back());
    }
    std::printf("%zu banks, %zu events, %zu records in the original block\n", files.size(), total,
                ServerSoundRegistry::stockRecords);
    setup();
    if (stock)
    {
        const bool alive = guarded(&load) && guarded(&probesRun);
        std::printf("unpatched game code: %s\n", alive ? "survived" : "crashed");
        return alive ? 0 : 3;
    }
    static ServerSoundRegistry registry;
    const auto address = reinterpret_cast<std::uintptr_t>(host);
    auto apply = [&] {
        for (auto &p : registry.Prepare(address, [](const char *line) { std::printf("     %s\n", line); }))
            write(p.address, p.after.data(), p.after.size());
        registry.Publish();
    };
    // Part one: the stock loader fills one bank first, so that Prepare has to carry records over.
    auto all = digests;
    digests = {all.front()};
    check(guarded(&load), "original code loads the first bank");
    apply();
    check(registry.Active(), "the game reads the new table");
    digests = all;
    std::string large;
    // Part two: far more events than the files hold, with the biggest bank under other names.
    auto biggest = *std::max_element(all.begin(), all.end(), [](auto &a, auto &b) { return a.size() < b.size(); });
    auto renamed = biggest;
    {
        const auto *h = reinterpret_cast<const std::uint32_t *>(renamed.data());
        auto *pool = renamed.data() + 24 + 2 * (h[4] + 2 * (std::size_t(h[2]) * 5 + h[3]));
        for (std::uint32_t i = 0; i < h[2]; ++i)
            pool[*reinterpret_cast<const std::uint32_t *>(renamed.data() + 24 + 20 * i)] = '~';
    }
    for (int round = 0; round < 4; ++round)
    {
        // The game clears its whole registry when it shuts the server down.
        if (round == 3)
            std::memset(host + ServerSoundRegistry::registryRva, 0, 0x252320);
        if (round == 2)
            digests.push_back(renamed);
        const std::string label = round == 0 ? "installed banks" : round == 1 ? "same banks again"
                                              : round == 2 ? "with another large bank" : "after a reset by the game";
        check(guarded(&load), label + ": loaded");
        std::size_t wrong = 0, seen = 0;
        std::set<std::string> done;
        auto script = reinterpret_cast<void (*)(const char *, std::uint64_t *, float *)>(host + 0x103e210);
        auto normal = [](std::string s) {
            for (char &c : s)
                c = c >= 'A' && c <= 'Z' ? char(c + 32) : c == '.' ? '_' : c;
            return s;
        };
        // A later bank wins when two banks have the same name, so walk backwards.
        for (std::size_t b = digests.size(); b-- > 0;)
        {
            const auto list = names(digests[b]);
            for (std::size_t i = list.size(); i-- > 0;)
            {
                if (!done.insert(normal(list[i])).second)
                    continue;
                float value = -1, expected;
                std::memcpy(&expected, digests[b].data() + 24 + 20 * i + 16, 4);
                script(list[i].c_str(), nullptr, &value);
                ++seen;
                wrong += std::memcmp(&value, &expected, 4) != 0;
            }
        }
        check(!wrong, label + ": " + std::to_string(seen) + " sounds found with their own duration, " +
                          std::to_string(wrong) + " wrong");
        check(guarded(&probesRun), label + ": unknown names end without a wild read");
        const auto used = *reinterpret_cast<std::uint64_t *>(host + ServerSoundRegistry::registryRva + 0x408);
        // One record more than sounds: the empty first one, or the lost first sound of the stock loader.
        check(used == seen + 1 && used <= registry.Capacity(),
              label + ": " + std::to_string(used) + " records of " + std::to_string(registry.Capacity()));
    }
    // The original block and what lies behind it must not have been touched after the move.
    const auto *behind = host + ServerSoundRegistry::registryRva + ServerSoundRegistry::headsOffset;
    std::size_t heads = 0;
    for (std::size_t i = 0; i < 0x2000; ++i)
        heads += reinterpret_cast<const std::uint32_t *>(behind)[i] >= events(all.front());
    check(!heads, "original bucket heads were left alone");
    std::printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures != 0;
}
catch (const std::exception &e)
{
    std::printf("FAIL %s\n", e.what());
    return 1;
}

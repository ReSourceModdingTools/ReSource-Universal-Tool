// Runs the game's own reader of banks.rson, the server's bank loader and the client's startup code, unchanged except for
// the patches under test, on made-up banks. The executable is mapped, never started.
// Usage: sound_bank_slots_tests <r5apex.exe>
#include "../plugins/engine_capacity/server_sound_registry.hpp"
#include "../plugins/engine_capacity/sound_bank_slots.hpp"
#include <string>
using resource::assettracker::ServerSoundRegistry;
using resource::assettracker::SoundBankSlots;
namespace native = resource::assettracker::native;
namespace
{
unsigned char *host;
int failures = 0, errors = 0;
std::vector<std::string> bankNames;
std::vector<std::vector<unsigned char>> digests;
char asked[64];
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
std::string soundOf(std::size_t bank) { return "sound_of_bank_" + std::to_string(bank); }
// One sound per bank; its length is the number of the bank.
std::vector<unsigned char> digest(std::size_t bank)
{
    const auto name = soundOf(bank);
    std::vector<unsigned char> d(24 + 20 + name.size() + 1);
    const std::uint32_t head[6] = {0x524d4446, 0x10000, 1, 0, 0, std::uint32_t(name.size() + 1)};
    const float length = float(bank) + 0.5f;
    std::memcpy(d.data(), head, 24);
    std::memcpy(d.data() + 24 + 16, &length, 4);
    std::memcpy(d.data() + 44, name.c_str(), name.size() + 1);
    return d;
}
struct Buffer
{
    unsigned char *data;
    std::uint64_t size;
    std::int64_t owned;
};
bool fakeReadFile(void *, const char *path, const char *, Buffer *out)
{
    static unsigned char any[1];
    *out = {any, 1, -1};
    if (std::strstr(path, "banks.rson"))
        return true;
    for (std::size_t i = 0; i < bankNames.size(); ++i)
        if (bankNames[i] == asked)
        {
            *out = {digests[i].data(), digests[i].size() + 1, -1};
            return true;
        }
    return false;
}
std::int64_t fakePath(char *out, std::size_t, const char *, const char *, const char *name)
{
    strcpy_s(asked, name);
    *out = 0;
    return 0;
}
// What the game's text parser hands to the reader: an array of objects with one key each.
struct Key
{
    const char *key;
    std::uint32_t type;
    const char *text;
    Key *next;
};
struct Root
{
    std::uint32_t type, count;
    Key **items;
};
std::vector<Key> keys;
std::vector<Key *> items;
Root root;
Root *fakeParse()
{
    keys.clear();
    items.clear();
    for (auto &name : bankNames)
        keys.push_back({"name", 2, name.c_str(), nullptr});
    for (auto &key : keys)
        items.push_back(&key);
    root = {0x1008, std::uint32_t(items.size()), items.data()};
    return &root;
}
int fakeFlag(void *, const char *) { return 0; }
void fakeFree() {}
void fakeError(const char *format, ...)
{
    char text[256];
    va_list list;
    va_start(list, format);
    std::vsnprintf(text, sizeof(text), format, list);
    va_end(list);
    std::printf("     game: %s", text);
    ++errors;
}
void setup()
{
    static void *flagTable[0x20], *fileTable[0x20], *flagObject = flagTable, *fileObject[2] = {nullptr, fileTable};
    flagTable[0x58 / 8] = reinterpret_cast<void *>(&fakeFlag);
    fileTable[0x70 / 8] = reinterpret_cast<void *>(&fakeReadFile);
    auto replace = [](std::uintptr_t rva, void *target) {
        unsigned char jump[12] = {0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xe0};
        std::memcpy(jump + 2, &target, 8);
        write(native::Address(host) + rva, jump, sizeof(jump));
    };
    replace(0x22f1c0, reinterpret_cast<void *>(&fakePath));
    replace(0x446f20, reinterpret_cast<void *>(&fakeParse));
    replace(0x444890, reinterpret_cast<void *>(&fakeFree));
    replace(0x464c60, reinterpret_cast<void *>(&fakeError));
    void *nothing = reinterpret_cast<void *>(&fakeFree);
    write(native::Address(host) + 0x171c188, &nothing, 8);
    at<unsigned char>(0x27208b0d) = 1;
    write(native::Address(host) + 0x1f07600, &flagObject, 8);
    at<void *>(0xd40b390) = fileObject;
}
int where(EXCEPTION_POINTERS *e)
{
    std::printf("     exception %08lx at r5apex+%llx\n", e->ExceptionRecord->ExceptionCode,
                static_cast<unsigned long long>(static_cast<unsigned char *>(e->ExceptionRecord->ExceptionAddress) - host));
    return EXCEPTION_EXECUTE_HANDLER;
}
template <class F> bool guarded(F body)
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
void useBanks(std::size_t count)
{
    bankNames.clear();
    digests.clear();
    for (std::size_t i = 0; i < count; ++i)
    {
        bankNames.push_back("bank_" + std::to_string(i));
        digests.push_back(digest(i));
    }
}
bool readList(unsigned char *names)
{
    return guarded([&] {
        reinterpret_cast<void (*)(unsigned char *)>(host + 0xbbfdf0)(names);
        return true;
    });
}
bool loadServer()
{
    return guarded([] { return reinterpret_cast<bool (*)()>(host + 0x103ddf0)(); });
}
bool serverKnows(std::size_t bank)
{
    float value = -1;
    const auto name = soundOf(bank);
    const bool alive = guarded([&] {
        reinterpret_cast<void (*)(const char *, std::uint64_t *, float *)>(host + 0x103e210)(name.c_str(), nullptr, &value);
        return true;
    });
    return alive && value == float(bank) + 0.5f;
}
// Enters pieces of game functions with chosen registers and leaves them at the next `leave`.
struct Pieces
{
    unsigned char *page = native::AllocateNear(native::Address(host), 0x1000);
    native::Code code{page, 0x1000};
    static constexpr unsigned frame = 0x708;
    std::uintptr_t enter(std::initializer_list<unsigned char> registers, std::uintptr_t rva)
    {
        const auto start = code.Here();
        code.Bytes({0x53, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x81, 0xec});
        code.U32(frame);
        code.Bytes(registers);
        code.JumpTo(native::Address(host) + rva);
        return start;
    }
    void leave(std::uintptr_t rva, std::initializer_list<unsigned char> result)
    {
        jump(rva);
        code.Bytes(result);
        code.Bytes({0x48, 0x81, 0xc4});
        code.U32(frame);
        code.Bytes({0x41, 0x5f, 0x41, 0x5e, 0x41, 0x5d, 0x41, 0x5c, 0x5f, 0x5e, 0x5d, 0x5b, 0xc3});
    }
    void jump(std::uintptr_t rva)
    {
        const auto from = native::Address(host) + rva;
        unsigned char bytes[5] = {0xe9};
        const auto value = native::Relative(code.Here(), from + 5);
        std::memcpy(bytes + 1, &value, 4);
        write(from, bytes, 5);
    }
};
}
// Like the SDK's CSOM_InitializeBankList, which takes the place of the game's reader: 16 names, then the count.
void sdkReader(unsigned char *list)
{
    std::uint32_t used = 0;
    for (auto &name : bankNames)
        if (used < 16)
            strcpy_s(reinterpret_cast<char *>(list) + 64 * used++, 64, name.c_str());
    std::memcpy(list + 0x400, &used, sizeof(used));
}
int main(int argc, char **argv)
try
{
    if (argc < 2)
        return 2;
    host = reinterpret_cast<unsigned char *>(LoadLibraryExA(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES));
    if (!host)
        throw std::runtime_error("cannot map the executable");
    setup();
    const auto address = native::Address(host);
    const auto count = [](const unsigned char *list, std::size_t offset) {
        return *reinterpret_cast<const std::uint32_t *>(list + offset);
    };

    std::vector<unsigned char> plain(0x404);
    useBanks(17);
    check(readList(plain.data()) && errors == 1 && !count(plain.data(), 0x400), "original code refuses 17 banks");
    useBanks(3);
    check(loadServer() && serverKnows(1), "original code loads 3 banks");

    static ServerSoundRegistry registry;
    static SoundBankSlots slots;
    for (auto &p : registry.Prepare(address, [](const char *line) { std::printf("     %s\n", line); }))
        write(p.address, p.after.data(), p.after.size());
    registry.Publish();
    for (auto &p : slots.Prepare(address, [](const char *line) { std::printf("     %s\n", line); }))
        write(p.address, p.after.data(), p.after.size());
    slots.Publish();
    check(slots.Active() && registry.Active(), "patches are in place");
    check(count(slots.ServerList(), SoundBankSlots::countOffset) == 3 &&
              !std::strcmp(reinterpret_cast<const char *>(slots.ServerList()) + 2 * 64, "bank_2"),
          "banks that were loaded before are carried over");

    // The client's own loop: read the list, take every name, store a handle for it, copy the handles for the lookup.
    // Opening the file with Miles is the piece left out; the address of the name serves as the handle.
    Pieces pieces;
    if (!pieces.page)
        throw std::runtime_error("no memory near the image");
    const auto client = pieces.enter({0x45, 0x33, 0xed}, 0x95ab9f); // xor r13d,r13d
    pieces.jump(0x95abee);
    pieces.code.Bytes({0x48, 0x8b, 0xfe}); // mov rdi,rsi
    pieces.code.JumpTo(address + 0x95af7a);
    pieces.jump(0x95afa8);
    pieces.code.JumpTo(address + 0x95b047);
    pieces.leave(0x95b06f, {0x48, 0x8b, 0xc3}); // mov rax,rbx
    // lea of the sound metadata in r13, then the number of the bank in r14 or rbp
    const auto first = pieces.enter({0x4c, 0x8b, 0xea, 0x4c, 0x8b, 0xf1}, 0x9afc00);
    pieces.leave(0x9afc05, {0x48, 0x8b, 0xc5});
    const auto second = pieces.enter({0x4c, 0x8b, 0xea, 0x48, 0x8b, 0xe9}, 0x9afce0);
    pieces.leave(0x9afce5, {0x48, 0x8b, 0xc6});
    DWORD old;
    VirtualProtect(pieces.page, 0x1000, PAGE_EXECUTE_READ, &old);
    using ReadHandle = const char *(*)(std::uint64_t, const unsigned char *);

    std::vector<unsigned char> around(host + 0x255b9600, host + 0x255b9600 + 0x1000);
    for (const std::size_t banks : {std::size_t(1), std::size_t(16), std::size_t(17), SoundBankSlots::banks})
    {
        const auto label = std::to_string(banks) + " banks: ";
        errors = 0;
        useBanks(banks);
        // The game clears its registry when it shuts the server down.
        std::memset(host + ServerSoundRegistry::registryRva, 0, 0x252320);
        check(loadServer() && !errors, label + "the server loads them");
        std::size_t known = 0;
        for (std::size_t i = 0; i < banks; ++i)
            known += serverKnows(i);
        check(known == banks, label + "the server knows the sound of each, " + std::to_string(known));
        std::uint64_t loaded = 0;
        check(guarded([&] {
                  loaded = reinterpret_cast<std::uint64_t (*)()>(client)();
                  return true;
              }) && loaded == banks && !errors,
              label + "the client opens each");
        std::size_t right = 0;
        for (std::size_t i = 0; i < banks; ++i)
        {
            const char *a = nullptr, *b = nullptr;
            guarded([&] {
                a = reinterpret_cast<ReadHandle>(first)(i, host + 0xd4df230);
                b = reinterpret_cast<ReadHandle>(second)(i, host + 0xd4df230);
                return true;
            });
            right += a && a == b && bankNames[i] == a;
        }
        check(right == banks, label + "the client's lookup reads the handle of each, " + std::to_string(right));
    }
    errors = 0;
    useBanks(SoundBankSlots::banks + 1);
    std::memset(host + ServerSoundRegistry::registryRva, 0, 0x252320);
    check(loadServer() && errors == 1 && !count(slots.ServerList(), SoundBankSlots::countOffset),
          "256 banks are refused with the game's message");
    {
        unsigned char jump[12] = {0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xe0};
        void *target = reinterpret_cast<void *>(&sdkReader);
        std::memcpy(jump + 2, &target, 8);
        write(address + 0xbbfdf0, jump, sizeof(jump));
    }
    for (const std::size_t banks : {std::size_t(1), std::size_t(11), std::size_t(16)})
    {
        const auto label = "reader of the SDK, " + std::to_string(banks) + " banks: ";
        errors = 0;
        useBanks(banks);
        std::memset(host + ServerSoundRegistry::registryRva, 0, 0x252320);
        std::size_t known = 0;
        const bool server = loadServer();
        for (std::size_t i = 0; i < banks; ++i)
            known += serverKnows(i);
        check(server && !errors && known == banks, label + "the server knows the sound of each, " + std::to_string(known));
        std::uint64_t loaded = 0;
        guarded([&] {
            loaded = reinterpret_cast<std::uint64_t (*)()>(client)();
            return true;
        });
        check(loaded == banks && !errors, label + "the client opens each, " + std::to_string(loaded));
    }
    check(!std::memcmp(around.data(), host + 0x255b9600, around.size()), "the client's original state was left alone");
    std::printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures != 0;
}
catch (const std::exception &e)
{
    std::printf("FAIL %s\n", e.what());
    return 1;
}

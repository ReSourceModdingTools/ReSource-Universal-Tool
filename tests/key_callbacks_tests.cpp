// Functions of client scripts on console commands: the game's own code that adds, removes, triggers and runs them,
// before and after the patch. The executable is mapped, never started.
// Usage: key_callbacks_tests <r5apex.exe>
#include "../plugins/engine_capacity/key_callbacks.hpp"
#include <algorithm>
#include <cstdio>
#include <string>
using resource::assettracker::KeyCallbacks;
namespace native = resource::assettracker::native;
using Record = KeyCallbacks::Record;
namespace
{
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
struct State
{
    void *rbx, *rsi, *rdi, *rbp;
    std::uint64_t function[2]; // what the game holds at [rsp+50]
    std::uint64_t exit;
};
// Runs a piece of a game function, up to one of the exits.
class Runner
{
  public:
    explicit Runner(std::uintptr_t host) : host_(host), page_(native::AllocateNear(host, 0x1000)), code_(page_, 0x1000)
    {
        native::Need(page_ != nullptr, "no memory near the image");
        DWORD old;
        native::Need(VirtualProtect(page_, 0x1000, PAGE_EXECUTE_READWRITE, &old) != 0, "VirtualProtect");
        code_.Bytes({0x53, 0x55, 0x56, 0x57, 0x48, 0x81, 0xec, 0x98, 0x00, 0x00, 0x00}); // push rbx,rbp,rsi,rdi; sub 98
        code_.Bytes({0x48, 0x89, 0x94, 0x24, 0x80, 0x00, 0x00, 0x00});                   // mov [rsp+80],rdx
        code_.Bytes({0x48, 0x8b, 0x1a, 0x48, 0x8b, 0x72, 0x08, 0x48, 0x8b, 0x7a, 0x10}); // rbx, rsi, rdi
        code_.Bytes({0x48, 0x8b, 0x6a, 0x18, 0x0f, 0x10, 0x42, 0x20});                   // rbp; movups xmm0,[rdx+20]
        code_.Bytes({0x0f, 0x11, 0x44, 0x24, 0x50, 0xff, 0xe1}); // movups [rsp+50],xmm0; jmp rcx
    }
    void Exit(std::uint32_t rva)
    {
        Jump(rva, code_.Here());
        code_.Bytes({0x48, 0x8b, 0x94, 0x24, 0x80, 0x00, 0x00, 0x00, 0x48, 0xc7, 0x42, 0x30}); // mov [state.exit],rva
        code_.U32(rva);
        code_.Bytes({0x48, 0x81, 0xc4, 0x98, 0x00, 0x00, 0x00, 0x5f, 0x5e, 0x5d, 0x5b, 0xc3});
    }
    // Sends calls of a game function to one of ours.
    void Replace(std::uint32_t rva, const void *function)
    {
        Jump(rva, code_.Here());
        code_.Bytes({0x48, 0xb8});
        code_.U64(native::Address(function));
        code_.Bytes({0xff, 0xe0});
    }
    std::uint64_t Run(std::uint32_t rva, State state) const
    {
        reinterpret_cast<void (*)(std::uintptr_t, State *)>(page_)(host_ + rva, &state);
        return state.exit;
    }

  private:
    void Jump(std::uint32_t rva, std::uintptr_t to)
    {
        unsigned char jump[5] = {0xe9};
        const auto value = native::Relative(to, host_ + rva + 5);
        std::memcpy(jump + 1, &value, 4);
        write(host_ + rva, jump, 5);
    }
    std::uintptr_t host_;
    unsigned char *page_;
    native::Code code_;
};
struct Command
{
    unsigned char other[0x48];
    Record *list;
    unsigned char rest[0x20];
};
std::vector<std::uint64_t> called;
bool argumentsRight;
unsigned char engine[0x100];
void OnCall(void *self, Record *function, void *arguments, std::int64_t count, void *a, void *b)
{
    called.push_back(function->function[1]);
    const auto *player = static_cast<const std::uint64_t *>(arguments);
    // The game leaves the 4 bytes at 8 of the argument as they were on its stack.
    argumentsRight &= self == engine && count == 1 && !a && !b && !player[0] && !(player[1] >> 32);
}
void Nothing() {}

struct Game
{
    std::uintptr_t host;
    const Runner &run;
    void Init() const
    {
        State s{};
        native::Need(run.Run(0x783525, s) == 0x783702, "init");
    }
    bool Add(Command &command, std::uint64_t id) const
    {
        State s{};
        s.rdi = &command;
        s.function[0] = 1;
        s.function[1] = id;
        return run.Run(0x784615, s) == 0x784712;
    }
    void Remove(Command &command, std::uint64_t id) const
    {
        State s{};
        s.rsi = &command;
        for (auto *r = command.list; r; r = r->next)
            if (r->function[1] == id)
                s.rbx = r;
        native::Need(s.rbx != nullptr, "the function is not in the list");
        native::Need(run.Run(0x78489e, s) == 0x784889, "remove");
    }
    void Press(Command &command) const
    {
        reinterpret_cast<void (*)(void *, Record *)>(host + 0x7844a0)(&command, command.list);
    }
    std::vector<std::uint64_t> Frame() const
    {
        called.clear();
        argumentsRight = true;
        reinterpret_cast<void (*)(void *)>(host + 0x783f20)(engine);
        std::sort(called.begin(), called.end());
        return called;
    }
};
std::vector<std::uint64_t> range(std::uint64_t from, std::uint64_t to)
{
    std::vector<std::uint64_t> out;
    for (; from < to; ++from)
        out.push_back(from);
    return out;
}
} // namespace

int main(int argc, char **argv)
try
{
    native::Need(argc == 2, "usage: key_callbacks_tests <r5apex.exe>");
    const auto image = LoadLibraryExA(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES);
    native::Need(image != nullptr, "could not map the executable");
    const auto host = native::Address(image);
    KeyCallbacks keys;

    const auto places = keys.Prepare(host);
    keys.DiscardUnpublished();
    unsigned accepted = 0, bytes = 0;
    for (auto &place : places)
        for (std::size_t i = 0; i < place.before.size(); ++i, ++bytes)
        {
            const unsigned char other = place.before[i] ^ 1;
            write(place.address + i, &other, 1);
            try
            {
                keys.Prepare(host);
                ++accepted;
            }
            catch (const std::exception &)
            {
            }
            keys.DiscardUnpublished();
            write(place.address + i, &place.before[i], 1);
        }
    check(!accepted, "other code is refused: " + std::to_string(bytes) + " bytes");

    const auto patches = keys.Prepare(host);
    Runner run(host);
    for (const std::uint32_t rva : {0x783702, 0x784712, 0x78462b, 0x784889})
        run.Exit(rva);
    run.Replace(0x1055bf0, reinterpret_cast<const void *>(&OnCall));
    run.Replace(0x783a70, reinterpret_cast<const void *>(&Nothing));
    *reinterpret_cast<int *>(engine + 0x38) = 1;
    const Game game{host, run};

    const auto held = [&](std::size_t wanted) {
        std::vector<Command> commands(wanted);
        std::size_t n = 0;
        while (n < wanted && game.Add(commands[n], n))
            ++n;
        return n;
    };
    game.Init();
    check(held(200) == 50, "unpatched: 50 functions, the 51st is refused");
    {
        game.Init();
        std::vector<Command> commands(40);
        for (std::size_t i = 0; i < commands.size(); ++i)
            native::Need(game.Add(commands[i], i), "add");
        for (auto &command : commands)
            game.Press(command);
        check(game.Frame() == range(0, 15) && argumentsRight, "unpatched: 15 commands a frame, the rest is lost");
    }

    for (auto &patch : patches)
        write(patch.address, patch.after.data(), patch.after.size());
    keys.Publish();
    check(keys.Active(), "patch is in place");

    constexpr std::size_t many = 1000;
    for (int life = 0; life < 3; ++life)
    {
        game.Init();
        check(held(many) == many, "patched: " + std::to_string(many) + " functions, script engine " +
                                      std::to_string(life + 1));
    }
    const auto room = KeyCallbacks::Added();
    check(room >= many - 50 && room < many, "a new script engine uses the same records: " + std::to_string(room));

    game.Init();
    std::vector<Command> commands(40);
    for (std::size_t i = 0; i < many; ++i)
        native::Need(game.Add(commands[i % commands.size()], i), "add");
    for (auto &command : commands)
        game.Press(command);
    check(game.Frame() == range(0, many) && argumentsRight, "patched: 40 commands and 1000 functions in a frame, "
                                                            "each runs once with the player");
    check(game.Frame().empty(), "nothing runs again in the next frame");

    for (std::size_t i = 0; i < many; ++i)
        if (i % 2)
            game.Remove(commands[i % commands.size()], i);
    for (auto &command : commands)
        if (command.list)
            game.Press(command);
    std::vector<std::uint64_t> even;
    for (std::size_t i = 0; i < many; i += 2)
        even.push_back(i);
    check(game.Frame() == even, "removed functions do not run, the others do");
    for (std::size_t i = 1; i < many; i += 2)
        native::Need(game.Add(commands[i % commands.size()], i), "add again");
    check(KeyCallbacks::Added() == room, "removed records are used again");
    for (auto &command : commands)
        game.Press(command);
    check(game.Frame() == range(0, many), "all run again");

    // The game forgets the pressed commands when a function is removed. The ones past 15 go with them.
    for (auto &command : commands)
        game.Press(command);
    game.Remove(commands[39], 39);
    check(game.Frame().empty(), "removing a function empties the whole list");
    for (auto &command : commands)
        game.Press(command);
    game.Remove(commands[39], 79);
    for (std::size_t i = 0; i < 15; ++i)
        game.Press(commands[i]);
    check(game.Frame().size() == 15 * many / commands.size(), "and nothing of it comes back with a full list");
    std::printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures != 0;
}
catch (const std::exception &e)
{
    std::printf("FAIL %s\n", e.what());
    return 1;
}

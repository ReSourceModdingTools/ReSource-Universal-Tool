// The recorder of the Live Console plugin on functions of this program, without a game.
//   powershell -File plugins/build_plugin.ps1 -Plugin live_console -Tests [-SdkRoot DIR] [FOLDER]
// The events stay in FOLDER/platform/ReSourceLiveConsole when 1 is given, so live_events.py can be tried on them.
#include "../foundation/plugin_mods.hpp"
#include "../plugins/live_console/recorder.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <intrin.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <thread>

namespace
{
struct Thing
{
    int health = 100;
    const char* name = "npc_soldier";
    float origin[3] = {1, 2, 3.5f};
    std::uint32_t enemy = 0xFFFFFFFF;
};
struct Row
{
    Thing* thing;
    std::uint64_t serial;
};
Row g_table[4]{};
float g_time = 12.5f;
int g_made = 0;

__declspec(noinline) double hurt(Thing* thing, double amount, int kind, const char* text, double last)
{
    ++g_made;
    thing->health -= static_cast<int>(amount);
    return amount * 2 + kind + last + static_cast<double>(std::strlen(text));
}
__declspec(noinline) int quick(int value)
{
    _ReadWriteBarrier();
    return value * 7 + g_made;
}

// As the game calls a script function: the values of the call are in the stack of the machine, from a place on that is
// itself an argument on the stack.
struct Machine
{
    char before[0x88]{};
    std::int64_t (*values)[2] = nullptr;
};
__declspec(noinline) std::int64_t call(Machine* machine, int a, int b, int count, std::int64_t base, std::int64_t other)
{
    ++g_made;
    return machine->values[base][1] + a + b + count + other;
}

int g_crashes = 0;
LONG CALLBACK like_the_sdk(EXCEPTION_POINTERS* about) // takes it for a crash, before any __except
{
    g_crashes += about->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION;
    return EXCEPTION_CONTINUE_SEARCH;
}

void check(bool good, const char* what)
{
    std::printf("%s: %s\n", good ? "ok" : "FAILED", what);
    if (!good)
        std::exit(1);
}

// Where the code of a function is, also when its address leads to a jump.
long long place(const void* function)
{
    return static_cast<const std::uint8_t*>(function) - reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
}

std::uint64_t number(const std::string& file, std::size_t at)
{
    std::uint64_t value = 0;
    std::memcpy(&value, file.data() + at, 8);
    return value;
}
} // namespace

int main(int count, char** given)
{
    AddVectoredExceptionHandler(TRUE, &like_the_sdk);
    const std::filesystem::path folder = std::filesystem::path(given[count - 1]) / "platform/ReSourceLiveConsole";
    std::filesystem::create_directories(folder);
    Thing soldier, enemy;
    enemy.name = "npc_spectre";
    g_table[2] = {&enemy, 7};
    soldier.enemy = 7u << 16 | 2;

    auto* const base = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
    const auto* const head = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    constexpr const char* load_name = R"({"do":"add","add":8},{"do":"load"})";
    char plan[8192];
    std::snprintf(plan, sizeof(plan), R"({"image":{"time":%u,"size":%u},"ringBytes":65536,"textBytes":32,
 "globals":{"time":{"type":"float","at":%lld}},"problems":[],
 "sources":[
  {"name":"test.hurt","about":"","owner":"test","on":true,"at":%lld,"fields":[
   {"name":"thing.class","from":"rcx","steps":[%s],"type":"text"},
   {"name":"health","from":"rcx","steps":[{"do":"add","add":0}],"type":"int32"},
   {"name":"origin","from":"rcx","steps":[{"do":"add","add":%zu}],"type":"vector"},
   {"name":"amount","from":"xmm1","type":"double"},
   {"name":"kind","from":"r8","type":"int32"},
   {"name":"text","from":"r9","type":"text"},
   {"name":"last","from":"stack5","type":"double"},
   {"name":"enemy.class","from":"rcx","steps":[{"do":"add","add":%zu},{"do":"table","at":%lld,"apart":16,"serial":8},%s],"type":"text"},
   {"name":"wild","from":"rcx","steps":[%s,{"do":"load"},{"do":"load"}],"type":"int32"},
   {"name":"rare","from":"r8","type":"int32","when":[{"from":"r8","type":"int32","is":"atLeast","value":5}]}]},
  {"name":"test.quick","about":"","owner":"test","on":true,"at":%lld,"fields":[{"name":"value","from":"rcx","type":"int32"}]},
  {"name":"test.broken","about":"","owner":"test","on":true,"at":1,"fields":[{"name":"value","from":"rex","type":"int32"}]},
  {"name":"test.call","about":"","owner":"test","on":true,"at":%lld,"fields":[
   {"name":"argument1","from":"rcx","steps":[{"do":"add","add":136},{"do":"load"},{"do":"index","from":"stack5","add":1,"scale":16},{"do":"add","add":8}],"type":"int64"},
   {"name":"other","from":"rcx","steps":[{"do":"add","add":136},{"do":"load"},{"do":"index","from":"stack6","add":0,"scale":16},{"do":"add","add":8}],"type":"int64"}]},
  {"name":"test.float","about":"","owner":"test","on":true,"at":1,"fields":[{"name":"value","from":"rcx","steps":[{"do":"index","from":"xmm1","add":0,"scale":16}],"type":"int32"}]},
  {"name":"test.missing","about":"","owner":"test","on":true,"problem":"its pattern is not there"}]})",
                  static_cast<unsigned>(head->FileHeader.TimeDateStamp), static_cast<unsigned>(head->OptionalHeader.SizeOfImage),
                  place(&g_time), place(reinterpret_cast<const void*>(&hurt)), load_name, offsetof(Thing, origin),
                  offsetof(Thing, enemy), place(g_table), load_name, load_name, place(reinterpret_cast<const void*>(&quick)),
                  place(reinterpret_cast<const void*>(&call)));
    // The start of a function, as a plugin has it in its source, from before anybody hooks it.
    std::string pattern;
    for (std::size_t i = 0; i < 48; ++i)
        std::snprintf(pattern.data() + (pattern.resize(pattern.size() + 3), i * 3), 4, "%02X ", base[place(reinterpret_cast<const void*>(&hurt)) + i]);
    std::ofstream(folder / "events-plan.json", std::ios::binary) << plan;

    // What it costs without the recorder, for the comparison below.
    constexpr int kCalls = 1000000;
    const auto time_of = [](int calls) {
        const auto start = std::chrono::steady_clock::now();
        int all = 0;
        for (int i = 0; i < calls; ++i)
            all += quick(i);
        const std::chrono::duration<double, std::nano> took = std::chrono::steady_clock::now() - start;
        return all == 1 ? 0.0 : took.count() / calls;
    };
    const double bare = time_of(kCalls);

    std::string reason;
    check(recorder::open(folder, base, 1, [](const void*) { return -1; }, reason), reason.empty() ? "the recorder starts" : reason.c_str());
    check(recorder::sources().size() == 6, "every source is listed");
    check(recorder::sources()[0].problem.empty() && recorder::sources()[1].problem.empty(), "the good sources are hooked");
    check(!recorder::sources()[2].problem.empty() && !recorder::sources()[4].problem.empty() && !recorder::sources()[5].problem.empty(), "the bad ones say why");
    std::ifstream refused_file(folder / "events-refused.json", std::ios::binary);
    const std::string refused{std::istreambuf_iterator<char>(refused_file), {}};
    check(refused.find("unknown: rex") != refused.npos && refused.find("test.call") == refused.npos, "RUT can read why");
    check(recorder::sources()[3].problem.empty(), "an index can be an argument on the stack");

    wchar_t file_name[32768];
    GetModuleFileNameW(nullptr, file_name, static_cast<DWORD>(std::size(file_name)));
    const long long hooked = place(reinterpret_cast<const void*>(&hurt));
    const auto found = modfiles::Code(file_name).find(pattern);
    check(base[hooked] == 0xE9, "somebody has hooked the function");
    check(found && *found == hooked, "a function that is hooked already is found");

    constexpr std::int64_t first = 0x5EC0DE0000000077, second = 0x5EC0DE0000000088;
    std::int64_t values[8][2]{};
    values[4][1] = first, values[6][1] = second;
    Machine machine;
    machine.values = values;
    check(call(&machine, 1, 2, 2, 3, 6) == 11, "a function with arguments on the stack gets them");
    const auto written = [&](std::int64_t value) {
        std::ifstream now(folder / "events.bin", std::ios::binary);
        const std::string all{std::istreambuf_iterator<char>(now), {}};
        return all.find(std::string(reinterpret_cast<const char*>(&value), 8)) != all.npos;
    };
    check(written(first) && written(second), "what an argument on the stack points at is written down");

    check(hurt(&soldier, 25, 3, "first", 0.25) == 25 * 2 + 3 + 0.25 + 5, "the function gets its values and gives its result");
    check(soldier.health == 75, "the function did its work");
    enemy.name = reinterpret_cast<const char*>(0x7FFFFFFF0000ull); // no memory
    hurt(&soldier, 5, 9, "a text that is longer than the longest text it may take", 1);
    enemy.name = reinterpret_cast<const char*>(0xDEAD000000000000ull); // no address at all
    hurt(&soldier, 5, 9, "x", 1);
    check(g_crashes == 0, "memory that is not there is no crash for the handler of the SDK");

    std::thread other([&] { time_of(20000); });
    const double recorded = time_of(kCalls);
    other.join();
    check(recorder::set("test.quick", true, "value", "no|77*"), "a filter is set");
    check(!recorder::set("test.quick", true, "nothing", "1") && !recorder::set("nothing", true), "what is not there is refused");
    time_of(1000);
    check(recorder::set("test.quick", false), "a source is switched off");
    const double off = time_of(kCalls);
    hurt(&soldier, 1, 1, "end", 2);
    recorder::frame();
    std::printf("1 call costs %.1f ns more, %.1f ns more while the source is off\n", recorded - bare, off - bare);

    std::ifstream in(folder / "events.bin", std::ios::binary);
    const std::string file{std::istreambuf_iterator<char>(in), {}};
    check(file.starts_with("RLCEVNT1") && number(file, 24) == 65536, "the file is made");
    const std::size_t rows = static_cast<std::size_t>(number(file, 40));
    check(number(file, rows) == 4 && number(file, rows + 8) == 4, "4 calls, 4 events");
    // 11 of 0 ... 999 begin with 77
    check(number(file, rows + 64 + 8) == kCalls + 20000 + 11, "every event of 2 threads is there, and only those that fit the filter");
    check(number(file, rows + 3 * 64 + 8) == 1, "the call with its arguments on the stack is there");
    return 0;
}

#include "recorder.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <intrin.h>

#include "detours/include/detours.h"

#include <rapidjson/document.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace recorder
{
namespace
{
namespace fs = std::filesystem;
using rapidjson::Value;

// ---- The ring. live_events.py reads it: the same layout is there. ----

struct Header
{
    char magic[8];
    std::uint64_t pid, started;
    std::uint64_t capacity, rows, first_row, first_record; // the last 2: where they begin in the file
    std::atomic<std::uint64_t> written;                    // bytes ever, so the place is written % capacity
    std::uint64_t clock0, clock1;                          // of the processor, and the time at the same moment
    double time0, time1;
};
// 1 per source, each in its own cache line, because several threads write them.
struct alignas(64) Count
{
    std::atomic<std::uint64_t> calls, written, clocks, unreadable;
    std::atomic<std::uint32_t> on;
    std::uint32_t error; // of Windows, when the function could not be hooked
    std::uint32_t unused[6];
};
struct Record
{
    std::uint64_t tag; // its place in the ring + 1, written last: a reader finds and checks a record by it
    std::uint32_t size;
    std::uint16_t row, fields;
    double time, game;
    std::int64_t tick, frame;
    std::uint32_t thread, unused;
};
static_assert(sizeof(Header) == 96 && sizeof(Count) == 64 && sizeof(Record) == 56);

enum class Kind : std::uint8_t // of a written value
{
    none,
    integer,
    number,
    text,
    cut_text,
    vector,
    boolean,
    pointer,
    unreadable
};

Header* g_head = nullptr;
Count* g_counts = nullptr;
std::uint8_t* g_ring = nullptr;
std::uint8_t* g_game = nullptr;
Side g_side = nullptr;
std::size_t g_text = 0; // the longest text that is taken whole

// ---- Described functions ----

struct Registers // as the entry stub stores them
{
    std::uint64_t general[4];
    alignas(16) float vector[4][4];
};
static_assert(sizeof(Registers) == 0x60);

constexpr const char* kFrom[] = {"rcx", "rdx", "r8", "r9", "xmm0", "xmm1", "xmm2", "xmm3"};
constexpr int kStack = 8; // from here on: argument 5, 6, ... on the stack; below 0: a place in the game
constexpr bool is_whole(int from) // not in a floating point register
{
    return from < 4 || from >= kStack;
}

enum class Type : std::uint8_t
{
    int8,
    uint8,
    int16,
    uint16,
    int32,
    uint32,
    int64,
    uint64,
    float32,
    float64,
    boolean,
    text,
    vector,
    pointer,
    script,
    side
};
constexpr const char* kTypes[] = {"int8",  "uint8", "int16", "uint16", "int32",  "uint32",  "int64",  "uint64",
                                  "float", "double", "bool", "text",   "vector", "pointer", "script", "side"};
constexpr std::size_t kSizes[] = {1, 1, 2, 2, 4, 4, 8, 8, 4, 8, 1};

struct Step
{
    enum class Do : std::uint8_t
    {
        add,
        load,
        table,
        index
    } what;
    int from = 0; // index: this value, plus the 32-bit number it points at when `inside` is set
    bool inside = false;
    std::int64_t add = 0, scale = 1; // table: where it begins in the game, and how far its rows are apart
    std::int64_t serial = 0;         // table: where the serial number is in a row
};
struct Place
{
    int from = 0;
    std::uint8_t* fixed = nullptr;
    std::vector<Step> steps;
    Type type = Type::int64;
};
struct Condition
{
    Place place;
    enum class Is : std::uint8_t
    {
        any_bit,
        equal,
        below,
        at_least
    } is;
    std::int64_t value = 0;
};
struct Field
{
    std::string name;
    Place place;
    std::vector<Condition> when;
};
struct Filter
{
    std::size_t field;
    std::string wanted; // lower case
};
struct Row
{
    std::uint16_t number = 0;
    std::vector<Field> fields;
    std::vector<Condition> when;
    std::atomic<const Filter*> only{nullptr};
    void* next = nullptr; // the function itself, behind the hook
};
std::vector<std::unique_ptr<Row>> g_rows;
std::vector<Source> g_sources;
std::optional<Place> g_time, g_tick, g_frame;

double now_ms()
{
    FILETIME time;
    GetSystemTimePreciseAsFileTime(&time);
    return static_cast<double>(((std::uint64_t(time.dwHighDateTime) << 32) | time.dwLowDateTime) - 116444736000000000ull) /
           10000.0;
}

// ---- Reading values ----

// Any address in here can be wrong, and the crash handler of the SDK ends the game at the first access violation, also
// at one that __except would handle. So every read is 1 instruction at a known place, and a handler in front of that
// one goes on behind it.
struct Load
{
    std::uint8_t code[24];
};
constexpr Load load_of(std::initializer_list<int> instruction)
{
    Load load{};
    std::size_t at = 0;
    for (const int one : instruction)
        load.code[at++] = static_cast<std::uint8_t>(one);
    // mov [rdx], rax; mov eax, 1; ret; and at kFailed: xor eax, eax; ret
    for (const int one : {0x48, 0x89, 0x02, 0xB8, 1, 0, 0, 0, 0xC3})
        load.code[at++] = static_cast<std::uint8_t>(one);
    load.code[16] = 0x33, load.code[17] = 0xC0, load.code[18] = 0xC3;
    return load;
}
constexpr std::size_t kFailed = 16;
// rax = what is at rcx, for 1, 2, 4 and 8 bytes
constexpr Load kLoads[] = {load_of({0x0F, 0xB6, 0x01}), load_of({0x0F, 0xB7, 0x01}), load_of({0x8B, 0x01}),
                           load_of({0x48, 0x8B, 0x01})};
using LoadFunction = int (*)(std::uint64_t at, std::uint64_t* out);
LoadFunction g_load[std::size(kLoads)]{};
std::uint64_t g_loads = 0; // where the 4 of them are

LONG CALLBACK on_fault(EXCEPTION_POINTERS* about)
{
    const std::uint64_t from = about->ContextRecord->Rip - g_loads;
    if (from >= sizeof(kLoads) || from % sizeof(Load))
        return EXCEPTION_CONTINUE_SEARCH;
    about->ContextRecord->Rip += kFailed;
    return EXCEPTION_CONTINUE_EXECUTION;
}

constexpr std::uint64_t kNoMemory = 0x10000; // Windows never gives memory below this

struct Call
{
    const Registers& regs;
    const std::uint64_t* stack; // as the function gets it: [0] is where it returns to
    bool unreadable = false;

    // False: the pointer is not set, or it is no memory.
    bool read(std::uint64_t at, std::size_t size, std::uint64_t& out)
    {
        if (at < kNoMemory)
            return false;
        if (g_load[size == 1 ? 0 : size == 2 ? 1 : size == 4 ? 2 : 3](at, &out))
            return true;
        unreadable = true;
        return false;
    }

    // The bits of an argument that is no floating point number in a register.
    std::uint64_t argument(int from) const
    {
        return from < 4 ? regs.general[from] : stack[from - kStack + 5]; // behind 4 places for the registers
    }

    // Where the steps lead to.
    bool follow(const Place& place, std::uint64_t& at)
    {
        if (place.fixed)
            at = reinterpret_cast<std::uint64_t>(place.fixed);
        else if (is_whole(place.from))
            at = argument(place.from);
        else
            return false;
        for (const Step& step : place.steps)
        {
            std::uint64_t value = 0;
            switch (step.what)
            {
            case Step::Do::index:
                value = argument(step.from);
                if (step.inside && !read(value + step.serial, 4, value))
                    return false;
                at += (static_cast<std::int32_t>(value) + step.add) * step.scale;
                break;
            case Step::Do::add:
                if (at < kNoMemory)
                    return false;
                at += step.add;
                break;
            case Step::Do::load:
                if (!read(at, 8, at))
                    return false;
                break;
            case Step::Do::table:
            {
                // A handle: the low half is the row, the high half has to be the serial number the row has now.
                std::uint64_t handle = 0;
                if (!read(at, 4, handle) || handle == 0xFFFFFFFF)
                    return false;
                const std::uint64_t row = reinterpret_cast<std::uint64_t>(g_game) + step.add + (handle & 0xFFFF) * step.scale;
                if (!read(row + step.serial, 4, value) || value != handle >> 16 || !read(row, 8, at))
                    return false;
                break;
            }
            }
        }
        return true;
    }

    // The bits of a plain value, in its register or in the memory the steps lead to; of the others where they are.
    bool value(const Place& place, std::uint64_t& out)
    {
        out = 0;
        if (!place.fixed && place.from >= 4 && place.from < kStack)
        {
            std::memcpy(&out, regs.vector[place.from - 4], 8);
            return true;
        }
        if (!follow(place, out))
            return false;
        if (place.type > Type::boolean || (place.steps.empty() && !place.fixed))
            return true;
        return read(out, kSizes[static_cast<std::size_t>(place.type)], out);
    }
};

std::int64_t whole(Type type, std::uint64_t bits)
{
    switch (type)
    {
    case Type::int8: return static_cast<std::int8_t>(bits);
    case Type::uint8: return static_cast<std::uint8_t>(bits);
    case Type::int16: return static_cast<std::int16_t>(bits);
    case Type::uint16: return static_cast<std::uint16_t>(bits);
    case Type::int32: return static_cast<std::int32_t>(bits);
    case Type::uint32: return static_cast<std::uint32_t>(bits);
    case Type::boolean: return static_cast<std::uint8_t>(bits) != 0;
    case Type::side: return g_side(reinterpret_cast<const void*>(bits));
    default: return static_cast<std::int64_t>(bits);
    }
}

double fraction(Type type, std::uint64_t bits)
{
    return type == Type::float64 ? std::bit_cast<double>(bits) : std::bit_cast<float>(static_cast<std::uint32_t>(bits));
}

struct Out // the record that is being made
{
    std::uint8_t* data;
    std::size_t size;
};

void put(Out& out, const void* data, std::size_t size)
{
    std::memcpy(out.data + out.size, data, size);
    out.size += size;
}
void put(Out& out, Kind kind)
{
    out.data[out.size++] = static_cast<std::uint8_t>(kind);
}
template <class T> void put(Out& out, Kind kind, T value)
{
    put(out, kind);
    put(out, &value, sizeof(value));
}

bool put_text(Out& out, Call& call, std::uint64_t at)
{
    const std::size_t start = out.size;
    out.size += 3;
    std::size_t length = 0;
    std::uint64_t part = 0;
    bool ended = false;
    // 8 bytes at a time, from places that divide by 8, so no read goes over the end of the memory.
    for (std::uint64_t word = at & ~7ull; !ended && length < g_text; word += 8)
    {
        if (!call.read(word, 8, part))
            return false;
        for (std::uint64_t i = word < at ? at - word : 0; i < 8 && length < g_text; ++i)
        {
            const char one = static_cast<char>(part >> (i * 8));
            if ((ended = !one))
                break;
            out.data[out.size + length++] = static_cast<std::uint8_t>(one);
        }
    }
    const auto size = static_cast<std::uint16_t>(length);
    out.data[start] = static_cast<std::uint8_t>(ended ? Kind::text : Kind::cut_text);
    std::memcpy(out.data + start + 1, &size, 2);
    out.size += length;
    return true;
}

void put_name(Out& out, std::string_view name)
{
    put(out, Kind::text, static_cast<std::uint16_t>(name.size()));
    put(out, name.data(), name.size());
}

bool put_vector(Out& out, Call& call, std::uint64_t at)
{
    put(out, Kind::vector);
    for (int i = 0; i < 3; ++i, at += 4)
    {
        std::uint64_t bits = 0;
        if (!call.read(at, 4, bits))
            return false;
        put(out, &bits, 4);
    }
    return true;
}

// A value of the script: 4 bytes type, then the value. The types are those of squirrel.h.
bool put_script(Out& out, Call& call, std::uint64_t object)
{
    std::uint64_t type = 0, bits = 0;
    if (!call.read(object, 4, type) || !call.read(object + 8, 8, bits))
        return false;
    switch (type &= 0xFFFFFF)
    {
    case 0x1: put_name(out, "null"); return true;
    case 0x2: put(out, Kind::integer, whole(Type::int32, bits)); return true;
    case 0x4: put(out, Kind::number, fraction(Type::float32, bits)); return true;
    case 0x8: put(out, Kind::boolean, static_cast<std::uint8_t>(static_cast<std::uint32_t>(bits) != 0)); return true;
    case 0x10:
    case 0x400: return put_text(out, call, bits + 0x40);
    case 0x40000: return put_vector(out, call, object + 4);
    default: break;
    }
    static constexpr std::pair<std::uint32_t, const char*> names[] = {
        {0x20, "<table>"},    {0x40, "<array>"},  {0x100, "<function>"}, {0x200, "<function>"}, {0x1000, "<thread>"},
        {0x4000, "<class>"}, {0x8000, "<entity>"}, {0x400000, "<entity>"}, {0x200000, "<struct>"}};
    const auto known = std::find_if(std::begin(names), std::end(names), [&](const auto& one) { return one.first == type; });
    put_name(out, known == std::end(names) ? "<other>" : known->second);
    return true;
}

bool holds(const std::vector<Condition>& all, Call& call)
{
    for (const Condition& one : all)
    {
        std::uint64_t bits = 0;
        if (!call.value(one.place, bits))
            return false;
        const std::int64_t value = whole(one.place.type, bits);
        const bool good = one.is == Condition::Is::any_bit    ? (value & one.value) != 0
                          : one.is == Condition::Is::equal    ? value == one.value
                          : one.is == Condition::Is::below    ? value < one.value
                                                              : value >= one.value;
        if (!good)
            return false;
    }
    return true;
}

// False: there is no value.
bool put_value(Out& out, const Field& field, Call& call)
{
    std::uint64_t bits = 0;
    const Type type = field.place.type;
    if (!holds(field.when, call) || !call.value(field.place, bits))
        return false;
    switch (type)
    {
    case Type::float32:
    case Type::float64: put(out, Kind::number, fraction(type, bits)); return true;
    case Type::boolean: put(out, Kind::boolean, static_cast<std::uint8_t>(whole(type, bits))); return true;
    case Type::pointer: put(out, Kind::pointer, bits); return true;
    case Type::text: return put_text(out, call, bits);
    case Type::script: return put_script(out, call, bits);
    case Type::vector: return put_vector(out, call, bits);
    default: put(out, Kind::integer, whole(type, bits)); return true;
    }
}

double number_at(const std::optional<Place>& place)
{
    static constexpr Registers none{};
    Call call{none, nullptr};
    std::uint64_t bits = 0;
    if (!place || !call.value(*place, bits))
        return 0;
    const bool floating = place->type == Type::float32 || place->type == Type::float64;
    return floating ? fraction(place->type, bits) : static_cast<double>(whole(place->type, bits));
}

char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
}

// * stands for any text.
bool fits_one(std::string_view text, std::string_view wanted)
{
    std::size_t at = 0, star = std::string_view::npos, from = 0, w = 0;
    while (at < text.size())
    {
        if (w < wanted.size() && wanted[w] == '*')
            star = w++, from = at;
        else if (w < wanted.size() && wanted[w] == lower(text[at]))
            ++w, ++at;
        else if (star != std::string_view::npos)
            w = star + 1, at = ++from;
        else
            return false;
    }
    while (w < wanted.size() && wanted[w] == '*')
        ++w;
    return w == wanted.size();
}

// Several texts to look for have a | between them.
bool fits(std::string_view text, std::string_view wanted)
{
    for (;;)
    {
        const std::size_t end = wanted.find('|');
        if (fits_one(text, wanted.substr(0, end)))
            return true;
        if (end == std::string_view::npos)
            return false;
        wanted.remove_prefix(end + 1);
    }
}

bool passes(const Filter& filter, const std::uint8_t* value)
{
    const auto kind = static_cast<Kind>(value[0]);
    if (kind == Kind::text || kind == Kind::cut_text)
    {
        std::uint16_t length;
        std::memcpy(&length, value + 1, 2);
        return fits({reinterpret_cast<const char*>(value + 3), length}, filter.wanted);
    }
    char text[32] = "";
    if (kind == Kind::integer)
    {
        std::int64_t number;
        std::memcpy(&number, value + 1, 8);
        std::snprintf(text, sizeof(text), "%lld", static_cast<long long>(number));
    }
    else if (kind == Kind::boolean)
        std::snprintf(text, sizeof(text), "%s", value[1] ? "true" : "false");
    return fits(text, filter.wanted);
}

void into_ring(std::uint64_t at, const std::uint8_t* data, std::size_t size)
{
    const std::uint64_t place = at % g_head->capacity;
    const std::size_t first = static_cast<std::size_t>((std::min<std::uint64_t>)(size, g_head->capacity - place));
    std::memcpy(g_ring + place, data, first);
    std::memcpy(g_ring, data + first, size - first);
}

// The place for the record of 1 thread. Each thread makes its own once and keeps it.
thread_local std::unique_ptr<std::uint8_t[]> t_room;
std::size_t g_room = 0;

void write(const Row& row, Count& count, const Registers& regs, const std::uint64_t* stack)
{
    Call call{regs, stack};
    if (!holds(row.when, call))
        return;
    if (!t_room)
        t_room = std::make_unique<std::uint8_t[]>(g_room);
    Out out{t_room.get(), sizeof(Record)};
    const Filter* const only = row.only.load(std::memory_order_acquire);
    for (std::size_t i = 0; i < row.fields.size(); ++i)
    {
        const std::size_t start = out.size;
        call.unreadable = false;
        if (!put_value(out, row.fields[i], call))
        {
            out.size = start;
            put(out, call.unreadable ? Kind::unreadable : Kind::none);
        }
        if (call.unreadable)
            count.unreadable.fetch_add(1, std::memory_order_relaxed);
        if (only && only->field == i && !passes(*only, out.data + start))
            return;
    }
    const std::size_t size = (out.size + 7) & ~std::size_t(7);
    std::memset(out.data + out.size, 0, size - out.size);
    Record record{0,
                  static_cast<std::uint32_t>(size),
                  row.number,
                  static_cast<std::uint16_t>(row.fields.size()),
                  now_ms(),
                  number_at(g_time),
                  static_cast<std::int64_t>(number_at(g_tick)),
                  static_cast<std::int64_t>(number_at(g_frame)),
                  GetCurrentThreadId(),
                  0};
    const std::uint64_t at = g_head->written.fetch_add(size, std::memory_order_relaxed);
    std::memcpy(out.data, &record, sizeof(record));
    auto& tag = *reinterpret_cast<std::atomic<std::uint64_t>*>(g_ring + at % g_head->capacity);
    tag.store(0, std::memory_order_release);
    into_ring(at + 8, out.data + 8, size - 8);
    tag.store(at + 1, std::memory_order_release);
    count.written.fetch_add(1, std::memory_order_relaxed);
}

void __fastcall on_call(const Row* row, const Registers* regs, const std::uint64_t* stack)
{
    Count& count = g_counts[row->number];
    if (!count.on.load(std::memory_order_relaxed))
        return;
    const DWORD error = GetLastError(); // the function that is called next may look at it
    const std::uint64_t began = __rdtsc();
    write(*row, count, *regs, stack);
    count.calls.fetch_add(1, std::memory_order_relaxed);
    count.clocks.fetch_add(__rdtsc() - began, std::memory_order_relaxed);
    SetLastError(error);
}

// ---- The entry stubs ----

// Keeps every register a function gets its arguments in, calls on_call and goes on with the function itself.
constexpr std::size_t kFrame = 0x98, kSaved = 0x20, kStubSize = 192;

struct Code
{
    std::uint8_t* at;
    void bytes(std::initializer_list<int> all)
    {
        for (const int one : all)
            *at++ = static_cast<std::uint8_t>(one);
    }
    void number(std::uint32_t value)
    {
        std::memcpy(at, &value, 4);
        at += 4;
    }
    void address(const void* value)
    {
        std::memcpy(at, &value, 8);
        at += 8;
    }
    void registers(bool save)
    {
        const int move = save ? 0x89 : 0x8B, wide = save ? 0x29 : 0x28;
        bytes({0x48, move, 0x4C, 0x24, kSaved});        // rcx
        bytes({0x48, move, 0x54, 0x24, kSaved + 8});    // rdx
        bytes({0x4C, move, 0x44, 0x24, kSaved + 16});   // r8
        bytes({0x4C, move, 0x4C, 0x24, kSaved + 24});   // r9
        for (int i = 0; i < 4; ++i)                     // movaps xmm0 to xmm3
        {
            bytes({0x0F, wide, 0x84 + i * 8, 0x24});
            number(static_cast<std::uint32_t>(kSaved + 32 + i * 16));
        }
        bytes({0x48, move, 0x84, 0x24}); // rax
        number(static_cast<std::uint32_t>(kSaved + sizeof(Registers)));
    }
};

// So a stack can be walked through a stub, by Windows and by RUT's own stack reader.
struct Unwind
{
    std::uint8_t version = 1, prolog = 7, codes = 2, frame = 0;
    std::uint8_t at = 7, what = 0x01; // the large form of "the stack got bigger", in steps of 8
    std::uint16_t size = kFrame / 8;
};
static_assert(sizeof(Unwind) == 8);

std::uint8_t* g_stubs = nullptr;

void* make_stub(Row& row)
{
    std::uint8_t* const begin = g_stubs + row.number * kStubSize;
    Code code{begin};
    code.bytes({0x48, 0x81, 0xEC}); // sub rsp
    code.number(kFrame);
    code.registers(true);
    code.bytes({0x48, 0xB9}); // mov rcx
    code.address(&row);
    code.bytes({0x48, 0x8D, 0x54, 0x24, kSaved}); // lea rdx, the registers
    code.bytes({0x4C, 0x8D, 0x84, 0x24});         // lea r8, the stack as the function gets it
    code.number(kFrame);
    code.bytes({0x48, 0xB8}); // mov rax
    code.address(reinterpret_cast<const void*>(&on_call));
    code.bytes({0xFF, 0xD0}); // call rax
    code.registers(false);
    code.bytes({0x48, 0x81, 0xC4}); // add rsp
    code.number(kFrame);
    code.bytes({0x49, 0xBB}); // mov r11
    code.address(&row.next);
    code.bytes({0x41, 0xFF, 0x23}); // jmp [r11]
    return begin;
}

bool make_stubs(std::size_t count)
{
    const std::size_t code = count * kStubSize, rows = code + sizeof(Unwind);
    const std::size_t loads = rows + count * sizeof(RUNTIME_FUNCTION), size = loads + sizeof(kLoads);
    g_stubs = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!g_stubs)
        return false;
    std::memset(g_stubs, 0xCC, code);
    new (g_stubs + code) Unwind;
    auto* const functions = reinterpret_cast<RUNTIME_FUNCTION*>(g_stubs + rows);
    for (std::size_t i = 0; i < count; ++i)
    {
        make_stub(*g_rows[i]);
        functions[i].BeginAddress = static_cast<DWORD>(i * kStubSize);
        functions[i].EndAddress = static_cast<DWORD>((i + 1) * kStubSize);
        functions[i].UnwindData = static_cast<DWORD>(code);
    }
    std::memcpy(g_stubs + loads, kLoads, sizeof(kLoads));
    for (std::size_t i = 0; i < std::size(kLoads); ++i)
        g_load[i] = reinterpret_cast<LoadFunction>(g_stubs + loads + i * sizeof(Load));
    g_loads = reinterpret_cast<std::uint64_t>(g_stubs + loads);
    DWORD before = 0;
    if (!VirtualProtect(g_stubs, size, PAGE_EXECUTE_READ, &before))
        return false;
    FlushInstructionCache(GetCurrentProcess(), g_stubs, size);
    RtlAddFunctionTable(functions, static_cast<DWORD>(count), reinterpret_cast<DWORD64>(g_stubs));
    return AddVectoredExceptionHandler(TRUE, &on_fault) != nullptr; // in front of the one of the SDK
}

// ---- The plan ----

// Throws the reason as std::runtime_error; whoever reads 1 source catches it.
[[noreturn]] void bad(const std::string& why)
{
    throw std::runtime_error(why);
}
const Value& need(const Value& from, const char* key)
{
    if (!from.IsObject() || !from.HasMember(key))
        bad(std::string("it has no ") + key);
    return from[key];
}
std::int64_t whole_number(const Value& from, const char* key)
{
    const Value& value = need(from, key);
    return value.IsInt64() ? value.GetInt64() : (bad(std::string(key) + " is not a whole number"), 0);
}
std::string word(const Value& from, const char* key)
{
    const Value& value = need(from, key);
    return value.IsString() ? value.GetString() : (bad(std::string(key) + " is not a text"), "");
}

template <std::size_t N> int place_in(const char* const (&names)[N], const std::string& name)
{
    const auto found = std::find_if(std::begin(names), std::end(names), [&](const char* one) { return name == one; });
    return found == std::end(names) ? bad("unknown: " + name), 0 : static_cast<int>(found - std::begin(names));
}

int from_of(const std::string& name)
{
    if (name.starts_with("stack"))
    {
        const int number = std::atoi(name.c_str() + 5);
        return number < 5 ? (bad("an argument on the stack has a number from 5 on"), 0) : kStack + number - 5;
    }
    return place_in(kFrom, name);
}

Place read_place(const Value& from)
{
    Place place;
    place.type = static_cast<Type>(place_in(kTypes, word(from, "type")));
    if (from.HasMember("at"))
        place.fixed = g_game + whole_number(from, "at");
    else
        place.from = from_of(word(from, "from"));
    if (!from.HasMember("steps"))
        return place;
    for (const Value& one : need(from, "steps").GetArray())
    {
        const std::string what = word(one, "do");
        Step step{};
        if (what == "add")
            step = {Step::Do::add, 0, false, whole_number(one, "add")};
        else if (what == "load")
            step = {Step::Do::load};
        else if (what == "table")
            step = {Step::Do::table, 0, false, whole_number(one, "at"), whole_number(one, "apart"), whole_number(one, "serial")};
        else if (what == "index")
        {
            step = {Step::Do::index, from_of(word(one, "from")), one.HasMember("inside"), whole_number(one, "add"),
                    whole_number(one, "scale")};
            if (!is_whole(step.from))
                bad("a floating point register is no index");
            if (step.inside)
                step.serial = whole_number(one, "inside");
        }
        else
            bad("unknown step: " + what);
        place.steps.push_back(step);
    }
    if (!place.fixed && !is_whole(place.from) && !place.steps.empty())
        bad("a floating point register is no address");
    return place;
}

std::vector<Condition> read_conditions(const Value& from)
{
    std::vector<Condition> all;
    if (!from.HasMember("when"))
        return all;
    static constexpr const char* names[] = {"anyBit", "equal", "below", "atLeast"};
    for (const Value& one : from["when"].GetArray())
        all.push_back({read_place(one), static_cast<Condition::Is>(place_in(names, word(one, "is"))), whole_number(one, "value")});
    return all;
}

std::optional<Place> read_global(const Value& plan, const char* name)
{
    if (!plan.HasMember("globals") || !plan["globals"].HasMember(name))
        return std::nullopt;
    return read_place(plan["globals"][name]);
}

// A whole file, which another program may still hold.
std::string whole_file(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

bool open_ring(const fs::path& path, std::uint64_t capacity, std::uint64_t started)
{
    const std::uint64_t first_row = 128, first_record = (first_row + g_rows.size() * sizeof(Count) + 4095) & ~4095ull;
    const std::uint64_t size = first_record + capacity;
    // Temporary: Windows keeps it in memory and does not write it to the disk as long as there is room.
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, CREATE_ALWAYS,
                                    FILE_ATTRIBUTE_TEMPORARY, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    void* view = nullptr;
    if (const HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READWRITE, static_cast<DWORD>(size >> 32),
                                                  static_cast<DWORD>(size), nullptr))
    {
        view = MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, 0);
        CloseHandle(mapping);
    }
    CloseHandle(file);
    if (!view)
        return false;
    auto* const bytes = static_cast<std::uint8_t*>(view);
    g_counts = reinterpret_cast<Count*>(bytes + first_row);
    g_ring = bytes + first_record;
    g_head = reinterpret_cast<Header*>(bytes);
    g_head->pid = GetCurrentProcessId();
    g_head->started = started;
    g_head->capacity = capacity;
    g_head->rows = g_rows.size();
    g_head->first_row = first_row;
    g_head->first_record = first_record;
    g_head->clock0 = g_head->clock1 = __rdtsc();
    g_head->time0 = g_head->time1 = now_ms();
    std::memcpy(g_head->magic, "RLCEVNT1", 8); // last, so a reader never sees half of it
    return true;
}

// Why a source is not recorded, in words: a row of the ring has room for a number only.
void write_refused(const fs::path& path, std::uint64_t started)
{
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> out(buffer);
    out.StartObject();
    out.Key("started");
    out.Uint64(started);
    out.Key("sources");
    out.StartObject();
    for (const Source& one : g_sources)
        if (!one.problem.empty())
        {
            out.Key(one.name.c_str());
            out.String(one.problem.c_str());
        }
    out.EndObject();
    out.EndObject();
    std::ofstream(path, std::ios::binary).write(buffer.GetString(), static_cast<std::streamsize>(buffer.GetSize()));
}

// Each function in its own transaction, so 1 that cannot be hooked costs only itself.
LONG hook(Row& row)
{
    LONG error = DetourTransactionBegin();
    if (error != NO_ERROR)
        return error;
    DetourUpdateThread(GetCurrentThread());
    error = DetourAttach(&row.next, g_stubs + row.number * kStubSize);
    if (error == NO_ERROR)
        return DetourTransactionCommit();
    DetourTransactionAbort();
    return error;
}
} // namespace

bool open(const fs::path& folder, void* game, std::uint64_t started, Side side, std::string& reason)
{
    g_game = static_cast<std::uint8_t*>(game);
    g_side = side;
    rapidjson::Document plan;
    const std::string text = whole_file(folder / L"events-plan.json");
    if (text.empty())
        return reason = "RUT has made no plan for it; start the game with RUT", false;
    plan.Parse(text.c_str(), text.size());
    if (plan.HasParseError())
        return reason = "events-plan.json is damaged", false;
    try
    {
        const auto* const head = reinterpret_cast<const IMAGE_NT_HEADERS*>(
            g_game + reinterpret_cast<const IMAGE_DOS_HEADER*>(g_game)->e_lfanew);
        const Value& image = need(plan, "image");
        if (whole_number(image, "time") != head->FileHeader.TimeDateStamp ||
            whole_number(image, "size") != head->OptionalHeader.SizeOfImage)
            bad("the plan was made for another build of the game");
        g_time = read_global(plan, "time");
        g_tick = read_global(plan, "tick");
        g_frame = read_global(plan, "frame");
        g_text = static_cast<std::size_t>(std::clamp<std::int64_t>(whole_number(plan, "textBytes"), 1, 0xFFFF)); // its length has 16 bits
        const std::uint64_t capacity = (static_cast<std::uint64_t>(whole_number(plan, "ringBytes")) + 7) & ~7ull;
        std::vector<std::uint32_t> places;
        std::vector<bool> on;
        std::size_t fields = 0;
        for (const Value& one : need(plan, "sources").GetArray())
        {
            auto row = std::make_unique<Row>();
            row->number = static_cast<std::uint16_t>(g_rows.size());
            Source source{word(one, "name"), ""};
            std::uint32_t place = 0;
            try
            {
                if (one.HasMember("problem"))
                    bad(word(one, "problem"));
                place = static_cast<std::uint32_t>(whole_number(one, "at"));
                row->when = read_conditions(one);
                for (const Value& field : need(one, "fields").GetArray())
                    row->fields.push_back({word(field, "name"), read_place(field), read_conditions(field)});
            }
            catch (const std::runtime_error& error)
            {
                source.problem = error.what();
                row->fields.clear();
            }
            fields = (std::max)(fields, row->fields.size());
            places.push_back(place);
            on.push_back(one.HasMember("on") && one["on"].IsTrue());
            g_rows.push_back(std::move(row));
            g_sources.push_back(std::move(source));
        }
        g_room = sizeof(Record) + fields * (g_text + 3) + 24;
        if (capacity < g_room * 2)
            bad("ringBytes is too small for 2 records");
        if (!open_ring(folder / L"events.bin", capacity, started))
            bad("events.bin cannot be written, Windows error " + std::to_string(GetLastError()));
        if (!make_stubs(g_rows.size()))
            bad("no memory for the hooks, Windows error " + std::to_string(GetLastError()));
        for (std::size_t i = 0; i < g_rows.size(); ++i)
        {
            if (!g_sources[i].problem.empty())
            {
                g_counts[i].error = ERROR_INVALID_DATA;
                continue;
            }
            g_rows[i]->next = g_game + places[i];
            g_counts[i].on = on[i];
            if (const LONG error = hook(*g_rows[i]); error != NO_ERROR)
            {
                g_sources[i].problem = "it could not be hooked, error " + std::to_string(error);
                g_counts[i].on = 0;
                g_counts[i].error = static_cast<std::uint32_t>(error);
            }
        }
        write_refused(folder / L"events-refused.json", started);
        return true;
    }
    catch (const std::runtime_error& error)
    {
        reason = error.what();
        return false;
    }
}

const std::vector<Source>& sources()
{
    return g_sources;
}

bool set(const std::string& source, bool on, const std::string& field, const std::string& wanted)
{
    for (std::size_t i = 0; i < g_sources.size() && g_head; ++i)
    {
        if (g_sources[i].name != source || !g_sources[i].problem.empty())
            continue;
        const Filter* only = nullptr;
        if (!field.empty())
        {
            const auto& fields = g_rows[i]->fields;
            const auto found = std::find_if(fields.begin(), fields.end(), [&](const Field& one) { return one.name == field; });
            if (found == fields.end())
                return false;
            auto* const made = new Filter{static_cast<std::size_t>(found - fields.begin()), wanted};
            std::transform(made->wanted.begin(), made->wanted.end(), made->wanted.begin(), lower);
            only = made;
        }
        // The one before stays in memory: a thread can be in the middle of reading it.
        g_rows[i]->only.store(only, std::memory_order_release);
        g_counts[i].on = on;
        return true;
    }
    return false;
}

void frame()
{
    if (!g_head)
        return;
    g_head->clock1 = __rdtsc();
    g_head->time1 = now_ms();
}
} // namespace recorder

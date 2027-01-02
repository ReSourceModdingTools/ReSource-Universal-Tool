// The running game's console for tools: every line the moment it is printed, and commands with the lines they caused.
// Works through files in platform/ReSourceLiveConsole of the game, so nothing listens on the network:
//   live.jsonl            every line of this start of the game, 1 JSON object per line
//   requests/<id>.json    what a tool asks for; this plugin deletes the file when it takes it
//   requests/<id>.answer  what came back; the tool deletes it
//   events.bin            what happened in the game, see recorder.hpp
//   frames.bin            when the main thread and the server began their last frame, so a tool sees a game that hangs
// The tool side is foundation/runtime_diagnostics/live_console.py.
#include "../console_filter/sdk.hpp"

#include "../console_filter/plugin.hpp"
#include "../console_filter/sink.hpp"
#include "fresh_file.hpp"
#include "recorder.hpp"
#include "../../foundation/plugin_mods.hpp"
#include "../../foundation/sdk_sources.hpp"
#include "engine/cmd.h"
#include "vscript/languages/squirrel_re/include/sqarray.h"
#include "vscript/languages/squirrel_re/include/sqtable.h"

#include "detours/include/detours.h"

#include <rapidjson/document.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace
{
namespace fs = std::filesystem;
using Buffer = rapidjson::StringBuffer;
using Writer = rapidjson::Writer<Buffer>;
using rapidjson::SizeType;

void put(Writer& out, const char* key, std::string_view value)
{
    out.Key(key);
    out.String(value.data(), static_cast<SizeType>(value.size()));
}
void put(Writer& out, const char* key, const char* value)
{
    put(out, key, std::string_view(value ? value : ""));
}
void put(Writer& out, const char* key, std::uint64_t value)
{
    out.Key(key);
    out.Uint64(value);
}

double now_ms()
{
    FILETIME time;
    GetSystemTimePreciseAsFileTime(&time);
    const std::uint64_t ticks = (std::uint64_t(time.dwHighDateTime) << 32) | time.dwLowDateTime;
    return static_cast<double>(ticks - 116444736000000000ull) / 10000.0;
}

// ---- Every line ----

fs::path g_folder, g_requests;
std::mutex g_line; // guards the file, the number and the lines of the running item
HANDLE g_live = INVALID_HANDLE_VALUE;
std::uint64_t g_number = 0;
std::atomic<sink::Function> g_next{nullptr};
sink::Function* g_slot = nullptr;

struct Capture
{
    std::vector<std::string> lines;
    DWORD thread = 0;        // the main thread, while it runs the item
    DWORD server_thread = 0; // the thread of the server frame, between the 2 marks of the item
};
Capture g_capture;

const char* source_name(int context)
{
    static const sdk_sources::Names names = sdk_sources::read(plugin::host().sdk);
    return names.of(context);
}

void on_message(int type, int level, int context, const char* logger, const char* format, va_list args,
                UINT exit_code, const char* uptime)
{
    va_list copy;
    va_copy(copy, args);
    const int size = std::vsnprintf(nullptr, 0, format, copy);
    va_end(copy);
    if (size >= 0)
    {
        std::string text(static_cast<std::size_t>(size) + 1, '\0');
        va_copy(copy, args);
        std::vsnprintf(text.data(), text.size(), format, copy);
        va_end(copy);
        text.pop_back();

        const std::scoped_lock lock(g_line);
        Buffer buffer;
        Writer out(buffer);
        out.StartObject();
        put(out, "n", ++g_number);
        out.Key("t");
        out.Double(now_ms());
        out.Key("k");
        out.Int(type);
        out.Key("l");
        out.Int(level);
        put(out, "s", source_name(context));
        put(out, "g", logger);
        put(out, "x", text);
        if (exit_code)
            put(out, "exit", std::uint64_t(exit_code));
        out.EndObject();
        const DWORD thread = GetCurrentThreadId();
        if (thread == g_capture.thread || thread == g_capture.server_thread)
            g_capture.lines.emplace_back(buffer.GetString(), buffer.GetSize());
        buffer.Put('\n');
        DWORD written = 0;
        // Straight to Windows, so the line is readable at once and stays when the game crashes.
        WriteFile(g_live, buffer.GetString(), static_cast<DWORD>(buffer.GetSize()), &written, nullptr);
    }
    g_next.load()(type, level, context, logger, format, args, exit_code, uptime);
}

// ---- Frames ----

// 1 row per part of the game that runs in frames. live_hang.py reads them. Times are milliseconds since 1970.
struct Beat
{
    char name[16];
    std::uint64_t thread, count;
    double last, longest;
};
struct Beats
{
    char magic[8];
    std::uint64_t pid, started, rows;
    Beat row[2];
};
static_assert(sizeof(Beat) == 48 && sizeof(Beats) == 32 + 2 * 48);
enum class Part
{
    main,
    server
};
Beats* g_beats = nullptr; // a view of the file, so writing it is writing memory, and it stays when the game crashes

// A game that hangs on request, which is how the notice of a hang is tested: the game ends an endless loop in script by
// itself. The thread of this part waits, or works without an end, for the given time.
struct Stand
{
    std::atomic<std::int64_t> milliseconds{0};
    std::atomic<bool> works{false};
};
Stand g_stand[2]; // by Part

void stand(Part part)
{
    Stand& wanted = g_stand[static_cast<std::size_t>(part)];
    if (!wanted.milliseconds.load(std::memory_order_relaxed))
        return;
    const std::int64_t time = wanted.milliseconds.exchange(0);
    const bool works = wanted.works;
    plugin::event("stands_on_request", {{"part", part == Part::main ? "main" : "server"}, {"milliseconds", time}, {"works", works}});
    const double end = now_ms() + static_cast<double>(time);
    while (now_ms() < end)
        if (!works)
            Sleep(static_cast<DWORD>((std::min)(end - now_ms() + 1, 100.0)));
}

void beat(Part part)
{
    if (!g_beats)
        return;
    Beat& row = g_beats->row[static_cast<std::size_t>(part)];
    const double now = now_ms();
    if (row.count && now - row.last > row.longest)
        row.longest = now - row.last;
    row.thread = GetCurrentThreadId(); // the server runs on a thread of the job system, which changes
    row.last = now;
    ++row.count;
    stand(part);
}

bool open_beats(std::uint64_t started)
{
    const HANDLE file = fresh_file(g_folder / L"frames.bin", GENERIC_READ | GENERIC_WRITE, FILE_ATTRIBUTE_NORMAL);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    if (const HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READWRITE, 0, sizeof(Beats), nullptr))
    {
        g_beats = static_cast<Beats*>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, sizeof(Beats)));
        CloseHandle(mapping);
    }
    CloseHandle(file);
    if (!g_beats)
        return false;
    *g_beats = {{'R', 'L', 'C', 'B', 'E', 'A', 'T', '1'}, GetCurrentProcessId(), started, 2, {{"main"}, {"server"}}};
    return true;
}

// ---- Requests ----

struct Request
{
    std::string id;
    rapidjson::Document json;
};
std::mutex g_queue_lock;
std::deque<std::unique_ptr<Request>> g_queue;
std::atomic<bool> g_waiting{false}; // so a frame without a request costs 1 read

std::string name_text(const fs::path& file)
{
    const std::u8string name = file.stem().u8string();
    return {name.begin(), name.end()};
}

// The tool renames a finished request into place and can still hold it at that moment. Opening it shared for deletion
// works then too, which std::ifstream does not do.
std::optional<std::string> read_shared(const fs::path& file)
{
    const HANDLE handle = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return std::nullopt;
    LARGE_INTEGER size{};
    DWORD got = 0;
    std::string text;
    bool good = GetFileSizeEx(handle, &size) != 0;
    if (good)
    {
        text.resize(static_cast<std::size_t>(size.QuadPart));
        good = ReadFile(handle, text.data(), static_cast<DWORD>(text.size()), &got, nullptr) && got == text.size();
    }
    CloseHandle(handle);
    return good ? std::optional(std::move(text)) : std::nullopt;
}

// False when a request is there that another program still holds.
bool collect()
{
    std::error_code error;
    std::vector<fs::path> files;
    for (const auto& entry : fs::directory_iterator(g_requests, error))
        if (entry.path().extension() == L".json")
            files.push_back(entry.path());
    std::sort(files.begin(), files.end());
    for (const fs::path& file : files)
    {
        const std::optional<std::string> text = read_shared(file);
        // Deleted before it is queued, so no request runs twice. The requests after it wait, to keep their order.
        if (!text || !fs::remove(file, error))
        {
            if (fs::exists(file, error))
                return false;
            continue; // the tool gave up and took it back
        }
        auto request = std::make_unique<Request>();
        const std::u8string name = file.stem().u8string();
        request->id.assign(name.begin(), name.end());
        request->json.Parse(text->c_str(), text->size());
        const std::scoped_lock lock(g_queue_lock);
        g_queue.push_back(std::move(request));
        g_waiting = true;
    }
    return true;
}

void watch()
{
    const HANDLE change = FindFirstChangeNotificationW(g_requests.c_str(), FALSE, FILE_NOTIFY_CHANGE_FILE_NAME);
    if (change == INVALID_HANDLE_VALUE)
    {
        plugin::warn("The requests folder cannot be watched, Windows error %lu", GetLastError());
        return;
    }
    plugin::log("Ready for requests");
    for (;;)
    {
        // A held file gives no new notification when it is let go, so it is tried again soon.
        const DWORD result = WaitForSingleObject(change, collect() ? INFINITE : 5);
        if (result == WAIT_OBJECT_0 ? !FindNextChangeNotification(change) : result != WAIT_TIMEOUT)
            return;
    }
}

void answer(const std::string& id, const Buffer& text)
{
    const fs::path part = g_requests / fs::path(std::u8string(id.begin(), id.end())).concat(L".part");
    fs::path done = part;
    done.replace_extension(L".answer");
    {
        std::ofstream out(part, std::ios::binary);
        out.write(text.GetString(), static_cast<std::streamsize>(text.GetSize()));
    }
    std::error_code error;
    fs::rename(part, done, error);
    if (error)
        plugin::warn("An answer could not be written: %s", error.message().c_str());
}

// ---- Script ----

constexpr const char* kSides[] = {"server", "client", "ui"};
constexpr std::size_t kContexts = std::size(kSides);
std::atomic<CSquirrelVM*> g_vms[kContexts]{}; // the one of the server is made and destroyed on its own thread
ScriptFunctionBinding_t g_bindings[kContexts][2];
bool g_bound[kContexts]{};

struct Script
{
    std::string code;
    std::string value; // JSON
    std::string text;
    bool ran = false, ok = false;
    const void* other = nullptr; // the script machine the game ran it on, when that is none of the known ones
};
Script* g_script = nullptr; // while an item runs it

const char* type_name(SQObjectType type)
{
    switch (type)
    {
    case OT_NULL: return "null";
    case OT_INTEGER: return "int";
    case OT_FLOAT: return "float";
    case OT_BOOL: return "bool";
    case OT_STRING: return "string";
    case OT_TABLE: return "table";
    case OT_ARRAY: return "array";
    case OT_ASSET: return "asset";
    case OT_VECTOR: return "vector";
    case OT_ENTITY: return "entity";
    case OT_STRUCTINSTANCE: return "struct";
    case OT_CLOSURE:
    case OT_NATIVECLOSURE: return "function";
    default: return "other";
    }
}

void put_float(Writer& out, float value)
{
    if (std::isfinite(value))
        out.Double(value);
    else
        out.String(std::isnan(value) ? "nan" : value > 0 ? "inf" : "-inf");
}

// `open` holds the tables and arrays around the value, because a table can contain itself.
void put_value(Writer& out, const SQObject& value, std::vector<const void*>& open)
{
    const auto inside = [&](const void* what) { return std::find(open.begin(), open.end(), what) != open.end(); };
    switch (sq_type(value))
    {
    case OT_NULL: out.Null(); return;
    case OT_BOOL: out.Bool(_bool(value)); return;
    case OT_INTEGER: out.Int64(_integer(value)); return;
    case OT_FLOAT: put_float(out, _float(value)); return;
    case OT_STRING:
    case OT_ASSET: out.String(_stringval(value)); return;
    case OT_VECTOR:
        out.StartArray();
        put_float(out, _vector(value)->x);
        put_float(out, _vector(value)->y);
        put_float(out, _vector(value)->z);
        out.EndArray();
        return;
    case OT_ARRAY:
        if (inside(_array(value)))
            break;
        open.push_back(_array(value));
        out.StartArray();
        for (SQUnsignedInteger i = 0; i < _array(value)->_values.size(); ++i)
            put_value(out, _array(value)->_values[i], open);
        out.EndArray();
        open.pop_back();
        return;
    case OT_TABLE:
        if (inside(_table(value)))
            break;
        open.push_back(_table(value));
        out.StartObject();
        for (SQInteger i = 0; i < _table(value)->_numofnodes; ++i)
        {
            const auto& node = _table(value)->_nodes[i];
            if (sq_type(node.key) == OT_NULL)
                continue;
            if (sq_type(node.key) == OT_STRING)
                out.Key(_stringval(node.key));
            else
            {
                Buffer key;
                Writer key_out(key);
                put_value(key_out, node.key, open);
                out.Key(key.GetString());
            }
            put_value(out, node.val, open);
        }
        out.EndObject();
        open.pop_back();
        return;
    default: break;
    }
    out.String((std::string("<") + type_name(sq_type(value)) + ">").c_str());
}

// Called by the SDK's own script commands, which wait for the server and check that the VM is there.
SQRESULT run_script(HSQUIRRELVM vm)
{
    if (g_script && !g_script->ran)
        for (const auto& one : g_vms)
            if (CSquirrelVM* const known = one; known && known->GetVM() == vm)
            {
                g_script->ran = true;
                g_script->ok = g_pSquirrelVMBridge->Run(known, g_script->code.c_str());
                return SQ_OK;
            }
    if (g_script && !g_script->ran)
        g_script->other = vm;
    return SQ_OK;
}

SQRESULT take_result(HSQUIRRELVM vm)
{
    if (!g_script)
        return SQ_OK;
    SQObject value{};
    const SQChar* text = nullptr;
    if (SQ_FAILED(g_pSquirrelVMBridge->StackGetObject(vm, 2, &value)))
        return SQ_OK;
    Buffer buffer;
    Writer out(buffer);
    std::vector<const void*> open;
    out.StartObject();
    put(out, "type", type_name(sq_type(value)));
    out.Key("value");
    put_value(out, value, open);
    out.EndObject();
    g_script->value.assign(buffer.GetString(), buffer.GetSize());
    if (SQ_SUCCEEDED(g_pSquirrelVMBridge->StackGetString(vm, 3, &text)) && text)
        g_script->text = text;
    return SQ_OK;
}

template <std::size_t Context> void add_functions(CSquirrelVM* vm)
{
    const CSquirrelVM* const before = g_vms[Context].exchange(vm);
    plugin::event("script_started", {{"side", kSides[Context]}, {"vm", plugin_output::place(vm)}, {"replaces", before ? plugin_output::place(before) : "none"}});
    auto& [run, result] = g_bindings[Context];
    if (!g_bound[Context])
    {
        run.Init("LiveConsole_Run", "LiveConsole_Run", "Runs the code a tool sent", "void", "", false, run_script);
        result.Init("LiveConsole_Result", "LiveConsole_Result", "Gives a value back to the tool", "void",
                    "var value, string text", false, take_result);
        g_bound[Context] = true;
    }
    if (SQ_FAILED(g_pSquirrelVMBridge->RegisterFunction(vm, &run, true)) ||
        SQ_FAILED(g_pSquirrelVMBridge->RegisterFunction(vm, &result, true)))
        plugin::warn("Script code cannot be run: its functions could not be added");
}

// ---- Items, on the main thread ----

using AddText = decltype(Cbuf_AddText);
using Execute = decltype(Cbuf_Execute);
using Dispatch = decltype(v_Cmd_Dispatch);
AddText g_add_text = nullptr;
Execute g_execute = nullptr;
Dispatch g_dispatch = nullptr;
// The server frame can run as a job beside the main thread. Cmd_ExecuteCommand waits for that job before a command with
// FCVAR_SERVER_FRAME_THREAD; what goes to Cmd_Dispatch directly has to do the same, or 2 threads run 1 script machine.
using WaitForJob = void (*)(std::uint32_t, std::uint64_t, std::uint64_t); // the job and which others to help with meanwhile
WaitForJob g_wait_for_job = nullptr;
std::uint32_t* g_server_job = nullptr; // 0 when there is none
void wait_for_server_frame()
{
    if (const std::uint32_t job = *g_server_job)
    {
        g_wait_for_job(job, 0, ~std::uint64_t{0});
        *g_server_job = 0;
    }
}
using Shutdown = void (*)(CSquirrelVM*);
Shutdown g_shutdown = nullptr;

struct Running
{
    std::unique_ptr<Request> request;
    Buffer buffer;
    Writer out{buffer};
    SizeType item = 0;
    bool started = false; // the item waits for the server
    double began = 0;
    std::string line, before; // before: the value of the replicated variable this line sets
    bool sets = false;
    ConCommandBase* base = nullptr;
};
std::unique_ptr<Running> g_running;

enum class Mark
{
    none,
    begun,
    done
};
std::atomic<Mark> g_mark{Mark::none};
std::uint64_t g_mark_number = 0;

// Both marks go into the same line of commands as the command between them, so they say when the server runs it.
void on_mark(const CCommand& args)
{
    const std::uint64_t number = args.ArgC() > 1 ? std::strtoull(args.Arg(1), nullptr, 10) : 0;
    const std::scoped_lock lock(g_line);
    if (number != g_mark_number)
        return;
    const bool begins = g_mark == Mark::none;
    g_capture.server_thread = begins ? GetCurrentThreadId() : 0;
    g_mark = begins ? Mark::begun : Mark::done;
}
ConCommand g_mark_command("live_console_mark", on_mark,
                          "Used by ResourceLiveConsole to tell which lines a server command printed",
                          FCVAR_GAMEDLL | FCVAR_RELEASE);

const char* text_of(const rapidjson::Value& item, const char* key)
{
    return item.HasMember(key) && item[key].IsString() ? item[key].GetString() : "";
}

void describe(Writer& out, ConCommandBase* base, bool with_help = true)
{
    put(out, "name", base->GetName());
    put(out, "kind", base->IsCommand() ? "command" : "convar");
    out.Key("flags");
    out.Uint(static_cast<unsigned>(base->GetFlags()));
    if (with_help)
    {
        put(out, "help", base->GetHelpText());
        put(out, "usage", base->GetUsageText());
    }
    if (base->IsCommand())
        return;
    const auto* const variable = static_cast<const ConVar*>(base);
    const bool hidden = base->IsFlagSet(FCVAR_PROTECTED);
    put(out, "value", hidden ? "" : variable->GetString());
    if (hidden)
    {
        out.Key("protected");
        out.Bool(true);
    }
    put(out, "default", variable->GetDefault());
    float limit;
    if (variable->GetMin(limit))
    {
        out.Key("min");
        put_float(out, limit);
    }
    if (variable->GetMax(limit))
    {
        out.Key("max");
        put_float(out, limit);
    }
}

void capture_main(bool on)
{
    const std::scoped_lock lock(g_line);
    g_capture.thread = on ? GetCurrentThreadId() : 0;
}

void start_item(Running& run)
{
    const std::scoped_lock lock(g_line);
    g_capture = {};
    g_mark = Mark::none;
    ++g_mark_number;
    run.began = now_ms();
    run.out.StartObject();
    put(run.out, "from", g_number + 1);
    run.out.Key("at");
    run.out.Double(run.began);
}

void end_item(Running& run)
{
    std::vector<std::string> lines;
    std::uint64_t last;
    {
        const std::scoped_lock lock(g_line);
        lines = std::move(g_capture.lines);
        g_capture = {};
        last = g_number;
    }
    put(run.out, "to", last);
    run.out.Key("ms");
    run.out.Double(now_ms() - run.began);
    run.out.Key("lines");
    run.out.StartArray();
    for (const std::string& line : lines)
        run.out.RawValue(line.c_str(), line.size(), rapidjson::kObjectType);
    run.out.EndArray();
    run.out.EndObject();
    run.started = false;
    ++run.item;
}

void begin_command(Running& run, const char* line)
{
    run.line = line;
    CCommand words;
    const bool fits = run.line.size() <= static_cast<std::size_t>(CCommand::MaxCommandLength()) &&
                      words.Tokenize(line, cmd_source_t::kCommandSrcCode) && words.ArgC() > 0;
    run.base = fits ? g_pCVar->FindCommandBase(words.Arg(0)) : nullptr;
    if (!fits)
    {
        run.out.Key("tooLong");
        run.out.Int(CCommand::MaxCommandLength());
        end_item(run);
        return;
    }
    run.out.Key("known");
    run.out.Bool(run.base != nullptr);
    if (run.base)
    {
        run.out.Key("about");
        run.out.StartObject();
        describe(run.out, run.base);
        run.out.EndObject();
    }
    run.sets = run.base && !run.base->IsCommand() && run.base->IsFlagSet(FCVAR_REPLICATED) && words.ArgC() > 1;
    if (run.sets)
        run.before = static_cast<const ConVar*>(run.base)->GetString();
    const ConVar* const cheats = g_pCVar->FindVar("sv_cheats");
    run.out.Key("cheats");
    run.out.Bool(cheats && cheats->GetBool());
    // What waits already runs first, so its lines do not count for this command.
    g_execute();
    const std::string mark = "live_console_mark " + std::to_string(g_mark_number) + "\n";
    const auto add = [](const std::string& text) {
        g_add_text(Cbuf_GetCurrentPlayer(), text.c_str(), cmd_source_t::kCommandSrcCode);
    };
    capture_main(true);
    add(mark);
    add(run.line + "\n");
    add(mark);
    g_execute();
    capture_main(false);
    run.started = true;
}

// The server runs its commands in its own frame. A command of the client is over at once.
bool command_over(Running& run, double limit)
{
    const bool on_server = run.base && run.base->IsFlagSet(FCVAR_GAMEDLL);
    if (g_mark != Mark::done && on_server && now_ms() - run.began < limit)
        return false;
    // The server sets a replicated variable in its own frame as well.
    if (run.sets && g_mark != Mark::done && now_ms() - run.began < limit &&
        run.before == static_cast<const ConVar*>(run.base)->GetString())
        return false;
    if (on_server)
    {
        run.out.Key("serverRan");
        run.out.Bool(g_mark == Mark::done);
    }
    if (run.base && !run.base->IsCommand())
        put(run.out, "after", static_cast<const ConVar*>(run.base)->GetString());
    return true;
}

void script_item(Running& run, const rapidjson::Value& item)
{
    const std::string side = text_of(item, "side");
    const std::string name = side == "server" ? "script" : "script_" + side;
    ConCommandBase* const base = g_pCVar->FindCommandBase(name.c_str());
    run.out.Key("known");
    run.out.Bool(base != nullptr);
    if (!base)
        return;
    Script script;
    // The SDK keeps its own pointer to a script VM that the game has destroyed and would run the code in freed memory.
    const std::size_t context = std::find(std::begin(kSides), std::end(kSides), side) - std::begin(kSides);
    const auto refused = [&](const char* reason, const void* vm) {
        put(run.out, "refused", reason);
        plugin::warn("The %s script did not run the code of a tool: %s. Known script machine %s, met %s", side.c_str(), reason,
                     context < kContexts && g_vms[context] ? plugin_output::place(g_vms[context]).c_str() : "none",
                     vm ? plugin_output::place(vm).c_str() : "none");
    };
    if (context == kContexts || !g_vms[context])
    {
        refused("no machine", nullptr);
        run.out.Key("ran");
        run.out.Bool(false);
        run.out.Key("ok");
        run.out.Bool(false);
        return;
    }
    script.code = text_of(item, "code");
    CCommand command;
    command.Tokenize((name + " LiveConsole_Run()").c_str(), cmd_source_t::kCommandSrcCode);
    g_script = &script;
    capture_main(true);
    if (base->IsFlagSet(FCVAR_SERVER_FRAME_THREAD))
        wait_for_server_frame();
    g_dispatch(ECommandTarget_t::CBUF_SERVER, base, &command, false);
    capture_main(false);
    g_script = nullptr;
    if (!script.ran)
        refused(script.other ? "other machine" : "not reached", script.other);
    run.out.Key("ran");
    run.out.Bool(script.ran);
    run.out.Key("ok");
    run.out.Bool(script.ok);
    if (!script.value.empty())
    {
        run.out.Key("result");
        run.out.RawValue(script.value.c_str(), script.value.size(), rapidjson::kObjectType);
        put(run.out, "text", script.text);
    }
}

// Which sides have their scripts now. A side whose scripts do not compile has none.
void sides_item(Running& run)
{
    run.out.Key("sides");
    run.out.StartObject();
    for (std::size_t context = 0; context < kContexts; ++context)
    {
        run.out.Key(kSides[context]);
        run.out.Bool(g_vms[context].load() != nullptr);
    }
    run.out.EndObject();
}

// What is written down of the game, and switching it on and off.
void stand_item(Running& run, const rapidjson::Value& item)
{
    const std::string name = text_of(item, "part");
    const Part part = name == "server" ? Part::server : Part::main;
    const bool good = item.HasMember("milliseconds") && item["milliseconds"].IsInt64() && item["milliseconds"].GetInt64() > 0;
    // Its frames have to come through here, or nothing would ever stand.
    const bool known = good && g_beats && g_beats->row[static_cast<std::size_t>(part)].count && (name == "server" || name == "main");
    run.out.Key("known");
    run.out.Bool(known);
    if (!known)
        return;
    Stand& wanted = g_stand[static_cast<std::size_t>(part)];
    wanted.works = item.HasMember("works") && item["works"].IsTrue();
    wanted.milliseconds = item["milliseconds"].GetInt64(); // from the next frame on, so this answer still comes
}

void events_item(Running& run, const rapidjson::Value& item)
{
    if (item.HasMember("source"))
    {
        run.out.Key("known");
        run.out.Bool(recorder::set(text_of(item, "source"), item.HasMember("on") && item["on"].IsTrue(),
                                   text_of(item, "field"), text_of(item, "wanted")));
    }
    run.out.Key("sources");
    run.out.StartArray();
    for (const recorder::Source& one : recorder::sources())
    {
        run.out.StartObject();
        put(run.out, "name", one.name);
        put(run.out, "problem", one.problem);
        run.out.EndObject();
    }
    run.out.EndArray();
}

// The side of a script machine.
int side_of(const void* vm)
{
    const CSquirrelVM* const script = vm ? static_cast<const SQVM*>(vm)->_sharedstate->_scriptvm : nullptr;
    for (std::size_t context = 0; context < kContexts; ++context)
        if (script && g_vms[context] == script)
            return static_cast<int>(context);
    return -1;
}

void convar_item(Running& run, const rapidjson::Value& item)
{
    ConCommandBase* const base = g_pCVar->FindCommandBase(text_of(item, "name"));
    run.out.Key("known");
    run.out.Bool(base != nullptr);
    if (!base)
        return;
    run.out.Key("about");
    run.out.StartObject();
    describe(run.out, base);
    run.out.EndObject();
    if (base->IsCommand() || !item.HasMember("set") || !item["set"].IsString())
        return;
    capture_main(true);
    static_cast<ConVar*>(base)->SetValue(item["set"].GetString());
    capture_main(false);
    put(run.out, "after", static_cast<const ConVar*>(base)->GetString());
}

void list_item(Running& run)
{
    run.out.Key("commands");
    run.out.StartArray();
    ICvar::Iterator at(g_pCVar);
    for (at.SetFirst(); at.IsValid(); at.Next())
    {
        run.out.StartObject();
        describe(run.out, at.Get());
        run.out.EndObject();
    }
    run.out.EndArray();
}

void work()
{
    if (!g_running)
    {
        if (!g_waiting)
            return;
        const std::scoped_lock lock(g_queue_lock);
        g_running = std::make_unique<Running>();
        g_running->request = std::move(g_queue.front());
        g_queue.pop_front();
        g_waiting = !g_queue.empty();
        g_running->out.StartObject();
        g_running->out.Key("items");
        g_running->out.StartArray();
    }
    Running& run = *g_running;
    const rapidjson::Document& json = run.request->json;
    const bool good = !json.HasParseError() && json.IsObject() && json.HasMember("items") && json["items"].IsArray();
    const double limit =
        good && json.HasMember("serverWaitMs") && json["serverWaitMs"].IsNumber() ? json["serverWaitMs"].GetDouble() : 0;
    while (good && run.item < json["items"].Size())
    {
        const rapidjson::Value& item = json["items"][run.item];
        const std::string what = item.IsObject() ? text_of(item, "do") : "";
        if (!run.started)
        {
            start_item(run);
            if (what == "command")
            {
                begin_command(run, text_of(item, "text"));
                if (!run.started)
                    continue;
            }
        }
        if (run.started)
        {
            if (!command_over(run, limit))
                return; // the server's next frame
        }
        else if (what == "script")
            script_item(run, item);
        else if (what == "convar")
            convar_item(run, item);
        else if (what == "list")
            list_item(run);
        else if (what == "sides")
            sides_item(run);
        else if (what == "events")
            events_item(run, item);
        else if (what == "stand")
            stand_item(run, item);
        else
        {
            run.out.Key("unknownItem");
            run.out.Bool(true);
        }
        end_item(run);
    }
    run.out.EndArray();
    if (!good)
        put(run.out, "error", "The request is not a JSON object with items");
    run.out.EndObject();
    answer(run.request->id, run.buffer);
    g_running.reset();
}

// The game destroys a script VM: when a level ends, when UI script starts again and after a compile error.
void on_shutdown(CSquirrelVM* vm)
{
    for (std::size_t context = 0; context < kContexts; ++context)
        if (g_vms[context].load() == vm)
        {
            g_vms[context] = nullptr;
            plugin::event("script_ended", {{"side", kSides[context]}, {"vm", plugin_output::place(vm)}});
        }
    g_shutdown(vm);
}

// SV_Frame, on the main thread or on one of the job system.
using ServerFrame = void (*)(double, bool, bool);
ServerFrame g_server_frame = nullptr;
void on_server_frame(double time, bool first, bool final)
{
    beat(Part::server);
    g_server_frame(time, first, final);
}

// The engine calls this on its main thread every frame.
void on_execute()
{
    static bool inside = false;
    if (ThreadInMainThread())
    {
        beat(Part::main);
        recorder::frame();
    }
    if (!inside && plugin::active() && ThreadInMainThread() && (g_running || g_waiting))
    {
        inside = true;
        work();
        inside = false;
    }
    g_execute();
}

fs::path program_file()
{
    std::wstring file(32768, L'\0'); // the longest path Windows has
    file.resize(GetModuleFileNameW(plugin::host().game, file.data(), static_cast<DWORD>(file.size())));
    return file;
}

// Empty, or what is missing. The code is looked up in the program file: in memory the SDK or another plugin may already
// have put a jump over the start of any of these functions. Hooks go on top of such a jump.
std::string find_engine()
{
    const modfiles::Code code(program_file());
    std::string missing;
    const auto find = [&](const char* name, std::string_view pattern) -> std::uint8_t* {
        const auto place = code.find(pattern);
        if (place)
            return reinterpret_cast<std::uint8_t*>(plugin::host().game) + *place;
        missing += (missing.empty() ? "" : ", ") + std::string(name);
        return nullptr;
    };
    // The SDK's own patterns, engine/cmd.h.
    g_add_text = reinterpret_cast<decltype(g_add_text)>(
        find("Cbuf_AddText", "48 89 5C 24 ?? 48 89 74 24 ?? 57 48 83 EC 20 48 63 D9 41 8B F8 48 8D 0D ?? ?? ?? ?? "
                             "48 8B F2 FF 15 ?? ?? ?? ?? 48 8D 05 ?? ?? ?? ?? 41 B9 ?? ?? ?? ??"));
    g_execute = reinterpret_cast<decltype(g_execute)>(
        find("Cbuf_Execute", "48 89 5C 24 ?? 48 89 6C 24 ?? 48 89 74 24 ?? 57 48 83 EC 20 FF 15 ?? ?? ?? ??"));
    // A call: 1 byte, then how far its target is from the end of the instruction.
    if (std::uint8_t* const call = find("Cmd_Dispatch", "E8 ?? ?? ?? ?? 8B ?? 0C 49 FF C7"))
        g_dispatch = reinterpret_cast<decltype(g_dispatch)>(call + 5 + *reinterpret_cast<const std::int32_t*>(call + 1));
    // In Cmd_ExecuteCommand: mov ecx, [job]; test; je; xor edx, edx; lea r8, [rdx-1]; call wait; mov [job], esi; then the
    // arguments and the call of Cmd_Dispatch.
    if (std::uint8_t* const wait = find("JobSystem_WaitForJob", "8B 0D ?? ?? ?? ?? 85 C9 74 11 33 D2 4C 8D 42 FF E8 ?? ?? ?? ?? "
                                                                "89 35 ?? ?? ?? ?? 4C 8B C5 48 8B D7 41 8B CF E8"))
    {
        g_server_job = reinterpret_cast<std::uint32_t*>(wait + 6 + *reinterpret_cast<const std::int32_t*>(wait + 2));
        g_wait_for_job = reinterpret_cast<WaitForJob>(wait + 21 + *reinterpret_cast<const std::int32_t*>(wait + 17));
    }
    // CSquirrelVM::Shutdown and SV_Frame, which the SDK has no pattern for.
    g_shutdown = reinterpret_cast<Shutdown>(
        find("CSquirrelVM::Shutdown", "40 57 48 83 EC 20 48 8B F9 48 8B 49 08 48 85 C9 0F 84 ?? ?? ?? ?? 48 89 5C 24 30 "
                                      "48 89 6C 24 38 48 89 74 24 40 E8"));
    const std::string needed = missing;
    // Without this one only the frames of the server are not watched.
    g_server_frame = reinterpret_cast<ServerFrame>(
        find("SV_Frame", "48 89 6C 24 20 56 41 54 41 56 48 83 EC 70 48 63 0D ?? ?? ?? ?? 4C 8D 25"));
    return needed;
}

std::string g_no_events; // why

bool open_files()
{
    g_folder = program_file().parent_path() / L"platform" / L"ReSourceLiveConsole";
    g_requests = g_folder / L"requests";
    std::error_code error;
    fs::create_directories(g_requests, error);
    // Requests nobody answered before belong to an earlier start of the game.
    for (const auto& entry : fs::directory_iterator(g_requests, error))
        fs::remove(entry.path(), error);
    g_live = fresh_file(g_folder / L"live.jsonl", GENERIC_WRITE, FILE_ATTRIBUTE_NORMAL);
    if (g_live == INVALID_HANDLE_VALUE)
    {
        plugin::warn("The live log cannot be written, Windows error %lu", GetLastError());
        return false;
    }
    FILETIME created{}, unused{};
    GetProcessTimes(GetCurrentProcess(), &created, &unused, &unused, &unused);
    Buffer buffer;
    Writer out(buffer);
    out.StartObject();
    put(out, "format", "resource-live-console-v1");
    put(out, "pid", std::uint64_t(GetCurrentProcessId()));
    const std::uint64_t started = (std::uint64_t(created.dwHighDateTime) << 32) | created.dwLowDateTime;
    put(out, "started", started);
    out.Key("t");
    out.Double(now_ms());
    out.EndObject();
    buffer.Put('\n');
    if (!open_beats(started))
        plugin::warn("The frames are not written down, Windows error %lu", GetLastError());
    if (!recorder::open(g_folder, plugin::host().game, started, &side_of, g_no_events))
        plugin::warn("The events of the game are not written down: %s", g_no_events.c_str());
    for (const recorder::Source& one : recorder::sources())
        if (!one.problem.empty())
            plugin::warn("The events %s are not written down: %s", one.name.c_str(), one.problem.c_str());
    DWORD written = 0;
    return WriteFile(g_live, buffer.GetString(), static_cast<DWORD>(buffer.GetSize()), &written, nullptr) != 0;
}

bool hook(bool on)
{
    if (DetourTransactionBegin() != NO_ERROR)
        return false;
    DetourUpdateThread(GetCurrentThread());
    LONG error = NO_ERROR;
    const auto change = [&](auto& target, auto mine) {
        if (error == NO_ERROR)
            error = on ? DetourAttach(&reinterpret_cast<PVOID&>(target), reinterpret_cast<PVOID>(mine))
                       : DetourDetach(&reinterpret_cast<PVOID&>(target), reinterpret_cast<PVOID>(mine));
    };
    change(g_execute, &on_execute);
    change(g_shutdown, &on_shutdown);
    if (g_server_frame)
        change(g_server_frame, &on_server_frame);
    if (error == NO_ERROR)
        return DetourTransactionCommit() == NO_ERROR;
    DetourTransactionAbort();
    return false;
}
} // namespace

bool console_load()
{
    const auto given = [](const wchar_t* option) {
        const std::wstring line = std::wstring(L" ") + GetCommandLineW() + L" ";
        return line.find(std::wstring(L" ") + option + L" ") != std::wstring::npos;
    };
    if (!given(L"-dev") && !given(L"-devsdk"))
    {
        plugin::log("Off, because this is not a developer game. Start it with -dev or -devsdk");
        return true;
    }
    std::string reason;
    void* const* const functions = *reinterpret_cast<void* const* const*>(plugin::host().plugins);
    // CoreMsgV is the second function of VPluginSystem002, see plugin.hpp.
    g_slot = sink::find(plugin::host().sdk, functions[1], reason);
    if (!g_slot)
    {
        plugin::warn("Off: %s", reason.c_str());
        return false;
    }
    try
    {
        if (const std::string missing = find_engine(); !missing.empty())
        {
            plugin::warn("Off: not found in this game: %s", missing.c_str());
            return false;
        }
    }
    catch (const std::exception& error)
    {
        plugin::warn("Off: %s", error.what());
        return false;
    }
    // A line, a hook or the watching thread can be in this DLL at any time, so it stays in memory.
    plugin::keep_loaded();
    if (!open_files())
        return false;
    g_next = *g_slot;
    InterlockedExchangePointer(reinterpret_cast<void* volatile*>(g_slot), reinterpret_cast<void*>(&on_message));
    plugin::add_callback(plugin::Callback::server_script_functions, "ResourceLiveConsole_Server", &add_functions<0>);
    plugin::add_callback(plugin::Callback::client_script_functions, "ResourceLiveConsole_Client", &add_functions<1>);
    plugin::add_callback(plugin::Callback::ui_script_functions, "ResourceLiveConsole_UI", &add_functions<2>);
    if (!hook(true))
    {
        plugin::warn("Off: the console could not be hooked");
        return false;
    }
    if (!g_server_frame)
        plugin::warn("The frames of the server are not watched: SV_Frame was not found in this game");
    std::thread(watch).detach();
    return true;
}

void console_unload()
{
    if (!g_next.load())
        return;
    hook(false);
    // When another plugin stands in front now, taking this one out would cut that plugin off.
    InterlockedCompareExchangePointer(reinterpret_cast<void* volatile*>(g_slot),
                                      reinterpret_cast<void*>(g_next.load()), reinterpret_cast<void*>(&on_message));
}

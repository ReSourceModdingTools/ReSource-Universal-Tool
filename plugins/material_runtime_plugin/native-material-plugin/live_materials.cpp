#include "live_materials.h"

#include "../../../foundation/plugin_output.hpp"

#include <Windows.h>
#include <d3d11.h>
#include <detours.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

// A material of a package has no proxies: its functions for them are empty. A live material gets a copy of its function table
// in which those go to a companion, a material that the engine makes from the text. A package's material exists twice: the record
// that is loaded, and the slot that it is bound to, which is what models and panels point to and what gets the function table.
// A model with such a material takes the engine's path for single models, which asks for the proxies before it queues a draw, so
// each thing that is drawn has its own values. The path for many models at once never asks; the engine chooses by HasProxy when
// it loads the model.
namespace resource::materials::native
{
namespace
{
using Microsoft::WRL::ComPtr;

constexpr std::uintptr_t LoadRva = 0x3b49e0, UnloadRva = 0x3b4c30, BindRva = 0x3b4d40, UploadRva = 0x3b46a0;
constexpr std::uintptr_t ParseValueRva = 0x3dc470;
constexpr std::uintptr_t MaterialSystemRva = 0x235a6540, CreateMaterialRva = 0x3bf040;
constexpr std::uintptr_t KeyValuesSystemRva = 0x1f105c0, LoadKeyValuesRva = 0x4763c0;
constexpr std::uintptr_t FrameMemoryRva = 0xc1df350;
constexpr unsigned char FrameMemoryKind = 0xa7; // what the engine's own model callbacks ask for
constexpr std::size_t Guid = 0x10, Name = 0x18, Constants = 0x100, UploadBuffer = 0x108;
constexpr std::size_t ProxyCount = 0x30, Parameters = 0x38, ParameterBytes = 6, ParameterType = 4, KeyValuesBytes = 0x50;
// Places in the function table of a material.
constexpr std::size_t HasProxy = 0xf8, ProxyNeedsEntity = 0x100, CallProxy = 0x2f0, FindParameter = 0x318, GetFloat = 0x360,
                      GetVector = 0x378, GetMatrix = 0x390, TableBytes = 0x600;
constexpr int AnyType = 0xb, Quiet = 1;
constexpr std::uint32_t None = UINT32_MAX;
enum ParameterKind : unsigned char
{
    Integer = 0,
    Float = 1,
    Vector3 = 3,
    Vector4 = 4,
    Transform = 5, // 2 rows of 3; the engine gives it out as a matrix too
    Matrix = 6
};

struct Tail
{
    char magic[8];
    std::uint32_t values, text;
};
static_assert(sizeof(Tail) == 16);
constexpr char Magic[] = {'R', 'U', 'T', 'L', 'I', 'V', 'E', '1'};

struct Shader // what the engine's loader gets of a material
{
    const char *data;
    std::uint32_t size;
};

struct Sink
{
    std::string variable;
    std::size_t offset;
    std::string kind;
    std::uint32_t parameter = None;
    unsigned char type = 0;
};

struct Live
{
    std::string name, text;
    std::vector<char> rest;
    std::vector<Sink> sinks;
    // The engine's upload reads only the buffer of the material that it gets, so this stands in for one.
    std::array<char, UploadBuffer + sizeof(void *)> upload{};
    ComPtr<ID3D11Buffer> buffer;
    std::vector<void *> table;
    void *companion = nullptr;
    bool failed = false;
    std::uint64_t calls = 0;
    std::vector<float> last;
};

struct Loaded
{
    Live *live;
    void *constants;
};

struct Bound
{
    Live *live;
    void *constants, **table;
};

using Load = void (*)(char *material, const Shader *shader);
using Unload = void (*)(char *material);
using Bind = std::uintptr_t (*)(char *slot, char *fresh, char *old);
using ParseValue = std::size_t (*)(void *owner, char *parameter, void *value, const char *text, void *list);
Load engineLoad{};
Unload engineUnload{};
Bind engineBind{};
ParseValue engineParseValue{};
std::recursive_mutex lock;
std::unordered_map<std::uint64_t, std::unique_ptr<Live>> known; // for as long as the plugin: a draw in flight can use them
std::unordered_map<void *, Loaded> loaded; // by record
std::unordered_map<void *, Bound> bound;   // by slot
std::atomic_bool running{true}, started{false};
// One for each step from the package to the screen, so a break in the chain shows where it is.
plugin_output::Counter binds("live_material_binds"), proxyQuestions("live_material_proxy_questions"),
    proxyCalls("live_material_proxy_calls"), strangers("live_material_not_bound"), unready("live_material_without_companion"),
    withoutMemory("live_material_without_frame_memory"), uploads("live_material_uploads"),
    matrices("material_matrix_sizes_corrected");

char *Image()
{
    return reinterpret_cast<char *>(GetModuleHandleW(nullptr));
}

template <typename T> T &At(void *base, std::size_t offset)
{
    return *reinterpret_cast<T *>(static_cast<char *>(base) + offset);
}

template <typename Result, typename... Args> Result Call(void *object, std::size_t place, Args... args)
{
    return At<Result (*)(void *, Args...)>(At<void *>(object, 0), place)(object, args...);
}

template <typename Function> Function Engine(std::uintptr_t rva)
{
    return reinterpret_cast<Function>(Image() + rva);
}

bool Read(const Shader &shader, Live &live)
{
    if (!shader.data || shader.size < sizeof(Tail))
        return false;
    Tail tail;
    std::memcpy(&tail, shader.data + shader.size - sizeof(tail), sizeof(tail));
    if (std::memcmp(tail.magic, Magic, sizeof(Magic)) ||
        std::uint64_t(tail.values) + tail.text + sizeof(tail) > shader.size || !tail.values || tail.values % 16)
        return false;
    live.rest.assign(shader.data, shader.data + tail.values);
    const std::string text(shader.data + tail.values, tail.text);
    const auto split = text.find("\n\n");
    if (split == std::string::npos)
        return false;
    live.text = text.substr(split + 2);
    std::istringstream lines(text.substr(0, split + 1));
    for (Sink sink; lines >> sink.variable >> sink.offset >> sink.kind;)
    {
        const std::size_t count = sink.kind == "matrix" ? 8 : sink.kind == "vector" ? 3 : sink.kind == "float" ? 1 : 0;
        if (!count || sink.offset + count * sizeof(float) > live.rest.size())
            return false;
        live.sinks.push_back(sink);
    }
    return !live.sinks.empty();
}

// The engine's own way to make key values (0x3bf090): memory and the name come from its key value system.
void *MakeKeyValues(const std::string &name, const std::string &text)
{
    void *const system = Image() + KeyValuesSystemRva;
    auto *const values = Call<char *>(system, 0x8, std::size_t(KeyValuesBytes));
    if (!values)
        return nullptr;
    std::memset(values, 0, KeyValuesBytes);
    std::uint32_t exact = UINT32_MAX; // the name as it is written; the answer is the name without regard to case
    const auto symbol = Call<std::uint32_t>(system, 0x50, &exact, "Basic", true);
    At<std::uint32_t>(values, 0) = (exact & 0xffffff) | (symbol & 0xff) << 24;
    At<std::uint16_t>(values, 0x2a) = static_cast<std::uint16_t>(symbol >> 8);
    using LoadKeyValues = bool (*)(void *, const char *, const char *, void *, const char *, void *, void *, void *);
    return Engine<LoadKeyValues>(LoadKeyValuesRva)(values, name.c_str(), text.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr)
               ? values
               : nullptr;
}

bool Fail(Live &live, const std::string &reason)
{
    live.failed = true;
    plugin_output::event("live_material_failed", {{"material", live.name}}, reason);
    return false;
}

bool MakeCompanion(Live &live)
{
    if (live.companion || live.failed)
        return live.companion != nullptr;
    const auto name = "resource_live/" + live.name;
    void *const values = MakeKeyValues(name, live.text);
    if (!values)
        return Fail(live, "The engine cannot read its material text");
    using Create = void *(*)(void *, const char *, unsigned char, void *);
    void *const made = Engine<Create>(CreateMaterialRva)(Image() + MaterialSystemRva, name.c_str(), 0, values);
    if (!made)
        return Fail(live, "The engine did not make its material");
    const bool proxies = Call<bool>(made, HasProxy);
    std::string missing;
    for (auto &sink : live.sinks)
    {
        sink.parameter = Call<std::uint32_t>(made, FindParameter, sink.variable.c_str(), AnyType, Quiet);
        if (sink.parameter == None)
        {
            missing += " " + sink.variable;
            continue;
        }
        sink.type = At<unsigned char>(At<void *>(made, Parameters), sink.parameter * ParameterBytes + ParameterType);
        const bool number = sink.type == Integer || sink.type == Float;
        if (sink.kind == "matrix" ? sink.type != Matrix && sink.type != Transform
                                  : !number && !(sink.kind == "vector" && (sink.type == Vector3 || sink.type == Vector4)))
        {
            missing += " " + sink.variable + " (type " + std::to_string(sink.type) + ")";
            sink.parameter = None;
        }
    }
    if (!proxies)
        return Fail(live, "The engine knows none of its proxies");
    live.companion = made;
    plugin_output::event("live_material_ready", {{"material", live.name}, {"values", live.sinks.size()}, {"proxies", At<std::uint32_t>(made, ProxyCount)}},
                         missing.empty() ? std::string{} : "These values stay at rest:" + missing);
    return true;
}

void ReadValues(const Live &live, char *out)
{
    std::memcpy(out, live.rest.data(), live.rest.size());
    if (!running.load(std::memory_order_relaxed))
        return;
    for (const auto &sink : live.sinks)
    {
        if (sink.parameter == None)
            continue;
        const auto at = static_cast<short>(sink.parameter);
        float values[8]{};
        std::size_t count = 1;
        if (sink.kind == "matrix")
        {
            std::memcpy(values, Call<const float *>(live.companion, GetMatrix, at), sizeof(values));
            count = 8;
        }
        else if (sink.kind == "vector" && sink.type >= Vector3)
        {
            Call<void>(live.companion, GetVector, at, static_cast<float *>(values));
            count = 3;
        }
        else
        {
            count = sink.kind == "vector" ? 3 : 1;
            std::fill_n(values, count, Call<float>(live.companion, GetFloat, at));
        }
        std::memcpy(out + sink.offset, values, count * sizeof(float));
    }
}

Live *Find(void *material)
{
    const auto found = bound.find(material);
    return found == bound.end() ? nullptr : found->second.live;
}

bool LiveHasProxy(void *)
{
    proxyQuestions.hit();
    return true;
}

bool LiveNeedsEntity(void *material)
{
    std::lock_guard guard(lock);
    Live *const live = Find(material);
    return !live || !live->companion || Call<bool>(live->companion, ProxyNeedsEntity);
}

void LiveCallProxy(void *material, void *renderable)
{
    std::lock_guard guard(lock);
    Live *const live = Find(material);
    proxyCalls.hit();
    if (!live)
    {
        strangers.hit();
        return;
    }
    if (!MakeCompanion(*live))
    {
        unready.hit();
        return;
    }
    if (running.load(std::memory_order_relaxed))
        Call<void>(live->companion, CallProxy, renderable);
    using Allocate = char *(*)(std::uint32_t, unsigned char);
    char *const block = At<Allocate>(Image(), FrameMemoryRva)(static_cast<std::uint32_t>(live->rest.size()), FrameMemoryKind);
    if (!block)
    {
        withoutMemory.hit();
        return;
    }
    ReadValues(*live, block);
    using Upload = void (*)(void *, const void *, std::size_t);
    Engine<Upload>(UploadRva)(live->upload.data(), block, live->rest.size());
    live->last.resize(live->rest.size() / sizeof(float));
    std::memcpy(live->last.data(), block, live->rest.size());
    ++live->calls;
    uploads.hit();
}

Live *Prepare(char *material, const Shader &shader)
{
    auto fresh = std::make_unique<Live>();
    if (!Read(shader, *fresh))
        return nullptr;
    const char *const name = At<const char *>(material, Name);
    fresh->name = name && *name ? name : std::to_string(At<std::uint64_t>(material, Guid));
    auto &slot = known[At<std::uint64_t>(material, Guid)];
    if (slot && slot->text == fresh->text && slot->rest == fresh->rest)
        return slot.get();
    auto *const stock = At<ID3D11Buffer *>(material, Constants);
    ComPtr<ID3D11Device> device;
    if (!stock)
        return Fail(*fresh, "The engine gave it no constants"), nullptr;
    stock->GetDevice(&device);
    const D3D11_BUFFER_DESC shape{static_cast<UINT>(fresh->rest.size()), D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER,
                                  D3D11_CPU_ACCESS_WRITE};
    const D3D11_SUBRESOURCE_DATA data{fresh->rest.data()};
    if (FAILED(device->CreateBuffer(&shape, &data, &fresh->buffer)))
        return Fail(*fresh, "Direct3D made no buffer for its values"), nullptr;
    At<void *>(fresh->upload.data(), UploadBuffer) = fresh->buffer.Get();
    if (slot)
        slot.release(); // a changed package: a draw in flight can still use the old one
    slot = std::move(fresh);
    return slot.get();
}

void LiveLoad(char *material, const Shader *shader)
{
    engineLoad(material, shader);
    std::lock_guard guard(lock);
    try
    {
        loaded.erase(material);
        Live *const live = shader ? Prepare(material, *shader) : nullptr;
        if (!live)
            return;
        loaded[material] = {live, At<void *>(material, Constants)};
        At<void *>(material, Constants) = live->buffer.Get(); // the engine copies it into the slot
        plugin_output::detail("live material %s is loaded", live->name.c_str());
    }
    catch (const std::exception &error)
    {
        plugin_output::event("live_material_failed", {}, error.what());
    }
}

void GiveBack(void *slot, const Bound &entry)
{
    At<void *>(slot, Constants) = entry.constants;
    At<void *>(slot, 0) = entry.table;
}

void LiveUnload(char *material)
{
    {
        std::lock_guard guard(lock);
        if (const auto found = loaded.find(material); found != loaded.end())
        {
            At<void *>(material, Constants) = found->second.constants;
            loaded.erase(found);
        }
    }
    engineUnload(material);
}

// The engine gives a slot its function table and the contents of the record. Without a fresh record the slot is given up.
std::uintptr_t LiveBind(char *slot, char *fresh, char *old)
{
    {
        std::lock_guard guard(lock);
        if (const auto found = bound.find(slot); found != bound.end())
        {
            GiveBack(slot, found->second);
            bound.erase(found);
        }
    }
    const auto result = engineBind(slot, fresh, old);
    std::lock_guard guard(lock);
    try
    {
        const auto found = fresh ? loaded.find(fresh) : loaded.end();
        if (found == loaded.end())
            return result;
        Live *const live = found->second.live;
        auto **const table = At<void **>(slot, 0);
        if (live->table.empty())
        {
            // With the type information that stands before the functions.
            live->table.assign(table - 1, table + TableBytes / sizeof(void *));
            live->table[1 + HasProxy / sizeof(void *)] = reinterpret_cast<void *>(&LiveHasProxy);
            live->table[1 + ProxyNeedsEntity / sizeof(void *)] = reinterpret_cast<void *>(&LiveNeedsEntity);
            live->table[1 + CallProxy / sizeof(void *)] = reinterpret_cast<void *>(&LiveCallProxy);
        }
        bound[slot] = {live, found->second.constants, table};
        At<void *>(slot, 0) = live->table.data() + 1;
        binds.hit();
    }
    catch (const std::exception &error)
    {
        plugin_output::event("live_material_failed", {}, error.what());
    }
    return result;
}

// The engine reads the value of a material variable and answers with its size in bytes, which is the room that the variable
// gets. For a matrix written as numbers it answers 1, so a matrix that the shader doesn't declare itself got 1 byte, and the
// first proxy that set it wrote over the memory behind the material's values.
std::size_t LiveParseValue(void *owner, char *parameter, void *value, const char *text, void *list)
{
    const std::size_t size = engineParseValue(owner, parameter, value, text, list);
    const auto type = static_cast<unsigned char>(parameter[ParameterType]);
    if (size != 1 || (type != Transform && type != Matrix))
        return size;
    matrices.hit();
    return (type == Transform ? 6 : 16) * sizeof(float);
}

// Each live material that was drawn: how often, and the values that it got last.
std::string State()
{
    std::lock_guard guard(lock);
    std::ostringstream text;
    for (const auto &[slot, entry] : bound)
    {
        const Live &live = *entry.live;
        if (!live.calls)
            continue;
        text << (text.tellp() ? " | " : "") << live.name << " calls=" << live.calls;
        for (const auto &sink : live.sinks)
        {
            text << ' ' << sink.variable << '=';
            const std::size_t count = sink.kind == "matrix" ? 8 : sink.kind == "vector" ? 3 : 1;
            for (std::size_t i = 0; i < count; ++i)
                text << (i ? "," : "") << live.last[sink.offset / sizeof(float) + i];
        }
    }
    return text.str();
}

bool Attach(bool on)
{
    if (DetourTransactionBegin() != NO_ERROR)
        return false;
    DetourUpdateThread(GetCurrentThread());
    const auto change = [on](void **engine, void *own) { return on ? DetourAttach(engine, own) : DetourDetach(engine, own); };
    const bool set = change(reinterpret_cast<void **>(&engineLoad), reinterpret_cast<void *>(&LiveLoad)) == NO_ERROR &&
                     change(reinterpret_cast<void **>(&engineUnload), reinterpret_cast<void *>(&LiveUnload)) == NO_ERROR &&
                     change(reinterpret_cast<void **>(&engineBind), reinterpret_cast<void *>(&LiveBind)) == NO_ERROR &&
                     change(reinterpret_cast<void **>(&engineParseValue), reinterpret_cast<void *>(&LiveParseValue)) == NO_ERROR;
    if (!set)
    {
        DetourTransactionAbort();
        return false;
    }
    return DetourTransactionCommit() == NO_ERROR;
}
} // namespace

bool StartLiveMaterials() noexcept
try
{
    if (started.load())
        return true;
    const void *const load = Image() + LoadRva, *const unload = Image() + UnloadRva,
               *const bind = Image() + BindRva, *const parse = Image() + ParseValueRva;
    if (!plugin_output::matches("live_material_load", load, {0x48, 0x89, 0x6c, 0x24, 0x20, 0x57}, "hook") ||
        !plugin_output::matches("live_material_unload", unload, {0x48, 0x89, 0x5c, 0x24, 0x08, 0x57}, "hook") ||
        !plugin_output::matches("live_material_bind", bind, {0x40, 0x55, 0x53, 0x57, 0x41, 0x54, 0x41, 0x55, 0x48}, "hook") ||
        !plugin_output::matches("material_matrix_size", parse,
                                {0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7c, 0x24, 0x18, 0x4c, 0x89, 0x74, 0x24, 0x20}, "hook"))
        return false;
    engineLoad = Engine<Load>(LoadRva);
    engineUnload = Engine<Unload>(UnloadRva);
    engineBind = Engine<Bind>(BindRva);
    engineParseValue = Engine<ParseValue>(ParseValueRva);
    if (!Attach(true))
    {
        plugin_output::hook_failed("live_material_load", load, "Detours could not set it");
        return false;
    }
    started = true;
    plugin_output::hook_set("live_material_load", load);
    plugin_output::hook_set("live_material_unload", unload);
    plugin_output::hook_set("live_material_bind", bind);
    plugin_output::hook_set("material_matrix_size", parse);
    plugin_output::value("live_materials_loaded", [] {
        std::lock_guard guard(lock);
        return std::to_string(loaded.size());
    });
    plugin_output::value("live_materials_bound", [] {
        std::lock_guard guard(lock);
        return std::to_string(bound.size());
    });
    plugin_output::value("live_materials_on", [] { return std::string(running.load() ? "1" : "0"); });
    plugin_output::value("live_material_values", State);
    return true;
}
catch (...)
{
    return false;
}

void EnableLiveMaterials(bool on) noexcept
{
    running = on;
    plugin_output::event("live_materials", {{"on", on}});
}

void StopLiveMaterials() noexcept
{
    if (!started.exchange(false))
        return;
    Attach(false);
    std::lock_guard guard(lock);
    for (const auto &[slot, entry] : bound)
        GiveBack(slot, entry);
    for (const auto &[material, entry] : loaded)
        At<void *>(material, Constants) = entry.constants;
    bound.clear();
    loaded.clear();
    plugin_output::hook_removed("live_material_load");
    plugin_output::hook_removed("live_material_unload");
    plugin_output::hook_removed("live_material_bind");
    plugin_output::hook_removed("material_matrix_size");
}

}

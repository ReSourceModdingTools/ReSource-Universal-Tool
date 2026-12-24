// The game's Squirrel VMs as the script bridge uses them: the SDK's bridge interface for the plain stack work, and
// functions of the game, taken from the bindings, for what that interface lacks. No part of the plugin's behaviour
// is here. Not engine-free.
#pragma once

#include "../core/module.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "script_bridge_api.hpp"
#include "value_stack.hpp"

namespace npci
{
enum class VmKind : std::uint8_t
{
    server,
    client,
    ui
};
constexpr std::array<VmKind, 3> kVmKinds = {VmKind::server, VmKind::client, VmKind::ui};
const char* vm_name(VmKind kind);

// A Squirrel value as the game holds it.
struct SqObject
{
    std::uint32_t type = 0;
    std::uint32_t pad = 0;
    void* value = nullptr;
};
static_assert(sizeof(SqObject) == 16);

// What the game passes to and gets from a script function.
#pragma pack(push, 4)
struct ScriptVariant
{
    union
    {
        std::int32_t integer;
        float number;
        float vector[3];
        const char* text;
        void* object;
    };
    std::int16_t flags;
    std::int16_t type;
};
#pragma pack(pop)
static_assert(sizeof(ScriptVariant) == 16);

// How the game describes a native function to a VM.
struct NativeBinding
{
    const char* script_name = nullptr;
    const char* native_name = nullptr;
    const char* help = nullptr;
    const char* returns = nullptr;
    const char* parameters = nullptr;
    bool check_params = false;
    bool variadic = false;
    std::int32_t dev_level = 0;
    const char* code_hook = nullptr;
    std::int32_t code_hook_flags = 0;
    std::int32_t return_type = 0x21; // told by `returns`
    std::uint64_t parameter_types[4] = {}; // a vector the game fills from `parameters`
    void* function = nullptr;
};
static_assert(sizeof(NativeBinding) == 0x68);
static_assert(offsetof(NativeBinding, code_hook) == 0x30);
static_assert(offsetof(NativeBinding, function) == 0x60);

// VSquirrelVMBridge001 of the SDK. The order of the functions is the interface.
struct VmInterface
{
    virtual long RegisterFunction(void* vm, NativeBinding* binding, const bool use_type_compiler) = 0;
    virtual long RegisterConstant(void* vm, const char* name, const long value) = 0;
    virtual int ExecuteFunction(void* vm, void* function, const ScriptVariant* args, unsigned int count,
                                ScriptVariant* result, void* scope) = 0;
    virtual bool ExecuteCodeCallback(void* vm, const char* name) = 0;
    virtual bool Run(void* vm, const char* script) = 0;
    virtual long StackGetBool(void* v, const long at, unsigned long* out) = 0;
    virtual long StackGetInteger(void* v, const long at, long* out) = 0;
    virtual long StackGetFloat(void* v, const long at, float* out) = 0;
    virtual long StackGetVector(void* v, const long at, const float** out) = 0;
    virtual long StackGetThread(void* v, const long at, void** out) = 0;
    virtual long StackGetString(void* v, const long at, const char** out) = 0;
    virtual long StackGetObject(void* v, const long at, SqObject* out) = 0;
    virtual void StackPushBool(void* v, const unsigned long value) = 0;
    virtual void StackPushInteger(void* v, const long value) = 0;
    virtual void StackPushFloat(void* v, const float value) = 0;
    virtual void StackPushVector(void* v, const float* value) = 0;
    virtual void StackPushString(void* v, const char* text, const long length) = 0;
    virtual void StackPushObject(void* v, SqObject value) = 0;
    virtual void StackPushNull(void* v) = 0;
    virtual long StackGetTop(void* v) = 0;
    virtual void StackSetTop(void* v, const long top) = 0;
    virtual void RaiseError(void* v, const char* format, ...) = 0;
    virtual bool ThrowError(void* vm, void* v) = 0;

  protected:
    ~VmInterface() = default;
};

class GameVms
{
  public:
    // False when scripts cannot be served in this game build; `problem` says why.
    bool load(Host& host, std::string& problem);

    VmInterface& api() const;
    // A VM the game started. What the last VM of this kind held is gone.
    void started(VmKind kind, void* vm);
    // The VM, null when the game ended it.
    void* running(VmKind kind) const;
    // Which VM a script stack belongs to. False for a VM the plugin was not told about.
    bool kind_of(void* v, VmKind& out) const;
    void* root_stack(void* vm) const;
    bool can_publish() const;
    // Puts a native the VM already took into its root table under its own name. The game keeps natives in a table only
    // its compiler reads, so without this a script cannot ask whether one is there. Call it before scripts run.
    bool publish_native(void* vm, const std::string& name) const;
    // Entity numbers count as the game's network slots do.
    std::uint32_t number_mask() const;
    Handle entity_of(double number) const;

    bool can_call_server() const;
    // A handle to a function of the server's scripts, null when they have none. Stays valid as long as the VM.
    // Null when there is none, or when it is of another type: `other` is then that type, the script way.
    void* find_function(std::string_view name, std::string_view signature, std::string& other) const;
    ScriptStatus call(void* function, const std::vector<ScriptValue>& args, ScriptValue* result) const;
    // Calls a script function with 1 value. False when the script stopped with an error.
    bool call_back(VmKind kind, void* function, const Value& value, bool entity_numbers) const;
    // Keeps a script function so it outlives the native that got it. Null when the value is no function.
    void* keep_function(VmKind kind, void* v, int at) const;
    void release(VmKind kind, void* kept) const;

    StackType type_of(std::uint32_t tag) const;
    bool object_of(VmKind kind, Handle entity, SqObject& out) const;
    bool handle_of(VmKind kind, const SqObject& object, Handle& out) const;

    bool map_key(void* entity, const std::string& name, std::string& out) const;

    // Functions of the game on a script stack.
    void (*new_table)(void* v) = nullptr;
    void (*new_array)(void* v, int size) = nullptr;
    long (*array_append)(void* v, int at) = nullptr;
    long (*new_slot)(void* v, int at) = nullptr;
    long (*next)(void* v, int at) = nullptr;

  private:
    using InstanceFn = SqObject* (*)(void* entity);
    using TypeTextFn = const char* (*)(const void* type);
    using FindFn = void* (*)(void* vm, const char* name, const char* signature, void* scope);
    using KeepFn = void* (*)(void* vm, const SqObject* object);
    using FreeFn = void (*)(void* vm, ScriptVariant* variant);
    using RawGetFn = long (*)(void* v);
    using KeyFn = bool (*)(void* entity, const char* name, char* out, int size);

    void* server_entity(std::uint32_t index) const;

    Host* host_ = nullptr;
    VmInterface* api_ = nullptr;
    std::array<void*, 3> started_{};
    std::array<void* const*, 3> globals_{};
    std::map<std::uint32_t, StackType> tags_;
    std::uint32_t closure_tag_ = 0, function_tag_ = 0, native_closure_tag_ = 0, table_tag_ = 0;
    std::uint32_t root_at_ = 0, shared_at_ = 0, vm_at_ = 0, native_at_ = 0, handle_at_ = 0;
    std::uint32_t client_handle_at_ = 0, client_scriptable_at_ = 0;
    const unsigned char* entities_ = nullptr;
    const unsigned char* client_entities_ = nullptr;
    std::uint32_t entity_stride_ = 0, client_entity_stride_ = 0;
    std::uint32_t mask_ = 0;
    InstanceFn server_instance_ = nullptr, client_instance_ = nullptr;
    FindFn find_ = nullptr;
    TypeTextFn type_text_ = nullptr;
    std::uint32_t closure_function_at_ = 0; // a closure holds the function it was made of
    std::uint32_t function_type_at_ = 0;    // and only that one has the type
    KeepFn keep_ = nullptr;
    FreeFn free_ = nullptr;
    RawGetFn raw_get_ = nullptr;
    std::uint32_t root_table_at_ = 0, natives_at_ = 0;
    bool can_publish_ = false;
    bool has_keys_ = false;
    std::uint32_t key_slot_ = 0;
};

// 1 script stack with the operations value_stack.hpp asks for.
class GameStack
{
  public:
    GameStack(const GameVms& vms, VmKind kind, void* v);

    int top() const;
    void set_top(int top);
    StackType type(int at) const;
    bool boolean(int at) const;
    std::int32_t integer(int at) const;
    float number(int at) const;
    std::string text(int at) const;
    Vec3 vector(int at) const;
    bool entity(int at, Handle& out) const;
    const void* identity(int at) const;
    void push_null();
    void push_bool(bool value);
    void push_integer(std::int32_t value);
    void push_number(float value);
    void push_text(const std::string& value);
    void push_vector(const Vec3& value);
    void push_table();
    void push_list();
    void push_copy(int at);
    void push_entity(Handle entity);
    bool next();
    void slot();
    void append();

  private:
    SqObject object(int at) const;

    const GameVms& vms_;
    VmInterface& api_;
    VmKind kind_;
    void* v_;
};
} // namespace npci

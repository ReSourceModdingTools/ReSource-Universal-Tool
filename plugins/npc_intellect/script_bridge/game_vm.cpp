#include "game_vm.hpp"

#include "script_entries.hpp"

#include "../plugin.hpp"

#include <cmath>
#include <tuple>
#include <type_traits>
#include <utility>

namespace npci
{
namespace
{
constexpr char kInterface[] = "VSquirrelVMBridge001";

// The types of a ScriptVariant, and the flag for one that owns what it points to.
enum : std::int16_t
{
    kVoid = 0,
    kFloat = 1,
    kVector = 3,
    kInt = 5,
    kBool = 6,
    kText = 0x22,
    kObject = kVariantObject,
    kTextOrNull = 0x2a,
    kOwned = 1
};

ScriptVariant variant(std::int16_t type)
{
    ScriptVariant out{};
    out.type = type;
    return out;
}
} // namespace

const char* vm_name(VmKind kind)
{
    switch (kind)
    {
    case VmKind::server:
        return "server";
    case VmKind::client:
        return "client";
    case VmKind::ui:
        break;
    }
    return "ui";
}

bool GameVms::load(Host& host, std::string& problem)
{
    host_ = &host;
    const Build& build = host.build();
    const Image& image = host.image();
    const auto missing = [&problem](const std::string& what) {
        if (problem.empty())
            problem = "this game build has no " + what;
    };
    const auto place = [&](const char* name, std::uint64_t bytes) -> const unsigned char* {
        std::uint32_t rva = 0;
        if (build.global(name, rva) && rva + bytes <= image.size)
            return reinterpret_cast<const unsigned char*>(image.base + rva);
        return nullptr;
    };
    const auto field = [&](const char* name, std::uint32_t size, std::uint32_t& at) {
        const Field* const found = build.field(name);
        if (!found || found->size != size)
            return false;
        at = found->at;
        return true;
    };
    const auto function = [&](const char* site, auto& out) {
        out = reinterpret_cast<std::remove_reference_t<decltype(out)>>(host.callable(site));
        return out != nullptr;
    };

    api_ = static_cast<VmInterface*>(plugin::interface_of(kInterface));
    if (!api_)
        problem = std::string("the SDK has no ") + kInterface;

    const std::pair<const char*, StackType> kTypes[] = {
        {"script_type.null", StackType::none},     {"script_type.bool", StackType::boolean},
        {"script_type.int", StackType::integer},   {"script_type.float", StackType::number},
        {"script_type.string", StackType::text},   {"script_type.vector", StackType::vector},
        {"script_type.entity", StackType::entity}, {"script_type.array", StackType::list},
        {"script_type.table", StackType::table},
    };
    for (const auto& [name, type] : kTypes)
    {
        std::int64_t tag = 0;
        if (build.value(name, tag))
        {
            tags_[static_cast<std::uint32_t>(tag)] = type;
            if (type == StackType::table)
                table_tag_ = static_cast<std::uint32_t>(tag);
        }
        else
            missing(std::string("value ") + name);
    }
    std::int64_t closure = 0, native_closure = 0, of_function = 0, index_bits = 0;
    if (build.value("script_type.closure", closure) && build.value("script_type.native_closure", native_closure) &&
        build.value("script_type.function", of_function))
    {
        closure_tag_ = static_cast<std::uint32_t>(closure);
        native_closure_tag_ = static_cast<std::uint32_t>(native_closure);
        function_tag_ = static_cast<std::uint32_t>(of_function);
    }
    else
        missing("value script_type.closure, script_type.native_closure or script_type.function");
    if (build.value("handle.index_bits", index_bits) && index_bits > 0 && index_bits < 32)
        mask_ = (std::uint32_t{1} << index_bits) - 1;
    else
        missing("value handle.index_bits");

    const std::tuple<const char*, std::uint32_t, std::uint32_t*> kFields[] = {
        {"script_vm.squirrel", 8u, &root_at_},      {"squirrel_vm.shared_state", 8u, &shared_at_},
        {"shared_state.script_vm", 8u, &vm_at_},    {"script_instance.native", 8u, &native_at_},
        {"entity.handle", 4u, &handle_at_},
    };
    for (const auto& [name, size, at] : kFields)
        if (!field(name, size, *at))
            missing(std::string("field ") + name);
    if (!build.size("entity_entry", entity_stride_) || entity_stride_ == 0)
        missing("size entity_entry");
    entities_ = place("entity_list", (std::uint64_t{mask_} + 1) * entity_stride_);
    if (!entities_)
        missing("global entity_list");
    const char* const kVmGlobals[] = {"server_script_vm", "client_script_vm", "ui_script_vm"};
    for (const VmKind kind : kVmKinds)
    {
        const std::size_t at = static_cast<std::size_t>(kind);
        globals_[at] = reinterpret_cast<void* const*>(place(kVmGlobals[at], sizeof(void*)));
        if (!globals_[at])
            missing(std::string("global ") + kVmGlobals[at]);
    }

    if (!function("script_new_table", new_table))
        missing("usable site script_new_table");
    if (!function("script_new_array", new_array))
        missing("usable site script_new_array");
    if (!function("script_array_append", array_append))
        missing("usable site script_array_append");
    if (!function("script_new_slot", new_slot))
        missing("usable site script_new_slot");
    if (!function("script_next", next))
        missing("usable site script_next");
    if (!function("script_keep_object", keep_))
        missing("usable site script_keep_object");
    if (!function("script_variant_free", free_))
        missing("usable site script_variant_free");
    if (!function("entity_script_instance", server_instance_))
        missing("usable site entity_script_instance");
    if (!problem.empty())
        return false;

    // What follows switches off 1 ability each when it is missing.
    if (!function("script_find_function", find_) || !function("script_type_text", type_text_) ||
        !field("script_closure.function", sizeof(SqObject), closure_function_at_) ||
        !field("script_function.type", sizeof(void*), function_type_at_))
    {
        find_ = nullptr;
        plugin::warn("script_bridge: functions of the game's scripts cannot be called in this game build");
    }
    can_publish_ = field("squirrel_vm.root_table", sizeof(SqObject), root_table_at_) &&
                   field("shared_state.native_functions", sizeof(void*), natives_at_) &&
                   function("script_raw_get", raw_get_);
    if (!can_publish_)
        plugin::warn("script_bridge: scripts cannot test for the plugin's functions in this game build");
    const bool client = field("client_entity.handle", 4, client_handle_at_) &&
                        field("client_entity.scriptable", 1, client_scriptable_at_) &&
                        build.size("client_entity_entry", client_entity_stride_) && client_entity_stride_ > 0;
    if (client)
        client_entities_ = place("client_entity_list", (std::uint64_t{mask_} + 1) * client_entity_stride_);
    if (!client_entities_ || !function("client_entity_script_instance", client_instance_))
        plugin::warn("script_bridge: client scripts get null for every entity in this game build");
    std::int64_t slot = 0;
    KeyFn same_family = nullptr;
    // The function that stands next to the virtual one proves the entity class is the one the slot was read from.
    has_keys_ = build.value("vtable.get_key_value", slot) && slot >= 0 &&
                function("entity_key_value_as_string", same_family);
    key_slot_ = static_cast<std::uint32_t>(slot);
    if (!has_keys_)
        plugin::warn("script_bridge: key values of the map cannot be read in this game build");
    return true;
}

VmInterface& GameVms::api() const
{
    return *api_;
}

void GameVms::started(VmKind kind, void* vm)
{
    started_[static_cast<std::size_t>(kind)] = vm;
}

void* GameVms::running(VmKind kind) const
{
    const std::size_t at = static_cast<std::size_t>(kind);
    void* const vm = started_[at];
    return vm && globals_[at] && *globals_[at] == vm ? vm : nullptr;
}

bool GameVms::kind_of(void* v, VmKind& out) const
{
    const void* const shared = v ? read<void*>(v, shared_at_) : nullptr;
    void* const vm = shared ? read<void*>(shared, vm_at_) : nullptr;
    // Not `running`: natives may be called while the VM starts, before the game stored it.
    for (const VmKind kind : kVmKinds)
        if (vm && started_[static_cast<std::size_t>(kind)] == vm)
        {
            out = kind;
            return true;
        }
    return false;
}

void* GameVms::root_stack(void* vm) const
{
    return read<void*>(vm, root_at_);
}

bool GameVms::can_publish() const
{
    return can_publish_;
}

bool GameVms::publish_native(void* vm, const std::string& name) const
{
    void* const v = can_publish_ && vm ? root_stack(vm) : nullptr;
    void* const shared = v ? read<void*>(v, shared_at_) : nullptr;
    if (!shared)
        return false;
    const SqObject root = read<SqObject>(v, root_table_at_);
    SqObject natives;
    natives.type = table_tag_;
    natives.value = read<void*>(shared, natives_at_); // held as a plain pointer to the table
    if (root.type != table_tag_ || !root.value || !natives.value)
        return false;
    const long before = api_->StackGetTop(v);
    const long length = static_cast<long>(name.size());
    api_->StackPushObject(v, root);
    api_->StackPushString(v, name.c_str(), length);
    api_->StackPushObject(v, natives);
    api_->StackPushString(v, name.c_str(), length);
    // Swaps the name on top for the value, or takes it off when the table has none.
    SqObject native;
    if (raw_get_(v) >= 0)
        api_->StackGetObject(v, api_->StackGetTop(v), &native);
    const bool found = native.type == native_closure_tag_ && native.value;
    bool done = false;
    if (found)
    {
        // The table of natives still holds the function while it is off the stack.
        api_->StackSetTop(v, before + 2);
        api_->StackPushObject(v, native);
        done = new_slot(v, -3) >= 0;
    }
    api_->StackSetTop(v, before);
    return done;
}

std::uint32_t GameVms::number_mask() const
{
    return mask_;
}

void* GameVms::server_entity(std::uint32_t index) const
{
    return read<void*>(entities_, static_cast<std::size_t>(index) * entity_stride_);
}

Handle GameVms::entity_of(double number) const
{
    if (!(number >= 0) || number > static_cast<double>(mask_) || number != std::floor(number))
        return kNoHandle;
    const void* const entity = server_entity(static_cast<std::uint32_t>(number));
    return entity ? read<std::uint32_t>(entity, handle_at_) : kNoHandle;
}

StackType GameVms::type_of(std::uint32_t tag) const
{
    const auto known = tags_.find(tag);
    return known == tags_.end() ? StackType::other : known->second;
}

bool GameVms::object_of(VmKind kind, Handle entity, SqObject& out) const
{
    if (entity == kNoHandle)
        return false;
    const SqObject* object = nullptr;
    if (kind == VmKind::server)
    {
        void* const found = host_->entity(entity);
        object = found ? server_instance_(found) : nullptr;
    }
    else if (kind == VmKind::client && client_entities_ && client_instance_)
    {
        // The client's copy of an entity sits in the slot of the same number. Its own handle may count reuse
        // differently, so whether the entity is still the same one is asked of the server's list.
        void* const found =
            read<void*>(client_entities_, static_cast<std::size_t>(entity & mask_) * client_entity_stride_);
        if (found && entity_of(static_cast<double>(entity & mask_)) == entity &&
            read<std::uint8_t>(found, client_scriptable_at_) != 0)
            object = client_instance_(found);
    }
    if (!object || type_of(object->type) != StackType::entity)
        return false;
    out = *object;
    return true;
}

bool GameVms::handle_of(VmKind kind, const SqObject& object, Handle& out) const
{
    if (type_of(object.type) != StackType::entity || !object.value)
        return false;
    // Null once the entity was removed.
    const void* const native = read<void*>(object.value, native_at_);
    if (!native)
        return false;
    if (kind == VmKind::server)
        out = read<std::uint32_t>(native, handle_at_);
    else if (kind == VmKind::client && client_entities_)
        out = entity_of(static_cast<double>(read<std::uint32_t>(native, client_handle_at_) & mask_));
    else
        return false;
    return out != kNoHandle;
}

bool GameVms::can_call_server() const
{
    return find_ && running(VmKind::server);
}

void* GameVms::find_function(std::string_view name, std::string_view signature,
                             std::string& other) const
{
    other.clear();
    void* const vm = running(VmKind::server);
    // Without a type: the game ends itself when the type it is given is not the function's own.
    void* const found = find_ && vm ? find_(vm, std::string(name).c_str(), nullptr, nullptr) : nullptr;
    if (!found)
        return nullptr;
    const SqObject closure = read<SqObject>(found, 0);
    const SqObject function = closure.type == closure_tag_ && closure.value
                                  ? read<SqObject>(closure.value, closure_function_at_)
                                  : SqObject{};
    const void* const type =
        function.type == function_tag_ && function.value ? read<void*>(function.value, function_type_at_) : nullptr;
    const char* const text = type ? type_text_(type) : nullptr;
    if (text && same_signature(text, signature))
        return found;
    other = text ? text : "something that is no script function";
    return nullptr;
}

ScriptStatus GameVms::call(void* function, const std::vector<ScriptValue>& args, ScriptValue* result) const
{
    void* const vm = running(VmKind::server);
    if (!vm)
        return ScriptStatus::not_ready;
    if (!function)
        return ScriptStatus::no_function;
    std::vector<ScriptVariant> given;
    for (const ScriptValue& value : args)
    {
        ScriptVariant out = variant(kVoid);
        switch (value.type)
        {
        case ScriptType::none:
            break;
        case ScriptType::boolean:
            out = variant(kBool);
            out.integer = value.number != 0 ? 1 : 0;
            break;
        case ScriptType::integer:
            out = variant(kInt);
            out.integer = static_cast<std::int32_t>(value.number);
            break;
        case ScriptType::number:
            out = variant(kFloat);
            out.number = static_cast<float>(value.number);
            break;
        case ScriptType::text:
            out = variant(kText);
            out.text = value.text.c_str();
            break;
        case ScriptType::vector:
            out = variant(kVector);
            out.vector[0] = value.vector.x;
            out.vector[1] = value.vector.y;
            out.vector[2] = value.vector.z;
            break;
        case ScriptType::entity:
        {
            void* const entity = host_->entity(value.entity);
            SqObject* const object = entity ? server_instance_(entity) : nullptr;
            if (!object)
                return ScriptStatus::bad_argument;
            out = variant(kObject);
            out.object = object;
            break;
        }
        }
        given.push_back(out);
    }
    ScriptVariant answer = variant(kVoid);
    const unsigned int count = static_cast<unsigned int>(given.size());
    if (api_->ExecuteFunction(vm, function, given.data(), count, &answer, nullptr) < 0)
        return ScriptStatus::failed;
    if (result)
    {
        *result = ScriptValue{};
        if (answer.type == kFloat)
            *result = ScriptValue::of(static_cast<double>(answer.number));
        else if (answer.type == kInt)
            *result = ScriptValue::of(static_cast<int>(answer.integer));
        else if (answer.type == kBool)
            *result = ScriptValue::of((answer.integer & 0xff) != 0);
        else if ((answer.type == kText || answer.type == kTextOrNull) && answer.text)
            *result = ScriptValue::of(std::string_view(answer.text));
        else if (answer.type == kVector)
            *result = ScriptValue::of(Vec3{answer.vector[0], answer.vector[1], answer.vector[2]});
        else if (answer.type == kObject && answer.object)
        {
            Handle handle = kNoHandle;
            if (handle_of(VmKind::server, *static_cast<const SqObject*>(answer.object), handle))
                *result = ScriptValue::of_entity(handle);
        }
    }
    free_answer(free_, vm, answer);
    return ScriptStatus::done;
}

bool GameVms::call_back(VmKind kind, void* function, const Value& value, bool entity_numbers) const
{
    void* const vm = running(kind);
    void* const v = vm ? root_stack(vm) : nullptr;
    if (!v || !function)
        return false;
    // The value is built on the VM's own stack, taken off as an object and given back when the call is over.
    GameStack stack(*this, kind, v);
    const int before = stack.top();
    push_value(stack, value, entity_numbers, mask_);
    SqObject built;
    api_->StackGetObject(v, stack.top(), &built);
    ScriptVariant argument = variant(kObject);
    argument.object = keep_(vm, &built);
    argument.flags = kOwned;
    stack.set_top(before);
    if (!argument.object)
        return false;
    ScriptVariant answer = variant(kVoid);
    const bool good = api_->ExecuteFunction(vm, function, &argument, 1, &answer, nullptr) >= 0;
    if (good)
        free_answer(free_, vm, answer);
    free_(vm, &argument); // kept above, so its reference is ours to give back
    return good;
}

void* GameVms::keep_function(VmKind kind, void* v, int at) const
{
    SqObject object;
    api_->StackGetObject(v, at, &object);
    void* const vm = started_[static_cast<std::size_t>(kind)];
    if (!vm || (object.type != closure_tag_ && object.type != native_closure_tag_))
        return nullptr;
    return keep_(vm, &object);
}

void GameVms::release(VmKind kind, void* kept) const
{
    void* const vm = running(kind);
    if (!vm || !kept)
        return;
    ScriptVariant holder = variant(kObject);
    holder.object = kept;
    holder.flags = kOwned;
    free_(vm, &holder);
}

bool GameVms::map_key(void* entity, const std::string& name, std::string& out) const
{
    if (!has_keys_ || !entity)
        return false;
    char buffer[0x100] = {}; // the size the engine itself passes
    void* const* const functions = read<void* const*>(entity, 0);
    const auto get = reinterpret_cast<KeyFn>(functions[key_slot_ / sizeof(void*)]);
    if (!get(entity, name.c_str(), buffer, static_cast<int>(sizeof(buffer))))
        return false;
    buffer[sizeof(buffer) - 1] = '\0';
    out = buffer;
    return true;
}

GameStack::GameStack(const GameVms& vms, VmKind kind, void* v) : vms_(vms), api_(vms.api()), kind_(kind), v_(v)
{
}

SqObject GameStack::object(int at) const
{
    SqObject out;
    api_.StackGetObject(v_, at, &out);
    return out;
}

int GameStack::top() const
{
    return static_cast<int>(api_.StackGetTop(v_));
}

void GameStack::set_top(int top)
{
    api_.StackSetTop(v_, top);
}

StackType GameStack::type(int at) const
{
    return vms_.type_of(object(at).type);
}

bool GameStack::boolean(int at) const
{
    unsigned long out = 0;
    api_.StackGetBool(v_, at, &out);
    return out != 0;
}

std::int32_t GameStack::integer(int at) const
{
    long out = 0;
    api_.StackGetInteger(v_, at, &out);
    return out;
}

float GameStack::number(int at) const
{
    float out = 0;
    api_.StackGetFloat(v_, at, &out);
    return out;
}

std::string GameStack::text(int at) const
{
    const char* out = nullptr;
    api_.StackGetString(v_, at, &out);
    return out ? out : "";
}

Vec3 GameStack::vector(int at) const
{
    const float* out = nullptr;
    api_.StackGetVector(v_, at, &out);
    return out ? Vec3{out[0], out[1], out[2]} : Vec3{};
}

bool GameStack::entity(int at, Handle& out) const
{
    return vms_.handle_of(kind_, object(at), out);
}

const void* GameStack::identity(int at) const
{
    return object(at).value;
}

void GameStack::push_null()
{
    api_.StackPushNull(v_);
}

void GameStack::push_bool(bool value)
{
    api_.StackPushBool(v_, value ? 1 : 0);
}

void GameStack::push_integer(std::int32_t value)
{
    api_.StackPushInteger(v_, value);
}

void GameStack::push_number(float value)
{
    api_.StackPushFloat(v_, value);
}

void GameStack::push_text(const std::string& value)
{
    api_.StackPushString(v_, value.c_str(), static_cast<long>(value.size()));
}

void GameStack::push_vector(const Vec3& value)
{
    const float out[3] = {value.x, value.y, value.z};
    api_.StackPushVector(v_, out);
}

void GameStack::push_table()
{
    vms_.new_table(v_);
}

void GameStack::push_list()
{
    vms_.new_array(v_, 0);
}

void GameStack::push_copy(int at)
{
    api_.StackPushObject(v_, object(at));
}

void GameStack::push_entity(Handle entity)
{
    SqObject out;
    if (vms_.object_of(kind_, entity, out))
        api_.StackPushObject(v_, out);
    else
        api_.StackPushNull(v_);
}

bool GameStack::next()
{
    return vms_.next(v_, -2) >= 0;
}

void GameStack::slot()
{
    vms_.new_slot(v_, -3);
}

void GameStack::append()
{
    vms_.array_append(v_, -2);
}
} // namespace npci

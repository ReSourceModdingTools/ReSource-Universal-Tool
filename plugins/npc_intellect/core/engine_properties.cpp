// The core's own registry entries. Engine fields become properties from the "access" rows of bindings.json:
// 1 row gives a field a type and says how it may be set (plainly, through an engine function, or not at all and
// why). No field, type or setter is named in this file, so another row is another property with no new code.
#include "../plugin.hpp"
#include "module.hpp"

#include <fstream>

namespace npci
{
namespace
{
constexpr char kModule[] = "core";

using SetInt = void (*)(void*, std::int64_t);
using SetFloat = void (*)(void*, float);
using SetHandle = void (*)(void*, std::uint32_t);
using SetVector = void (*)(void*, const Vec3&);
using SetEntity = void (*)(void*, void*);

std::uint32_t invalid_handle(const Build& build)
{
    std::int64_t value = 0;
    return build.value("handle.invalid", value) ? static_cast<std::uint32_t>(value) : kNoHandle;
}

// The object a row is about: the NPC itself, or what 1 of its fields leads to (a pointer or a handle).
void* object_of(Host& host, void* npc, const Access& access)
{
    if (access.of.empty())
        return npc;
    const Field* const link = host.build().field(access.of);
    if (!link)
        return nullptr;
    if (link->size == sizeof(void*))
        return read<void*>(npc, link->at);
    if (link->size == sizeof(std::uint32_t))
        return host.entity(read<std::uint32_t>(npc, link->at));
    return nullptr;
}

bool read_field(Host& host, const void* object, const Field& field, const Access& access, Value& out,
                std::string& error)
{
    const std::string& type = access.type;
    if (type == "float" && field.size == 4)
        out = Value::num(read<float>(object, field.at));
    else if (type == "float" && field.size == 8)
        out = Value::num(read<double>(object, field.at));
    else if (type == "bool" && field.size == 1)
        out = Value::flag(read<std::uint8_t>(object, field.at) != 0);
    else if (type == "handle" && field.size == 4)
    {
        const std::uint32_t handle = read<std::uint32_t>(object, field.at);
        out = Value::ent(handle == invalid_handle(host.build()) ? kNoHandle : handle);
    }
    else if (type == "vector" && field.size == sizeof(Vec3))
        out = Value::vec(read<Vec3>(object, field.at));
    else if (type == "int" && field.size == 1)
        out = Value::num(read<std::uint8_t>(object, field.at));
    else if (type == "int" && field.size == 2)
        out = Value::num(read<std::int16_t>(object, field.at));
    else if (type == "int" && field.size == 4)
        out = Value::num(read<std::int32_t>(object, field.at));
    else if (type == "int" && field.size == 8)
        out = Value::num(static_cast<double>(read<std::int64_t>(object, field.at)));
    else
    {
        error = "the bindings give this field a type and width that do not fit";
        return false;
    }
    return true;
}

void write_field(Host& host, void* object, const Field& field, const Access& access, const Value& in)
{
    const std::string& type = access.type;
    if (type == "float" && field.size == 4)
        write(object, field.at, static_cast<float>(in.number));
    else if (type == "float")
        write(object, field.at, in.number);
    else if (type == "bool")
        write(object, field.at, static_cast<std::uint8_t>(in.boolean ? 1 : 0));
    else if (type == "handle")
        write(object, field.at, in.entity == kNoHandle ? invalid_handle(host.build()) : in.entity);
    else if (type == "vector")
        write(object, field.at, in.vector);
    else if (field.size == 1)
        write(object, field.at, static_cast<std::uint8_t>(in.number));
    else if (field.size == 2)
        write(object, field.at, static_cast<std::int16_t>(in.number));
    else if (field.size == 4)
        write(object, field.at, static_cast<std::int32_t>(in.number));
    else
        write(object, field.at, static_cast<std::int64_t>(in.number));
}

Value::Kind kind_of(const std::string& type)
{
    if (type == "float" || type == "int")
        return Value::Kind::number;
    if (type == "bool")
        return Value::Kind::boolean;
    if (type == "handle")
        return Value::Kind::entity;
    if (type == "vector")
        return Value::Kind::vector;
    return Value::Kind::none;
}

void add(Host& host, Property property)
{
    std::string error;
    if (!host.registry().add(kModule, std::move(property), error))
        plugin::warn("registry: %s", error.c_str());
}

void add(Host& host, RegistryEntry entry)
{
    std::string error;
    if (!host.registry().add(kModule, std::move(entry), error))
        plugin::warn("registry: %s", error.c_str());
}

void register_fields(Host& host)
{
    const Build& build = host.build();
    for (const auto& [name, access] : build.access)
    {
        const Field* const field = build.field(name);
        const Value::Kind kind = kind_of(access.type);
        if (!field || kind == Value::Kind::none)
        {
            plugin::warn("bindings: access %s has no field or an unknown type %s", name.c_str(), access.type.c_str());
            continue;
        }
        Property property;
        property.name = name;
        property.about = "engine field" + (access.of.empty() ? std::string() : " of the object at " + access.of);
        property.scope = Scope::soldier;
        property.kind = kind;
        // The rows live as long as the build table, which is as long as the plugin.
        const Access* const row = &access;
        const Field place = *field;
        property.get = [&host, row, place](std::uint64_t who, Value& out, std::string& error) {
            void* const npc = host.npc(static_cast<std::uint32_t>(who));
            void* const object = npc ? object_of(host, npc, *row) : nullptr;
            if (!object)
            {
                error = "no such NPC, or it has no such object";
                return false;
            }
            return read_field(host, object, place, *row, out, error);
        };
        void* const setter = access.site.empty() ? nullptr : host.callable(access.site.c_str());
        if (access.direct || setter)
        {
            property.set = [&host, row, place, setter](std::uint64_t who, const Value& in, std::string& error) {
                void* const npc = host.npc(static_cast<std::uint32_t>(who));
                void* const object = npc ? object_of(host, npc, *row) : nullptr;
                if (!object)
                {
                    error = "no such NPC, or it has no such object";
                    return false;
                }
                if (!setter)
                    write_field(host, object, place, *row, in);
                else if (row->call == "this_int")
                {
                    const std::int64_t whole = row->type == "bool" ? static_cast<std::int64_t>(in.boolean)
                                                                   : static_cast<std::int64_t>(in.number);
                    reinterpret_cast<SetInt>(setter)(object, whole);
                }
                else if (row->call == "this_float")
                    reinterpret_cast<SetFloat>(setter)(object, static_cast<float>(in.number));
                else if (row->call == "this_handle")
                    reinterpret_cast<SetHandle>(setter)(
                        object, in.entity == kNoHandle ? invalid_handle(host.build()) : in.entity);
                else if (row->call == "this_vector")
                    reinterpret_cast<SetVector>(setter)(object, in.vector);
                else if (row->call == "this_entity")
                {
                    // The engine function takes the entity itself, so the handle has to lead to one.
                    void* const entity = host.entity(in.entity);
                    if (!entity)
                    {
                        error = "the entity given does not exist";
                        return false;
                    }
                    reinterpret_cast<SetEntity>(setter)(object, entity);
                }
                else
                {
                    error = "the bindings name a call shape this plugin does not know: " + row->call;
                    return false;
                }
                return true;
            };
        }
        else if (!access.site.empty())
            property.read_only = "its engine setter " + access.site + " does not hold the expected bytes in this game";
        else
            property.read_only = access.read_only;
        add(host, std::move(property));
    }
}

Value snapshot_value(Host& host, const Snapshot& now)
{
    const Build& build = host.build();
    Value conditions = Value::array();
    for (std::size_t bit = 0; bit < build.conditions.size() && bit < sizeof(now.conditions) * 8; ++bit)
        if (now.conditions[bit / 32] >> (bit % 32) & 1u)
            conditions.add(Value::str(build.conditions[bit]));
    Value out = Value::object();
    out.set("state", Value::num(now.state))
        .set("schedule", Value::num(now.schedule))
        .set("schedule_name", Value::str(now.schedule >= 0 && static_cast<std::size_t>(now.schedule) <
                                                                  build.schedules.size()
                                             ? build.schedules[static_cast<std::size_t>(now.schedule)]
                                             : std::string()))
        .set("task_status", Value::num(now.task_status))
        .set("conditions", std::move(conditions))
        .set("has_enemy", Value::flag(now.has_enemy))
        .set("has_goal", Value::flag(now.has_goal))
        .set("traversing", Value::flag(now.traversing))
        .set("path_fail", Value::num(now.path_fail))
        .set("last_attack", Value::num(now.last_attack))
        .set("origin", Value::vec(Vec3{now.origin[0], now.origin[1], now.origin[2]}));
    return out;
}

Value names_value(const std::vector<std::string>& names)
{
    Value out = Value::array();
    for (const std::string& name : names)
        out.add(Value::str(name));
    return out;
}
} // namespace

void register_core_entries(Host& host)
{
    register_fields(host);

    Property time;
    time.name = "core.time";
    time.about = "game time in seconds";
    time.kind = Value::Kind::number;
    time.get = [&host](std::uint64_t, Value& out, std::string&) {
        out = Value::num(host.entities() ? host.time() : 0);
        return true;
    };
    time.read_only = "it is the engine's clock; every timer of the game hangs on it";
    add(host, std::move(time));

    Property seed;
    seed.name = "kernel.seed";
    seed.about = "seed of every random stream; the same seed and events replay the same choices";
    seed.kind = Value::Kind::number;
    seed.get = [&host](std::uint64_t, Value& out, std::string&) {
        out = Value::num(static_cast<double>(host.kernel().settings().seed));
        return true;
    };
    seed.set = [&host](std::uint64_t, const Value& in, std::string& error) {
        return host.set_setting("kernel.json", "/seed", in, error);
    };
    add(host, std::move(seed));

    Property allowance;
    allowance.name = "kernel.allowance";
    allowance.about = "seconds of queued work the plugin may do in this tick";
    allowance.kind = Value::Kind::number;
    allowance.get = [&host](std::uint64_t, Value& out, std::string&) {
        out = Value::num(host.kernel().allowance());
        return true;
    };
    allowance.read_only = "it is measured from the engine's think limit each tick; change its share with the "
                          "setting kernel.json /headroom_share";
    add(host, std::move(allowance));

    // The kernel's own readings. Each is measured, so none can be set; the settings of kernel.json steer them.
    struct Reading
    {
        const char* name;
        const char* about;
        double (*read)(const Kernel&);
    };
    static const Reading kReadings[] = {
        {"kernel.jobs", "jobs waiting for a step",
         [](const Kernel& kernel) { return static_cast<double>(kernel.jobs()); }},
        {"kernel.background", "background work waiting, running or not yet handed back",
         [](const Kernel& kernel) { return static_cast<double>(kernel.background()); }},
        {"kernel.tick", "seconds of game time between the last 2 ticks",
         [](const Kernel& kernel) { return kernel.tick(); }},
    };
    for (const Reading& reading : kReadings)
    {
        Property property;
        property.name = reading.name;
        property.about = reading.about;
        property.kind = Value::Kind::number;
        property.get = [&host, read = reading.read](std::uint64_t, Value& out, std::string&) {
            out = Value::num(read(host.kernel()));
            return true;
        };
        property.read_only = "it is counted or measured by the kernel each tick";
        add(host, std::move(property));
    }

    RegistryEntry cost;
    cost.name = "kernel.cost";
    cost.about = "smoothed real seconds 1 step of work of a layer takes; 0 before the layer ran";
    cost.params = {Param{"layer", Value::Kind::text, false, "layer name, such as squad or world"}};
    cost.result = Value::Kind::number;
    cost.call = [&host](const Value& args, Value& out, std::string&) {
        out = Value::num(host.kernel().cost(args.text_or("layer", "")));
        return true;
    };
    add(host, std::move(cost));

    RegistryEntry snapshot;
    snapshot.name = "core.snapshot";
    snapshot.about = "what the plugin reads of an NPC at a decision: state, schedule, conditions by name, path state";
    snapshot.params = {Param{"npc", Value::Kind::entity, false, "the NPC"}};
    snapshot.result = Value::Kind::table;
    snapshot.call = [&host](const Value& args, Value& out, std::string& error) {
        Snapshot now;
        void* const npc = host.npc(args.entity_or("npc", kNoHandle));
        if (!npc || !host.snapshot(npc, now))
        {
            error = "no such NPC, or decision events are off in this game";
            return false;
        }
        out = snapshot_value(host, now);
        return true;
    };
    add(host, std::move(snapshot));

    RegistryEntry conditions;
    conditions.name = "core.conditions";
    conditions.about = "the engine's condition names; the index is the bit number";
    conditions.result = Value::Kind::list;
    conditions.call = [&host](const Value&, Value& out, std::string&) {
        out = names_value(host.build().conditions);
        return true;
    };
    add(host, std::move(conditions));

    RegistryEntry schedules;
    schedules.name = "core.schedules";
    schedules.about = "the engine's schedule names; the index is the schedule id";
    schedules.result = Value::Kind::list;
    schedules.call = [&host](const Value&, Value& out, std::string&) {
        out = names_value(host.build().schedules);
        return true;
    };
    add(host, std::move(schedules));

    RegistryEntry reselect;
    reselect.name = "core.reselect";
    reselect.about = "drops the NPC's schedule the way the engine does, so it chooses again at its next decision";
    reselect.command = true;
    reselect.params = {Param{"npc", Value::Kind::entity, false, "the NPC"}};
    reselect.result = Value::Kind::boolean;
    reselect.call = [&host](const Value& args, Value& out, std::string& error) {
        void* const npc = host.npc(args.entity_or("npc", kNoHandle));
        if (!npc)
        {
            error = "no such NPC";
            return false;
        }
        // False is an answer, not an error: the engine would not interrupt the NPC now (a traverse, a script).
        out = Value::flag(host.drop_schedule(npc));
        return true;
    };
    add(host, std::move(reselect));

    RegistryEntry reference;
    reference.name = "core.write_reference";
    reference.about = "writes the list of everything script can reach to a Markdown file in the plugin's data folder";
    reference.command = true;
    reference.params = {Param{"file", Value::Kind::text, true, "file name, script-reference.md when left out"}};
    reference.result = Value::Kind::text;
    reference.call = [&host](const Value& args, Value& out, std::string& error) {
        // A file name only: the reference is written next to the plugin's data files and nowhere else.
        const std::string asked(args.text_or("file", "script-reference.md"));
        const std::filesystem::path name = std::filesystem::path(asked).filename();
        const std::filesystem::path path = host.game_folder() / "platform" / "npc_intellect" / name;
        std::ofstream file(plugin_output::own_file(path), std::ios::out | std::ios::trunc | std::ios::binary);
        if (!file || !(file << host.registry().markdown()))
        {
            error = "the file cannot be written: " + path.string();
            return false;
        }
        out = Value::str(path.string());
        return true;
    };
    add(host, std::move(reference));

    host.registry().describe_event(kModule, EventDoc{"npc.decision",
                                                     "an NPC gathered its conditions and is about to keep or replace "
                                                     "its schedule; built only while a listener watches the kind",
                                                     {Param{"state", Value::Kind::number, false, ""},
                                                      Param{"schedule", Value::Kind::number, false, "id; the text of "
                                                                                                    "the same name "
                                                                                                    "is its name"},
                                                      Param{"task_status", Value::Kind::number, false, ""}}});
    host.registry().describe_event(kModule, EventDoc{"npc.schedule",
                                                     "an NPC chose a schedule; built only while a listener watches "
                                                     "the kind",
                                                     {Param{"schedule", Value::Kind::number, false, "id, -1 for none"},
                                                      Param{"selector", Value::Kind::text, false, "the selector "
                                                                                                  "that chose it"}}});
    host.registry().describe_event(kModule, EventDoc{"npc.removed", "an NPC the plugin knew was destroyed", {}});
    host.registry().describe_event(kModule,
                                   EventDoc{"settings.changed",
                                            "script changed a value of a data file",
                                            {Param{"file", Value::Kind::text, false, ""},
                                             Param{"pointer", Value::Kind::text, false, "JSON pointer"}}});
}
} // namespace npci

// Tests of plugins/npc_intellect/script_bridge: values to a script VM and back, what each VM may do, callbacks, and
// the jobs given to functions of the game's own scripts. The VM itself is a stand-in.
#include "../plugins/npc_intellect/data/settings_json.hpp"
#include "../plugins/npc_intellect/kernel/kernel.hpp"
#include "../plugins/npc_intellect/kernel/registry.hpp"
#include "../plugins/npc_intellect/script_bridge/bridge_settings.hpp"
#include "../plugins/npc_intellect/script_bridge/dispatch_core.hpp"
#include "../plugins/npc_intellect/script_bridge/script_bridge_api.hpp"
#include "../plugins/npc_intellect/script_bridge/script_entries.hpp"
#include "../plugins/npc_intellect/script_bridge/script_variant.hpp"
#include "../plugins/npc_intellect/script_bridge/value_stack.hpp"
#include "npc_intellect_tests.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <filesystem>
#include <regex>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace npci;
using npci_tests::check;

namespace
{
constexpr Handle kSoldier = 0x10005; // entity number 5
constexpr Handle kGone = 0x20006;
constexpr std::uint32_t kNumberMask = 0xffff;

BridgeSettings shipped(Problems& problems)
{
    std::string text_in;
    read_file(npci_tests::profile_folder() / "script-bridge.json", text_in);
    BridgeSettings settings;
    read_bridge_settings(text_in, settings, problems);
    return settings;
}

// What value_stack.hpp needs of a Squirrel VM.
class FakeStack
{
  public:
    struct Cell;
    using Rows = std::vector<std::pair<Cell, Cell>>;
    struct Cell
    {
        StackType type = StackType::none;
        bool boolean = false;
        std::int32_t integer = 0;
        float number = 0;
        std::string text;
        Vec3 vector;
        Handle entity = kNoHandle;
        std::shared_ptr<Rows> rows;
    };

    int top() const
    {
        return static_cast<int>(cells_.size());
    }
    void set_top(int size)
    {
        cells_.resize(static_cast<std::size_t>(size));
    }
    StackType type(int at) const
    {
        return cell(at).type;
    }
    bool boolean(int at) const
    {
        return cell(at).boolean;
    }
    std::int32_t integer(int at) const
    {
        return cell(at).integer;
    }
    float number(int at) const
    {
        return cell(at).number;
    }
    std::string text(int at) const
    {
        return cell(at).text;
    }
    Vec3 vector(int at) const
    {
        return cell(at).vector;
    }
    bool entity(int at, Handle& out) const
    {
        out = cell(at).entity;
        return out != kGone;
    }
    const void* identity(int at) const
    {
        return cell(at).rows.get();
    }
    void push_null()
    {
        push(StackType::none);
    }
    void push_bool(bool value)
    {
        push(StackType::boolean).boolean = value;
    }
    void push_integer(std::int32_t value)
    {
        push(StackType::integer).integer = value;
    }
    void push_number(float value)
    {
        push(StackType::number).number = value;
    }
    void push_text(const std::string& value)
    {
        push(StackType::text).text = value;
    }
    void push_vector(const Vec3& value)
    {
        push(StackType::vector).vector = value;
    }
    void push_entity(Handle value)
    {
        push(StackType::entity).entity = value;
    }
    void push_table()
    {
        push(StackType::table).rows = std::make_shared<Rows>();
    }
    void push_list()
    {
        push(StackType::list).rows = std::make_shared<Rows>();
    }
    void push_other()
    {
        push(StackType::other);
    }
    void push_copy(int at)
    {
        const Cell copy = cell(at);
        cells_.push_back(copy);
    }
    bool next()
    {
        Cell& place = cells_.back();
        const std::shared_ptr<Rows> rows = cells_[cells_.size() - 2].rows;
        const std::size_t at = place.type == StackType::none ? 0 : static_cast<std::size_t>(place.integer);
        if (at >= rows->size())
            return false;
        place.type = StackType::integer;
        place.integer = static_cast<std::int32_t>(at + 1);
        const std::pair<Cell, Cell> row = (*rows)[at];
        cells_.push_back(row.first);
        cells_.push_back(row.second);
        return true;
    }
    void slot()
    {
        const Cell value = cells_.back(), key = cells_[cells_.size() - 2];
        cells_.resize(cells_.size() - 2);
        cells_.back().rows->emplace_back(key, value);
    }
    void append()
    {
        const Cell value = cells_.back();
        cells_.pop_back();
        Cell key;
        key.type = StackType::integer;
        key.integer = static_cast<std::int32_t>(cells_.back().rows->size());
        cells_.back().rows->emplace_back(key, value);
    }
    Rows& rows(int at)
    {
        return *cell(at).rows;
    }

  private:
    const Cell& cell(int at) const
    {
        return cells_[static_cast<std::size_t>(at - 1)];
    }
    Cell& push(StackType type_in)
    {
        cells_.emplace_back();
        cells_.back().type = type_in;
        return cells_.back();
    }

    std::vector<Cell> cells_;
};

void value_tests()
{
    Value inner = Value::array();
    inner.add(Value::num(1)).add(Value::str("two")).add(Value());
    Value value = Value::object();
    value.set("flag", Value::flag(true)).set("whole", Value::num(16777217)).set("part", Value::num(0.5));
    value.set("text", Value::str("words")).set("place", Value::vec({1, 2, 3})).set("who", Value::ent(kSoldier));
    value.set("list", inner).set("empty", Value::object()).set("nothing", Value());

    FakeStack stack;
    push_value(stack, value, false, kNumberMask);
    Value out;
    std::string error;
    check(stack.top() == 1 && read_value(stack, 1, out, error) && out == value,
          "script_bridge: every kind of value comes back from script as it went");
    check(stack.top() == 1, "script_bridge: reading leaves the stack as it was");

    FakeStack numbers;
    push_value(numbers, Value::ent(kSoldier), true, kNumberMask);
    push_value(numbers, Value::ent(kNoHandle), true, kNumberMask);
    check(numbers.integer(1) == 5 && numbers.integer(2) == -1,
          "script_bridge: a VM without entities gets entity numbers");

    FakeStack bad;
    bad.push_other();
    error.clear();
    check(!read_value(bad, 1, out, error) && !error.empty(), "script_bridge: a function is no value");
    bad.push_entity(kGone);
    error.clear();
    check(!read_value(bad, 2, out, error) && !error.empty(), "script_bridge: an entity that is gone is refused");
    bad.push_table();
    bad.push_text("self");
    bad.push_copy(3);
    bad.slot();
    error.clear();
    check(!read_value(bad, 3, out, error) && !error.empty() && bad.top() == 3,
          "script_bridge: a table that holds itself is refused");
    bad.rows(3).clear();
}

void pattern_tests()
{
    check(pattern_takes("*", "npc.state") && pattern_takes("", "npc.state") && pattern_takes("npc.", "npc.state") &&
              pattern_takes("npc.state", "npc.state"),
          "script_bridge: a pattern takes everything, a prefix or 1 name");
    check(!pattern_takes("npc", "npc.state") && !pattern_takes("npc.state", "npc.states") &&
              !any_takes({}, "npc.state"),
          "script_bridge: a name is not a prefix, and no list allows nothing");
}

struct Bench
{
    Kernel kernel;
    Registry registry;
    Value setting = Value::num(3);
    double level = 1;
    double debug = 0;
    Handle asked = kNoHandle;
    std::vector<Event> heard;
    Problems problems;
    BridgeSettings settings = shipped(problems);
    Dispatcher dispatcher{registry, kernel,
                          SettingsAccess{[this](const std::string& file, std::string_view pointer, Value& out) {
                                             out = setting;
                                             return file == "a.json" && pointer == "/b";
                                         },
                                         [this](const std::string&, std::string_view, const Value& value,
                                                std::string&) {
                                             setting = value;
                                             return true;
                                         },
                                         [this] {
                                             Value values = Value::object();
                                             values.set("/b", setting);
                                             Value out = Value::object();
                                             out.set("a.json", std::move(values));
                                             return out;
                                         }},
                          [](double number) { return number == 5 ? kSoldier : kNoHandle; }};

    Bench()
    {
        kernel.listen([this](const Event& event) { heard.push_back(event); });
        std::string error;
        add_number("test.level", Scope::global, level);
        add_number("test.squad", Scope::squad, level);
        add_number("test.soldier", Scope::soldier, level);
        add_number("debug.level", Scope::global, debug);
        RegistryEntry twice;
        twice.name = "test.twice";
        twice.about = "sets the level to double a number";
        twice.command = true;
        twice.params = {Param{"number", Value::Kind::number, false, ""}};
        twice.result = Value::Kind::number;
        twice.call = [this](const Value& args, Value& out, std::string&) {
            level = 2 * args.number_or("number", 0);
            out = Value::num(level);
            return true;
        };
        registry.add("test", std::move(twice), error);
        RegistryEntry who;
        who.name = "debug.who";
        who.about = "remembers whom it was asked about";
        who.params = {Param{"who", Value::Kind::entity, false, ""}};
        who.call = [this](const Value& args, Value&, std::string&) {
            asked = args.entity_or("who", kNoHandle);
            return true;
        };
        registry.add("test", std::move(who), error);
        registry.describe_event("test", {"test.happened", "a test", {}});
    }
    Bench(const Bench&) = delete;
    Bench& operator=(const Bench&) = delete;

    void add_number(const char* name, Scope scope, double& held)
    {
        Property property;
        property.name = name;
        property.about = "a number";
        property.scope = scope;
        property.kind = Value::Kind::number;
        property.get = [&held](std::uint64_t, Value& out, std::string&) {
            out = Value::num(held);
            return true;
        };
        property.set = [&held](std::uint64_t, const Value& in, std::string&) {
            held = in.number;
            return true;
        };
        std::string error;
        registry.add("test", std::move(property), error);
    }
    bool run(const char* vm, Operation operation, const std::vector<Value>& args, Value& out, std::string& error)
    {
        error.clear();
        return dispatcher.run(operation, settings.vms.find(vm)->second, args, out, error);
    }
};

void settings_tests()
{
    Problems problems;
    const BridgeSettings settings = shipped(problems);
    check(problems.empty() && settings.enabled && settings.vms.size() == 3 && !settings.tasks.empty(),
          "script_bridge: the shipped script-bridge.json loads without a problem");
    check(settings.tasks.count("deploy.drone") && settings.tasks.count("deploy.tick"),
          "script_bridge: the tasks the shipped tactics send machines out with exist");
    BridgeSettings bad;
    check(!read_bridge_settings("[]", bad, problems) && !problems.empty(),
          "script_bridge: a file of another shape is refused");
    std::set<std::string> names;
    for (const OperationDoc& row : operations())
        names.insert(row.name);
    check(names.size() == operations().size() && names.size() == 11,
          "script_bridge: every native has a name of its own");

    // The scripts that ship with the plugin compile without it: a missing name would stop all scripts of the server.
    const auto scripts = npci_tests::profile_folder().parent_path() / "script";
    std::size_t files = 0;
    std::string named;
    // Anim_PlayOnly keeps the place of the clip before it (flag 0x8 of m_animNetworkFlags), and the entity goes back
    // there when nothing else moves it.
    std::string held;
    // The game's hitbox prop of a drone needs the same top health, so 1 function alone changes that of an NPC.
    std::string alone;
    // The game knows a function only by the exact types of its declaration.
    std::map<std::string, std::string> declared;
    const std::regex declares("(?:^|\\n)([\\w<> ]+) function (\\w+)(\\([^)]*\\))");
    const std::regex parameters("([\\w>]) +\\w+(?: *= *(?:<[^>]*>|[^,)]*))?(?= *[,)])");
    const std::regex tops("(\\w+)\\.SetMaxHealth\\(");
    const std::regex plays("(\\w+)\\.Anim_PlayOnly\\(");
    for (const auto& each : std::filesystem::recursive_directory_iterator(scripts))
    {
        if (each.path().extension() != ".gnut" && each.path().extension() != ".nut")
            continue;
        ++files;
        std::string source;
        read_file(each.path(), source);
        for (const std::string& name : names)
            if (std::regex_search(source, std::regex("\\b" + name + "\\b")))
                named += name + " ";
        for (std::sregex_iterator one(source.begin(), source.end(), declares), end; one != end; ++one)
            declared[(*one)[2].str()] =
                (*one)[1].str() + " functionref" +
                std::regex_replace(std::regex_replace((*one)[3].str(), std::regex("\\s+"), " "), parameters, "$1");
        for (std::sregex_iterator top(source.begin(), source.end(), tops), end; top != end; ++top)
        {
            const std::string before = source.substr(0, static_cast<std::size_t>(top->position()));
            const std::size_t function = before.rfind(" function ");
            const bool prop = std::regex_search(before, std::regex("entity " + (*top)[1].str() + " = CreateProp"));
            if (!prop && (function == std::string::npos ||
                          before.find(" function NpcIntellect_GiveHealth(", function) != function))
                alone += each.path().filename().string() + " ";
        }
        for (std::sregex_iterator play(source.begin(), source.end(), plays), end; play != end; ++play)
        {
            const std::string after = play->suffix().str();
            const std::string function = after.substr(0, after.find("\n}"));
            if (function.find((*play)[1].str() + ".Anim_DisableUpdatePosition()") == std::string::npos)
                held += each.path().filename().string() + " ";
        }
    }
    std::string differs;
    const std::function<void(const TaskFunction&)> compare = [&](const TaskFunction& call) {
        const auto own = declared.find(call.function);
        if (own != declared.end() && !same_signature(call.signature, own->second))
            differs += call.function + " ";
        for (const TaskFunction& next : call.then)
            compare(next);
    };
    for (const auto& [task, calls] : settings.tasks)
        for (const TaskFunction& call : calls)
            compare(call);
    check(!declared.empty() && differs.empty(),
          ("script_bridge: the profile calls the shipped scripts with the types they declare " + differs).c_str());
    check(alone.empty(),
          ("script_bridge: the top health of an NPC changes together with that of its hitbox " + alone).c_str());
    check(held.empty(), ("script_bridge: a clip without a place does not keep the one before it " + held).c_str());
    check(files > 0 && named.empty(), ("script_bridge: a shipped script needs no native of the plugin " + named).c_str());
}

void dispatch_tests()
{
    Bench bench;
    Value out;
    std::string error;
    check(bench.run("server", Operation::set, {Value::str("test.level"), Value(), Value::num(4)}, out, error) &&
              bench.run("server", Operation::get, {Value::str("test.level"), Value()}, out, error) &&
              out == Value::num(4),
          "script_bridge: a property any module registers is set and read by script");
    Value args = Value::object();
    args.set("number", Value::num(6));
    check(bench.run("server", Operation::call, {Value::str("test.twice"), args}, out, error) && out == Value::num(12) &&
              bench.level == 12,
          "script_bridge: a command any module registers is called by script");

    const auto refused = [&](const char* what, const char* vm, Operation operation, const std::vector<Value>& given) {
        const std::string title = std::string("script_bridge: script gets a reason for ") + what;
        check(!bench.run(vm, operation, given, out, error) && !error.empty(), title.c_str());
    };
    refused("an unknown property", "server", Operation::get, {Value::str("test.none"), Value()});
    refused("a name that is no string", "server", Operation::get, {Value::num(1), Value()});
    refused("a command read as a property", "server", Operation::get, {Value::str("test.twice"), Value()});
    refused("a global property with an owner", "server", Operation::get, {Value::str("test.level"), Value::num(1)});
    refused("a soldier's property without him", "server", Operation::get, {Value::str("test.soldier"), Value()});
    refused("a squad's property without its id", "server", Operation::get, {Value::str("test.squad"), Value()});
    refused("a value of the wrong kind", "server", Operation::set,
            {Value::str("test.level"), Value(), Value::str("much")});
    refused("a missing parameter", "server", Operation::call, {Value::str("test.twice"), Value()});
    refused("an unknown setting", "server", Operation::get_setting, {Value::str("a.json"), Value::str("/none")});
    refused("an unknown scope", "server", Operation::snapshot, {Value::str("team"), Value()});
    refused("an event without a kind", "server", Operation::publish, {Value::object()});
    refused("a write the client may not do", "client", Operation::set,
            {Value::str("test.level"), Value(), Value::num(1)});
    refused("a command the client may not call", "client", Operation::call, {Value::str("test.twice"), args});
    Value event = Value::object();
    event.set("kind", Value::str("test.happened"));
    refused("an event the client may not publish", "client", Operation::publish, {event});

    check(bench.run("server", Operation::get, {Value::str("test.soldier"), Value::ent(kSoldier)}, out, error) &&
              bench.run("server", Operation::get, {Value::str("test.squad"), Value::num(2)}, out, error),
          "script_bridge: properties of a soldier and of a squad are read");
    check(bench.run("client", Operation::get, {Value::str("test.level"), Value()}, out, error),
          "script_bridge: the client reads what the server has");
    check(bench.run("server", Operation::snapshot, {Value::str("global"), Value()}, out, error) &&
              out.table.size() == 2 && out.get("test.level"),
          "script_bridge: a snapshot holds every property of its scope");
    check(bench.run("server", Operation::describe, {}, out, error) && out.get("properties")->list.size() == 4 &&
              out.get("commands")->list.size() == 1 && out.get("events")->list.size() == 1,
          "script_bridge: script finds everything there is");
    check(bench.run("client", Operation::describe, {}, out, error) && out.get("commands")->list.empty(),
          "script_bridge: a VM is shown only what it may use");

    check(bench.run("server", Operation::set_setting, {Value::str("a.json"), Value::str("/b"), Value::num(9)}, out,
                    error) &&
              bench.run("server", Operation::get_setting, {Value::str("a.json"), Value::str("/b")}, out, error) &&
              out == Value::num(9) && bench.run("ui", Operation::settings, {}, out, error) && out.get("a.json"),
          "script_bridge: script reads and changes settings");
    check(bench.run("server", Operation::publish, {event}, out, error), "script_bridge: script publishes an event");
    bench.kernel.begin_tick(1, -1, -1);
    bench.kernel.deliver(1);
    check(bench.heard.size() == 1 && bench.heard.front().kind == "test.happened",
          "script_bridge: the event reaches the modules");

    check(bench.run("ui", Operation::set, {Value::str("debug.level"), Value(), Value::num(2)}, out, error) &&
              bench.debug == 0 && bench.dispatcher.waiting() == 1,
          "script_bridge: what another VM changes waits for the server");
    std::vector<std::string> problems;
    bench.dispatcher.run_waiting(problems);
    check(problems.empty() && bench.debug == 2 && bench.dispatcher.waiting() == 0,
          "script_bridge: the server tick makes the change");
    Value asked = Value::object();
    asked.set("who", Value::num(5));
    check(bench.run("ui", Operation::call, {Value::str("debug.who"), asked}, out, error) && bench.asked == kSoldier &&
              bench.run("ui", Operation::get, {Value::str("test.soldier"), Value::num(5)}, out, error),
          "script_bridge: the UI names a soldier by his entity number");
    refused("an entity number nobody has", "ui", Operation::get, {Value::str("test.soldier"), Value::num(6)});
}

void callback_tests()
{
    Bench bench;
    Callbacks callbacks(bench.kernel);
    const VmRights& server = bench.settings.vms.find("server")->second;
    const VmRights& ui = bench.settings.vms.find("ui")->second;
    int first = 0, second = 0;
    std::string error;
    check(!bench.kernel.wanted("npc.decision"), "script_bridge: nobody wants an event before a callback does");
    const int one = callbacks.add("server", server, "npc.decision", &first, error);
    const int two = callbacks.add("server", server, "npc.", &second, error);
    check(one != 0 && two != 0 && one != two && bench.kernel.wanted("npc.decision"),
          "script_bridge: a callback makes its event wanted");
    check(callbacks.matching("server", server, "npc.decision").size() == 2 &&
              callbacks.matching("server", server, "npc.removed").size() == 1 &&
              callbacks.matching("client", server, "npc.decision").empty(),
          "script_bridge: an event reaches the callbacks of its kind and its VM");
    check(!callbacks.remove("client", one) && callbacks.remove("server", one) == &first && !callbacks.has(one) &&
              !callbacks.remove("server", one),
          "script_bridge: a callback ends once, by its own VM");
    callbacks.drop("server");
    check(callbacks.rows().empty() && !bench.kernel.wanted("npc.decision"),
          "script_bridge: nothing stays wanted when a VM is gone");

    check(callbacks.add("ui", ui, "npc.decision", &first, error) == 0 && !error.empty(),
          "script_bridge: a VM gets a reason for an event it may not hear");
    callbacks.add("ui", ui, "*", &first, error);
    Event event;
    event.kind = "npc.decision";
    callbacks.queue("ui", ui, event);
    event.kind = "comm.voiced";
    callbacks.queue("ui", ui, event);
    check(callbacks.queued() == 1 && callbacks.take("ui").size() == 1 && callbacks.queued() == 0,
          "script_bridge: another VM gets the allowed events at its own frame");
    callbacks.drop("ui");
}

struct FakeBridge : ScriptBridge
{
    bool running = true;
    std::set<std::string> functions;
    std::vector<ScriptValue> last;
    std::string called;
    ScriptStatus status = ScriptStatus::done;
    ScriptValue answer = ScriptValue::of(1);
    const BridgeSettings* settings = nullptr;
    ScriptKeys* keys = nullptr;

    bool ready() const override
    {
        return running;
    }
    bool has_function(std::string_view name, std::string_view) override
    {
        return functions.count(std::string(name)) > 0;
    }
    ScriptStatus call(std::string_view name, std::string_view signature, const std::vector<ScriptValue>& args,
                      ScriptValue* result) override
    {
        if (!has_function(name, signature))
            return ScriptStatus::no_function;
        called = std::string(name);
        last = args;
        if (result)
            *result = answer;
        return status;
    }
    bool can_run(std::string_view task) override
    {
        return usable_function(*this, *settings, task) != nullptr;
    }
    ScriptStatus run(std::string_view, const Event&, ScriptValue*, std::string*) override
    {
        return ScriptStatus::not_ready;
    }
    bool add_native(const NativeSpec&, std::function<void(ScriptCall&)>) override
    {
        return false;
    }
    bool key(Handle entity, std::string_view name, std::string& out) override
    {
        return keys && keys->get(entity, name, out);
    }
};

// The scripts of the mod with what they have to tell.
struct TellingBridge final : FakeBridge
{
    std::vector<std::string> told;

    ScriptStatus run(std::string_view task, const Event&, ScriptValue* result, std::string*) override
    {
        if (task == "events.next")
        {
            *result = ScriptValue::of(std::string_view(told.empty() ? "" : told.front()));
            if (!told.empty())
                told.erase(told.begin());
        }
        else
            *result = task == "events.source" ? ScriptValue::of_entity(5) : ScriptValue();
        return ScriptStatus::done;
    }
};

void fetch_tests()
{
    Bench bench;
    TellingBridge bridge;
    bridge.settings = &bench.settings;
    std::vector<Event> heard;
    std::vector<std::string> problems;
    const auto publish = [&](const Value& given, std::string& error) {
        Event event;
        const bool good = to_event(given, event, error);
        heard.push_back(event);
        return good;
    };
    bridge.told = {"first.kind\nnumber damage 35.5\ntext how fell down\nplace 1 -2.5 3\n", "second.kind\n"};
    fetch_events(bridge, publish, problems);
    check(heard.empty() && bridge.told.size() == 2, "script_bridge: without the script mod nothing is fetched");
    for (const char* const task : {"events.next", "events.source", "events.subject"})
    {
        const auto row = bench.settings.tasks.find(task);
        check(row != bench.settings.tasks.end() && !row->second.empty(), "script_bridge: the events have their tasks");
        if (row != bench.settings.tasks.end() && !row->second.empty())
            bridge.functions.insert(row->second.front().function);
    }
    fetch_events(bridge, publish, problems);
    check(problems.empty() && heard.size() == 2 && heard[0].kind == "first.kind" && heard[1].kind == "second.kind",
          "script_bridge: what scripts tell comes in order");
    check(heard.size() == 2 && heard[0].source == 5 && heard[0].subject == kNoHandle &&
              heard[0].number("damage") == 35.5 && heard[0].text("how") == "fell down" && heard[0].has_position &&
              heard[0].position.y == -2.5f && !heard[1].has_position,
          "script_bridge: with whom it is about, its place, numbers and texts");
    check(heard.size() == 2 && heard[0].priority > 0, "script_bridge: and it does not wait for the next tick");
    bridge.told = {"third.kind\nnonsense\n"};
    fetch_events(bridge, publish, problems);
    check(problems.size() == 1 && heard.size() == 3, "script_bridge: a fact nobody can read is named");
}

void signature_tests()
{
    check(same_signature("void functionref( entity, entity = 0 )", "void functionref( entity, entity )"),
          "a parameter that may be left out is the same type");
    check(same_signature("void functionref( vector = <0, 0, 0>, int = 3, string )", "void functionref(vector,int,string)"),
          "a left out vector ends where the next parameter begins");
    check(same_signature("entity functionref( void functionref( int = 1 ), int )",
                         "entity functionref( void functionref( int ), int )"),
          "a function among the parameters is read as well");
    check(!same_signature("void functionref( entity, entity = 0 )", "void functionref( entity )"),
          "another number of parameters is another type");
    check(!same_signature("void functionref( entity, int )", "void functionref( entity, float )"), "so is another type");
    check(!same_signature("bool functionref( entity )", "void functionref( entity )"), "so is another answer");
}

// The game's side of an answer, counted as r5apex counts: an entity has 1 reference of the game's own, a new holder for
// an answer adds none, and freeing a variant gives 1 back for an object and frees the holder.
void answer_tests()
{
    constexpr std::uint32_t kEntityTag = 0x0a400000, kCounted = 0x08000000;
    int references = 1, holders = 0;
    int instance = 0;
    const auto answered = [&](std::uint32_t tag, void* value) {
        ++holders;
        ScriptVariant out{};
        out.type = kVariantObject;
        out.flags = 1;
        out.object = new SqObject{tag, 0, value};
        return out;
    };
    const auto game_frees = [&](void*, ScriptVariant* variant) {
        if (variant->type == kVariantObject)
        {
            SqObject* const holder = static_cast<SqObject*>(variant->object);
            if ((holder->type & kCounted) != 0 && holder->value == &instance)
                --references;
            if ((variant->flags & 1) != 0)
            {
                delete holder;
                --holders;
            }
        }
        *variant = ScriptVariant{};
    };
    for (int times = 0; times < 2; ++times)
    {
        ScriptVariant answer = answered(kEntityTag, &instance);
        free_answer(game_frees, nullptr, answer);
    }
    check(references == 1, "an entity a script function answers keeps the reference the game has for it");
    check(holders == 0, "and what the game made for the answer is freed");

    int frees = 0;
    ScriptVariant number{};
    number.type = 5;
    number.integer = 7;
    free_answer([&](void*, ScriptVariant* variant) { frees += variant->integer == 7 ? 1 : 0; }, nullptr, number);
    check(frees == 1, "an answer that is no object reaches the game as it is");
}

void task_tests()
{
    Bench bench;
    FakeBridge bridge;
    bridge.settings = &bench.settings;
    Event facts;
    facts.kind = "test";
    facts.at({1, 2, 3});
    std::string used, error;
    ScriptValue result;
    check(run_task(bridge, bench.settings, bench.kernel, bench.registry, "deliver.pod", facts, &result, &used, error) ==
                  ScriptStatus::no_function &&
              !error.empty(),
          "script_bridge: a task without a loaded function says so");
    bench.kernel.begin_tick(1, -1, -1);
    bench.kernel.deliver(1);
    check(bench.heard.size() == 1 && bench.heard.front().kind == "script.wanted" &&
              bench.heard.front().text("task") == "deliver.pod" && bench.heard.front().has_position,
          "script_bridge: a script callback is asked to do it instead");

    // Only the last choice of the row is there.
    const std::vector<TaskFunction>& row = bench.settings.tasks.find("deliver.soldier")->second;
    bridge.functions = {row.back().function};
    error.clear();
    check(run_task(bridge, bench.settings, bench.kernel, bench.registry, "deliver.soldier", facts, &result, &used, error) ==
                  ScriptStatus::bad_argument &&
              !error.empty() && bridge.called.empty(),
          "script_bridge: a missing fact is named and nothing is called");
    facts.set("team", 2.0).set("angles_x", 0.0).set("angles_y", 90.0).set("angles_z", 0.0);
    error.clear();
    check(run_task(bridge, bench.settings, bench.kernel, bench.registry, "deliver.soldier", facts, &result, &used, error) ==
                  ScriptStatus::done &&
              used == row.back().function && bridge.last.size() == row.back().arguments.size() &&
              bridge.last.back().vector.y == 90,
          "script_bridge: the first function the scripts have gets the facts");

    // An alarm without a reason, a role without immunities: the text is given and empty.
    {
        Event alarm;
        alarm.kind = "alarm.raised";
        alarm.at({1, 2, 3}).set("id", 1.0).set("on", 1.0).set("radius", 500.0);
        bridge.functions = {"NpcIntellect_Siren"};
        error.clear();
        check(run_task(bridge, bench.settings, bench.kernel, bench.registry, "security.siren", alarm, &result, &used,
                       error) == ScriptStatus::bad_argument,
              "script_bridge: a text nobody gave is missing");
        alarm.set("why", std::string_view());
        error.clear();
        check(run_task(bridge, bench.settings, bench.kernel, bench.registry, "security.siren", alarm, &result, &used,
                       error) == ScriptStatus::done &&
                  bridge.last.size() == 5 && bridge.last.back().type == ScriptType::text && bridge.last.back().text.empty(),
              "script_bridge: an empty text that was given reaches the script");
    }

    // What the team module gives when a squad calls for help: who, for which side and where.
    for (const char* const task : {"backup.reinforcements", "backup.mechanized", "backup.dropship"})
    {
        const std::string title = std::string("script_bridge: help can be brought by script: ") + task;
        const auto known = bench.settings.tasks.find(task);
        if (known == bench.settings.tasks.end() || known->second.empty())
        {
            check(false, title.c_str());
            continue;
        }
        const TaskFunction& shape = known->second.front();
        if (shape.then.empty())
        {
            check(false, (title + ", in 2 steps: its clips are looked up on what comes").c_str());
            continue;
        }
        const TaskFunction& bring = shape.then.front();
        Event call;
        call.kind = task;
        call.source = 5;
        call.squad = 7;
        call.at({1, 2, 3}).set("team", 2.0);
        bridge.functions = {shape.function, bring.function};
        bridge.answer.type = ScriptType::entity;
        bridge.answer.entity = 9;
        call.set("seconds", 5.0).set("height", 700.0);
        call.set("count", 3.0).set("nearest", 200.0).set("farthest", 900.0).set("tries", 8.0).set("stay_s", 30.0);
        error.clear();
        check(bridge.can_run(task) &&
                  run_task(bridge, bench.settings, bench.kernel, bench.registry, task, call, &result, &used, error) ==
                      ScriptStatus::done &&
                  used == shape.function && bridge.called == bring.function &&
                  bridge.last.size() == bring.arguments.size() && bridge.last.size() > 4 &&
                  bridge.last[0].entity == 5 && bridge.last[1].entity == 9 && bridge.last[2].number == 2 &&
                  bridge.last[3].vector.y == 2,
              title.c_str());
        if (std::string_view(task) == "backup.dropship")
            check(std::none_of(bridge.last.begin(), bridge.last.end(),
                               [](const ScriptValue& given) { return given.text.starts_with("rig/"); }),
                  "script_bridge: the ride from a dropship is the game's own, it is told no clips");
        call.source = kNoHandle;
        check(run_task(bridge, bench.settings, bench.kernel, bench.registry, task, call, &result, &used, error) ==
                      ScriptStatus::done &&
                  bridge.last.size() == bring.arguments.size() && bridge.last[0].entity == kNoHandle,
              (title + ", also when the caller is gone").c_str());
        bridge.answer.entity = kNoHandle;
        check(run_task(bridge, bench.settings, bench.kernel, bench.registry, task, call, &result, &used, error) ==
                      ScriptStatus::done &&
                  bridge.called == shape.function && result.entity == kNoHandle,
              (title + ", and nothing is sent when the crew has no shape").c_str());
        bridge.answer = ScriptValue::of(1);
    }
    bridge.functions = {row.back().function};
    bridge.running = false;
    check(run_task(bridge, bench.settings, bench.kernel, bench.registry, "deliver.soldier", facts, &result, &used, error) ==
              ScriptStatus::not_ready,
          "script_bridge: without running scripts nothing is called");
}

// A function that follows another one, and arguments the registry answers.
void chain_tests()
{
    Bench bench;
    FakeBridge bridge;
    bridge.settings = &bench.settings;
    std::string error;
    std::vector<Handle> asked;
    bool answers = true;
    RegistryEntry sequence;
    sequence.name = "actuation.sequence";
    sequence.about = "test";
    sequence.params = {Param{"who", Value::Kind::entity, false, ""}, Param{"name", Value::Kind::text, false, ""}};
    sequence.result = Value::Kind::text;
    sequence.call = [&](const Value& args, Value& out, std::string& problem) {
        asked.push_back(args.entity_or("who", kNoHandle));
        out = Value::str("rig/" + std::string(args.text_or("name", "")));
        problem = answers ? "" : "gone";
        return answers;
    };
    check(bench.registry.add("test", std::move(sequence), error), "script_bridge: the test query registers");
    const TaskFunction& first = bench.settings.tasks.find("deploy.drone")->second.front();
    check(first.then.size() == 1, "script_bridge: the drone rises in a second step");
    if (first.then.empty())
        return;
    const TaskFunction& second = first.then.front();
    Event facts;
    facts.kind = "test";
    facts.source = 5;
    ScriptValue result;
    std::string used;
    const auto run = [&] {
        asked.clear();
        error.clear();
        bridge.called.clear();
        result = ScriptValue{};
        return run_task(bridge, bench.settings, bench.kernel, bench.registry, "deploy.drone", facts, &result, &used,
                        error);
    };
    bridge.functions = {first.function};
    check(!bridge.can_run("deploy.drone") && run() == ScriptStatus::no_function && bridge.called.empty(),
          "script_bridge: nothing starts when a later step is missing");
    bridge.functions = {first.function, second.function};
    bridge.answer.type = ScriptType::entity;
    bridge.answer.entity = 9;
    check(run() == ScriptStatus::done && bridge.called == second.function && used == first.function &&
              result.entity == 9 && bridge.last.size() == second.arguments.size() && bridge.last[0].entity == 5 &&
              bridge.last[1].entity == 9 && bridge.last[2].text.rfind("rig/", 0) == 0 &&
              asked == std::vector<Handle>{5, 5, 9, 9},
          "script_bridge: the second step gets what the first gave, and names looked up on it");
    bridge.answer.entity = kNoHandle;
    check(run() == ScriptStatus::done && bridge.called == first.function && result.entity == kNoHandle,
          "script_bridge: a step that gives nothing is the last");
    answers = false;
    check(run() == ScriptStatus::bad_argument && !error.empty() && bridge.called.empty(),
          "script_bridge: a query that fails calls nothing and says so");

    const TaskFunction& ride = bench.settings.tasks.find("soldier.ride")->second.front();
    bridge.functions = {ride.function};
    Event line;
    line.kind = "test";
    line.source = 5;
    line.subject = 6;
    line.at({1, 2, 3}).set("points", std::string_view("0 0 0 1 1 1"));
    error.clear();
    check(run_task(bridge, bench.settings, bench.kernel, bench.registry, "soldier.ride", line, &result, &used, error) ==
              ScriptStatus::bad_argument,
          "script_bridge: nobody rides without the clip of the ride");
    answers = true;
    error.clear();
    check(run_task(bridge, bench.settings, bench.kernel, bench.registry, "soldier.ride", line, &result, &used, error) ==
                  ScriptStatus::done &&
              bridge.last.size() == ride.arguments.size() && bridge.last[8].text == "rig/pt_zipline_slide_idle",
          "script_bridge: a rider gets the clips of his own model");
    check(bridge.last[6].text == "rig/pt_zipline_start" && bridge.last[7].text.empty() &&
              bridge.last[9].text == "rig/pt_zipline_dismount_standF" && bridge.last[10].text.empty() &&
              bridge.last[14].text == "1" && bridge.last[15].number == 450 && bridge.last[16].number == 3,
          "script_bridge: a zipline is ridden with the clips and the pace of The Beacon");
    const TaskFunction& rope = bench.settings.tasks.find("soldier.rappel")->second.front();
    error.clear();
    check(run_task(bridge, bench.settings, bench.kernel, bench.registry, "soldier.rappel", line, &result, &used,
                   error) == ScriptStatus::done &&
              rope.function == ride.function && bridge.last.size() == rope.arguments.size() &&
              bridge.last.size() == ride.arguments.size() && bridge.last[6].text.empty() &&
              bridge.last[7].text == "rig/pt_zipline_ready2slide" && bridge.last[14].text == "6,1,1,1,1" &&
              bridge.last[16].number == 1,
          "script_bridge: down a rope he takes hold where he stands and lands as out of a dropship");
    const TaskFunction& pod = bench.settings.tasks.find("backup.reinforcements")->second.front();
    bridge.functions = {pod.function, pod.then.front().function};
    bridge.answer.entity = 9;
    asked.clear();
    line.set("team", 2.0).set("count", 3.0).set("nearest", 0.0).set("farthest", 9.0).set("tries", 8.0).set("stay_s", 3.0);
    error.clear();
    check(run_task(bridge, bench.settings, bench.kernel, bench.registry, "backup.reinforcements", line, &result, &used,
                   error) == ScriptStatus::done &&
              asked == std::vector<Handle>{9, 9, 9, 9} && (bridge.last.end() - 2)->text == "rig/pt_dp_exit_d" &&
              !bridge.last.back().text.empty(),
          "script_bridge: the clips of a crew are looked up on its own model, never on the caller, and it is told its weapons");
    answers = false;
    error.clear();
    check(run_task(bridge, bench.settings, bench.kernel, bench.registry, "backup.reinforcements", line, &result, &used,
                   error) == ScriptStatus::done &&
              (bridge.last.end() - 2)->type == ScriptType::text && (bridge.last.end() - 2)->text.empty(),
          "script_bridge: an optional query without an answer gives an empty text");

    // The heal drone has the model of its animations before anybody looks them up on it.
    answers = true;
    std::vector<std::string> order;
    bool dressed = true;
    RegistryEntry model;
    model.name = "actuation.give_model";
    model.about = "test";
    model.command = true;
    model.params = {Param{"npc", Value::Kind::entity, false, ""}, Param{"model", Value::Kind::text, false, ""}};
    model.result = Value::Kind::boolean;
    model.call = [&](const Value& args, Value& out, std::string& problem) {
        order.push_back(std::to_string(args.entity_or("npc", kNoHandle)) + " " + std::string(args.text_or("model", "")) +
                        " after " + std::to_string(asked.size()));
        out = Value::flag(dressed);
        problem = dressed ? "" : "not loaded";
        return dressed;
    };
    check(bench.registry.add("test", std::move(model), error), "script_bridge: the test command registers");
    const TaskFunction& sends = bench.settings.tasks.find("deploy.heal_drone")->second.front();
    check(sends.then.size() == 1, "script_bridge: the heal drone rises in a second step");
    if (sends.then.empty())
        return;
    bridge.functions = {sends.function, sends.then.front().function};
    bridge.answer.entity = 9;
    const auto heal = [&] {
        asked.clear();
        error.clear();
        bridge.called.clear();
        return run_task(bridge, bench.settings, bench.kernel, bench.registry, "deploy.heal_drone", facts, &result, &used,
                        error);
    };
    check(heal() == ScriptStatus::done && bridge.called == sends.then.front().function && order.size() == 1 &&
              order.front() == "9 mdl/robots/drone_air_attack/drone_air_attack_plasma.rmdl after 2" &&
              asked == std::vector<Handle>{5, 5, 9, 9},
          "script_bridge: it gets its model before its animations are looked up");
    dressed = false;
    check(heal() == ScriptStatus::bad_argument && bridge.called == sends.function &&
              error.find("not loaded") != std::string::npos,
          "script_bridge: without the model it does not rise, and the reason is told");
}

void entry_tests()
{
    Bench bench;
    Registry registry;
    ScriptKeys keys;
    Callbacks callbacks(bench.kernel);
    FakeBridge bridge;
    bridge.settings = &bench.settings;
    bridge.keys = &keys;
    bridge.functions = {"CreateDropPod"};
    ScriptBridgeEntries parts;
    parts.bridge = &bridge;
    parts.settings = &bench.settings;
    parts.kernel = &bench.kernel;
    parts.keys = &keys;
    parts.callbacks = &callbacks;
    parts.dispatcher = &bench.dispatcher;
    parts.vms = [] { return Value::object(); };
    parts.natives = [] { return Value::array(); };
    std::string error;
    check(register_script_bridge(registry, parts, error) && error.empty(),
          "script_bridge: the registry takes every entry");

    std::set<std::string> used;
    Value out;
    const auto works = [&](const char* name, const Value& args) {
        error.clear();
        used.insert(name);
        const std::string title = std::string("script_bridge: script calls ") + name;
        check(registry.call(name, args, out, error), title.c_str());
    };
    const auto fails = [&](const char* name, const Value& args) {
        error.clear();
        const std::string title = std::string("script_bridge: script gets a reason when it cannot call ") + name;
        check(!registry.call(name, args, out, error) && !error.empty(), title.c_str());
    };

    Value table = Value::object();
    table.set("role", Value::str("guard"));
    used.insert("script.keys");
    check(registry.set("script.keys", kSoldier, table, error) && registry.get("script.keys", kSoldier, out, error) &&
              out == table,
          "script_bridge: script sets and reads back script.keys");
    Value wrong = Value::object();
    wrong.set("role", Value::num(1));
    error.clear();
    check(!registry.set("script.keys", kSoldier, wrong, error) && !error.empty(),
          "script_bridge: script gets a reason for a refused script.keys");

    Value key = Value::object();
    key.set("entity", Value::ent(kSoldier)).set("name", Value::str("post"));
    Value set_key = key;
    set_key.set("value", Value::str("gate"));
    works("script.set_key", set_key);
    works("script.key", key);
    check(out == Value::str("gate"), "script_bridge: a key a script gave is read back");
    set_key.set("name", Value::str(""));
    fails("script.set_key", set_key);

    Value function = Value::object();
    function.set("function", Value::str("CreateDropPod")).set("signature", Value::str("void functionref()"));
    works("script.has_function", function);
    check(out == Value::flag(true), "script_bridge: script asks whether a function is loaded");
    works("script.call", function);
    check(out == Value::num(1), "script_bridge: the result of a script function comes back");
    function.set("function", Value::str("NoSuchFunction"));
    fails("script.call", function);
    Value task = Value::object();
    task.set("task", Value::str("deliver.pod"));
    works("script.can_run", task);
    works("script.tasks", Value());
    fails("script.run_task", task);
    Value facts = Value::object();
    facts.set("position", Value::vec({1, 2, 3}));
    task.set("facts", facts);
    works("script.run_task", task);

    const Value all = registry.describe();
    bool readable = true, reasons = true, covered = true;
    for (const Value& row : all.get("properties")->list)
    {
        const std::string name(row.text_or("name", ""));
        const Property& property = *registry.property(name);
        const std::uint64_t who = property.scope == Scope::global ? 0 : kSoldier;
        readable = readable && registry.get(name, who, out, error);
        if (property.set)
            covered = covered && used.count(name) > 0;
        else
            reasons = reasons && !property.read_only.empty();
    }
    for (const char* const part : {"queries", "commands"})
        for (const Value& row : all.get(part)->list)
            covered = covered && used.count(std::string(row.text_or("name", ""))) > 0;
    check(readable && reasons, "script_bridge: script reads every property, and 1 that cannot be set says why");
    check(covered, "script_bridge: these tests set or call everything there is");
}

const npci_tests::Suite suite("script_bridge", [] {
    value_tests();
    pattern_tests();
    settings_tests();
    dispatch_tests();
    callback_tests();
    fetch_tests();
    signature_tests();
    answer_tests();
    task_tests();
    chain_tests();
    entry_tests();
});
} // namespace

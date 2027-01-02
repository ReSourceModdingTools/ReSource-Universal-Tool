// Module `debug`: the plugin's 1 debug view and log. It records the events of the bus, shows what every NPC is
// running, draws the shapes the other modules hand in and checks each run against the thresholds of debug.json.
// Text overlays are not in this game build (the engine formats and discards them), so text goes to the log and
// only lines are drawn in the world.
#include "../core/module.hpp"
#include "../plugin.hpp"
#include "debug_api.hpp"
#include "debug_core.hpp"

#include <fstream>
#include <string>

namespace npci
{
namespace
{
constexpr char kSettingsFile[] = "debug.json";
// Real seconds the plugin took in a tick, and the same as a share of the think time the engine allows per tick.
constexpr char kTickMeasure[] = "plugin.tick_seconds";
constexpr char kTickShareMeasure[] = "plugin.tick_share";
constexpr char kLineSite[] = "overlay_line";
constexpr char kOverlayGlobal[] = "debug_overlay";

// void IVDebugOverlay::AddLineOverlay(from, to, r, g, b, a, no depth test, seconds)
using LineFn = void (*)(void* overlay, const Vec3& from, const Vec3& to, int r, int g, int b, int a, bool no_depth_test,
                        float seconds);

class DebugModule final : public Module, public Debug
{
  public:
    bool load(Host& host) override
    {
        host_ = &host;
        host.provide("debug", static_cast<Debug*>(this));
        core_.declare(kTickMeasure);
        core_.declare(kTickShareMeasure);
        register_entries(host);
        std::uint32_t overlay = 0;
        if (host.build().global(kOverlayGlobal, overlay) && overlay + sizeof(void*) <= host.image().size)
        {
            overlay_ = reinterpret_cast<void* const*>(host.image().base + overlay);
            draw_line_ = reinterpret_cast<LineFn>(host.callable(kLineSite));
        }
        if (!draw_line_)
            plugin::log("debug: nothing is drawn in the world in this game build, the log still works");
        if (const Field* const handle = host.build().field("entity.handle"); handle && handle->size == 4)
        {
            handle_at_ = handle->at;
            has_handle_ = true;
        }
        return true;
    }

    // Everything of the debug view that script can read, write and call.
    void register_entries(Host& host)
    {
        Registry& registry = host.registry();
        const auto add = [&registry](auto item) {
            std::string error;
            if (!registry.add("debug", std::move(item), error))
                plugin::warn("registry: %s", error.c_str());
        };
        const auto colour_of = [](const Value& args) {
            return static_cast<std::uint32_t>(args.number_or("colour", static_cast<double>(0xffffffffu)));
        };

        Property counters;
        counters.name = "debug.counters";
        counters.about = "every counter of the run, name to count";
        counters.kind = Value::Kind::table;
        counters.get = [this](std::uint64_t, Value& out, std::string&) {
            out = Value::object();
            for (const auto& [name, count] : core_.counters())
                out.set(name, Value::num(static_cast<double>(count)));
            return true;
        };
        // Setting it adds the difference, so the counters stay what the modules count plus what script wrote.
        counters.set = [this](std::uint64_t, const Value& in, std::string&) {
            for (const auto& [name, count] : in.table)
                core_.count(name, static_cast<std::int64_t>(count.number) - core_.counter(name));
            return true;
        };
        add(std::move(counters));

        Property measures;
        measures.name = "debug.measures";
        measures.about = "every measure of the run: name to readings, mean, min, max, p50 and p99";
        measures.kind = Value::Kind::table;
        measures.get = [this](std::uint64_t, Value& out, std::string&) {
            out = Value::object();
            for (const auto& [name, held] : core_.measures())
            {
                Value row = Value::object();
                row.set("readings", Value::num(static_cast<double>(held.count())));
                for (const char* const word : {"mean", "min", "max", "p50", "p99"})
                {
                    double value = 0;
                    held.statistic(word, value);
                    row.set(word, Value::num(value));
                }
                out.set(name, std::move(row));
            }
            return true;
        };
        measures.read_only = "a measure is the sum of its readings; add a reading with debug.measure";
        add(std::move(measures));

        for (const Scope scope : {Scope::soldier, Scope::squad})
        {
            Property topics;
            topics.name = scope == Scope::soldier ? "debug.topics" : "debug.squad_topics";
            topics.about = "the texts the debug view holds, topic to text";
            topics.scope = scope;
            topics.kind = Value::Kind::table;
            topics.get = [this, scope](std::uint64_t who, Value& out, std::string&) {
                out = Value::object();
                const auto held = scope == Scope::soldier ? core_.topics(static_cast<Handle>(who), kNoSquad)
                                                         : core_.topics(kNoHandle, static_cast<SquadId>(who));
                for (const auto& [topic, text_of] : held)
                    out.set(topic, Value::str(text_of));
                return true;
            };
            topics.set = [this, scope](std::uint64_t who, const Value& in, std::string&) {
                for (const auto& [topic, text_of] : in.table)
                    if (scope == Scope::soldier)
                        core_.text(static_cast<Handle>(who), kNoSquad, topic, text_of.text);
                    else
                        core_.text(kNoHandle, static_cast<SquadId>(who), topic, text_of.text);
                return true;
            };
            add(std::move(topics));
        }

        Property drawing;
        drawing.name = "debug.can_draw";
        drawing.about = "whether this game build can draw lines in the world";
        drawing.kind = Value::Kind::boolean;
        drawing.get = [this](std::uint64_t, Value& out, std::string&) {
            out = Value::flag(draw_line_ != nullptr);
            return true;
        };
        drawing.read_only = "it says what the game build holds; drawing is switched with the setting debug.json /draw";
        add(std::move(drawing));

        RegistryEntry line;
        line.name = "debug.line";
        line.about = "draws a line in the world while the debug view is on";
        line.command = true;
        line.params = {Param{"from", Value::Kind::vector, false, ""}, Param{"to", Value::Kind::vector, false, ""},
                       Param{"colour", Value::Kind::number, true, "0xRRGGBBAA, white when left out"},
                       Param{"seconds", Value::Kind::number, true, "how long it stays, 1 tick when left out"}};
        line.call = [this, colour_of](const Value& args, Value&, std::string&) {
            core_.line(args.vector_or("from", Vec3{}), args.vector_or("to", Vec3{}), colour_of(args),
                       args.number_or("seconds", 0));
            return true;
        };
        add(std::move(line));

        RegistryEntry marker;
        marker.name = "debug.marker";
        marker.about = "draws a cross in the world while the debug view is on";
        marker.command = true;
        marker.params = {Param{"at", Value::Kind::vector, false, ""}, Param{"size", Value::Kind::number, false, ""},
                         Param{"colour", Value::Kind::number, true, "0xRRGGBBAA, white when left out"},
                         Param{"seconds", Value::Kind::number, true, "how long it stays, 1 tick when left out"}};
        marker.call = [this, colour_of](const Value& args, Value&, std::string&) {
            core_.marker(args.vector_or("at", Vec3{}), static_cast<float>(args.number_or("size", 0)), colour_of(args),
                         args.number_or("seconds", 0));
            return true;
        };
        add(std::move(marker));

        RegistryEntry count;
        count.name = "debug.count";
        count.about = "adds to a counter of the run";
        count.command = true;
        count.params = {Param{"counter", Value::Kind::text, false, "counter name"},
                        Param{"by", Value::Kind::number, true, "1 when left out"}};
        count.call = [this](const Value& args, Value&, std::string&) {
            core_.count(args.text_or("counter", ""), static_cast<std::int64_t>(args.number_or("by", 1)));
            return true;
        };
        add(std::move(count));

        RegistryEntry measure;
        measure.name = "debug.measure";
        measure.about = "adds 1 reading to a measure of the run";
        measure.command = true;
        measure.params = {Param{"measure", Value::Kind::text, false, "measure name"},
                          Param{"value", Value::Kind::number, false, "the reading; 1 or 0 for a share"}};
        measure.call = [this](const Value& args, Value&, std::string&) {
            core_.measure(args.text_or("measure", ""), args.number_or("value", 0));
            return true;
        };
        add(std::move(measure));

        RegistryEntry statistic;
        statistic.name = "debug.statistic";
        statistic.about = "1 statistic of a measure: mean, min, max, or p and a percentage such as p99";
        statistic.params = {Param{"measure", Value::Kind::text, false, "measure name"},
                            Param{"statistic", Value::Kind::text, false, "mean, min, max, p50, p99 and so on"}};
        statistic.result = Value::Kind::number;
        statistic.call = [this](const Value& args, Value& out, std::string& error) {
            const auto found = core_.measures().find(args.text_or("measure", ""));
            double value = 0;
            if (found == core_.measures().end() || !found->second.statistic(args.text_or("statistic", ""), value))
            {
                error = "no reading under that name yet, or the statistic is not mean, min, max or p and a percentage";
                return false;
            }
            out = Value::num(value);
            return true;
        };
        add(std::move(statistic));

        RegistryEntry report;
        report.name = "debug.run_report";
        report.about = "the checks of debug.json against the counters and measures of the run so far, 1 line per "
                       "check: PASS, FAIL, SKIP when nothing feeds it, INFO without a bound";
        report.result = Value::Kind::list;
        report.call = [this](const Value&, Value& out, std::string&) {
            out = Value::array();
            for (const std::string& text_of : core_.run_report(now_ - run_started_))
                out.add(Value::str(text_of));
            return true;
        };
        add(std::move(report));

        RegistryEntry reset;
        reset.name = "debug.reset";
        reset.about = "starts the run again: counters, topics and the run time";
        reset.command = true;
        reset.call = [this](const Value&, Value&, std::string&) {
            flush();
            core_.reset();
            run_started_ = now_;
            return true;
        };
        add(std::move(reset));
    }

    void unload() override
    {
        flush();
        file_.close();
    }

    void configure(Host& host) override
    {
        std::string text_in;
        bool changed = false;
        if (!host.data(kSettingsFile, text_in, changed))
        {
            if (!missing_logged_)
                plugin::log("debug: %s is missing, the view stays off", kSettingsFile);
            missing_logged_ = true;
            return;
        }
        if (!changed)
            return;
        DebugSettings settings;
        Problems problems;
        read_debug_settings(text_in, settings, problems);
        for (const std::string& problem : problems)
            plugin::warn("%s", problem.c_str());
        const bool reopen = settings.log_file != core_.settings().log_file || !settings.enabled;
        core_.configure(settings);
        if (reopen)
        {
            file_.close();
            if (settings.enabled && !settings.log_file.empty())
            {
                // The setting is UTF-8 text.
                const std::filesystem::path path = host.game_folder() /
                    std::filesystem::path(std::u8string(settings.log_file.begin(), settings.log_file.end()));
                std::error_code ignored;
                std::filesystem::create_directories(path.parent_path(), ignored);
                file_.open(plugin_output::own_file(path), std::ios::out | std::ios::app);
                if (!file_)
                    plugin::warn("debug: %s cannot be written, the lines go to the game's log",
                                 settings.log_file.c_str());
            }
        }
        if (settings.enabled)
            plugin::log("debug: the view is on");
    }

    void level_start(Host& host) override
    {
        // A level is a run: report the last one against the checks, then start again.
        const double now = host.entities() ? host.time() : 0;
        if (run_started_ >= 0 && now_ > run_started_)
            for (const std::string& line : core_.run_report(now_ - run_started_))
                core_.lines().push_back(line);
        flush();
        core_.reset();
        run_started_ = now;
        now_ = now;
    }

    void decision(Host& host, void*, const Snapshot& now) override
    {
        if (!core_.shows(kNoSquad, now.handle))
            return;
        const Build& build = host.build();
        std::string running = now.schedule >= 0 && static_cast<std::size_t>(now.schedule) < build.schedules.size()
                                  ? build.schedules[static_cast<std::size_t>(now.schedule)]
                                  : std::string("no schedule");
        if (!now.selector.empty())
            running += " by " + now.selector;
        core_.text(now.handle, kNoSquad, "schedule", running);
        core_.text(now.handle, kNoSquad, "state", state_name(build, now.state));
    }

    void removed(void* npc) override
    {
        if (npc && has_handle_)
            core_.forget(read<std::uint32_t>(npc, handle_at_));
    }

    void event(Host&, const Event& event) override
    {
        core_.record(event);
    }

    void after_tick(Host& host, double now) override
    {
        tick_seconds_ = now > now_ ? now - now_ : tick_seconds_;
        now_ = now;
        // What the plugin itself took out of this tick, for the frame time check of a run (S20).
        core_.measure(kTickMeasure, host.kernel().spent());
        if (host.kernel().limit() > 0)
            core_.measure(kTickShareMeasure, host.kernel().spent() / host.kernel().limit());
        const std::string summary = core_.summary(now, host.kernel().allowance(), host.kernel().waiting(),
                                                  host.kernel().jobs());
        if (!summary.empty())
            core_.lines().push_back(summary);
        if (draw_line_ && overlay_ && *overlay_)
            for (const DebugLine& shape : core_.shapes())
            {
                // 0 seconds means until the next tick, which is 1 tick long for the renderer.
                const double seconds = shape.seconds > 0 ? shape.seconds : tick_seconds_;
                draw_line_(*overlay_, shape.from, shape.to, static_cast<int>(shape.colour >> 24),
                           static_cast<int>((shape.colour >> 16) & 0xff), static_cast<int>((shape.colour >> 8) & 0xff),
                           static_cast<int>(shape.colour & 0xff), false, static_cast<float>(seconds));
            }
        core_.shapes().clear();
        flush();
    }

    // Debug
    bool on() const override
    {
        return core_.on() || host_->kernel().tracing();
    }
    bool shows(SquadId squad, Handle soldier) const override
    {
        return core_.shows(squad, soldier) || host_->kernel().tracing();
    }
    void line(const Vec3& from, const Vec3& to, std::uint32_t colour, double seconds) override
    {
        core_.line(from, to, colour, seconds);
    }
    void marker(const Vec3& at, float size, std::uint32_t colour, double seconds) override
    {
        core_.marker(at, size, colour, seconds);
    }
    void text(Handle soldier, SquadId squad, std::string_view topic, std::string_view text_in) override
    {
        trace("trace.note", soldier, squad, topic, text_in);
        core_.text(soldier, squad, topic, text_in);
    }
    void count(std::string_view counter, std::int64_t by) override
    {
        core_.count(counter, by);
    }
    void fault(std::string_view counter, Handle soldier, std::string_view detail) override
    {
        trace("trace.fault", soldier, kNoSquad, {}, std::string(counter) + ": " + std::string(detail));
        core_.fault(counter, soldier, detail);
    }
    void declare(std::string_view name) override
    {
        core_.declare(name);
    }
    void measure(std::string_view name, double value) override
    {
        core_.measure(name, value);
    }

  private:
    // What the modules show goes to the debugger too, also while the view itself is off.
    void trace(const char* kind, Handle soldier, SquadId squad, std::string_view topic, std::string_view text_in) const
    {
        if (!host_->kernel().tracing())
            return;
        Event row;
        row.kind = kind;
        row.source = soldier;
        row.set("text", text_in);
        if (squad != kNoSquad)
            row.set("squad", static_cast<double>(squad));
        if (!topic.empty())
            row.set("topic", squad == kNoSquad ? std::string(topic) : std::string(topic) + " " + std::to_string(squad));
        host_->kernel().trace(row);
    }

    // The name the bindings give a state number, or the number when they give none.
    static std::string state_name(const Build& build, int state)
    {
        constexpr std::string_view group = "state.";
        for (const auto& [name, numbers] : build.values)
            if (name.size() > group.size() && std::string_view(name).substr(0, group.size()) == group &&
                !numbers.empty() && numbers.front() == state)
                return name.substr(group.size());
        return std::to_string(state);
    }

    void flush()
    {
        for (const std::string& line : core_.lines())
        {
            if (file_.is_open())
                file_ << line << '\n';
            else
                plugin::log("debug: %s", line.c_str());
        }
        if (file_.is_open() && !core_.lines().empty())
            file_.flush();
        core_.lines().clear();
    }

    Host* host_ = nullptr;
    DebugCore core_;
    std::ofstream file_;
    void* const* overlay_ = nullptr;
    LineFn draw_line_ = nullptr;
    std::uint32_t handle_at_ = 0;
    bool has_handle_ = false;
    bool missing_logged_ = false;
    double now_ = 0;
    double tick_seconds_ = 0;
    double run_started_ = -1;
};
} // namespace

Module* debug_module()
{
    static DebugModule module;
    return &module;
}
} // namespace npci

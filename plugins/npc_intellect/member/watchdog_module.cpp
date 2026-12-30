// Module "member": what the plugin does for 1 NPC at each of its decisions. Its first part is the behavior
// watchdog. This file is the game side of it: it feeds the watchdog and carries out what the watchdog decides.
#include "../actuation/actuation_api.hpp"
#include "../core/module.hpp"
#include "../plugin.hpp"
#include "member_api.hpp"

#include <algorithm>
#include <cctype>
#include <system_error>
#include <unordered_map>

namespace npci
{
namespace
{
constexpr char kFile[] = "watchdog.json";

// "behavior_*.txt" against a file name, without regard to case. Only * is special.
bool matches_pattern(std::string_view pattern, std::string_view name)
{
    std::size_t p = 0, n = 0, star = pattern.npos, mark = 0;
    const auto same = [](char a, char b) {
        return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
    };
    while (n < name.size())
    {
        if (p < pattern.size() && pattern[p] == '*')
        {
            star = p++;
            mark = n;
        }
        else if (p < pattern.size() && same(pattern[p], name[n]))
        {
            ++p;
            ++n;
        }
        else if (star != pattern.npos)
        {
            p = star + 1;
            n = ++mark;
        }
        else
            return false;
    }
    while (p < pattern.size() && pattern[p] == '*')
        ++p;
    return p == pattern.size();
}

class Member final : public Module
{
  public:
    bool load(Host& host) override
    {
        if (!host.decisions())
        {
            plugin::warn("member: the watchdog needs decision events, which are off");
            return false;
        }
        const Field* const handle = host.build().field("entity.handle");
        if (!handle || handle->size != sizeof(std::uint32_t))
        {
            plugin::warn("member: bindings have no entity.handle");
            return false;
        }
        handle_at_ = handle->at;
        register_entries(host);
        return true;
    }

    void unload() override
    {
        configured_ = false;
        watchdog_.clear();
        chosen_.clear();
        watch_aim(nullptr, false);
        aim_.clear();
    }

    // The aim ray is measured by the lane test of the actuation module, which sends it only while somebody watches.
    void event(Host&, const Event& event) override
    {
        if (event.kind == kAimRay)
            aim_[event.source] = AimReading{static_cast<float>(event.number("free_length", -1)),
                                            static_cast<float>(event.number("target_distance", -1)), event.time};
        else if (event.kind == kRemoved)
            aim_.erase(event.source);
    }

    void configure(Host& host) override
    {
        std::string text_in;
        bool changed = false;
        if (!host.data(kFile, text_in, changed))
            return;
        if (changed || !configured_)
        {
            WatchdogSettings settings;
            Problems problems, notes;
            const bool good = read_watchdog(text_in, host.build(), settings, problems, notes);
            for (const std::string& problem : problems)
                plugin::warn("%s: %s", kFile, problem.c_str());
            for (const std::string& note : notes)
                plugin::warn("%s: %s", kFile, note.c_str());
            if (good)
            {
                const std::size_t count = settings.detectors.size();
                const bool act = settings.act;
                bool aims = false;
                for (const Detector& detector : settings.detectors)
                {
                    aims = aims || detector.when.aim_free_below >= 0;
                    for (const Step& rung : detector.ladder)
                        aims = aims || (rung.has_needs && rung.needs.aim_free_below >= 0);
                }
                watch_aim(&host, aims);
                watchdog_.configure(std::move(settings));
                chosen_.clear();
                configured_ = true;
                last_summary_ = -1;
                reported_ = 0;
                plugin::log("watchdog: %zu detectors, mode %s", count, act ? "act" : "observe");
            }
            else
                plugin::warn("%s was not used%s", kFile, configured_ ? ". The previous settings stay" : "");
        }
        if (configured_)
            protect(host);
    }

    void level_start(Host& host) override
    {
        // An NPC whose end the plugin did not see must not leave its history to whatever reuses the address.
        const auto alive = [&](std::uint64_t key, std::uint32_t handle) {
            return host.entity(handle) == reinterpret_cast<void*>(key);
        };
        watchdog_.prune(alive);
        for (auto at = chosen_.begin(); at != chosen_.end();)
            at = alive(at->first, at->second.handle) ? std::next(at) : chosen_.erase(at);
    }

    void decision(Host& host, void* npc, const Snapshot& seen) override
    {
        if (!configured_)
            return;
        const Actuation* const body = service_of<Actuation>(host, "actuation");
        if (body && body->own_behavior(seen.handle))
            return;
        Snapshot now = seen;
        // The selector is only known when the running schedule is the one the plugin saw being chosen.
        const auto chosen = chosen_.find(now.key);
        if (chosen != chosen_.end() && chosen->second.handle == now.handle && chosen->second.schedule == now.schedule)
            now.selector = chosen->second.selector;
        if (const auto aim = aim_.find(now.handle); aim != aim_.end())
        {
            now.aim_free = aim->second.free;
            now.aim_target = aim->second.target;
            now.aim_time = aim->second.time;
        }
        if (const Members* const members = service_of<Members>(host, "member"))
        {
            now.relocating = members->relocating(now.handle);
            now.fire_held = members->fire_held(now.handle);
        }
        firings_.clear();
        watchdog_.decision(now, firings_);
        for (const Firing& firing : firings_)
            carry_out(host, npc, now, firing);
        summary(now.time);
    }

    void removed(void* npc) override
    {
        const std::uint64_t key = reinterpret_cast<std::uint64_t>(npc);
        watchdog_.removed(key);
        chosen_.erase(key);
    }

    bool selecting(void* npc) override
    {
        return configured_ && watchdog_.has_masks(reinterpret_cast<std::uint64_t>(npc));
    }

    bool veto_selector(void* npc, const char* selector) override
    {
        return configured_ && watchdog_.masked(reinterpret_cast<std::uint64_t>(npc), selector);
    }

    void* selected(Host& host, void* npc, void* record, int id, const char* selector) override
    {
        if (!configured_)
            return record;
        const std::uint64_t key = reinterpret_cast<std::uint64_t>(npc);
        const WatchdogSettings& settings = watchdog_.settings();
        std::string by = selector;

        // Leaving a selector out must never leave the NPC with nothing to do. The game cannot be asked a second
        // time in the same decision (its 0.2 s selector history would change the answer), so the masks go and
        // the next decision chooses freely.
        if (watchdog_.has_masks(key) && std::find(settings.fail_schedules.begin(), settings.fail_schedules.end(), id) !=
                                            settings.fail_schedules.end())
        {
            watchdog_.clear_masks(key);
            if (settings.log_each_firing)
                plugin::log("watchdog: NPC %x had nothing else to choose, its masks are lifted",
                            read<std::uint32_t>(npc, handle_at_));
        }

        if (const int preferred = watchdog_.take_preferred(key); preferred >= 0)
            if (void* const wanted = host.schedule_record(npc, preferred))
            {
                record = wanted;
                id = preferred;
                by.clear();
            }

        if (watchdog_.chosen(key, id) && settings.log_each_firing)
            plugin::log("watchdog: NPC %x ended at once what he chose, his masks are lifted",
                        read<std::uint32_t>(npc, handle_at_));

        chosen_[key] = Chosen{read<std::uint32_t>(npc, handle_at_), id, std::move(by)};
        return record;
    }

  private:
    struct Chosen
    {
        std::uint32_t handle = 0;
        int schedule = -1;
        std::string selector;
    };

    // The selectors that must stay: the game's own reactions, read from the block of its behavior files that
    // runs before every state (falling, flinching, leaving danger and so on), plus the ones the settings add.
    void protect(Host& host)
    {
        const WatchdogSettings& settings = watchdog_.settings();
        std::vector<std::string> names = settings.protected_also;
        std::size_t files = 0;
        if (!settings.behavior_folder.empty() && !settings.behavior_block.empty())
        {
            std::error_code error;
            const std::filesystem::path folder = host.game_folder() / settings.behavior_folder;
            for (std::filesystem::directory_iterator at(folder, error), end; !error && at != end; at.increment(error))
            {
                std::string text_in;
                if (!at->is_regular_file(error) ||
                    !matches_pattern(settings.behavior_pattern, at->path().filename().string()) ||
                    !read_file(at->path(), text_in))
                    continue;
                ++files;
                for (std::string& name : block_selectors(text_in, settings.behavior_block))
                    names.push_back(std::move(name));
            }
        }
        // Without the game's list nothing says which selectors are reactions, so none is ever masked.
        const bool masking = files > 0 || !settings.protected_also.empty();
        if (masking != masking_ || !protect_reported_)
        {
            if (masking)
                plugin::log("watchdog: %zu protected selectors from %zu behavior files", names.size(), files);
            else
                plugin::warn("watchdog: no behavior file was found in %s, so selectors are not masked and the "
                             "mask step only makes the NPC choose again",
                             settings.behavior_folder.c_str());
            protect_reported_ = true;
        }
        masking_ = masking;
        watchdog_.set_protected(names);
    }

    void carry_out(Host& host, void* npc, const Snapshot& now, const Firing& firing)
    {
        const WatchdogSettings& settings = watchdog_.settings();
        const char* outcome = "observed only";
        if (settings.act)
        {
            const PlanRequest wish{firing.request, npc, &now, firing.id.c_str()};
            if (firing.request != Request::none && host.request(wish))
                outcome = "a planner took it";
            else
                switch (firing.fallback)
                {
                case Fallback::reselect:
                    outcome = host.drop_schedule(npc) ? "chooses again" : "cannot be interrupted now";
                    break;
                case Fallback::mask:
                {
                    const bool masked = masking_ && watchdog_.add_mask(now.key, firing.selector, now.time);
                    const bool dropped = host.drop_schedule(npc);
                    outcome = masked ? (dropped ? "selector left out, chooses again" : "selector left out")
                                     : (dropped ? "chooses again, no selector to leave out"
                                                : "cannot be interrupted now");
                    break;
                }
                case Fallback::prefer:
                    if (!host.schedule_record(npc, firing.schedule))
                        outcome = "the preferred schedule is not available";
                    else
                    {
                        watchdog_.set_preferred(now.key, firing.schedule);
                        if (host.drop_schedule(npc))
                            outcome = "takes the preferred schedule";
                        else
                        {
                            watchdog_.set_preferred(now.key, -1);
                            outcome = "cannot be interrupted now";
                        }
                    }
                    break;
                default:
                    outcome = "no step applies";
                    break;
                }
        }
        {
            Event event;
            event.kind = "watchdog.fired";
            event.source = now.handle;
            event.at(Vec3{now.origin[0], now.origin[1], now.origin[2]});
            event.set("step", static_cast<double>(firing.rung + 1)).set("schedule", now.schedule);
            event.set("detector", std::string_view(firing.id))
                .set("request", std::string_view(name_of(firing.request)))
                .set("fallback", std::string_view(name_of(firing.fallback)))
                .set("selector", std::string_view(firing.selector))
                .set("outcome", std::string_view(outcome));
            host.kernel().publish(std::move(event));
        }
        if (settings.log_each_firing)
        {
            const std::vector<std::string>& schedules = host.build().schedules;
            const char* const schedule =
                now.schedule >= 0 && static_cast<std::size_t>(now.schedule) < schedules.size()
                    ? schedules[static_cast<std::size_t>(now.schedule)].c_str()
                    : "none";
            plugin::log("watchdog: %s, NPC %x, step %u, schedule %s, selector %s: %s", firing.id.c_str(), now.handle,
                        firing.rung + 1, schedule, firing.selector.empty() ? "unknown" : firing.selector.c_str(),
                        outcome);
        }
    }

    // Everything of the watchdog that script can read, write and call.
    void register_entries(Host& host)
    {
        Registry& registry = host.registry();
        std::string error;
        const auto key_of = [&host](std::uint64_t who) {
            return reinterpret_cast<std::uint64_t>(host.npc(static_cast<std::uint32_t>(who)));
        };
        const auto add = [&](auto item) {
            if (!registry.add("member", std::move(item), error))
                plugin::warn("registry: %s", error.c_str());
        };

        Property act;
        act.name = "watchdog.act";
        act.about = "true: the watchdog makes a stuck NPC choose again; false: it only watches and counts";
        act.kind = Value::Kind::boolean;
        act.get = [this](std::uint64_t, Value& out, std::string&) {
            out = Value::flag(watchdog_.settings().act);
            return true;
        };
        act.set = [&host](std::uint64_t, const Value& in, std::string& why) {
            return host.set_setting(kFile, "/mode", Value::str(in.boolean ? "act" : "observe"), why);
        };
        add(std::move(act));

        Property tracked;
        tracked.name = "watchdog.tracked";
        tracked.about = "how many NPCs the watchdog follows";
        tracked.kind = Value::Kind::number;
        tracked.get = [this](std::uint64_t, Value& out, std::string&) {
            out = Value::num(static_cast<double>(watchdog_.tracked()));
            return true;
        };
        tracked.read_only = "an NPC is followed from its first decision until it is destroyed; the count follows "
                            "the game";
        add(std::move(tracked));

        Property fired;
        fired.name = "watchdog.fired";
        fired.about = "firings per detector since the settings were read, as a table detector to count";
        fired.kind = Value::Kind::table;
        fired.get = [this](std::uint64_t, Value& out, std::string&) {
            out = Value::object();
            const std::vector<Detector>& detectors = watchdog_.settings().detectors;
            for (std::size_t i = 0; i < detectors.size() && i < watchdog_.fired().size(); ++i)
                out.set(detectors[i].id, Value::num(static_cast<double>(watchdog_.fired()[i])));
            return true;
        };
        fired.read_only = "it is a record of what happened; the command watchdog.reset starts every count again";
        add(std::move(fired));

        Property masks;
        masks.name = "watchdog.masked";
        masks.about = "whether selectors are left out for this NPC at the moment; set false to lift them";
        masks.scope = Scope::soldier;
        masks.kind = Value::Kind::boolean;
        masks.get = [this, key_of](std::uint64_t who, Value& out, std::string& why) {
            const std::uint64_t key = key_of(who);
            if (!key)
            {
                why = "no such NPC";
                return false;
            }
            out = Value::flag(watchdog_.has_masks(key));
            return true;
        };
        masks.set = [this, key_of](std::uint64_t who, const Value& in, std::string& why) {
            const std::uint64_t key = key_of(who);
            if (!key || in.boolean)
            {
                why = key ? "a mask is made with the command watchdog.mask, which names the selector" : "no such NPC";
                return false;
            }
            watchdog_.clear_masks(key);
            return true;
        };
        add(std::move(masks));

        RegistryEntry mask;
        mask.name = "watchdog.mask";
        mask.about = "leaves 1 selector out of this NPC's choices for the mask time of the settings";
        mask.command = true;
        mask.params = {Param{"npc", Value::Kind::entity, false, "the NPC"},
                       Param{"selector", Value::Kind::text, false, "selector name"}};
        mask.result = Value::Kind::boolean;
        mask.call = [this, &host, key_of](const Value& args, Value& out, std::string& why) {
            const std::uint64_t key = key_of(args.entity_or("npc", kNoHandle));
            if (!key)
            {
                why = "no such NPC";
                return false;
            }
            // False is an answer: the selector is protected or unknown, or masking is off.
            out = Value::flag(masking_ && watchdog_.add_mask(key, args.text_or("selector", ""), host.time()));
            return true;
        };
        add(std::move(mask));

        RegistryEntry prefer;
        prefer.name = "watchdog.prefer";
        prefer.about = "makes the NPC's next choice this schedule, once";
        prefer.command = true;
        prefer.params = {Param{"npc", Value::Kind::entity, false, "the NPC"},
                         Param{"schedule", Value::Kind::text, false, "schedule name, see core.schedules"}};
        prefer.result = Value::Kind::boolean;
        prefer.call = [this, &host, key_of](const Value& args, Value& out, std::string& why) {
            const std::uint64_t key = key_of(args.entity_or("npc", kNoHandle));
            const int schedule = host.build().schedule(args.text_or("schedule", ""));
            if (!key || schedule < 0)
            {
                why = key ? "there is no schedule of that name" : "no such NPC";
                return false;
            }
            watchdog_.set_preferred(key, schedule);
            out = Value::flag(host.drop_schedule(reinterpret_cast<void*>(key)));
            return true;
        };
        add(std::move(prefer));

        RegistryEntry is_protected;
        is_protected.name = "watchdog.protected";
        is_protected.about = "whether a selector is never masked";
        is_protected.params = {Param{"selector", Value::Kind::text, false, "selector name"}};
        is_protected.result = Value::Kind::boolean;
        is_protected.call = [this](const Value& args, Value& out, std::string&) {
            out = Value::flag(watchdog_.is_protected(args.text_or("selector", "")));
            return true;
        };
        add(std::move(is_protected));

        RegistryEntry reset;
        reset.name = "watchdog.reset";
        reset.about = "forgets every NPC's history and starts the firing counts again";
        reset.command = true;
        reset.call = [this](const Value&, Value&, std::string&) {
            watchdog_.configure(watchdog_.settings());
            chosen_.clear();
            return true;
        };
        add(std::move(reset));

        registry.describe_event("member",
                                EventDoc{"watchdog.fired",
                                         "a detector found an NPC stuck in a bad outcome and took a step",
                                         {Param{"detector", Value::Kind::text, false, "detector id"},
                                          Param{"step", Value::Kind::number, false, "step of its ladder, from 1"},
                                          Param{"request", Value::Kind::text, false, "what a planner was asked"},
                                          Param{"fallback", Value::Kind::text, false, "what was done otherwise"},
                                          Param{"selector", Value::Kind::text, false, "selector that led here"},
                                          Param{"outcome", Value::Kind::text, false, "what happened"}}});
    }

    void summary(double time)
    {
        const WatchdogSettings& settings = watchdog_.settings();
        if (settings.summary_seconds <= 0)
            return;
        // Game time starts again with a level.
        if (last_summary_ < 0 || time < last_summary_)
            last_summary_ = time;
        if (time - last_summary_ < settings.summary_seconds)
            return;
        last_summary_ = time;
        std::uint64_t total = 0;
        std::string line;
        for (std::size_t i = 0; i < settings.detectors.size(); ++i)
        {
            total += watchdog_.fired()[i];
            line += (line.empty() ? "" : ", ") + settings.detectors[i].id + " " + std::to_string(watchdog_.fired()[i]);
        }
        if (total == reported_)
            return;
        reported_ = total;
        plugin::log("watchdog: %zu NPCs watched. Firings so far: %s", watchdog_.tracked(), line.c_str());
    }

    struct AimReading
    {
        float free = -1, target = -1;
        double time = 0;
    };
    static constexpr std::string_view kAimRay = "aim.ray";
    static constexpr std::string_view kRemoved = "npc.removed";

    // Asks for the aim readings only while a detector uses them. `host` may be null when nothing is watched.
    void watch_aim(Host* host, bool wanted)
    {
        if (wanted == watching_aim_)
            return;
        Host* const use = host ? host : host_;
        if (!use)
            return;
        if (wanted)
            use->kernel().watch(kAimRay);
        else
            use->kernel().unwatch(kAimRay);
        watching_aim_ = wanted;
        host_ = wanted ? use : nullptr;
        if (!wanted)
            aim_.clear();
    }

    Host* host_ = nullptr;
    bool watching_aim_ = false;
    std::unordered_map<Handle, AimReading> aim_;
    Watchdog watchdog_;
    bool configured_ = false;
    bool masking_ = false;
    bool protect_reported_ = false;
    std::uint32_t handle_at_ = 0;
    std::unordered_map<std::uint64_t, Chosen> chosen_;
    std::vector<Firing> firings_;
    double last_summary_ = -1;
    std::uint64_t reported_ = 0;
};
} // namespace

Module* member_module()
{
    static Member module;
    return &module;
}
} // namespace npci

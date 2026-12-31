#include "clips_core.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <set>
#include <utility>

#include "../repertoire/clip_facts.hpp"
#include "number_fields.hpp"

namespace npci
{
namespace
{
constexpr double kDegrees = 57.295779513082321;

bool same_name(std::string_view a, std::string_view b)
{
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

double turn_between(double from, double to)
{
    return std::remainder(to - from, 360.0);
}

double heading_of(const Vec3& from, const Vec3& to)
{
    return std::atan2(static_cast<double>(to.y - from.y), static_cast<double>(to.x - from.x)) * kDegrees;
}

bool read_clip(const Json& object, const std::string& where, Clip& out, Problems& problems)
{
    if (!text(object, "name", out.name) || out.name.empty() || !text(object, "rig", out.rig))
    {
        problems.push_back(where + ": \"name\" or \"rig\" is missing");
        return false;
    }
    out.uses = texts(object, "uses");
    flag(object, "crouched", out.crouched);
    flag(object, "loop", out.loop);
    flag(object, "aims", out.aims);
    if (out.uses.empty())
    {
        problems.push_back(where + ": \"uses\" is missing");
        return false;
    }
    return read_numbers(object,
                        {{"seconds", &out.seconds, NumberRule::above_zero},
                         {"muzzle_low", &out.muzzle_low, NumberRule::any},
                         {"muzzle_high", &out.muzzle_high, NumberRule::any},
                         {"hip", &out.hip, NumberRule::any},
                         {"head", &out.head, NumberRule::any},
                         {"speed", &out.speed},
                         {"turn", &out.turn, NumberRule::any},
                         {"forward", &out.forward, NumberRule::any},
                         {"left", &out.left, NumberRule::any}},
                        {"name", "rig", "uses", "crouched", "loop", "aims"}, where, problems);
}

bool wanted_text(const Json& object, const char* name, std::string& out, Problems& problems)
{
    if (text(object, name, out) && !out.empty())
        return true;
    problems.push_back(std::string("actuation: \"") + name + "\" is missing");
    return false;
}

// The scripts know what a row means, here only its form is checked.
bool read_hit_rules(const Json& rows, std::vector<std::string>& out, Problems& problems)
{
    if (!rows.IsArray())
    {
        problems.push_back("actuation: \"hit_rules\" is not a list");
        return false;
    }
    bool good = true;
    for (rapidjson::SizeType i = 0; i < rows.Size(); ++i)
    {
        const std::string where = "hit_rules " + std::to_string(i);
        const Json& row = rows[i];
        std::string does;
        if (!row.IsObject() || !text(row, "does", does) ||
            (does != "head" && does != "gib" && does != "burn" && does != "death"))
        {
            problems.push_back(where + ": \"does\" is not head, gib, burn or death");
            good = false;
            continue;
        }
        report_unknown_keys(row,
                            {"about", "does", "weapons", "except", "classes", "flags", "head", "titan", "living", "share",
                             "within", "chance", "adds", "removes", "effect", "attach", "sound", "seconds"},
                            where, problems);
        std::string lines;
        const auto add = [&lines](const char* name, const std::string& values) {
            if (!values.empty())
                lines += std::string(name) + ' ' + values + '\n';
        };
        add("does", does);
        for (const char* const name : {"weapons", "except", "classes", "flags", "adds", "removes"})
        {
            std::string words;
            for (const std::string& word : texts(row, name))
                words += (words.empty() ? "" : " ") + word;
            add(name, words);
        }
        for (const char* const name : {"effect", "attach", "sound"})
        {
            std::string word;
            text(row, name, word);
            add(name, word);
        }
        for (const char* const name : {"head", "titan", "living"})
        {
            bool on = false;
            flag(row, name, on);
            if (on)
                add(name, "1");
        }
        for (const char* const name : {"share", "within", "chance", "seconds"})
            if (const Json* const value = member(row, name))
            {
                if (value->IsNumber() && value->GetDouble() >= 0)
                    add(name, std::to_string(value->GetDouble()));
                else
                {
                    problems.push_back(where + ": \"" + name + "\" is not a number from 0 on");
                    good = false;
                }
            }
        out.push_back(std::move(lines));
    }
    return good;
}
} // namespace

bool Clip::has_use(std::string_view use) const
{
    return std::find(uses.begin(), uses.end(), use) != uses.end();
}

bool read_clip_settings(std::string_view text_in, ClipSettings& out, Problems& problems)
{
    rapidjson::Document document;
    if (!open_settings(text_in, "npc-intellect-patrol-animation-v1", document, problems))
        return false;
    ClipSettings read;
    bool good = read_numbers(document,
                             {{"seconds_tolerance", &read.seconds_tolerance, NumberRule::above_zero},
                              {"lowered_below", &read.lowered_below, NumberRule::any},
                              {"still_speed", &read.still_speed},
                              {"speed_weight", &read.speed_weight},
                              {"relaxed_low", &read.relaxed_low, NumberRule::any},
                              {"relaxed_high", &read.relaxed_high, NumberRule::any},
                              {"turn_least", &read.turn_least},
                              {"turn_tolerance", &read.turn_tolerance},
                              {"corner_near", &read.corner_near},
                              {"corner_far_share", &read.corner_far_share, NumberRule::above_zero},
                              {"corner_height", &read.corner_height, NumberRule::above_zero},
                              {"turn_timeout", &read.turn_timeout, NumberRule::above_zero}},
                             {"format", "about", "measured", "clips", "signals", "signal_speed_share"},
                             "patrol-animation", problems);
    // Newer than the first data files: without it a man on his way shows no signals.
    if (member(document, "signal_speed_share") &&
        (!real(document, "signal_speed_share", read.signal_speed_share) || read.signal_speed_share < 0))
    {
        problems.push_back("patrol-animation: \"signal_speed_share\" is no share");
        good = false;
    }
    if (const Json* const signals = member(document, "signals"))
    {
        if (!signals->IsObject())
        {
            problems.push_back("patrol-animation: \"signals\" is not a list of names");
            return false;
        }
        for (auto at = signals->MemberBegin(); at != signals->MemberEnd(); ++at)
        {
            if (!at->value.IsString() || at->value.GetStringLength() == 0)
            {
                problems.push_back(std::string("patrol-animation: signal ") + at->name.GetString() +
                                   " names no other signal");
                good = false;
                continue;
            }
            read.signals.emplace(at->name.GetString(), at->value.GetString());
        }
    }
    const Json* const clips = member(document, "clips");
    if (!clips || !clips->IsArray())
    {
        problems.push_back("patrol-animation: \"clips\" is missing");
        return false;
    }
    for (rapidjson::SizeType i = 0; i < clips->Size(); ++i)
    {
        Clip clip;
        if (read_clip((*clips)[i], "clip " + std::to_string(i + 1), clip, problems))
            read.clips.push_back(std::move(clip));
        else
            good = false;
    }
    if (good)
        out = std::move(read);
    return good;
}

std::string_view plain_clip_name(std::string_view name)
{
    const std::size_t folder = name.find_last_of("\\/");
    if (folder != name.npos)
        name.remove_prefix(folder + 1);
    constexpr std::string_view ending = ".rseq";
    if (name.size() > ending.size() && same_name(name.substr(name.size() - ending.size()), ending))
        name.remove_suffix(ending.size());
    return name;
}

namespace
{
// Lower case, and 1 kind of slash: ported files are named with either.
std::string folded_path(std::string_view in)
{
    std::string made(in);
    for (char& letter : made)
        letter = letter == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
    return made;
}
} // namespace

SequenceSearch::SequenceSearch(std::string_view wanted)
    : wanted_(folded_path(wanted)), has_folder_(wanted_.find('/') != wanted_.npos)
{
    // Without a folder the file ending says nothing more than the name.
    if (!has_folder_)
        wanted_ = std::string(plain_clip_name(wanted_));
}

bool SequenceSearch::offer(std::string_view name)
{
    if (wanted_.empty())
        return true;
    const std::string folded = folded_path(name);
    if (folded == wanted_)
    {
        found_ = name;
        return true;
    }
    if (found_.empty() && !has_folder_ && plain_clip_name(folded) == wanted_)
        found_ = name;
    return false;
}

void ModelClips::build(const ClipSettings& settings, const std::vector<ModelSequence>& model)
{
    clips_.clear();
    refused_.clear();
    std::multimap<std::string, const ModelSequence*> by_name;
    const auto lower = [](std::string_view in) {
        std::string made(in);
        for (char& letter : made)
            letter = static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
        return made;
    };
    for (const ModelSequence& sequence : model)
        by_name.emplace(lower(plain_clip_name(sequence.name)), &sequence);
    for (const Clip& clip : settings.clips)
    {
        const auto range = by_name.equal_range(lower(clip.name));
        if (range.first == range.second)
            continue;
        const ModelSequence* found = nullptr;
        for (auto at = range.first; at != range.second && !found; ++at)
            if (std::abs(at->second->seconds - clip.seconds) <= settings.seconds_tolerance)
                found = at->second;
        if (found)
            clips_.push_back({&clip, found->name, found->index});
        else
            refused_.push_back(clip.name);
    }
}

bool ModelClips::can(std::string_view use) const
{
    return std::any_of(clips_.begin(), clips_.end(), [&](const ModelClip& at) { return at.clip->has_use(use); });
}

const ModelClip* ModelClips::by_sequence(int sequence) const
{
    for (const ModelClip& at : clips_)
        if (at.sequence == sequence)
            return &at;
    return nullptr;
}

const ModelClip* ModelClips::choose(const ClipWish& wish, const ClipSettings& settings) const
{
    const bool still = wish.speed < settings.still_speed;
    const auto same_movement = [&](const Clip& clip) {
        return clip.crouched == wish.crouched && (clip.speed < settings.still_speed) == still;
    };
    const ModelClip* best = nullptr;
    double best_cost = 0;
    for (const ModelClip& at : clips_)
    {
        const Clip& clip = *at.clip;
        if (!clip.has_use(wish.use))
            continue;
        double cost = 0;
        if (wish.use == "lowered")
        {
            // A clip with an aim layer would point the weapon at the target again.
            if (!same_movement(clip) || !clip.loop || clip.aims || clip.muzzle_high > settings.lowered_below)
                continue;
            // Compared with how the same model stands or moves when it aims.
            double nearest = -1;
            for (const ModelClip& other : clips_)
                if (other.clip->has_use("aimed") && same_movement(*other.clip))
                {
                    const double away =
                        std::hypot(clip.hip - other.clip->hip, clip.head - other.clip->head);
                    nearest = nearest < 0 ? away : std::min(nearest, away);
                }
            cost = std::max(0.0, nearest) +
                   (still ? 0.0 : settings.speed_weight * std::abs(clip.speed - wish.speed));
        }
        else if (wish.use == "relaxed_walk")
        {
            if (!clip.loop || clip.aims || clip.muzzle_low < settings.relaxed_low ||
                clip.muzzle_high > settings.relaxed_high)
                continue;
            cost = settings.speed_weight * std::abs(clip.speed - wish.speed);
        }
        else if (clip.crouched != wish.crouched)
            continue;
        else if (clip.speed >= settings.still_speed)
        {
            // It would carry a standing man away.
            if (still)
                continue;
            cost = settings.speed_weight * std::abs(clip.speed - wish.speed);
        }
        else if (!still)
            // Standing is as far off as his speed.
            cost = settings.speed_weight * wish.speed;
        if (!best || cost < best_cost)
        {
            best = &at;
            best_cost = cost;
        }
    }
    return best;
}

const ModelClip* ModelClips::choose_turn(std::string_view use, double degrees, const ClipSettings& settings) const
{
    const ModelClip* best = nullptr;
    double best_miss = settings.turn_tolerance;
    for (const ModelClip& at : clips_)
    {
        if (!at.clip->has_use(use))
            continue;
        const double miss = std::abs(turn_between(at.clip->turn, degrees));
        if (miss <= best_miss && (!best || miss < best_miss))
        {
            best = &at;
            best_miss = miss;
        }
    }
    return best;
}

CornerTurn::Output CornerTurn::step(const Input& input, const ModelClips& clips, const ClipSettings& settings)
{
    Output out;
    if (!input.relaxed || (phase_ != Phase::walking && input.now < began_))
    {
        // The first suspicion ends it at once.
        out.stop = phase_ != Phase::walking && input.playing;
        *this = CornerTurn();
        return out;
    }
    const auto start = [&](Phase phase, const ModelClip& clip, double yaw) {
        phase_ = phase;
        began_ = input.now;
        until_ = input.now + clip.clip->seconds + settings.turn_timeout;
        out.play = &clip;
        out.yaw = yaw;
    };
    if (phase_ != Phase::walking)
    {
        if (input.now > until_)
        {
            out.stop = input.playing;
            phase_ = Phase::walking;
            return out;
        }
        if (input.playing || input.now <= began_)
            return out;
        if (phase_ == Phase::stopping)
        {
            // The stop clip already made the turn, so the start goes straight on.
            if (const ModelClip* const go = clips.choose_turn("turn_start", 0, settings))
            {
                start(Phase::starting, *go, input.heading);
                return out;
            }
        }
        phase_ = Phase::walking;
        return out;
    }
    if (input.corner_id != done_)
    {
        // On its way to the outgoing corner the route is the game's own again.
        if (outgoing_ != kNoHandle && input.corner_id == outgoing_)
        {
            outgoing_ = kNoHandle;
            done_ = kNoHandle;
        }
    }
    if (input.corner_id == kNoHandle || input.next_id == kNoHandle || input.corner_id == done_)
        return out;
    const double leaving = heading_of(input.corner, input.next);
    const double turn = turn_between(input.heading, leaving);
    if (std::abs(turn) < settings.turn_least)
        return out;
    const ModelClip* const stop = clips.choose_turn("turn_stop", turn, settings);
    if (!stop)
        return out;
    const double away = distance_2d(input.at, input.corner);
    const double covers = std::hypot(stop->clip->forward, stop->clip->left) * settings.corner_far_share;
    if (away < settings.corner_near || away > covers ||
        std::abs(input.at.z - input.corner.z) > settings.corner_height)
        return out;
    done_ = input.corner_id;
    outgoing_ = input.next_id;
    start(Phase::stopping, *stop, turn_between(stop->clip->turn, leaving));
    return out;
}

bool may_salute(const SaluteFacts& facts, const SaluteSettings& settings)
{
    return facts.relaxed && !facts.threatened && facts.signals && facts.has_clip && facts.same_team &&
           facts.distance <= settings.distance && std::abs(facts.off_facing) <= settings.facing_degrees;
}

bool SaluteMemory::step(double now, Handle soldier, std::uint64_t squad, Handle player, bool may, Random& random,
                        const SaluteSettings& settings)
{
    Row& row = rows_[soldier];
    if (!may || player == kNoHandle)
    {
        row.player = kNoHandle;
        return false;
    }
    if (row.player != player)
    {
        row.player = player;
        row.at = now + random.range(settings.notice_min_s, settings.notice_max_s);
        row.decided = now < row.next || !random.chance(settings.chance);
        return false;
    }
    if (row.decided || now < row.at)
        return false;
    row.decided = true;
    if (squad != 0)
    {
        double& next = squads_[squad];
        if (now < next)
            return false;
        next = now + settings.squad_pause_s;
    }
    row.next = now + settings.soldier_pause_s;
    return true;
}

void SaluteMemory::forget(Handle soldier)
{
    rows_.erase(soldier);
}

void SaluteMemory::clear()
{
    rows_.clear();
    squads_.clear();
}

double SaluteMemory::next(Handle soldier) const
{
    const auto at = rows_.find(soldier);
    return at == rows_.end() ? 0 : at->second.next;
}

Handle SaluteMemory::greeting(Handle soldier) const
{
    const auto at = rows_.find(soldier);
    return at == rows_.end() ? kNoHandle : at->second.player;
}

void SaluteMemory::set_next(Handle soldier, double at)
{
    Row& row = rows_[soldier];
    row.next = at;
    row.player = kNoHandle; // the meeting is judged again
}

std::string outranked(const std::vector<ActionRow>& rows, std::string_view running, std::string_view action)
{
    const auto row_of = [&rows](std::string_view wanted) {
        return std::find_if(rows.begin(), rows.end(), [wanted](const ActionRow& row) {
            return std::find(row.actions.begin(), row.actions.end(), wanted) != row.actions.end();
        });
    };
    if (running.empty() || running == action)
        return {};
    auto held = row_of(running), asked = row_of(action);
    held = held == rows.end() ? row_of(kPlainAction) : held;
    asked = asked == rows.end() ? row_of(kPlainAction) : asked;
    if (asked < held || (asked == held && (held == rows.end() || !held->keeps)))
        return {};
    return std::string(action) + (asked == held ? " does not take the place of " : " is less important than ") +
           std::string(running);
}

bool kept(const std::vector<ActionRow>& rows, std::string_view action)
{
    return !action.empty() && std::any_of(rows.begin(), rows.end(), [action](const ActionRow& row) {
        return row.keeps && std::find(row.actions.begin(), row.actions.end(), action) != row.actions.end();
    });
}

namespace
{
// Newer than the first data files: without it every action takes the place of any other.
bool read_priorities(const Json& document, std::vector<ActionRow>& out, Problems& problems)
{
    const Json* const rows = member(document, "priorities");
    if (!rows)
        return true;
    if (!rows->IsArray())
    {
        problems.push_back("actuation: \"priorities\" is no list");
        return false;
    }
    bool good = true;
    std::set<std::string> seen;
    for (const Json& entry : rows->GetArray())
    {
        ActionRow row;
        report_unknown_keys(entry, {"actions", "keeps"}, "priorities", problems);
        if (entry.IsObject())
        {
            row.actions = texts(entry, "actions");
            flag(entry, "keeps", row.keeps);
        }
        if (row.actions.empty())
        {
            problems.push_back("actuation: a row of \"priorities\" names no actions");
            good = false;
        }
        for (const std::string& action : row.actions)
            if (!seen.insert(action).second)
            {
                problems.push_back("actuation: \"priorities\" names " + action + " twice");
                good = false;
            }
        out.push_back(std::move(row));
    }
    return good;
}
} // namespace

bool read_actuation_settings(std::string_view text_in, ActuationSettings& out, Problems& problems)
{
    rapidjson::Document document;
    if (!open_settings(text_in, "npc-intellect-actuation-v1", document, problems))
        return false;
    ActuationSettings read;
    bool good = read_numbers(document,
                             {{"leg_retry_s", &read.leg_retry_s, NumberRule::above_zero},
                              {"leg_give_up_s", &read.leg_give_up_s, NumberRule::above_zero},
                              {"arrive_height", &read.arrive_height, NumberRule::above_zero},
                              {"moving_speed", &read.moving_speed, NumberRule::above_zero},
                              {"lane_step_s", &read.lane_step_s},
                              {"lane_active_s", &read.lane_active_s, NumberRule::above_zero},
                              {"clip_blend_s", &read.clip_blend_s},
                              {"lie_wait_s", &read.lie_wait_s},
                              {"reaction_blend_s", &read.reaction_blend_s},
                              {"reaction_skip_s", &read.reaction_skip_s},
                              {"way_step_s", &read.way_step_s, NumberRule::above_zero},
                              {"way_spare", &read.way_spare},
                              {"upright_least", &read.upright_least, NumberRule::share},
                              {"turn_degrees", &read.turn_degrees, NumberRule::above_zero},
                              {"turn_retry_s", &read.turn_retry_s, NumberRule::above_zero},
                              {"look_importance", &read.look_importance, NumberRule::share},
                              {"look_ramp_s", &read.look_ramp_s},
                              {"part_every_s", &read.part_every_s},
                              {"ray_step", &read.ray_step, NumberRule::above_zero}},
                             {"format", "about", "leg_fallback", "leg_fallback_combat",
                              "salute_condition", "can_shoot_condition", "friend_in_way_condition", "grenade_schedule", "melee_schedule", "long_bursts", "aim_model",
                              "patrol_turns", "salute", "captain", "turn_schedule", "fighting_leg", "way_clips", "script_jobs",
                              "disabled_clips", "hit_rules", "deadly_events", "body_event", "body_bones", "spare_actions", "priorities",
                              "corner", "ended_clips_fade", "alert_idle", "own_behavior_without", "mechanical_lacks",
                              "height_point", "upright"},
                             "actuation", problems);
    good = read_priorities(document, read.priorities, problems) && good;
    read.own_behavior_without = texts(document, "own_behavior_without");
    read.upright = texts(document, "upright");
    good = wanted_text(document, "height_point", read.height_point, problems) && good;
    for (const std::string& name : texts(document, "mechanical_lacks"))
        if (const auto known = mechanic_named(name))
            read.mechanical_lacks.add(*known);
        else
        {
            problems.push_back("mechanical_lacks: nobody knows " + name);
            good = false;
        }
    good = wanted_text(document, "leg_fallback", read.leg_fallback, problems) && good;
    good = wanted_text(document, "leg_fallback_combat", read.leg_fallback_combat, problems) && good;
    good = wanted_text(document, "salute_condition", read.salute_condition, problems) && good;
    good = wanted_text(document, "can_shoot_condition", read.can_shoot_condition, problems) && good;
    good = wanted_text(document, "friend_in_way_condition", read.friend_in_way_condition, problems) && good;
    good = wanted_text(document, "grenade_schedule", read.grenade_schedule, problems) && good;
    good = wanted_text(document, "melee_schedule", read.melee_schedule, problems) && good;
    good = wanted_text(document, "turn_schedule", read.turn_schedule, problems) && good;
    // Newer than the first data files: without it nothing guards a step out from a corner.
    if (const Json* const corner = member(document, "corner"))
    {
        report_unknown_keys(*corner, {"about", "inside", "looks", "out", "throws", "shoots", "back"}, "corner",
                            problems);
        if (corner->IsObject())
            for (const char* const step : kCornerSteps)
                read.corner[step] = texts(*corner, step);
    }
    flag(document, "long_bursts", read.long_bursts);
    flag(document, "aim_model", read.aim_model);
    flag(document, "patrol_turns", read.patrol_turns);
    flag(document, "ended_clips_fade", read.ended_clips_fade);
    flag(document, "alert_idle", read.alert_idle);
    const Json* const salute = member(document, "salute");
    if (!salute)
    {
        problems.push_back("actuation: \"salute\" is missing");
        return false;
    }
    good = read_numbers(*salute,
                        {{"distance", &read.salute.distance, NumberRule::above_zero},
                         {"facing_degrees", &read.salute.facing_degrees, NumberRule::above_zero},
                         {"chance", &read.salute.chance, NumberRule::share},
                         {"soldier_pause_s", &read.salute.soldier_pause_s},
                         {"squad_pause_s", &read.salute.squad_pause_s},
                         {"notice_min_s", &read.salute.notice_min_s, NumberRule::above_zero},
                         {"notice_max_s", &read.salute.notice_max_s, NumberRule::above_zero}},
                        {"about"}, "salute", problems) &&
           good;
    // Both are newer than the first data files: without them the soldiers move and take hits as before.
    if (const Json* const fighting = member(document, "fighting_leg"))
    {
        good = read_numbers(*fighting,
                            {{"range_share", &read.fighting.range_share},
                             {"asked_share", &read.fighting.asked_share}},
                            {"about", "backward", "run", "sprints", "turning_start"}, "fighting_leg", problems) &&
               good;
        flag(*fighting, "turning_start", read.fighting.turning_start);
        good = wanted_text(*fighting, "backward", read.fighting.backward, problems) && good;
        good = wanted_text(*fighting, "run", read.fighting.run, problems) && good;
        read.fighting.sprints = texts(*fighting, "sprints");
    }
    // Newer still: without it the game puts every clip on as it always did.
    if (const Json* const fits = member(document, "way_clips"))
    {
        flag(*fits, "on", read.way_clips.on);
        const Json* const groups = member(*fits, "groups");
        if (groups && groups->IsArray())
            for (const Json& entry : groups->GetArray())
            {
                WayClipSettings::Group group;
                if (!entry.IsObject() || !text(entry, "blend", group.blend) || group.blend.empty())
                {
                    problems.push_back("actuation: a group of way_clips needs \"blend\", an activity");
                    good = false;
                    continue;
                }
                group.clips = texts(entry, "clips");
                read.way_clips.groups.push_back(std::move(group));
            }
    }
    if (const Json* const jobs = member(document, "script_jobs"))
    {
        report_unknown_keys(*jobs,
                            {"about", "watch_hits", "hit_event", "stand_down", "synced_melee", "ride", "rappel", "ride_event",
                             "hold_death", "death_event", "let_die", "disable", "get_up",
                             "drop_weapon", "take_up_weapon", "weapon_event", "lead_event", "hold_kill", "hackable",
                             "hit_rule"},
                            "script_jobs", problems);
        good = wanted_text(*jobs, "watch_hits", read.jobs.watch_hits, problems) && good;
        good = wanted_text(*jobs, "hit_event", read.jobs.hit_event, problems) && good;
        good = wanted_text(*jobs, "stand_down", read.jobs.stand_down, problems) && good;
        good = wanted_text(*jobs, "synced_melee", read.jobs.synced_melee, problems) && good;
        good = wanted_text(*jobs, "ride", read.jobs.ride, problems) && good;
        good = wanted_text(*jobs, "ride_event", read.jobs.ride_event, problems) && good;
        // Newer than the first data files. Without a job only what it does is refused.
        text(*jobs, "rappel", read.jobs.rappel);
        text(*jobs, "hold_death", read.jobs.hold_death);
        text(*jobs, "death_event", read.jobs.death_event);
        text(*jobs, "let_die", read.jobs.let_die);
        text(*jobs, "disable", read.jobs.disable);
        text(*jobs, "get_up", read.jobs.get_up);
        text(*jobs, "drop_weapon", read.jobs.drop_weapon);
        text(*jobs, "take_up_weapon", read.jobs.take_up_weapon);
        text(*jobs, "weapon_event", read.jobs.weapon_event);
        text(*jobs, "lead_event", read.jobs.lead_event);
        text(*jobs, "hold_kill", read.jobs.hold_kill);
        text(*jobs, "hackable", read.jobs.hackable);
        text(*jobs, "hit_rule", read.jobs.hit_rule);
    }
    read.disabled_clips = texts(document, "disabled_clips");
    if (const Json* const rules = member(document, "hit_rules"))
        good = read_hit_rules(*rules, read.hit_rules, problems) && good;
    read.deadly_events = texts(document, "deadly_events");
    text(document, "body_event", read.body_event);
    read.body_bones = texts(document, "body_bones");
    read.spare_actions = texts(document, "spare_actions");
    const Json* const captain = member(document, "captain");
    if (!captain)
    {
        problems.push_back("actuation: \"captain\" is missing");
        return false;
    }
    report_unknown_keys(*captain, {"about", "row", "health", "shield", "weapon", "ai_settings"}, "captain",
                        problems);
    good = wanted_text(*captain, "row", read.captain.row, problems) && good;
    good = wanted_text(*captain, "health", read.captain.health, problems) && good;
    good = wanted_text(*captain, "shield", read.captain.shield, problems) && good;
    good = wanted_text(*captain, "weapon", read.captain.weapon, problems) && good;
    good = wanted_text(*captain, "ai_settings", read.captain.ai_settings, problems) && good;
    if (good)
        out = std::move(read);
    return good;
}

const CaptainValue* CaptainRecord::find(std::string_view name) const
{
    const auto at = values.find(name);
    return at == values.end() ? nullptr : &at->second;
}

bool read_captain_record(std::string_view text_in, CaptainRecord& out, Problems& problems)
{
    rapidjson::Document document;
    if (!open_settings(text_in, "npc-intellect-captain-v1", document, problems))
        return false;
    report_unknown_keys(document, {"format", "about", "values"}, "captain", problems);
    const Json* const values = member(document, "values");
    if (!values || !values->IsObject())
    {
        problems.push_back("captain: \"values\" is missing");
        return false;
    }
    CaptainRecord read;
    bool good = true;
    for (const auto& entry : json_members(*values))
    {
        const std::string name(entry.name.GetString(), entry.name.GetStringLength());
        CaptainValue value;
        const bool has = real(entry.value, "value", value.value) || text(entry.value, "value", value.words);
        text(entry.value, "block", value.block);
        report_unknown_keys(entry.value, {"value", "file", "key", "block"}, "captain " + name, problems);
        if (!has || !text(entry.value, "file", value.file) || !text(entry.value, "key", value.key))
        {
            problems.push_back("captain: \"" + name + "\" has no value, no file or no key");
            good = false;
            continue;
        }
        read.values.emplace(name, std::move(value));
    }
    if (good)
        out = std::move(read);
    return good;
}

void reference_for(const Placement& begins, const Vec3& body, double yaw, Vec3& at, Vec3& angles)
{
    constexpr double kDegrees = 57.29577951308232;
    const double c = std::cos(yaw / kDegrees), s = std::sin(yaw / kDegrees);
    const double turned[3][3] = {{c, -s, 0}, {s, c, 0}, {0, 0, 1}};
    // The way back from where the body begins to the reference, then on from where it is to begin.
    double turn[3][3] = {}, moved[3] = {body.x, body.y, body.z};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
        {
            for (int k = 0; k < 3; ++k)
                turn[i][j] += turned[i][k] * begins.row[j][k];
            moved[i] -= turn[i][j] * begins.row[j][3];
        }
    at = {static_cast<float>(moved[0]), static_cast<float>(moved[1]), static_cast<float>(moved[2])};
    const double level = std::hypot(turn[0][0], turn[1][0]);
    const bool upright = level > 0.001; // else it points straight up or down and only 1 of 2 turns can be told
    angles = {static_cast<float>(std::atan2(-turn[2][0], level) * kDegrees),
              static_cast<float>((upright ? std::atan2(turn[1][0], turn[0][0]) : std::atan2(-turn[0][1], turn[1][1])) *
                                 kDegrees),
              static_cast<float>(upright ? std::atan2(turn[2][1], turn[2][2]) * kDegrees : 0)};
}
} // namespace npci

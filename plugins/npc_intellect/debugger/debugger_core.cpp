#include "debugger_core.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <type_traits>
#include <utility>

namespace npci
{
namespace
{
constexpr std::string_view kTrace = "trace.";
constexpr std::string_view kGame = "game";

std::string number_text(double value)
{
    if (!std::isfinite(value))
        return "null";
    // 3 digits are finer than a tick and a unit, and keep the file readable.
    char buffer[64];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), std::round(value * 1000) / 1000);
    return std::string(buffer, result.ptr);
}

std::string json_text(std::string_view text)
{
    std::string out = "\"";
    for (const char c : text)
    {
        if (c == '"' || c == '\\')
            (out += '\\') += c;
        else if (static_cast<unsigned char>(c) < 0x20)
        {
            char code[8];
            std::snprintf(code, sizeof(code), "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(c)));
            out += code;
        }
        else
            out += c;
    }
    return out += '"';
}

// Everything about the clips at work, as a JSON list.
std::string layers_json(const std::vector<LayerLook>& layers)
{
    std::string out = "[";
    for (const LayerLook& layer : layers)
    {
        out += (out.size() > 1 ? ",{" : "{") + std::string("\"slot\":") + std::to_string(layer.slot) +
               ",\"clip\":" + json_text(layer.clip) + ",\"weight\":" + number_text(layer.weight) +
               ",\"cycle\":" + number_text(layer.cycle) + ",\"rate\":" + number_text(layer.rate);
        if (layer.fades > 0)
            out += ",\"started\":" + number_text(layer.started) + ",\"fades\":" + number_text(layer.fades);
        out += "}";
    }
    return out + "]";
}

std::string layers_text(const std::vector<LayerLook>& layers)
{
    std::string out;
    for (const LayerLook& layer : layers)
        out += (out.empty() ? "" : ", ") + std::to_string(layer.slot) + " " + layer.clip;
    return out;
}

std::string_view or_game(std::string_view by)
{
    return by.empty() ? kGame : by;
}
} // namespace

// 1 line of the file: a JSON object.
class DebuggerCore::Row
{
  public:
    Row(double now, std::string_view kind) : kind_(kind), now_(now)
    {
    }
    Row& who(std::string text)
    {
        who_ = std::move(text);
        return *this;
    }
    Row& set(std::string_view name, std::string_view text)
    {
        if (!text.empty())
            rest_ += "," + json_text(name) + ":" + json_text(text);
        return *this;
    }
    Row& set(std::string_view name, const char* text)
    {
        return set(name, std::string_view(text));
    }
    Row& set(std::string_view name, double value)
    {
        rest_ += "," + json_text(name) + ":" + number_text(value);
        return *this;
    }
    Row& set(std::string_view name, const std::vector<double>& list)
    {
        rest_ += "," + json_text(name) + ":[";
        for (std::size_t i = 0; i < list.size(); ++i)
            rest_ += (i ? "," : "") + number_text(list[i]);
        rest_ += "]";
        return *this;
    }
    Row& set(std::string_view name, const std::vector<LayerLook>& layers)
    {
        if (!layers.empty())
            rest_ += "," + json_text(name) + ":" + layers_json(layers);
        return *this;
    }
    Row& set(std::string_view name, const Vec3& at)
    {
        rest_ += "," + json_text(name) + ":[" + number_text(at.x) + "," + number_text(at.y) + "," + number_text(at.z) + "]";
        return *this;
    }
    const std::string& kind() const
    {
        return kind_;
    }
    std::string text(std::uint64_t number) const
    {
        return "{\"n\":" + std::to_string(number) + ",\"t\":" + number_text(now_) + ",\"k\":" + json_text(kind_) +
               (who_.empty() ? "" : ",\"npc\":" + who_) + rest_ + "}";
    }
    double now() const
    {
        return now_;
    }

  private:
    std::string kind_, who_, rest_;
    double now_;
};

bool read_debugger_settings(std::string_view text_in, DebuggerSettings& out, Problems& problems)
{
    rapidjson::Document json;
    std::string error;
    if (!parse_json(text_in, json, error))
    {
        problems.push_back("debugger.json: " + error);
        return false;
    }
    report_unknown_keys(json,
                        {"format", "folder", "console", "callers", "leave_out", "npcs", "report_seconds", "report_rows",
                         "every_tick", "models", "shown_layers", "findings"},
                        "debugger.json", problems);
    const auto positive = [&problems](const Json& from, const char* name, double& value) {
        double read = value;
        if (real(from, name, read) && read >= 0)
            value = read;
        else if (member(from, name))
            problems.push_back(std::string("debugger.json: ") + name + " is a number, 0 or more");
    };
    const auto whole = [&](const char* name, auto& value) {
        double read = static_cast<double>(value);
        positive(json, name, read);
        value = static_cast<std::remove_reference_t<decltype(value)>>(read);
    };
    text(json, "folder", out.folder);
    flag(json, "console", out.console);
    whole("callers", out.callers);
    whole("report_rows", out.report_rows);
    whole("shown_layers", out.shown_layers);
    positive(json, "report_seconds", out.report_seconds);
    flag(json, "every_tick", out.every_tick);
    flag(json, "models", out.models);
    out.leave_out = texts(json, "leave_out");
    out.npcs.clear();
    if (const Json* const list = member(json, "npcs"); list && list->IsArray())
        for (const Json& item : list->GetArray())
            if (std::int64_t value = 0; number_of(item, value))
                out.npcs.push_back(value);
            else
                problems.push_back("debugger.json: npcs holds something that is not a number");
    if (const Json* const found = member(json, "findings"); found && found->IsObject())
    {
        report_unknown_keys(*found,
                            {"cut_share", "cut_least_s", "flip_s", "flip_count", "unseen_s", "frozen_s", "reaction_s", "faces", "no_face_s",
                             "reactions", "jump_speed", "jump_least", "slide_speed", "slide_s", "apart", "passive_s", "thrash_s",
                             "thrash_count", "burst_gap_s"},
                            "debugger.json findings", problems);
        positive(*found, "cut_share", out.cut_share);
        positive(*found, "cut_least_s", out.cut_least_s);
        positive(*found, "flip_s", out.flip_s);
        positive(*found, "flip_count", out.flip_count);
        positive(*found, "unseen_s", out.unseen_s);
        positive(*found, "frozen_s", out.frozen_s);
        positive(*found, "reaction_s", out.reaction_s);
        positive(*found, "no_face_s", out.no_face_s);
        out.faces = texts(*found, "faces");
        positive(*found, "jump_speed", out.jump_speed);
        positive(*found, "jump_least", out.jump_least);
        positive(*found, "slide_speed", out.slide_speed);
        positive(*found, "slide_s", out.slide_s);
        positive(*found, "apart", out.apart);
        positive(*found, "passive_s", out.passive_s);
        positive(*found, "thrash_s", out.thrash_s);
        positive(*found, "thrash_count", out.thrash_count);
        positive(*found, "burst_gap_s", out.burst_gap_s);
        out.reactions = texts(*found, "reactions");
    }
    return true;
}

std::vector<ClipSpan> clip_spans(double from, double to, double rate)
{
    if (to >= from || rate < 0)
        return {{from, to}};
    // The nearer way round tells a clip that began again from one that was set back.
    if (rate == 0 || to + 1 - from > from - to)
        return {};
    return {{from, 1}, {0, to}};
}

std::vector<std::string> model_rows(std::string_view model, const std::vector<ModelClipRow>& clips,
                                    const std::vector<ModelWay>& ways)
{
    std::vector<std::string> out;
    const std::string of = "{\"model\":" + json_text(model);
    out.push_back(of + ",\"clips\":" + std::to_string(clips.size()) + ",\"ways\":" + std::to_string(ways.size()) + "}");
    const auto vector_text = [](const Vec3& at) {
        return "[" + number_text(at.x) + "," + number_text(at.y) + "," + number_text(at.z) + "]";
    };
    for (const ModelClipRow& row : clips)
        out.push_back(of + ",\"number\":" + std::to_string(row.look.number) + ",\"clip\":" + json_text(row.look.name) +
                      ",\"seconds\":" + number_text(row.look.seconds) + ",\"loop\":" + (row.look.loop ? "1" : "0") +
                      ",\"flags\":" + std::to_string(row.flags) + ",\"activity\":" + std::to_string(row.activity) +
                      ",\"activity_weight\":" + std::to_string(row.activity_weight) +
                      ",\"fade_in\":" + number_text(row.look.fade_in) + ",\"fade_out\":" + number_text(row.look.fade_out) +
                      ",\"entry_node\":" + std::to_string(row.look.entry_node) +
                      ",\"exit_node\":" + std::to_string(row.look.exit_node) +
                      ",\"layers\":" + std::to_string(row.layer_count) + ",\"moved\":" + vector_text(row.moved) +
                      ",\"turned\":" + vector_text(row.turned) + "}");
    for (const ModelWay& way : ways)
        out.push_back(of + ",\"from_node\":" + std::to_string(way.from) + ",\"to_node\":" + std::to_string(way.to) +
                      ",\"clip\":" + json_text(way.clip) + "}");
    return out;
}

void DebuggerCore::configure(const DebuggerSettings& settings)
{
    settings_ = settings;
}

bool DebuggerCore::records(Handle npc) const
{
    return settings_.npcs.empty() || std::find(settings_.npcs.begin(), settings_.npcs.end(),
                                               static_cast<std::int64_t>(npc & mask_)) != settings_.npcs.end();
}

std::string DebuggerCore::who(Handle npc) const
{
    return npc == kNoHandle ? std::string() : std::to_string(npc & mask_);
}

bool DebuggerCore::left_out(std::string_view kind) const
{
    return std::any_of(settings_.leave_out.begin(), settings_.leave_out.end(),
                       [&](const std::string& pattern) { return kind_matches(kind, pattern); });
}

void DebuggerCore::write(Row& row)
{
    if (first_ < 0)
        first_ = row.now();
    last_ = std::max(last_, row.now());
    if (!left_out(row.kind()))
        rows_.push_back(row.text(++number_));
}

void DebuggerCore::find(double now, Handle npc, std::string_view kind, std::string_view about,
                        std::string_view detail)
{
    const bool first = ++found_[std::string(kind)][std::string(about)] == 1;
    Row row(now, "finding");
    write(row.who(who(npc)).set("what", kind).set("about", about).set("detail", detail));
    if (!first)
        return; // the console names each kind of trouble once
    findings_.push_back(number_text(now) + (npc == kNoHandle ? "" : " npc " + who(npc)) + " " + std::string(kind) +
                        ": " + std::string(about) + (detail.empty() ? "" : " (" + std::string(detail) + ")"));
}

bool DebuggerCore::repeats(std::vector<double>& times, double now, double span, double count) const
{
    std::erase_if(times, [&](double at) { return now - at > span; });
    times.push_back(now);
    if (span <= 0 || count <= 0 || static_cast<double>(times.size()) < count)
        return false;
    times.clear(); // told once per row of repeats
    return true;
}

void DebuggerCore::event(const Event& event, std::string_view by)
{
    const Handle npc = event.source;
    if (npc != kNoHandle && !records(npc))
        return;
    const bool traced = event.kind.size() > kTrace.size() &&
                        std::string_view(event.kind).substr(0, kTrace.size()) == kTrace;
    const std::string kind = traced ? event.kind.substr(kTrace.size()) : event.kind;
    std::string words;
    for (const auto& [name, value] : event.texts)
        words += name + "=" + value + ";";
    if (kind == "actuation.gate")
        fires_[npc].weapon_gate = event.text("reason");
    else if (kind == "member.holds_fire")
        fires_[npc].own_gate = event.text("reason");
    else if (kind == "actuation.shot")
    {
        shots_told_ = true;
        shot(fires_[npc], event.time);
    }
    if (kind == "refused")
        ++refused_[std::string(or_game(by)) + ": " + std::string(event.text("reason"))];
    if (traced)
    {
        // Asked every tick, answered the same: 1 row for a topic, and how often when the answer changes.
        const std::string topic(event.text("topic"));
        Repeat before;
        if (!topic.empty())
        {
            Repeat& held = npcs_[npc].last[kind + " " + std::string(by) + " " + topic];
            if (held.times > 0 && held.text == words)
            {
                ++held.times;
                return;
            }
            before = std::exchange(held, Repeat{std::move(words), 1});
        }
        Row row(event.time, kind);
        row.who(who(npc)).set("by", or_game(by));
        for (const auto& [name, value] : event.texts)
            row.set(name, value);
        for (const auto& [name, value] : event.numbers)
            row.set(name, value);
        if (before.times > 1)
            row.set("same_before", static_cast<double>(before.times));
        write(row);
        if (kind == "schedule")
        {
            const std::string chosen(event.text("schedule"));
            if (!chosen.empty() && npc != kNoHandle &&
                repeats(npcs_[npc].schedules[chosen], event.time, settings_.thrash_s, settings_.thrash_count))
                find(event.time, npc, "schedule.thrash",
                     chosen + " by " + std::string(event.text("selector").empty() ? "no selector"
                                                                                   : event.text("selector")),
                     "chosen again and again");
        }
        return;
    }
    Row row(event.time, "event");
    row.who(who(npc)).set("event", kind).set("by", or_game(by));
    if (event.subject != kNoHandle)
        row.set("subject", static_cast<double>(event.subject & mask_));
    if (event.squad != kNoSquad)
        row.set("squad", static_cast<double>(event.squad));
    if (event.has_position)
        row.set("at", event.position);
    for (const auto& [name, value] : event.texts)
        row.set(name, value);
    for (const auto& [name, value] : event.numbers)
        row.set(name, value);
    write(row);
    if (kind == "soldier.hurt_by")
        hit(event.time, npc, event.text("part"));
    else if (kind == "actuation.jolt")
    {
        Npc& shown = npcs_[npc];
        shown.jolt_at = event.time - event.number("asked_ago_s");
        shown.jolt_seconds = event.number("seconds");
        shown.jolt_moves = event.number("moves_after_s", -1);
        shown.jolt_full = event.number("full_after_s", -1);
        shown.jolt_by_shot = event.text("by") == "shot";
    }
}

void DebuggerCore::message(double now, std::string_view text, std::string_view by)
{
    Row row(now, "warning");
    write(row.set("by", or_game(by)).set("text", text));
}

bool DebuggerCore::is_reaction(std::string_view clip) const
{
    std::string small(clip);
    std::transform(small.begin(), small.end(), small.begin(),
                   [](unsigned char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c); });
    return std::any_of(settings_.reactions.begin(), settings_.reactions.end(),
                       [&](const std::string& part) { return small.find(part) != std::string::npos; });
}

void DebuggerCore::hit(double now, Handle npc, std::string_view part)
{
    Npc& row = npcs_[npc];
    if (row.hit_at >= 0)
        return; // the first of a burst is the one the player waits for
    row.hit_at = now;
    row.hit_part = part.empty() ? "unknown" : std::string(part);
    row.first_after = -1;
    row.hit_shows.clear();
}

void DebuggerCore::latency(double now, Handle npc, Npc& row, const NpcLook& look)
{
    if (row.late_clip.empty())
        return;
    const bool there = look.shown && look.shown_clip == row.late_clip;
    if (there && row.late_shown < 0)
    {
        row.late_shown = now;
        row.late_in = look.shown_cycle * row.clip.seconds;
        row.late_under = 0;
        for (const LayerLook& layer : look.shown_blends)
            row.late_under += layer.weight;
    }
    if (there && !look.shown_blends.empty())
        return;
    if (row.late_shown >= 0)
    {
        Row line(now, "latency");
        line.who(who(npc)).set("clip", row.late_clip).set("set_after_s", row.late_set - row.late_hit);
        line.set("shown_after_s", row.late_shown - row.late_hit).set("shown_in_s", row.late_in);
        line.set("shown_under", row.late_under);
        if (there)
            line.set("full_after_s", now - row.late_hit);
        // What the player waited for: from his shot, or from the hit on the server when that asked for the jolt, to the
        // first movement and to a pose he cannot miss. A jolt that was over before the hit belongs to another.
        const bool jolted = row.jolt_moves >= 0 && row.jolt_at + row.jolt_seconds >= row.late_hit;
        line.set("first_by", !jolted ? "server clip" : row.jolt_by_shot ? "shot" : "server");
        line.set("first_move_s", jolted ? row.jolt_moves : row.late_shown - row.late_hit);
        if (jolted && row.jolt_full >= 0)
            line.set("clear_s", row.jolt_full);
        else if (!jolted && there)
            line.set("clear_s", now - row.late_hit);
        if (jolted)
            line.set("jolt_before_hit_s", row.late_hit - row.jolt_at);
        write(line);
        row.jolt_at = row.jolt_moves = -1;
    }
    row.late_clip.clear();
}

void DebuggerCore::reacts(double now, Handle npc, Npc& row, std::string_view clip)
{
    if (row.hit_at < 0 || clip.empty())
        return;
    if (row.first_after < 0)
    {
        row.first_after = now;
        row.hit_shows = std::string(clip);
    }
    if (!is_reaction(clip))
        return;
    const double late = now - row.hit_at;
    Reaction& held = reactions_[row.hit_part][std::string(clip)];
    ++held.times;
    held.sum += late;
    held.most = std::max(held.most, late);
    Row line(now, "reaction");
    write(line.who(who(npc)).set("part", row.hit_part).set("clip", clip).set("after_s", late));
    if (row.known && row.clip.name == clip && row.shown_clip == clip && row.since >= row.hit_at)
    {
        row.late_clip = std::string(clip);
        row.late_hit = row.hit_at;
        row.late_set = row.since;
        row.late_shown = -1;
    }
    row.hit_at = -1;
}

void DebuggerCore::clip(double now, Handle npc, const SeenClip& look, std::string_view by, std::string_view callers)
{
    if (!records(npc))
        return;
    Npc& row = npcs_[npc];
    const std::string starter(or_game(by));
    if (row.known && row.clip.number == look.number && row.clip.name == look.name)
        return;
    const double ran = now - row.since;
    const std::string was = row.clip.name.empty() ? "#" + std::to_string(row.clip.number) : row.clip.name;
    const std::string is = look.name.empty() ? "#" + std::to_string(look.number) : look.name;
    Row line(now, "clip");
    line.who(who(npc)).set("clip", is).set("by", starter);
    line.set("number", look.number).set("seconds", look.seconds).set("loop", look.loop ? 1.0 : 0.0);
    line.set("fade_in", look.fade_in).set("fade_out", look.fade_out);
    line.set("entry_node", look.entry_node).set("exit_node", look.exit_node).set("model_way", look.way);
    line.set("schedule", row.look.schedule).set("state", row.look.state).set("task", row.look.task);
    if (row.known)
    {
        line.set("before", was).set("before_by", row.by).set("before_ran", ran).set("before_of", row.clip.seconds);
        line.set("before_cycle", row.look.cycle).set("before_rate", row.look.rate);
        line.set("before_fade_out", row.clip.fade_out).set("before_exit_node", row.clip.exit_node);
        // A clip that gave way in the tick it began was never on him. The change is one from the clip before it.
        const bool passing = ran <= 0 && !row.clip_before.empty();
        if (passing)
            if (const auto at = ways_.find({row.clip_before, was}); at != ways_.end() && --at->second.times <= 0)
                ways_.erase(at);
        const std::string from = passing ? row.clip_before : was;
        if (!passing)
        {
            row.clip_before = was;
            row.ran_before = ran;
            row.cut_before = !row.clip.loop && row.clip.seconds > 0 && ran < row.clip.seconds * settings_.cut_share;
            row.fade_before = row.clip.fade_out;
        }
        line.set("from", from);
        Way& way = ways_[{from, is}];
        way.ran_least = way.times == 0 ? row.ran_before : std::min(way.ran_least, row.ran_before);
        ++way.times;
        way.ran += row.ran_before;
        way.cut += row.cut_before ? 1 : 0;
        way.fade_out = row.fade_before;
        way.fade_in = look.fade_in;
        way.way = look.way;
        const std::string pair = row.by + " > " + starter;
        if (way.by.find(pair) == std::string::npos)
            way.by += (way.by.empty() ? "" : ", ") + pair;
    }
    write(line.set("callers", callers));
    if (row.known)
    {
        const std::string change = was + " by " + row.by + ", ended by " + is + " by " + starter;
        if (ran <= 0 && row.by != starter)
            find(now, npc, "clip.overruled", change, "in the same tick");
        else if (ran > 0 && !row.clip.loop && row.clip.seconds >= settings_.cut_least_s &&
                 ran < row.clip.seconds * settings_.cut_share)
            find(now, npc, "clip.cut", change, "ran " + number_text(ran) + " of " + number_text(row.clip.seconds) + " s");
        if (row.seen_at < 0 && ran > settings_.unseen_s && settings_.unseen_s > 0 && row.look.shown &&
            !row.judged_unseen)
            find(now, npc, "clip.unseen", was, "ran " + number_text(ran) + " s and the player's side never showed it");
    }
    if (repeats(row.starts[is], now, settings_.flip_s, settings_.flip_count))
        find(now, npc, "clip.flips", is + " by " + starter, "starts again and again");
    row.known = true;
    row.clip = look;
    row.by = starter;
    row.since = now;
    row.seen_at = row.look.shown && row.shown_clip == look.name ? now : -1;
    row.judged_unseen = row.judged_frozen = false;
}

void DebuggerCore::layer(double now, Handle npc, int slot, std::string_view clip, std::string_view by,
                         std::string_view callers)
{
    if (!records(npc))
        return;
    Row line(now, "layer");
    write(line.who(who(npc)).set("slot", slot).set("clip", clip).set("by", or_game(by)).set("callers", callers));
    if (!face_of({LayerLook{slot, std::string(clip)}}))
        faces_[npc].layer_by = std::string(clip) + " by " + std::string(or_game(by)) +
                               (callers.empty() ? "" : " from " + std::string(callers));
    if (settings_.shown_layers > 0 && slot >= settings_.shown_layers)
        find(now, npc, "layer.hidden", std::string(clip) + " by " + std::string(or_game(by)),
             "slot " + std::to_string(slot) + " is never shown");
}

void DebuggerCore::activity(double now, Handle npc, int number, std::string_view by)
{
    if (!records(npc))
        return;
    Repeat& before = npcs_[npc].last["activity"];
    std::string words = std::to_string(number) + std::string(by);
    if (before.text == words)
        return;
    before.text = std::move(words);
    Row line(now, "activity");
    write(line.who(who(npc)).set("activity", number).set("by", or_game(by)));
}

void DebuggerCore::shown(double now, Handle npc, std::string_view clip)
{
    if (!records(npc))
        return;
    Npc& row = npcs_[npc];
    if (row.shown_clip == clip)
        return;
    Row line(now, "shown");
    line.who(who(npc)).set("clip", clip).set("before", row.shown_clip);
    if (row.known && row.clip.name == clip)
    {
        line.set("after_s", now - row.since);
        if (row.seen_at < 0)
            row.seen_at = now;
    }
    else
        line.set("server_has", row.clip.name);
    write(line);
    row.blend_from = row.shown_clip;
    row.blend_to = std::string(clip);
    row.blend_fade = -1;
    row.blend_since = row.shown_clip.empty() ? -1 : now;
    if (row.known && row.clip.name == clip && !row.blend_from.empty())
        if (const auto way = ways_.find({row.blend_from, row.blend_to}); way != ways_.end())
        {
            ++way->second.seen;
            way->second.late += now - row.since;
        }
    // Nothing was there before the first clip, so nothing can blend.
    row.snap_wait = row.shown_clip.empty() ? 0 : 2;
    row.snap_from = row.shown_clip;
    row.shown_clip = std::string(clip);
    reacts(now, npc, row, clip);
}

void DebuggerCore::sample(double now, Handle npc, const NpcLook& look)
{
    if (!records(npc))
        return;
    Npc& row = npcs_[npc];
    if (look.shown && !look.shown_clip.empty())
        shown(now, npc, look.shown_clip);
    if (!look.shown)
        row.shown_clip.clear();

    // Ports of the same soldier differ, and a number is given to the next NPC when its owner is gone.
    if (row.looked < 0 || row.look.model != look.model)
    {
        Row line(now, "npc");
        write(line.who(who(npc)).set("handle", static_cast<double>(npc)).set("model", look.model).set("at", look.at));
    }
    const NpcLook& old = row.look;
    if (row.looked < 0 || old.state != look.state || old.schedule != look.schedule || old.task != look.task ||
        old.conditions != look.conditions || old.health != look.health || old.alive != look.alive ||
        old.efficiency != look.efficiency)
    {
        Row line(now, "mind");
        line.who(who(npc));
        if (row.looked < 0 || old.state != look.state)
            line.set("state", look.state);
        if (row.looked < 0 || old.schedule != look.schedule)
            line.set("schedule", look.schedule);
        if (row.looked < 0 || old.task != look.task)
            line.set("task", look.task);
        std::string gained, lost;
        const auto missing = [](const std::vector<std::string>& in, const std::string& name) {
            return std::find(in.begin(), in.end(), name) == in.end();
        };
        for (const std::string& name : look.conditions)
            if (missing(old.conditions, name))
                gained += (gained.empty() ? "" : " ") + name;
        for (const std::string& name : old.conditions)
            if (missing(look.conditions, name))
                lost += (lost.empty() ? "" : " ") + name;
        line.set("conditions_on", gained).set("conditions_off", lost);
        if (row.looked < 0 || old.health != look.health)
            line.set("health", static_cast<double>(look.health));
        if (look.efficiency >= 0 && (row.looked < 0 || old.efficiency != look.efficiency))
            line.set("efficiency", static_cast<double>(look.efficiency));
        if (old.alive != look.alive)
            line.set("alive", look.alive ? 1.0 : 0.0);
        write(line);
    }
    if (const std::string layers = layers_text(look.shown_layers); layers != layers_text(old.shown_layers))
    {
        Row line(now, "layers_shown");
        write(line.who(who(npc)).set("layers", layers.empty() ? "none" : layers));
        for (const LayerLook& layer : look.shown_layers)
            if (std::none_of(old.shown_layers.begin(), old.shown_layers.end(), [&](const LayerLook& before) {
                    return before.slot == layer.slot && before.clip == layer.clip;
                }))
                reacts(now, npc, row, layer.clip);
    }
    // How he moved against how his clip walks: what is left over is a slide.
    const double passed = row.looked >= 0 ? now - row.looked : 0;
    face(now, npc, look, passed);
    fire(now, npc, look, passed);
    const Vec3 moved = passed > 0 ? Vec3{look.at.x - old.at.x, look.at.y - old.at.y, look.at.z - old.at.z} : Vec3{};
    const double slide = passed > 0 && look.walked_known
                             ? std::hypot(static_cast<double>(moved.x - look.walked.x),
                                          static_cast<double>(moved.y - look.walked.y)) / passed
                             : 0;
    if (settings_.slide_speed > 0 && look.alive && slide > settings_.slide_speed)
    {
        if (row.slides_since < 0)
            row.slides_since = row.looked;
        if (!row.slides && now - row.slides_since >= settings_.slide_s)
        {
            row.slides = true;
            find(now, npc, "place.slides", row.clip.name + " by " + row.by + ", schedule " + look.schedule,
                 "moves at " + number_text(std::hypot(static_cast<double>(moved.x), static_cast<double>(moved.y)) / passed) +
                     " units a second, his clip walks " +
                     number_text(std::hypot(static_cast<double>(look.walked.x), static_cast<double>(look.walked.y)) / passed));
        }
    }
    else if (passed > 0)
    {
        row.slides_since = -1;
        row.slides = false;
    }
    if (settings_.every_tick)
        anim(now, npc, row, look, moved, slide);
    // The same clip begins again without having repeated by itself.
    if (row.looked >= 0 && row.known && row.since < row.looked && !row.clip.loop && look.rate > 0 &&
        look.cycle < old.cycle)
        find(now, npc, "clip.restarts", row.clip.name + " by " + row.by,
             "from " + number_text(old.cycle) + " back to " + number_text(look.cycle));
    // How long the change on the player's side took to fade.
    if (row.blend_since >= 0 && look.shown)
    {
        const auto fading = std::find_if(look.shown_blends.begin(), look.shown_blends.end(),
                                         [&](const LayerLook& layer) { return layer.clip == row.blend_from; });
        const bool fades = fading != look.shown_blends.end();
        const bool faded = std::any_of(old.shown_blends.begin(), old.shown_blends.end(),
                                       [&](const LayerLook& layer) { return layer.clip == row.blend_from; });
        if (fades && row.blend_fade < 0)
            row.blend_fade = fading->fades;
        if (!fades && faded)
        {
            const double took = now - row.blend_since;
            Row line(now, "blend");
            write(line.who(who(npc)).set("from", row.blend_from).set("to", row.blend_to).set("took_s", took).set(
                "fade_s", row.blend_fade));
            Way& way = ways_[{row.blend_from, row.blend_to}];
            way.fade_least = way.blended == 0 ? row.blend_fade : std::min(way.fade_least, row.blend_fade);
            ++way.blended;
            way.blend += took;
            way.blend_most = std::max(way.blend_most, took);
            row.blend_since = -1;
        }
    }

    latency(now, npc, row, look);
    // A change of clip on the player's side that never had a clip fading out is a snap.
    if (row.snap_wait > 0)
    {
        // Only the clip he comes from counts. Another one may still fade out from a change before this.
        if (std::any_of(look.shown_blends.begin(), look.shown_blends.end(),
                        [&](const LayerLook& layer) { return layer.clip == row.snap_from; }))
            row.snap_wait = 0;
        else if (--row.snap_wait == 0)
        {
            ++ways_[{row.snap_from, row.shown_clip}].snapped;
            row.blend_since = -1;
            find(now, npc, "clip.snap", row.snap_from + " to " + row.shown_clip, "no blend");
        }
    }
    if (row.looked >= 0 && look.alive && now > row.looked && settings_.jump_speed > 0)
    {
        const double far = distance(old.at, look.at);
        if (far > settings_.jump_least && far > settings_.jump_speed * (now - row.looked))
            find(now, npc, "place.jump", row.clip.name + " by " + row.by,
                 number_text(far) + " units in " + number_text(now - row.looked) + " s");
    }
    if (look.shown && settings_.apart > 0)
    {
        const double away = distance(look.at, look.shown_at);
        if (away > settings_.apart && !row.apart)
            find(now, npc, "place.apart", row.clip.name + " by " + row.by,
                 "the player sees him " + number_text(away) + " units off");
        row.apart = away > settings_.apart;
    }
    if (row.known && look.shown && settings_.unseen_s > 0 && !row.judged_unseen && row.shown_clip != row.clip.name &&
        now - row.since > settings_.unseen_s)
    {
        row.judged_unseen = true;
        find(now, npc, "clip.unseen", row.clip.name + " by " + row.by, "the player sees " + row.shown_clip);
    }
    if (row.known && !row.judged_frozen && !row.clip.loop && row.clip.seconds > 0 && settings_.frozen_s > 0 &&
        look.alive && now - row.since > row.clip.seconds + settings_.frozen_s)
    {
        row.judged_frozen = true;
        find(now, npc, "clip.frozen", row.clip.name + " by " + row.by,
             "ended " + number_text(now - row.since - row.clip.seconds) + " s ago and nothing followed");
    }
    if (row.hit_at >= 0 && (now - row.hit_at > settings_.reaction_s || !look.alive))
    {
        if (look.alive && settings_.reaction_s > 0)
            find(now, npc, "hit.no_reaction", row.hit_part + ", schedule " + look.schedule,
                 row.hit_shows.empty() ? "no new clip at all" : "the next clip was " + row.hit_shows);
        row.hit_at = -1;
    }
    if (!look.fights || !look.alive)
    {
        row.passive_since = -1;
        row.passive = false;
    }
    else
    {
        if (row.passive_since < 0 || look.last_attack > row.passive_since)
        {
            row.passive_since = std::max(now, look.last_attack);
            row.passive = false;
        }
        if (settings_.passive_s > 0 && !row.passive && now - row.passive_since > settings_.passive_s)
        {
            row.passive = true;
            find(now, npc, "fight.passive", look.schedule + ", clip " + row.clip.name,
                 "sees his enemy and has not attacked for " + number_text(now - row.passive_since) + " s");
        }
    }
    if (row.looked >= 0 && look.alive)
        watched_ += std::max(0.0, now - row.looked);
    row.look = look;
    row.looked = now;
}

void DebuggerCore::anim(double now, Handle npc, const Npc& row, const NpcLook& look, const Vec3& moved, double slide)
{
    Row line(now, "anim");
    line.who(who(npc)).set("clip", row.clip.name).set("by", row.by).set("cycle", look.cycle).set("rate", look.rate);
    line.set("finished", look.finished ? 1.0 : 0.0).set("activity", look.activity).set("ideal", look.ideal_activity);
    line.set("poses", look.poses).set("fading", look.blends).set("layers", look.layers);
    line.set("at", look.at).set("angles", Vec3{static_cast<float>(look.pitch), static_cast<float>(look.yaw),
                                              static_cast<float>(look.roll)});
    line.set("moved", moved);
    if (look.walked_known)
        line.set("clip_moved", look.walked).set("clip_turned", look.walked_yaw).set("slide", slide);
    if (look.shown)
    {
        line.set("shown", look.shown_clip).set("shown_cycle", look.shown_cycle).set("shown_rate", look.shown_rate);
        line.set("shown_poses", look.shown_poses).set("shown_fading", look.shown_blends);
        line.set("shown_layers", look.shown_layers).set("shown_at", look.shown_at).set("shown_yaw", look.shown_yaw);
    }
    write(line);
}

void DebuggerCore::thing(double now, Handle who_is, const ThingLook& look)
{
    const auto [at, fresh] = things_.try_emplace(who_is);
    Thing& row = at->second;
    // A rate of 0 on 1 side does not tell whether the other side stands still.
    const bool runs = !fresh && look.cycle != row.look.cycle;
    const bool shown_runs = !fresh && look.shown && row.look.shown && look.shown_cycle != row.look.shown_cycle;
    row.look = look;
    const std::string words = look.model + "|" + look.clip + "|" + number_text(look.rate) + "|" + look.shown_clip + "|" +
                              number_text(look.shown_rate) + "|" + (runs ? "r" : "") + (shown_runs ? "s" : "") +
                              (look.shown ? "p" : "") + (look.shown_model ? "m" : "");
    if (!fresh && row.written == words)
        return;
    row.written = words;
    Row line(now, "thing");
    line.set("thing", static_cast<double>(who_is & mask_)).set("model", look.model).set("clip", look.clip);
    line.set("cycle", look.cycle).set("rate", look.rate).set("runs", runs ? 1.0 : 0.0).set("at", look.at);
    line.set("on_screen_side", look.shown ? 1.0 : 0.0);
    if (look.shown)
        line.set("shown_model", look.shown_model ? 1.0 : 0.0).set("shown", look.shown_clip)
            .set("shown_cycle", look.shown_cycle).set("shown_rate", look.shown_rate)
            .set("shown_runs", shown_runs ? 1.0 : 0.0).set("shown_at", look.shown_at);
    write(line);
}

void DebuggerCore::thing_gone(double now, Handle who_is)
{
    if (things_.erase(who_is) == 0)
        return;
    Row line(now, "thing_gone");
    write(line.set("thing", static_cast<double>(who_is & mask_)));
}

void DebuggerCore::removed(double now, Handle npc)
{
    if (auto fire = fires_.extract(npc)) // his number may be given to another
        past_fires_.emplace_back(npc, std::move(fire.mapped()));
    if (npcs_.erase(npc) == 0 || !records(npc))
        return;
    Row line(now, "gone");
    write(line.who(who(npc)));
}

void DebuggerCore::mark(double now, Handle npc, std::string_view text)
{
    Row line(now, "mark");
    line.who(who(npc)).set("text", text);
    std::string words = number_text(now) + (npc == kNoHandle ? "" : " npc " + who(npc)) + " " + std::string(text);
    if (const auto at = npcs_.find(npc); npc != kNoHandle && at != npcs_.end())
    {
        const Npc& row = at->second;
        line.set("clip", row.clip.name).set("by", row.by).set("shown", row.shown_clip);
        line.set("schedule", row.look.schedule).set("state", row.look.state).set("at", row.look.at);
        words += ", clip " + row.clip.name + " by " + row.by + ", shown " + row.shown_clip + ", " + row.look.schedule;
    }
    write(line);
    marks_.push_back(words + ", row " + std::to_string(number_));
}

void DebuggerCore::level(double now)
{
    things_.clear();
    npcs_.clear();
    Row line(now, "level");
    write(line);
}

std::vector<std::string> DebuggerCore::transitions() const
{
    std::vector<std::string> out{"from;to;times;cut short;mean seconds the first ran;shortest;blended;snapped;"
                                 "mean blend seconds;longest blend;shortest fade the game used;mean delay to the player;fade out of the first;"
                                 "fade in of the second;clip the model has in between;who started them"};
    const auto mean = [](double sum, std::int64_t times) {
        return number_text(times > 0 ? sum / static_cast<double>(times) : 0);
    };
    for (const auto& [pair, way] : ways_)
        out.push_back(pair.first + ";" + pair.second + ";" + std::to_string(way.times) + ";" + std::to_string(way.cut) +
                      ";" + mean(way.ran, way.times) + ";" + number_text(way.ran_least) + ";" +
                      std::to_string(way.blended) + ";" + std::to_string(way.snapped) + ";" +
                      mean(way.blend, way.blended) + ";" + number_text(way.blend_most) + ";" + number_text(way.fade_least) + ";" +
                      mean(way.late, way.seen) + ";" + number_text(way.fade_out) + ";" + number_text(way.fade_in) + ";" +
                      way.way + ";" + way.by);
    return out;
}

const LayerLook* DebuggerCore::face_of(const std::vector<LayerLook>& layers) const
{
    for (const LayerLook& layer : layers)
    {
        std::string small = layer.clip;
        std::transform(small.begin(), small.end(), small.begin(),
                       [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
        if (std::any_of(settings_.faces.begin(), settings_.faces.end(),
                        [&](const std::string& part) { return small.find(part) != std::string::npos; }))
            return &layer;
    }
    return nullptr;
}

void DebuggerCore::face(double now, Handle npc, const NpcLook& look, double passed)
{
    if (settings_.faces.empty() || !look.alive)
        return;
    Faces& held = faces_[npc];
    held.lived += passed;
    const auto judge = [&](Bare& side, const std::vector<LayerLook>& layers, const char* where) {
        if (const LayerLook* const worn = face_of(layers))
        {
            side.last = worn->clip;
            side.since = -1;
            side.judged = false;
            return;
        }
        if (side.since < 0)
        {
            side.since = now;
            ++side.times;
            return;
        }
        side.sum += passed;
        side.longest = std::max(side.longest, now - side.since);
        if (settings_.no_face_s <= 0 || side.judged || now - side.since < settings_.no_face_s)
            return;
        side.judged = true;
        find(now, npc, "face.none",
             std::string(where) + ", after " + (side.last.empty() ? "none at all" : side.last) + ", schedule " +
                 look.schedule,
             "for " + number_text(now - side.since) + " s so far, the last other layer was " +
                 (held.layer_by.empty() ? "none" : held.layer_by));
    };
    judge(held.game, look.layers, "in the game");
    if (look.shown)
        judge(held.shown, look.shown_layers, "for the player");
}

void DebuggerCore::shot(Fire& of, double at) const
{
    ++of.shots;
    const double gap = at - of.last_shot;
    if (of.last_shot < 0 || gap > settings_.burst_gap_s)
    {
        ++of.bursts;
        if (of.last_shot >= 0)
        {
            ++of.rests;
            of.rested += gap;
        }
    }
    of.last_shot = at;
}

void DebuggerCore::fire(double now, Handle npc, const NpcLook& look, double passed)
{
    if (!look.alive || !look.fights || passed <= 0)
        return;
    Fire& of = fires_[npc];
    of.model = look.model;
    of.fights += passed;
    // The game notes 1 attack for all rounds of a burst weapon.
    const bool earlier = of.last_shot < 0 && of.shots == 0 && look.last_attack < now - passed;
    if (!shots_told_ && !earlier && look.last_attack > of.last_shot)
        shot(of, look.last_attack);
    const auto is = [&](std::string_view name) {
        return std::find(look.conditions.begin(), look.conditions.end(), name) != look.conditions.end();
    };
    std::string why;
    if (of.last_shot >= 0 && now - of.last_shot <= settings_.burst_gap_s)
        why = "shooting";
    else if (!of.own_gate.empty())
        why = of.own_gate;
    else if (!of.weapon_gate.empty())
        why = of.weapon_gate;
    else if (is("COND_CAN_RANGE_ATTACK1"))
        why = "free to shoot, does " + look.schedule;
    else
    {
        why = "the game sees no shot";
        for (const std::string& name : look.conditions)
            if (name.find("FACING") != std::string::npos || name.find("OCCLUDED") != std::string::npos ||
                name.find("BLOCKED") != std::string::npos || name.find("TOO_") != std::string::npos ||
                name.find("AMMO") != std::string::npos)
                why += " " + name;
        why += ", does " + look.schedule;
    }
    of.held[why] += passed;
}

std::vector<std::string> DebuggerCore::report() const
{
    std::vector<std::string> out;
    const auto limit = [this](std::size_t size) {
        return settings_.report_rows > 0 ? std::min(size, static_cast<std::size_t>(settings_.report_rows)) : size;
    };
    const auto ranked = [&](const std::map<std::string, std::int64_t>& from) {
        std::vector<std::pair<std::int64_t, std::string>> rows;
        for (const auto& [about, times] : from)
            rows.emplace_back(times, about);
        std::stable_sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        const std::size_t shown = limit(rows.size());
        for (std::size_t i = 0; i < shown; ++i)
            out.push_back("  " + std::to_string(rows[i].first) + "x " + rows[i].second);
        if (shown < rows.size())
            out.push_back("  and " + std::to_string(rows.size() - shown) + " more kinds");
    };
    out.push_back("NPC Intellect debugger, game time " + number_text(std::max(first_, 0.0)) + " to " +
                  number_text(last_) + " s, " + std::to_string(number_) + " rows");
    out.push_back("");
    if (!marks_.empty())
    {
        out.push_back("Marked by the user:");
        for (const std::string& mark : marks_)
            out.push_back("  " + mark);
        out.push_back("");
    }
    std::vector<std::pair<std::int64_t, std::string>> kinds;
    for (const auto& [kind, abouts] : found_)
    {
        std::int64_t sum = 0;
        for (const auto& [about, times] : abouts)
            sum += times;
        kinds.emplace_back(sum, kind);
    }
    std::stable_sort(kinds.begin(), kinds.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    // Recordings differ in length and in how many soldiers lived. Only the rate compares them.
    const double minutes = watched_ / 60;
    out.push_back("Watched: " + number_text(minutes) + " soldier-minutes");
    out.push_back(kinds.empty() ? "Findings: none" : "Findings:");
    for (const auto& [sum, kind] : kinds)
    {
        out.push_back(kind + ": " + std::to_string(sum) +
                      (minutes > 0 ? ", " + number_text(static_cast<double>(sum) / minutes) + " per soldier-minute"
                                   : std::string()));
        ranked(found_.at(kind));
    }
    out.push_back("");
    out.push_back(reactions_.empty() ? "Reactions to hits: none" : "Reactions to hits, by part:");
    for (const auto& [part, clips] : reactions_)
        for (const auto& [clip, held] : clips)
            out.push_back("  " + part + ": " + std::to_string(held.times) + "x " + clip + ", after " +
                          number_text(held.sum / static_cast<double>(held.times)) + " s, slowest " +
                          number_text(held.most) + " s");
    out.push_back("");
    out.push_back(faces_.empty() ? "Faces: nobody was seen" : "Time without a face, by soldier:");
    for (const auto& [npc, held] : faces_)
        if (held.lived > 0)
            out.push_back("  " + who(npc) + ": " + number_text(held.game.sum) + " of " + number_text(held.lived) + " s, " +
                          std::to_string(held.game.times) + "x, longest " + number_text(held.game.longest) +
                          " s; for the player " + number_text(held.shown.sum) + " s, " +
                          std::to_string(held.shown.times) + "x, longest " + number_text(held.shown.longest) + " s");
    out.push_back("");
    std::vector<std::pair<Handle, Fire>> fires = past_fires_;
    fires.insert(fires.end(), fires_.begin(), fires_.end());
    out.push_back(fires.empty() ? "Fire: nobody was in a fight" : "Fire while he sees his enemy, by soldier:");
    for (const auto& [npc, of] : fires)
    {
        if (of.fights <= 0 && of.shots == 0)
            continue;
        const auto per = [](double sum, std::int64_t of_them) {
            return number_text(of_them > 0 ? sum / static_cast<double>(of_them) : 0);
        };
        out.push_back("  " + who(npc) + " " + of.model + ": sees him for " + number_text(of.fights) + " s, " +
                      std::to_string(of.shots) + " rounds in " + std::to_string(of.bursts) + " bursts, " +
                      per(static_cast<double>(of.shots), of.bursts) + " a burst, " + per(of.rested, of.rests) +
                      " s between them");
        std::vector<std::pair<double, std::string>> rows;
        for (const auto& [why, seconds] : of.held)
            rows.emplace_back(seconds, why);
        std::stable_sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        for (std::size_t i = 0; i < limit(rows.size()); ++i)
            out.push_back("    " + number_text(rows[i].first) + " s " + rows[i].second);
    }
    out.push_back("");
    out.push_back(refused_.empty() ? "Refused: nothing" : "Refused:");
    ranked(refused_);
    return out;
}
} // namespace npci

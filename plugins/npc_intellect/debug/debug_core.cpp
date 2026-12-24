#include "debug_core.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace npci
{
namespace
{
// Numbers are written with the shortest text that reads back to the same value, so a line is stable.
std::string number_text(double value)
{
    char buffer[40];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    return std::string(buffer, result.ptr);
}

bool to_number(std::string_view text, double& out)
{
    const auto result = std::from_chars(text.data(), text.data() + text.size(), out);
    return result.ec == std::errc() && result.ptr == text.data() + text.size();
}

// Texts are kept on 1 line and free of the separators of the line format.
std::string escaped(std::string_view text)
{
    std::string out;
    for (const char c : text)
    {
        if (c == '%' || c == ' ' || c == '=' || c == '\n' || c == '\r' || c == '\t')
        {
            char code[4];
            std::snprintf(code, sizeof(code), "%%%02x", static_cast<unsigned>(static_cast<unsigned char>(c)));
            out += code;
        }
        else
            out += c;
    }
    return out;
}

int hex_value(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    return -1;
}

std::string unescaped(std::string_view text)
{
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i)
    {
        if (text[i] == '%' && i + 2 < text.size() && hex_value(text[i + 1]) >= 0 && hex_value(text[i + 2]) >= 0)
        {
            out += static_cast<char>(hex_value(text[i + 1]) * 16 + hex_value(text[i + 2]));
            i += 2;
        }
        else
            out += text[i];
    }
    return out;
}

bool listed(const std::vector<std::int64_t>& list, std::int64_t value)
{
    return list.empty() || std::find(list.begin(), list.end(), value) != list.end();
}

std::vector<std::int64_t> numbers_of(const Json& object, const char* name, Problems& problems)
{
    std::vector<std::int64_t> out;
    const Json* const list = member(object, name);
    if (!list)
        return out;
    if (!list->IsArray())
    {
        problems.push_back(std::string("debug.json: ") + name + " is a list of numbers");
        return out;
    }
    for (const Json& item : list->GetArray())
    {
        std::int64_t value = 0;
        if (number_of(item, value))
            out.push_back(value);
        else
            problems.push_back(std::string("debug.json: ") + name + " holds something that is not a number");
    }
    return out;
}
} // namespace

bool read_debug_settings(std::string_view text_in, DebugSettings& out, Problems& problems)
{
    rapidjson::Document json;
    std::string error;
    if (!parse_json(text_in, json, error))
    {
        problems.push_back(error);
        return false;
    }
    report_unknown_keys(json,
                        {"format", "enabled", "draw", "record_events", "kinds", "squads", "soldiers", "log_file",
                         "summary_interval", "measure_accuracy", "checks"},
                        "debug.json", problems);
    flag(json, "enabled", out.enabled);
    flag(json, "draw", out.draw);
    flag(json, "record_events", out.record_events);
    out.kinds = texts(json, "kinds");
    out.squads = numbers_of(json, "squads", problems);
    out.soldiers = numbers_of(json, "soldiers", problems);
    text(json, "log_file", out.log_file);
    real(json, "summary_interval", out.summary_interval);
    if (out.summary_interval < 0)
    {
        problems.push_back("debug.json: summary_interval is 0 or more seconds");
        out.summary_interval = 0;
    }
    real(json, "measure_accuracy", out.measure_accuracy);
    if (out.measure_accuracy <= 0 || out.measure_accuracy >= 1)
    {
        problems.push_back("debug.json: measure_accuracy is a share above 0 and below 1");
        out.measure_accuracy = DebugSettings().measure_accuracy;
    }
    out.checks.clear();
    if (const Json* const checks = member(json, "checks"); checks && checks->IsArray())
        for (const Json& item : checks->GetArray())
        {
            RunCheck check;
            report_unknown_keys(item,
                                {"name", "counter", "per_minute", "measure", "statistic", "at_most", "at_least"},
                                "debug.json checks", problems);
            const bool counts = text(item, "counter", check.counter);
            const bool measures = text(item, "measure", check.measure);
            if (counts == measures)
            {
                problems.push_back("debug.json: a check names 1 \"counter\" or 1 \"measure\"");
                continue;
            }
            if (!text(item, "name", check.name))
                check.name = counts ? check.counter : check.measure;
            if (measures)
            {
                double unused = 0;
                if (!text(item, "statistic", check.statistic) || !Distribution().statistic(check.statistic, unused))
                {
                    problems.push_back("debug.json: statistic of check " + check.name +
                                       " is mean, min, max or p and a percentage, such as p99");
                    continue;
                }
                check.has_most = real(item, "at_most", check.at_most);
                check.has_least = real(item, "at_least", check.at_least);
            }
            real(item, "per_minute", check.per_minute);
            if (check.per_minute < 0)
            {
                problems.push_back("debug.json: per_minute of check " + check.name + " is 0 or more");
                check.per_minute = 0;
            }
            out.checks.push_back(std::move(check));
        }
    return true;
}

std::string event_line(const Event& event)
{
    std::string line = "t=" + number_text(event.time) + " kind=" + escaped(event.kind);
    if (event.source != kNoHandle)
        line += " source=" + std::to_string(event.source);
    if (event.subject != kNoHandle)
        line += " subject=" + std::to_string(event.subject);
    if (event.squad != kNoSquad)
        line += " squad=" + std::to_string(event.squad);
    if (event.priority != 0)
        line += " priority=" + std::to_string(event.priority);
    if (event.has_position)
        line += " at=" + number_text(event.position.x) + "," + number_text(event.position.y) + "," +
                number_text(event.position.z);
    for (const auto& [name, value] : event.numbers)
        line += " n." + escaped(name) + "=" + number_text(value);
    for (const auto& [name, value] : event.texts)
        line += " s." + escaped(name) + "=" + escaped(value);
    return line;
}

bool read_event_line(std::string_view line, Event& out)
{
    out = Event{};
    bool has_kind = false;
    while (!line.empty())
    {
        const std::size_t space = line.find(' ');
        const std::string_view part = line.substr(0, space);
        line = space == std::string_view::npos ? std::string_view{} : line.substr(space + 1);
        if (part.empty())
            continue;
        const std::size_t equals = part.find('=');
        if (equals == std::string_view::npos)
            return false;
        const std::string_view name = part.substr(0, equals), value = part.substr(equals + 1);
        double number = 0;
        if (name == "kind")
        {
            out.kind = unescaped(value);
            has_kind = true;
        }
        else if (name == "at")
        {
            const std::size_t first = value.find(','), second = value.find(',', first + 1);
            double x = 0, y = 0, z = 0;
            if (first == std::string_view::npos || second == std::string_view::npos ||
                !to_number(value.substr(0, first), x) || !to_number(value.substr(first + 1, second - first - 1), y) ||
                !to_number(value.substr(second + 1), z))
                return false;
            out.at(Vec3{static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)});
        }
        else if (name.substr(0, 2) == "s.")
            out.texts.emplace_back(unescaped(name.substr(2)), unescaped(value));
        else if (!to_number(value, number))
            return false;
        else if (name == "t")
            out.time = number;
        else if (name == "source")
            out.source = static_cast<Handle>(number);
        else if (name == "subject")
            out.subject = static_cast<Handle>(number);
        else if (name == "squad")
            out.squad = static_cast<SquadId>(number);
        else if (name == "priority")
            out.priority = static_cast<int>(number);
        else if (name.substr(0, 2) == "n.")
            out.numbers.emplace_back(unescaped(name.substr(2)), number);
        else
            return false;
    }
    return has_kind;
}

void DebugCore::configure(const DebugSettings& settings)
{
    settings_ = settings;
}

const DebugSettings& DebugCore::settings() const
{
    return settings_;
}

bool DebugCore::on() const
{
    return settings_.enabled;
}

bool DebugCore::shows(SquadId squad, Handle soldier) const
{
    if (!settings_.enabled)
        return false;
    const bool squad_fits = squad == kNoSquad || listed(settings_.squads, squad);
    const bool soldier_fits = soldier == kNoHandle || listed(settings_.soldiers, soldier);
    return squad_fits && soldier_fits;
}

bool DebugCore::records(std::string_view kind) const
{
    if (!settings_.enabled || !settings_.record_events)
        return false;
    if (settings_.kinds.empty())
        return true;
    for (const std::string& pattern : settings_.kinds)
        if (kind_matches(kind, pattern))
            return true;
    return false;
}

void DebugCore::line(const Vec3& from, const Vec3& to, std::uint32_t colour, double seconds)
{
    if (settings_.enabled && settings_.draw)
        shapes_.push_back(DebugLine{from, to, colour, seconds});
}

void DebugCore::marker(const Vec3& at, float size, std::uint32_t colour, double seconds)
{
    if (!settings_.enabled || !settings_.draw)
        return;
    const float half = size * 0.5f;
    shapes_.push_back(DebugLine{at - Vec3{half, 0, 0}, at + Vec3{half, 0, 0}, colour, seconds});
    shapes_.push_back(DebugLine{at - Vec3{0, half, 0}, at + Vec3{0, half, 0}, colour, seconds});
    shapes_.push_back(DebugLine{at - Vec3{0, 0, half}, at + Vec3{0, 0, half}, colour, seconds});
}

void DebugCore::text(Handle soldier, SquadId squad, std::string_view topic, std::string_view text_in)
{
    if (!shows(squad, soldier))
        return;
    // A soldier's topics are kept under his handle, a squad's under its id in the upper half.
    const std::uint64_t who = soldier != kNoHandle ? soldier : (static_cast<std::uint64_t>(squad) << 32);
    std::string& held = topics_[{who, std::string(topic)}];
    if (held == text_in)
        return;
    held = std::string(text_in);
    std::string line = "t=" + number_text(now_);
    if (soldier != kNoHandle)
        line += " soldier=" + std::to_string(soldier);
    if (squad != kNoSquad)
        line += " squad=" + std::to_string(squad);
    lines_.push_back(line + " " + std::string(topic) + ": " + held);
}

void DebugCore::count(std::string_view counter, std::int64_t by)
{
    if (!settings_.enabled)
        return;
    const auto found = counters_.find(counter);
    if (found == counters_.end())
        counters_.emplace(std::string(counter), by);
    else
        found->second += by;
}

void DebugCore::fault(std::string_view counter, Handle soldier, std::string_view detail)
{
    const auto found = counters_.find(counter);
    if (found == counters_.end())
        counters_.emplace(std::string(counter), 1);
    else
        ++found->second;
    bool& logged = faults_[std::string(counter)];
    if (logged && !settings_.enabled)
        return;
    logged = true;
    std::string line = "t=" + number_text(now_) + " FAULT " + std::string(counter);
    if (soldier != kNoHandle)
        line += " soldier=" + std::to_string(soldier);
    if (!detail.empty())
        line += ": " + std::string(detail);
    lines_.push_back(std::move(line));
}

void DebugCore::declare(std::string_view name)
{
    if (!name.empty())
        declared_.emplace(std::string(name), true);
}

void DebugCore::measure(std::string_view name, double value)
{
    if (!settings_.enabled || name.empty() || !std::isfinite(value))
        return;
    auto found = measures_.find(name);
    if (found == measures_.end())
        found = measures_.emplace(std::string(name), Distribution()).first;
    found->second.add(value, settings_.measure_accuracy);
}

bool DebugCore::fed(std::string_view name) const
{
    return declared_.find(name) != declared_.end() || counters_.find(name) != counters_.end() ||
           measures_.find(name) != measures_.end();
}

// Bucket n holds the values from base^(n-1), not included, up to base^n. With base (1 + a) / (1 - a) the middle
// of a bucket is within the share a of every value in it.
void Distribution::add(double value, double accuracy)
{
    if (base_ <= 1)
        base_ = (1 + accuracy) / (1 - accuracy);
    if (count_ == 0 || value < least_)
        least_ = value;
    if (count_ == 0 || value > most_)
        most_ = value;
    ++count_;
    sum_ += value;
    if (value == 0)
    {
        ++zero_;
        return;
    }
    const std::int64_t bucket = static_cast<std::int64_t>(std::ceil(std::log(std::fabs(value)) / std::log(base_)));
    ++(value > 0 ? above_ : below_)[bucket];
}

std::uint64_t Distribution::count() const
{
    return count_;
}

double Distribution::mean() const
{
    return count_ ? sum_ / static_cast<double>(count_) : 0;
}

double Distribution::least() const
{
    return least_;
}

double Distribution::most() const
{
    return most_;
}

double Distribution::quantile(double share) const
{
    if (count_ == 0)
        return 0;
    // Nearest rank: the smallest reading that has at least this share of all readings at or below it, so a high
    // percentile of few readings is their largest. Counted from the smallest: the most negative, then 0, then up.
    const double wanted = std::ceil(std::clamp(share, 0.0, 1.0) * static_cast<double>(count_));
    const std::uint64_t rank = wanted < 1 ? 0 : static_cast<std::uint64_t>(wanted) - 1;
    const auto middle = [&](std::int64_t bucket) {
        return 2.0 * std::pow(base_, static_cast<double>(bucket)) / (base_ + 1.0);
    };
    std::uint64_t seen = 0;
    for (auto entry = below_.rbegin(); entry != below_.rend(); ++entry)
        if ((seen += entry->second) > rank)
            return std::clamp(-middle(entry->first), least_, most_);
    if ((seen += zero_) > rank)
        return 0;
    for (const auto& [bucket, readings] : above_)
        if ((seen += readings) > rank)
            return std::clamp(middle(bucket), least_, most_);
    return most_;
}

bool Distribution::statistic(std::string_view word, double& out) const
{
    if (word == "mean")
        out = mean();
    else if (word == "min")
        out = least();
    else if (word == "max")
        out = most();
    else if (word.size() > 1 && word.front() == 'p')
    {
        const std::string digits(word.substr(1));
        char* end = nullptr;
        const double percent = std::strtod(digits.c_str(), &end);
        if (end == digits.c_str() || *end != 0 || percent < 0 || percent > 100)
            return false;
        out = quantile(percent / 100.0);
    }
    else
        return false;
    return true;
}

void DebugCore::record(const Event& event)
{
    if (records(event.kind) && shows(event.squad, event.source))
        lines_.push_back(event_line(event));
}

void DebugCore::forget(Handle soldier)
{
    for (auto topic = topics_.begin(); topic != topics_.end();)
        topic = topic->first.first == soldier ? topics_.erase(topic) : std::next(topic);
}

std::map<std::string, std::string> DebugCore::topics(Handle soldier, SquadId squad) const
{
    const std::uint64_t who = soldier != kNoHandle ? soldier : (static_cast<std::uint64_t>(squad) << 32);
    std::map<std::string, std::string> out;
    for (const auto& [key, held] : topics_)
        if (key.first == who)
            out[key.second] = held;
    return out;
}

std::int64_t DebugCore::counter(std::string_view name) const
{
    const auto found = counters_.find(name);
    return found == counters_.end() ? 0 : found->second;
}

std::string DebugCore::summary(double now, double allowance, std::size_t waiting_events, std::size_t jobs)
{
    now_ = now;
    if (!settings_.enabled || settings_.summary_interval <= 0)
        return {};
    if (last_summary_ >= 0 && now >= last_summary_ && now - last_summary_ < settings_.summary_interval)
        return {};
    last_summary_ = now;
    std::string line = "t=" + number_text(now) + " summary allowance_ms=" + number_text(allowance * 1000.0) +
                       " events_waiting=" + std::to_string(waiting_events) + " jobs=" + std::to_string(jobs);
    for (const auto& [name, value] : counters_)
        line += " " + name + "=" + std::to_string(value);
    return line;
}

std::vector<std::string> DebugCore::run_report(double seconds) const
{
    std::vector<std::string> out;
    const double minutes = seconds / 60.0;
    for (const RunCheck& check : settings_.checks)
    {
        if (!check.measure.empty())
        {
            const auto found = measures_.find(check.measure);
            double value = 0;
            if (found == measures_.end() || found->second.count() == 0)
            {
                out.push_back("SKIP " + check.name + ": measure " + check.measure +
                              (fed(check.measure) ? " has no reading in this run" : " is fed by no running module"));
                continue;
            }
            found->second.statistic(check.statistic, value);
            const bool good =
                (!check.has_most || value <= check.at_most) && (!check.has_least || value >= check.at_least);
            std::string line = std::string(!check.has_most && !check.has_least ? "INFO " : good ? "PASS " : "FAIL ") +
                               check.name + ": " + check.statistic + " of " + check.measure + " is " +
                               number_text(value) + " over " + std::to_string(found->second.count()) + " readings";
            if (check.has_most)
                line += ", at most " + number_text(check.at_most);
            if (check.has_least)
                line += ", at least " + number_text(check.at_least);
            out.push_back(std::move(line));
            continue;
        }
        if (!fed(check.counter))
        {
            out.push_back("SKIP " + check.name + ": counter " + check.counter + " is fed by no running module");
            continue;
        }
        const std::int64_t value = counter(check.counter);
        const double allowed = check.per_minute * minutes;
        const bool good = static_cast<double>(value) <= allowed;
        out.push_back(std::string(good ? "PASS " : "FAIL ") + check.name + ": " + check.counter + " is " +
                      std::to_string(value) + ", allowed " + number_text(allowed) + " in " + number_text(seconds) +
                      " s");
    }
    return out;
}

void DebugCore::reset()
{
    counters_.clear();
    measures_.clear();
    faults_.clear();
    topics_.clear();
    last_summary_ = -1;
}

std::vector<std::string>& DebugCore::lines()
{
    return lines_;
}

std::vector<DebugLine>& DebugCore::shapes()
{
    return shapes_;
}
} // namespace npci

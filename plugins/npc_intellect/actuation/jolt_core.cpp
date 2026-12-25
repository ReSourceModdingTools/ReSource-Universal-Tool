#include "jolt_core.hpp"
#include "number_fields.hpp"

#include <algorithm>
#include <utility>

namespace npci
{
void JoltTable::set(const JoltSettings& settings)
{
    const std::lock_guard<std::mutex> held(own_);
    settings_ = settings;
}

bool JoltTable::waits(Handle npc) const
{
    const std::lock_guard<std::mutex> held(own_);
    const auto row = rows_.find(npc);
    return row != rows_.end() && row->second.next.number >= 0;
}

void JoltTable::offer(Handle npc, const JoltClip& clip, bool open)
{
    const std::lock_guard<std::mutex> held(own_);
    Row& row = rows_[npc];
    row.next = clip;
    row.open = open;
}

void JoltTable::open(Handle npc, bool on)
{
    const std::lock_guard<std::mutex> held(own_);
    if (const auto row = rows_.find(npc); row != rows_.end())
        row->second.open = on;
}

void JoltTable::withdraw(Handle npc)
{
    const std::lock_guard<std::mutex> held(own_);
    if (const auto row = rows_.find(npc); row != rows_.end())
    {
        row->second.next = {};
        row->second.asked = -1;
    }
}

void JoltTable::forget(Handle npc)
{
    const std::lock_guard<std::mutex> held(own_);
    rows_.erase(npc);
}

void JoltTable::clear()
{
    const std::lock_guard<std::mutex> held(own_);
    rows_.clear();
    seen_.clear();
}

double JoltTable::show(Handle npc, double clock)
{
    const std::lock_guard<std::mutex> held(own_);
    const auto found = rows_.find(npc);
    if (!settings_.enabled || found == rows_.end())
        return 0;
    Row& row = found->second;
    if (clock < row.busy_until)
        return row.running;
    if (row.next.number < 0)
        return 0;
    if (row.asked < 0)
    {
        row.asked = clock;
        row.by_shot = false;
    }
    return row.next.seconds;
}

std::vector<Handle> JoltTable::known() const
{
    const std::lock_guard<std::mutex> held(own_);
    std::vector<Handle> out;
    for (const auto& [npc, row] : rows_)
        out.push_back(npc);
    return out;
}

std::vector<JoltSeen> JoltTable::take_seen()
{
    const std::lock_guard<std::mutex> held(own_);
    return std::exchange(seen_, {});
}

void JoltTable::landed(Handle npc, double clock)
{
    const std::lock_guard<std::mutex> held(own_);
    const auto found = rows_.find(npc);
    if (!settings_.enabled || found == rows_.end())
        return;
    Row& row = found->second;
    if (!row.open || row.next.number < 0 || row.asked >= 0 || clock < row.busy_until)
        return;
    row.asked = clock;
    row.by_shot = true;
}

std::vector<JoltStart> JoltTable::picture(double clock, const std::function<bool(Handle, int)>& still)
{
    const std::lock_guard<std::mutex> held(own_);
    std::vector<JoltStart> out;
    for (auto& [npc, row] : rows_)
    {
        const auto told = [&, &row = row] {
            seen_.push_back(std::move(row.seen));
            row.seen = {};
            row.number = -1;
        };
        if (row.number >= 0)
        {
            const bool there = still(npc, row.number);
            if (there && row.seen.moves_after < 0)
                row.seen.moves_after = clock - row.seen.asked;
            if (there && clock - row.began >= settings_.fade_in_s)
                row.seen.full_after = clock - row.seen.asked;
            if (!there || row.seen.full_after >= 0)
                told();
        }
        if (row.asked < 0 || row.next.number < 0)
            continue;
        if (row.number >= 0)
            told();
        out.push_back({npc, row.next});
        row.number = row.next.number;
        row.began = clock;
        row.running = row.next.seconds;
        row.busy_until = clock + row.next.seconds * settings_.again_share;
        row.seen = {npc, row.next.name, row.next.seconds, row.by_shot, row.asked};
        row.next = {};
        row.asked = -1;
    }
    return out;
}

void JoltTable::failed(Handle npc)
{
    const std::lock_guard<std::mutex> held(own_);
    if (const auto row = rows_.find(npc); row != rows_.end())
    {
        row->second.number = -1;
        row->second.busy_until = -1;
    }
}

bool read_jolt_settings(std::string_view text_in, JoltSettings& out, Problems& problems)
{
    rapidjson::Document document;
    if (!open_settings(text_in, "npc-intellect-jolt-v1", document, problems))
        return false;
    JoltSettings read;
    bool good = read_numbers(document,
                             {{"weight", &read.weight, NumberRule::share},
                              {"fade_in_s", &read.fade_in_s, NumberRule::above_zero},
                              {"fade_out_s", &read.fade_out_s, NumberRule::above_zero},
                              {"again_share", &read.again_share, NumberRule::share}},
                             {"format", "about", "enabled", "use"}, "jolt", problems);
    if (!text(document, "use", read.use) || read.use.empty())
    {
        problems.push_back("jolt: \"use\" is missing");
        good = false;
    }
    flag(document, "enabled", read.enabled);
    if (good)
        out = read;
    return good;
}
} // namespace npci

#include "formats/map_audio_entities.hpp"
#include "foundation/core.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <stdexcept>

namespace rsr::map::audio_zones
{
// The S3 client orders the trigger list.
// It picks the first containing resolved environment.
// Event targets are computed separately before time smoothing.
Mix blend(std::vector<Zone> zones)
{
    std::stable_sort(zones.begin(), zones.end(), [](const Zone &a, const Zone &b) {
        return a.priority != b.priority ? a.priority > b.priority : a.extent < b.extent;
    });
    Mix result;
    const Zone *winner = nullptr;
    std::map<int, std::map<std::string, float>, std::greater<int>> groups;
    for (const auto &z : zones)
    {
        if (!z.environment.empty() && z.distance == 0)
        {
            if (!winner)
            {
                winner = &z;
                result.environment = z.environment;
            }
            else if (z.priority == winner->priority && z.extent == winner->extent &&
                     lower(z.environment) != lower(winner->environment))
            {
                result.tied = true;
                result.environment.clear();
            }
        }
        if (z.event.empty() || z.distance > z.fade)
            continue;
        const float inverse = z.fade <= 0.0001f ? 0.f : 1.f / z.fade;
        auto &weight = groups[z.priority][lower(z.event)];
        weight = std::max(weight, 1.f - z.distance * inverse);
    }
    float remaining = 1.f;
    std::map<std::string, float> targets;
    for (const auto &[priority, events] : groups)
    {
        if (remaining <= 0.001f)
            break;
        float sum = 0;
        for (const auto &event : events)
            sum += event.second;
        // The native branch compares against the remaining budget, not 1.
        const float scale = remaining < sum ? remaining / sum : remaining;
        for (const auto &[name, weight] : events)
        {
            const float share = scale * weight;
            auto &target = targets[name];
            target = std::max(target, std::sqrt(share));
            remaining -= share;
        }
    }
    for (const auto &target : targets)
        if (target.second > 0.001f)
            result.gains.emplace_back(target);
    return result;
}

std::string preview(const Document &doc, Vec3 listener, const std::vector<std::string> &environments)
{
    std::vector<Zone> zones;
    unsigned skipped = 0, unresolved = 0;
    for (const auto &e : doc.entities)
    {
        if (e.property("classname") != "trigger_soundscape")
            continue;
        AudioEntityDraft box;
        std::string error;
        if (!e.property("parentBrushModel").empty() || !inspect_audio_entity(doc, e.id, box, error))
        {
            ++skipped;
            continue;
        }
        const auto lo = box.minimum, hi = box.maximum;
        const auto size = hi - lo;
        Zone z;
        z.extent = float(size.x + size.y + size.z);
        // Maximum outside plane distance for a single axis-aligned box.
        z.distance = float(std::max({0., lo.x - listener.x, lo.y - listener.y, lo.z - listener.z, listener.x - hi.x,
                                     listener.y - hi.y, listener.z - hi.z}));
        const auto priority = e.property("priority"), fade = e.property("fade_dist");
        if (!priority.empty())
            std::from_chars(priority.data(), priority.data() + priority.size(), z.priority);
        if (!fade.empty())
            z.fade = std::stof(fade);
        z.event = e.property("play_event");
        if (z.event.empty())
            z.event = e.property("soundscape_name");
        z.event.resize(std::min<size_t>(63, z.event.size()));
        auto env = e.property("environment").substr(0, 63);
        if (!env.empty() && z.distance == 0)
        {
            const auto match = std::find_if(environments.begin(), environments.end(),
                                            [&](const auto &name) { return lower(name) == lower(env); });
            if (match != environments.end())
                z.environment = *match;
            else
                ++unresolved;
        }
        zones.push_back(std::move(z));
    }
    auto mix = blend(std::move(zones));
    std::string report = "Environment  ";
    if (environments.empty())
        report += "Load installed names to resolve environments.";
    else if (mix.tied)
        report += "Equal priority and size. Runtime order unknown.";
    else
        report += mix.environment.empty() ? "No resolved box at listener" : mix.environment;
    if (unresolved)
        report += "\nUnresolved environments  " + std::to_string(unresolved);
    if (skipped)
        report += "\nSkipped moving or unsupported volumes  " + std::to_string(skipped);
    if (mix.gains.empty())
        report += "\nNo event targets";
    for (const auto &[event, gain] : mix.gains)
        report += "\n" + event + "  " + std::to_string(gain);
    return report;
}
}

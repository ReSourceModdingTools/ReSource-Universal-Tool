#include "formats/efct.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <map>
#include <sstream>
#include <thread>

namespace rsr
{
EfctCoverageReport efct_coverage_report(std::span<const Package> packages,
                                        std::span<const std::pair<std::size_t, std::size_t>> selected, unsigned workers,
                                        std::optional<double> sample_time, std::uint32_t seed)
{
    if (!workers) // 0 = auto: one worker per hardware thread
        workers = std::max(1u, std::thread::hardware_concurrency());
    if (sample_time && (!std::isfinite(*sample_time) || *sample_time < 0))
        throw Error("EFCT sample time must be finite and nonnegative");
    const auto started = std::chrono::steady_clock::now();
    std::vector<std::pair<std::size_t, std::size_t>> jobs;
    for (const auto &ref : selected)
    {
        if (ref.first >= packages.size() || ref.second >= packages[ref.first].assets.size())
            throw Error("EFCT report selection is outside its package");
        if (packages[ref.first].format == "rpak" && packages[ref.first].assets[ref.second].type == "efct")
            jobs.push_back(ref);
    }
    if (jobs.empty())
        throw Error("No EFCT assets matched the report selection");
    struct Observation
    {
        std::string json, blocker;
        bool parsed = false, compiled = false, partial = false, sampled = false, live = false;
        std::size_t frames = 0;
    };
    std::vector<Observation> observations(jobs.size());
    std::atomic_size_t next{0};
    {
        std::vector<std::jthread> threads;
        for (std::size_t t = 0; t < std::min<std::size_t>(workers, jobs.size()); ++t)
            threads.emplace_back([&] {
                for (;;)
                {
                    const auto i = next.fetch_add(1);
                    if (i >= jobs.size())
                        return;
                    const auto [pi, ai] = jobs[i];
                    const auto &package = packages[pi];
                    const auto &asset = package.assets[ai];
                    auto &result = observations[i];
                    std::string name = asset.name;
                    std::size_t elements = 0, maximum_live = 0;
                    try
                    {
                        const auto definition = inspect_efct(package, asset);
                        result.parsed = true;
                        name = definition.name;
                        elements = definition.elements.size();
                        const auto compile = compile_efct(definition, packages);
                        result.compiled = bool(compile.program);
                        result.partial = result.compiled && !compile.blocker.empty();
                        result.blocker = compile.blocker;
                        if (compile.program)
                        {
                            const auto times = sample_time ? std::vector<double>{*sample_time}
                                                           : efct_sample_times(*compile.program, true);
                            for (const auto time : times)
                            {
                                const auto sample = sample_efct(*compile.program, time, seed);
                                ++result.frames;
                                maximum_live = std::max(maximum_live, sample.particles.size());
                            }
                            result.sampled = true;
                            result.live = maximum_live > 0;
                        }
                    }
                    catch (const std::exception &error)
                    {
                        result.blocker = error.what();
                    }
                    std::ostringstream json;
                    json << "{\"guid\":" << json_string(hex64(asset.guid)) << ",\"name\":" << json_string(name)
                         << ",\"package\":" << json_string(path_text(package.path)) << ",\"elements\":" << elements
                         << ",\"parsed\":" << (result.parsed ? "true" : "false")
                         << ",\"cpuCompatible\":" << (result.compiled ? "true" : "false") << ",\"simulation\":"
                         << json_string(!result.compiled ? "blocked"
                                        : result.partial ? "partial"
                                                         : "simulated")
                         << ",\"sampled\":" << (result.sampled ? "true" : "false")
                         << ",\"sampleCount\":" << result.frames << ",\"maximumLiveParticles\":" << maximum_live
                         << ",\"firstBlocker\":" << json_string(result.blocker) << "}";
                    result.json = json.str();
                }
            });
    }
    std::size_t parsed = 0, compiled = 0, partial = 0, sampled = 0, live = 0, frames = 0, errors = 0;
    std::map<std::string, std::size_t> blockers;
    for (const auto &result : observations)
    {
        parsed += result.parsed;
        compiled += result.compiled;
        partial += result.partial;
        sampled += result.sampled;
        live += result.live;
        frames += result.frames;
        if (!result.parsed || (result.compiled && !result.sampled))
            ++errors;
        if (!result.blocker.empty())
            ++blockers[result.blocker];
    }
    std::vector<std::pair<std::string, std::size_t>> ranked(blockers.begin(), blockers.end());
    std::sort(ranked.begin(), ranked.end(), [](const auto &a, const auto &b) {
        return a.second != b.second ? a.second > b.second : a.first < b.first;
    });
    std::ostringstream report;
    report.precision(17);
    report << "{\"schema\":\"resource-efct-cpu-coverage-v1\",\"passed\":" << (errors ? "false" : "true")
           << ",\"total\":" << jobs.size() << ",\"checked\":" << jobs.size() << ",\"parsed\":" << parsed
           << ",\"cpuCompatible\":" << compiled << ",\"runtime\":\"native\",\"simulated\":" << compiled - partial
           << ",\"partial\":" << partial << ",\"blocked\":" << jobs.size() - compiled << ",\"sampled\":" << sampled
           << ",\"withLiveParticles\":" << live << ",\"sampleCount\":" << frames << ",\"errors\":" << errors
           << ",\"cpuCompatiblePercent\":" << 100.0 * compiled / jobs.size()
           << ",\"materialsChecked\":false,\"gpuChecked\":false,\"pixelsChecked\":false,\"renderReady\":null"
           << ",\"sampleMode\":" << json_string(sample_time ? "single-time" : "extended-schedule")
           << ",\"seed\":" << seed << ",\"workers\":" << std::min<std::size_t>(workers, jobs.size())
           << ",\"reportSeconds\":" << std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count()
           << ",\"firstBlockers\":[";
    bool comma = false;
    for (const auto &[reason, count] : ranked)
    {
        if (comma)
            report << ',';
        comma = true;
        report << "{\"reason\":" << json_string(reason) << ",\"count\":" << count << "}";
    }
    report << "],\"effects\":[";
    comma = false;
    for (const auto &result : observations)
    {
        if (comma)
            report << ',';
        comma = true;
        report << result.json;
    }
    report << "]}";
    return {report.str(), errors == 0,
            jobs.size(),  parsed,
            compiled,     sampled,
            live,         frames,
            errors,       std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count()};
}
}

#include "modules/ReBuild/map_cover_candidates.hpp"
#include "formats/map_project_io.hpp"
#include "foundation/map_parallel.hpp"
#include "foundation/core.hpp"
#include <charconv>
#include <fstream>
#include <iostream>
#include <cmath>
#include <iomanip>
namespace rsr::map
{
int run_map_cover_candidates_cli(const std::vector<std::string> &args)
{
    if (args.size() < 2)
        throw Error(
            "map-cover-candidates MAP [--spacing N] [--memory-mib N] [--threads N] [--max N] [--floor OBJECT_ID]...");
    CoverCandidateOptions o;
    auto integer = [](const std::string &text, std::uint64_t maximum) {
        std::uint64_t value{};
        const auto r = std::from_chars(text.data(), text.data() + text.size(), value);
        if (r.ec != std::errc{} || r.ptr != text.data() + text.size() || value > maximum)
            throw Error("Invalid bounded cover option integer");
        return value;
    };
    for (std::size_t i = 2; i < args.size(); ++i)
    {
        const auto flag = args[i];
        if (++i == args.size())
            throw Error("Missing cover option value");
        if (flag == "--threads")
            o.workers = unsigned(integer(args[i], map_worker_hard_limit));
        else if (flag == "--max")
            o.candidate_limit = std::size_t(integer(args[i], (std::numeric_limits<std::size_t>::max)()));
        else if (flag == "--memory-mib")
            o.memory_budget = std::size_t(integer(args[i], map_parallel_max_memory >> 20)) << 20;
        else if (flag == "--floor")
        {
            o.floor_objects.push_back(integer(args[i], max_object_id));
        }
        else if (flag == "--spacing")
        {
            auto r = std::from_chars(args[i].data(), args[i].data() + args[i].size(), o.spacing);
            if (r.ec != std::errc{} || r.ptr != args[i].data() + args[i].size() || !std::isfinite(o.spacing))
                throw Error("Invalid finite cover spacing");
        }
        else
            throw Error("Unknown cover option: " + flag);
    }
    const auto path = path_utf8(args[1]);
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input)
        throw Error("Cannot open cover source map");
    const auto extent = input.tellg();
    if (extent < 0 || std::uint64_t(extent) > map_memory_budget(0))
        throw Error("Cover source file exceeds available memory");
    std::string text(std::size_t(extent), '\0');
    input.seekg(0);
    if (!text.empty())
        input.read(text.data(), std::streamsize(text.size()));
    if (std::size_t(input.gcount()) != text.size() || input.peek() != std::char_traits<char>::eof())
        throw Error("Cover source changed/truncated while reading");
    Document document;
    std::string error;
    const bool project = lower(path_text(path.extension())) == ".rmap";
    if (!(project ? parse_project(text, document, error) : parse(text, document, error)))
        throw Error(error);
    CoverCandidateResult result;
    if (!generate_cover_candidates(document, o, result, error))
        throw Error(error);
    std::cout
        << std::setprecision(17)
        << "{\"success\":true,\"engine_ready\":false,\"profile\":\"reviewable-geometric-cover-proposals\","
           "\"source_sha256\":"
        << json_string(sha256_hex(std::span(reinterpret_cast<const std::uint8_t *>(text.data()), text.size())))
        << ",\"samples\":" << result.samples << ",\"work\":" << result.work
        << ",\"workers\":" << result.parallel.workers << ",\"truncated\":" << result.truncated << ",\"candidates\":[";
    bool comma = false;
    for (const auto &c : result.candidates)
    {
        if (comma)
            std::cout << ',';
        comma = true;
        std::cout << "{\"origin\":[" << c.origin.x << ',' << c.origin.y << ',' << c.origin.z << "],\"yaw\":" << c.yaw
                  << ",\"classname\":" << json_string(c.crouching ? "info_node_cover_crouch" : "info_node_cover_stand")
                  << ",\"floor\":" << c.floor << ",\"wall\":" << c.wall << ",\"wall_distance\":" << c.wall_distance
                  << '}';
    }
    std::cout << "]}\n";
    return 0;
}
}

// Native graph inspection and offline candidate baking.
#include "modules/ReBuild/map_ai_graph_cli.hpp"
#include "foundation/publish_rename.hpp"
#include "foundation/map_naming.hpp"
#include "modules/ReBuild/map_ai_graph.hpp"
#include "foundation/core.hpp"
#include "foundation/map_parallel.hpp"
#include "modules/ReBuild/map_ai_graph_bake.hpp"
#include <unordered_set>
#include <fstream>
#include <charconv>
#include <iostream>
// Reuse the candidate baker so the graph covers the final BSP and descriptor-ordered partitions.
#include "formats/map_bsp_job.hpp"
#include "formats/map_navmesh.hpp"
#include "modules/ReBuild/map_world_collision_packet.hpp"
#include <chrono>
#include <sstream>
namespace rsr::map
{
namespace
{
// A fresh output directory prevents a failed bake from mixing old and new hulls.
template <class Writer> void publish_ai(const fs::path &output, Writer action)
{
    const auto stage = output.parent_path() /
                       (".resource-ai-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    if (!fs::create_directory(stage))
        throw Error("Cannot reserve AI staging directory");
    try
    {
        action([&](const fs::path &path, const auto &data) {
            auto file = stage / path;
            fs::create_directories(file.parent_path());
            std::ofstream out(file, std::ios::binary);
            out.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
            out.close();
            if (!out)
                throw Error("Cannot write AI output: " + path_text(file));
        });
        rsr::publish_rename(stage, output);
    }
    catch (...)
    {
        std::error_code ec;
        fs::remove_all(stage, ec);
        throw;
    }
}
int bake_graph_files(std::vector<std::string> args)
{
    const bool navigation_only = args[0] == "map-navmesh-from-bsp";
    bool discover = navigation_only && args.size() == 7 && args[4] == "--auto-traversal";
    if (navigation_only && args.size() != 4 && !discover)
        throw Error("map-navmesh-from-bsp BSP MAP_NAME NEW_DIRECTORY [--auto-traversal JUMP_TYPE DROP_TYPE]");
    if (!navigation_only && args.size() != 5)
        throw Error("map-ai-graph-bake BSP LARGE.nm MAP_NAME NEW_DIRECTORY");
    const auto &map = args[navigation_only ? 2 : 3];
    if (auto problem = map_name_problem(map); !problem.empty())
        throw Error(problem);
    const auto source = path_utf8(args[1]),
               output = fs::absolute(path_utf8(args[navigation_only ? 3 : 4])).lexically_normal();
    if (fs::exists(output) || !fs::is_directory(output.parent_path()))
        throw Error("Provide a new AI folder under an existing directory");
    bsp::Container image;
    std::string why;
    {
        auto storage = file_view(source);
        if (!bsp::parse_container(storage->span(), image, why, bsp::ContainerProfilePolicy::source_analysis))
            throw Error(why);
    }

    if (navigation_only)
    {
        for (std::size_t i = 0; i < image.lumps.size(); ++i)
            if (i != 3 && i != 14 && i != 16 && i != 18 && i != 19)
                Bytes{}.swap(image.lumps[i].bytes);
        CompileResult scene;
        NavMeshOptions options;
        if (discover)
        {
            auto activity = [](const std::string &raw) {
                unsigned value{};
                auto end = raw.data() + raw.size();
                auto result = std::from_chars(raw.data(), end, value);
                if (result.ec != std::errc{} || result.ptr != end || value > 31 || value == 19)
                    throw Error("Invalid traversal activity");
                return value;
            };
            options.discover_traversals = true;
            options.jump_type = activity(args[5]);
            options.drop_type = activity(args[6]);
        }
        if (!bsp::collect_world_navigation_geometry(image, scene, options.exclusions, why))
            throw Error(why);
        image = {};
        bsp::CandidateNavmeshOutput generated;
        if (!make_candidate_navmesh_callback(std::move(options))(scene, map, generated, why, nullptr))
            throw Error(why);
        publish_ai(output, [&](auto write) {
            for (const auto &file : generated.files)
                write(path_utf8(file.path), file.bytes);
            write("navmesh.json", generated.manifest_json);
        });
        std::cout << generated.manifest_json << '\n';
        return 0;
    }
    auto bounded = [](const fs::path &path, std::size_t limit) {
        auto storage = file_view(path);
        auto data = storage->span();
        if (data.empty() || data.size() > limit)
            throw Error("Empty or oversized graph input: " + path_text(path));
        return Bytes(data.begin(), data.end());
    };
    std::vector<bsp::EntitySidecar> partitions;
    const auto &descriptor = image.lumps[24].bytes;
    if (descriptor.empty() || descriptor.back() != 0)
        throw Error("Missing BSP partition descriptor");
    std::istringstream input(std::string(descriptor.begin(), descriptor.end() - 1));
    std::string token;
    if (!(input >> token) || token != "01*")
        throw Error("Unsupported entity partition version");
    std::unordered_set<std::string> seen;
    while (input >> token)
    {
        if (!(!token.empty() &&
              token.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") == std::string::npos) ||
            !seen.insert(token).second)
            throw Error("Unsafe or duplicate entity partition");
        const auto suffix = "_" + token + ".ent";
        auto path = source.parent_path() / source.stem();
        path += suffix;
        if (fs::exists(path))
            partitions.push_back({suffix, bounded(path, map_memory_budget(0))});
    }
    bsp::CandidateNavmeshOutput navigation;
    navigation.hulls = 1;
    navigation.files.push_back({map_ai_graph_navmesh_path(map), bounded(path_utf8(args[2]), map_memory_budget(0))});
    NavHullOutput hull;
    if (!validate_map_navmesh(navigation.files.front().bytes, hull, why, nullptr))
        throw Error(why);
    if (hull.name != "large")
        throw Error("AI graph requires a large-hull NavMesh");
    bsp::CandidateAiGraphOutput graph;
    Document empty;
    if (!bsp::make_candidate_ai_graph_callback()(empty, empty, image, partitions, navigation, map, graph, why, nullptr))
        throw Error(why);
    publish_ai(output, [&](auto write) {
        write(fs::path("maps/graphs") / (map + ".ain"), graph.bytes);
        write("ai-graph.json", graph.manifest_json);
    });
    std::cout << graph.manifest_json;
    return 0;
}
}
int run_map_ai_graph_cli(const std::vector<std::string> &args)
{
    try
    {
        if (!args.empty() && (args[0] == "map-ai-graph-bake" || args[0] == "map-navmesh-from-bsp"))
            return bake_graph_files(args);
        if (args.size() != 2 || args[0] != "map-ai-graph-validate")
            throw Error("map-ai-graph-validate FILE.ain");
        std::ifstream input(path_utf8(args[1]), std::ios::binary | std::ios::ate);
        if (!input)
            throw Error("Cannot open AI graph input");
        auto size = input.tellg();
        if (size < 0 || std::uint64_t(size) > map_memory_budget(0))
            throw Error("AI graph input exceeds the available memory");
        AiGraphBytes bytes(static_cast<std::size_t>(size));
        input.seekg(0);
        if (!bytes.empty())
            input.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!input || input.peek() != std::char_traits<char>::eof())
            throw Error("AI graph changed while reading or is truncated");
        AiGraphReadback info;
        std::string error;
        if (!validate_ai_graph_bytes(bytes, info, error))
            throw Error(error);
        std::cout << "{\"valid\":true,\"engine_ready\":false,\"version\":" << info.version
                  << ",\"map_revision\":" << info.map_revision << ",\"map_files_crc\":" << info.map_files_crc
                  << ",\"script_revision\":" << info.compatibility << ",\"bytes\":" << info.bytes << ",\"sections\":[";
        bool comma = false;
        for (const auto &section : info.sections)
        {
            if (comma)
                std::cout << ',';
            comma = true;
            std::cout << "{\"name\":" << json_string(section.name) << ",\"offset\":" << section.offset
                      << ",\"bytes\":" << section.bytes << ",\"count\":" << section.count << '}';
        }
        std::cout << "],\"navmesh_crc\":";
        if (info.navmesh_crc)
            std::cout << *info.navmesh_crc;
        else
            std::cout << "null";
        std::cout << "}\n";
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << "{\"valid\":false,\"error\":" << json_string(e.what()) << "}\n";
        return 2;
    }
}
}

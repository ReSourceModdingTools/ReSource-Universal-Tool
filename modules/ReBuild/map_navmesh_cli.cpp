// Original bounded CLI adapter; never starts an external generator or game.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <string_view>
#include <windows.h>
#include "foundation/publish_rename.hpp"
#include "formats/map_navmesh.hpp"
#include "foundation/map_naming.hpp"
#include "formats/rb_ai_navigation.hpp"
#include "formats/map_project_io.hpp"
#include <charconv>
#include <chrono>
#include <fstream>
#include <iostream>
#include <locale>
#include <sstream>
namespace rsr::map
{
namespace
{
// A literal costs nothing while the check passes; a string is read only after the check has filled it.
void need(bool okay, const char *why)
{
    if (!okay)
        throw Error(std::string(why));
}
void need(bool okay, const std::string &why)
{
    if (!okay)
        throw Error(std::string(why));
}
bool map_name(std::string_view value)
{
    return map_name_valid(value);
}
// Whole-file read: the file's own size is the only bound.
Bytes bounded_read(const fs::path &path, std::size_t limit = SIZE_MAX)
{
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    need(bool(stream), "Cannot open navigation input");
    auto size = stream.tellg();
    need(size >= 0 && std::uint64_t(size) <= limit, "Navigation input exceeds byte budget");
    Bytes bytes(static_cast<std::size_t>(size));
    stream.seekg(0);
    if (!bytes.empty())
        stream.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    need(bool(stream) && stream.peek() == std::char_traits<char>::eof(), "Navigation input changed or is truncated");
    return bytes;
}
template <class T> T number(std::string_view text)
{
    T value{};
    auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    need(parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size(), "Invalid navigation numeric argument");
    return value;
}
std::string summary_json(const NavHullOutput &hull, std::size_t byte_size = 0)
{
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << "{\"hull\":" << json_string(hull.name) << ",\"bytes\":" << (byte_size ? byte_size : hull.bytes.size())
      << ",\"tiles\":" << hull.tiles << ",\"polygons\":" << hull.polygons << ",\"islands\":" << hull.islands
      << ",\"persisted_links\":" << hull.persisted_links << ",\"off_mesh_connections\":" << hull.off_mesh_connections
      << ",\"radius\":" << hull.radius << ",\"height\":" << hull.height << ",\"climb\":" << hull.climb
      << ",\"cell_size\":" << hull.cell_size << '}';
    return s.str();
}
void point(std::ostream &out, Vec3 p)
{
    out << '[' << p.x << ',' << p.y << ',' << p.z << ']';
}
}
std::string map_navmesh_manifest(const NavMeshResult &result, std::string_view name)
{
    need(map_name(name), map_name_problem(name));
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << "{\"schema\":\"resource-map-navmesh-v1\",\"map\":" << json_string(name)
      << ",\"native_set_version\":8,\"native_tile_version\":16,\"engine_ready\":false,\"source_triangles\":"
      << result.source_triangles << ",\"peak_native_bytes\":" << result.peak_native_bytes
      << ",\"workers\":" << result.parallel.workers
      << ",\"walkability_backend\":" << json_string(result.walkability_backend)
      << ",\"accelerated_triangles\":" << result.accelerated_triangles
      << ",\"cpu_boundary_triangles\":" << result.cpu_boundary_triangles << ",\"hulls\":[";
    bool comma = false;
    for (auto &hull : result.hulls)
    {
        if (comma)
            s << ',';
        comma = true;
        s << summary_json(hull);
    }
    s << "],\"warnings\":[";
    comma = false;
    for (auto &warning : result.warnings)
    {
        if (comma)
            s << ',';
        comma = true;
        s << json_string(warning);
    }
    s << "]}";
    return s.str();
}
int run_map_navmesh_cli(const std::vector<std::string> &args)
{
    try
    {
        need(!args.empty(), "Missing navigation command");
        if (args[0] == "map-navmesh-validate")
        {
            need(args.size() == 2, "map-navmesh-validate FILE.nm");
            auto bytes = bounded_read(path_utf8(args[1]));
            NavHullOutput result;
            std::string error;
            need(validate_map_navmesh(bytes, result, error), error);
            std::cout << "{\"valid\":true,\"engine_ready\":false,\"summary\":" << summary_json(result, bytes.size())
                      << "}\n";
            return 0;
        }
        if (args[0] == "map-navmesh-query")
        {
            need(args.size() == 8, "map-navmesh-query FILE.nm SX SY SZ EX EY EZ");
            auto bytes = bounded_read(path_utf8(args[1]));
            Vec3 from{number<double>(args[2]), number<double>(args[3]), number<double>(args[4])},
                to{number<double>(args[5]), number<double>(args[6]), number<double>(args[7])};
            NavQueryResult result;
            std::string error;
            need(query_map_navmesh(bytes, from, to, result, error), error);
            std::ostringstream out;
            out.imbue(std::locale::classic());
            out << "{\"start_found\":" << (result.start_found ? "true" : "false")
                << ",\"goal_found\":" << (result.goal_found ? "true" : "false")
                << ",\"reached_goal\":" << (result.reached_goal ? "true" : "false")
                << ",\"partial\":" << (result.partial ? "true" : "false")
                << ",\"corridor_polygons\":" << result.corridor_polygons << ",\"status\":" << result.status
                << ",\"straight_status\":" << result.straight_status << ",\"snapped_start\":";
            point(out, result.snapped_start);
            out << ",\"snapped_goal\":";
            point(out, result.snapped_goal);
            out << ",\"points\":[";
            bool comma = false;
            for (auto p : result.points)
            {
                if (comma)
                    out << ',';
                comma = true;
                point(out, p);
            }
            out << "]}\n";
            std::cout << out.str();
            return 0;
        }
        need(
            args[0] == "map-navmesh-generate" && args.size() >= 4,
            "map-navmesh-generate MAP NEW_DIRECTORY MAP_NAME [--hulls MASK1..31] [--auto-traversal JUMP_TYPE "
            "DROP_TYPE] [--threads N] [--memory-mib MIB] [--max-slope1..60]");
        need(map_name(args[3]), map_name_problem(args[3]));
        NavMeshOptions options;
        for (std::size_t i = 4; i < args.size(); ++i)
        {
            auto flag = args[i];
            need(++i < args.size(), "Navigation option value missing");
            if (flag == "--auto-traversal")
            {
                options.discover_traversals = true;
                options.jump_type = number<unsigned>(args[i]);
                need(++i < args.size(), "Missing drop activity");
                options.drop_type = number<unsigned>(args[i]);
            }
            else if (flag == "--hulls")
                options.hull_mask = number<std::uint32_t>(args[i]);
            else if (flag == "--threads")
                options.workers = number<unsigned>(args[i]);
            else if (flag == "--memory-mib")
            {
                auto mib = number<std::size_t>(args[i]);
                need(mib >= (navmesh_min_memory >> 20) && mib <= (navmesh_max_memory >> 20),
                     "Navigation memory budget must be " + std::to_string(navmesh_min_memory >> 20) +
                         " MiB up to installed memory (" + std::to_string(navmesh_max_memory >> 20) + " MiB)");
                options.memory_budget_bytes = mib * 1024 * 1024;
            }
            else if (flag == "--max-slope")
                options.max_slope_degrees = number<float>(args[i]);
            else
                throw Error("Unknown navigation option: " + flag);
        }
        auto output = fs::absolute(path_utf8(args[2])).lexically_normal();
        need(!fs::exists(output) && fs::is_directory(output.parent_path()),
             "Navigation output must be a new directory beneath an existing parent");
        auto bytes = bounded_read(path_utf8(args[1]));
        std::string_view source(reinterpret_cast<const char *>(bytes.data()), bytes.size());
        Document document;
        std::string error;
        auto extension = lower(path_text(path_utf8(args[1]).extension()));
        need(extension == ".rmap" ? parse_project(source, document, error) : parse(source, document, error), error);
        bool graph = false;
        need(collect_ai_navigation(document, options, graph, error), error);
        CompileOptions compile;
        compile.workers = options.workers;
        compile.plan_lightmap_charts = false;
        auto scene = compile_scene(document, compile);
        need(scene.success, "Navigation source map compilation failed; inspect map diagnostics");
        NavMeshResult generated;
        need(generate_map_navmeshes(scene, options, generated, error), error);
        auto manifest = map_navmesh_manifest(generated, args[3]);
        static std::atomic_uint64_t serial{};
        fs::path staging;
        for (unsigned i = 0; i < 32; ++i)
        {
            staging =
                output.parent_path() / (L".resource-nav-stage-" +
                                        std::to_wstring(std::chrono::steady_clock::now().time_since_epoch().count()) +
                                        L"-" + std::to_wstring(++serial));
            if (CreateDirectoryW(staging.c_str(), nullptr))
                break;
            need(GetLastError() == ERROR_ALREADY_EXISTS, "Cannot create navigation staging directory");
            staging.clear();
        }
        need(!staging.empty(), "Cannot reserve navigation staging directory");
        fs::create_directories(staging / "maps/navmesh");
        auto write = [&](const fs::path &relative, std::span<const std::uint8_t> data) {
            std::ofstream stream(staging / relative, std::ios::binary);
            need(bool(stream), "Cannot create navigation artifact");
            if (!data.empty())
                stream.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
            stream.flush();
            need(bool(stream), "Navigation artifact write failed; staging retained");
            stream.close();
            need(!stream.fail(), "Navigation artifact close failed; staging retained");
        };
        for (auto &hull : generated.hulls)
            write(fs::path("maps/navmesh") / path_utf8(args[3] + "_" + hull.name + ".nm"), hull.bytes);
        write("navmesh.json", {reinterpret_cast<const std::uint8_t *>(manifest.data()), manifest.size()});
        std::error_code moved;
        publish_rename(staging, output, moved);
        need(!moved,
             "Navigation publication failed; owned staging retained, existing destination preserved");
        std::cout << manifest << '\n';
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cout << "{\"success\":false,\"engine_ready\":false,\"error\":" << json_string(e.what()) << "}\n";
        return 1;
    }
}
}

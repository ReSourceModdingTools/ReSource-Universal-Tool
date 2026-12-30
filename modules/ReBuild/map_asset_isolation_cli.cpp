#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "foundation/publish_rename.hpp"
#include "formats/map_asset_isolation_pipeline.hpp"
#include "formats/scratch.hpp"
#include "foundation/map_naming.hpp"
#include "formats/map_project_io.hpp"
#include "foundation/map_parallel.hpp"
#include "foundation/package_time.hpp"
#include "formats/map_particle_precache.hpp"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <set>
#include "map_asset_port.inl"

namespace rsr::map
{
int run_map_asset_isolation(std::span<const std::string> args)
{
    try
    {
        if (args.size() < 2)
            throw Error(
                "map-isolate-assets MAP or map-isolate-package PACKAGE --map-name mp_NAME --provider FILE.rpak ... "
                "--out NEW_DIRECTORY");
        const bool package_mode = args[0] == "map-isolate-package";
        std::string map;
        fs::path out;
        std::vector<fs::path> paths;
        std::set<std::string> once;
        asset_port::Options port;
        for (std::size_t i = 2; i < args.size(); ++i)
        {
            auto flag = args[i];
            if (++i == args.size())
                throw Error("Isolation option value is missing");
            if (flag == "--provider")
            {
                paths.push_back(path_utf8(args[i]));
            }
            else if (!package_mode && flag == "--source")
                port.sources.push_back(path_utf8(args[i]));
            else if (!package_mode && flag == "--target-bank")
                port.banks.push_back(path_utf8(args[i]));
            else
            {
                if (!once.insert(flag).second)
                    throw Error("Repeated isolation option");
                if (flag == "--map-name")
                    map = args[i];
                else if (flag == "--out")
                    out = path_utf8(args[i]);
                else if (!package_mode && flag == "--port-profile")
                    port.profile = path_utf8(args[i]);
                else if (!package_mode && flag == "--port-work")
                    port.work = path_utf8(args[i]);
                else
                    throw Error("Unknown isolation option: " + flag);
            }
        }
        if (map.empty() || out.empty())
            throw Error("Isolation requires --map-name and --out");
        auto input = path_utf8(args[1]);
        MapAssetIsolationResult assets;
        std::string runtime, error;
        // Document warnings (refused or unbound assets with their reasons) are reported, never dropped.
        std::vector<std::string> warnings;
        if (package_mode)
        {
            paths.insert(paths.begin(), input);
            auto packages = load_particle_provider_packages(paths);
            if (packages.empty() || packages.front().assets.empty())
                throw Error("Isolation package has no native assets");
            MapAssetIsolationOptions options;
            options.map_name = map;
            options.created = package_time_now();
            for (const auto &asset : packages.front().assets)
                options.roots.push_back({0, asset.guid});
            options.read_stream = [&packages](std::size_t i, const Asset &asset, std::uint64_t bytes, bool optional) {
                if (i >= packages.size())
                    throw Error("Isolation stream provider is outside the explicit snapshot set");
                return read_asset_stream(packages[i], asset, bytes, optional);
            };
            options.read_stream_into = [&packages](std::size_t i, const Asset &asset, std::span<std::uint8_t> out,
                                                   bool optional) {
                if (i >= packages.size())
                    throw Error("Isolation stream provider is outside the explicit snapshot set");
                read_asset_stream_into(packages[i], asset, out, optional);
            };
            // A game whose files cannot be read only means that everything is packed.
            try
            {
                options.game_streams = game_streams_for({});
            }
            catch (const std::exception &problem)
            {
                warnings.push_back(std::string("Streamed data the game already has is packed again: ") +
                                   problem.what());
            }
            if (!isolate_map_assets(packages, options, assets, error))
                throw Error(error);
            warnings.insert(warnings.end(), assets.warnings.begin(), assets.warnings.end());
        }
        else
        {
            if (fs::file_size(input) > map_memory_budget(0))
                throw Error("Isolation map exceeds the available memory");
            auto raw = read_file(input);
            std::string_view text(reinterpret_cast<const char *>(raw.data()), raw.size());
            Document source;
            bool okay = lower(path_text(input.extension())) == ".rmap" ? parse_project(text, source, error)
                                                                       : parse(text, source, error);
            if (!okay)
                throw Error(error);
            if (!port.profile.empty() || !port.sources.empty() || !port.banks.empty() || !port.work.empty())
                asset_port::convert(source, port, map, paths);
            std::string notice;
            auto packages = complete_document_providers(
                source, std::make_shared<const std::vector<Package>>(load_particle_provider_packages(paths)), &notice);
            MapDocumentAssetIsolation isolated;
            if (!isolate_document_assets(source, map, *packages, isolated, error))
                throw Error(error);
            if (!serialize_project(isolated.runtime_document, runtime, error, false))
                throw Error(error);
            assets = std::move(isolated.assets);
            warnings = std::move(isolated.warnings);
            if (!notice.empty())
                warnings.push_back(std::move(notice));
        }

        out = fs::absolute(out).lexically_normal();
        if (fs::exists(out) || !fs::is_directory(out.parent_path()) || out.filename().empty())
            throw Error("Isolation output must be a fresh directory beneath an existing parent");
        auto parent = fs::canonical(out.parent_path());
        out = parent / out.filename();
        for (auto p = parent; !p.empty(); p = p.parent_path())
        {
            auto attrs = GetFileAttributesW(p.c_str());
            if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
                throw Error("Isolation output parent contains a reparse point");
            if (p == p.parent_path())
                break;
        }
        static std::atomic_uint64_t serial{};
        fs::path stage;
        for (unsigned i = 0; i < 32; ++i)
        {
            auto token = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
                         std::to_string(++serial);
            stage = parent / path_utf8(".resource-isolation-stage-" + token);
            std::error_code ec;
            if (fs::create_directory(stage, ec))
                break;
            stage.clear();
        }
        if (stage.empty())
            throw Error("Cannot reserve isolation staging directory");
        own_scratch(stage);
        auto write = [&](std::string_view name, std::span<const std::uint8_t> bytes) {
            auto path = stage / checked_relative(name);
            if (path.parent_path() != stage)
                throw Error("Isolation standalone output requires plain basenames");
            HANDLE handle = CreateFileW(path.c_str(), GENERIC_WRITE | GENERIC_READ, 0, nullptr, CREATE_NEW,
                                        FILE_ATTRIBUTE_NORMAL, nullptr);
            if (handle == INVALID_HANDLE_VALUE)
                throw Error("Cannot create fresh isolation output; staging retained at " + path_text(stage));
            bool success = false;
            try
            {
                std::size_t cursor = 0;
                while (cursor < bytes.size())
                {
                    auto count = DWORD(std::min<std::size_t>(bytes.size() - cursor, 1024 * 1024));
                    DWORD written{};
                    if (!WriteFile(handle, bytes.data() + cursor, count, &written, nullptr) || written != count)
                        throw Error("Isolation staging write failed");
                    cursor += written;
                }
                if (!FlushFileBuffers(handle))
                    throw Error("Isolation staging flush failed");
                success = true;
            }
            catch (...)
            {
                CloseHandle(handle);
                throw;
            }
            CloseHandle(handle);
            // The file is read back and compared byte for byte with what was meant to be written. That is the check
            // two SHA256 passes made, without hashing either side.
            const auto read_back_equal = [&] {
                const auto disk = read_file(path);
                return disk.size() == bytes.size() && std::equal(disk.begin(), disk.end(), bytes.begin());
            };
            if (!success || !read_back_equal())
                throw Error("Isolation staging readback failed");
        };
        for (auto &file : assets.files)
            write(file.path, file.bytes);
        if (!package_mode)
            write("runtime.rmap", {reinterpret_cast<const std::uint8_t *>(runtime.data()), runtime.size()});
        auto receipt = assets.receipt_json;
        if (receipt.empty())
            receipt = "{\"schema\":\"resource-map-asset-isolation-empty-v1\",\"map\":" + json_string(map) +
                      ",\"assets\":0,\"engine_ready\":false}";
        write("asset-isolation.json", {reinterpret_cast<const std::uint8_t *>(receipt.data()), receipt.size()});
        if (std::error_code moved; publish_rename(stage, out, moved), moved)
            throw Error("Isolation publication failed; fresh staging retained at " + path_text(stage));
        std::cout << "{\"published\":true,\"engine_ready\":false,\"assets\":" << assets.identities.size()
                  << ",\"output\":" << json_string(path_text(out)) << ",\"warnings\":[";
        for (std::size_t i = 0; i < warnings.size(); ++i)
            std::cout << (i ? "," : "") << json_string(warnings[i]);
        std::cout << "]}\n";
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << "Map asset isolation: " << e.what() << '\n';
        return 2;
    }
}
}

// Original batch material coverage: parallel bounded MDL metadata, shared real renderer bindings.
#include "formats/game_material_packages.hpp"
#include "foundation/job_log.hpp"
#include "formats/asset_locator.hpp"
#include "formats/tf2_model_preview.hpp"
#include "engine/model_material.hpp"
#include "foundation/runtime_settings.hpp"
#include <cstdio>
#include "engine/map_graphics_device.hpp"
#include <wrl/client.h>
#include <atomic>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>
#include <algorithm>
namespace rsr
{
int run_material_census(const std::vector<std::string> &args)
{
    std::vector<fs::path> sources;
    fs::path report;
    unsigned workers = std::max(1u, std::thread::hardware_concurrency());
    for (std::size_t i = 1; i < args.size(); ++i)
    {
        if (args[i] == "--report")
        {
            if (++i == args.size())
                throw Error("Missing census report path");
            report = path_utf8(args[i]);
        }
        else if (args[i] == "--threads")
        {
            if (++i == args.size())
                throw Error("Missing worker count");
            workers = unsigned(std::stoul(args[i]));
            if (!workers)
                throw Error("Census workers must be at least 1");
        }
        else
            sources.push_back(path_utf8(args[i]));
    }
    if (sources.empty())
        throw Error("model-material-census COMMON_DIR.vpk [PACKAGE.rpak...] [--report FILE] [--threads N]");
    sources = discover_vpk_material_packages(sources);
    std::vector<Package> packages;
    for (auto &source : sources)
        packages.push_back(lower(path_text(source.extension())) == ".vpk" ? open_vpk(source) : open_rpak(source));
    AssetLocator locator((report.empty() ? fs::temp_directory_path() : fs::absolute(report).parent_path()) /
                         "resource-model-materials.cache");
    locator.load();
    if (const auto unsaved = recover_model_material_packages(packages, locator); !unsaved.empty())
        std::cerr << "Asset index not saved: " << unsaved << '\n';
    struct Model
    {
        std::size_t package, index;
    };
    std::vector<Model> models;
    for (std::size_t p = 0; p < packages.size(); ++p)
        if (is_vpk_package(packages[p]))
            for (const auto &a : packages[p].assets)
                if (lower(path_text(path_utf8(a.name).extension())) == ".mdl")
                    models.push_back({p, a.index});
    struct Group
    {
        std::string name;
        std::vector<std::string> dirs;
        std::uint64_t guid = 0;
        std::set<std::string> models;
    };
    std::map<std::string, Group> groups;
    std::map<std::string, std::string> readErrors;
    std::atomic_size_t next{0}, parsed{0};
    std::mutex mutex;
    {
        std::vector<std::jthread> threads;
        for (unsigned t = 0; t < std::min<std::size_t>(workers, models.size()); ++t)
            threads.emplace_back([&, place = rsr::job_log::here] {
                const rsr::job_log::Bind bound(place);
                for (;;)
                {
                    auto index = next.fetch_add(1);
                    if (index >= models.size())
                        return;
                    auto ref = models[index];
                    auto &p = packages[ref.package];
                    auto &a = p.assets[ref.index];
                    try
                    {
                        auto metadata = tf2_model_material_references(p, a);
                        std::lock_guard lock(mutex);
                        ++parsed;
                        for (auto &material : metadata.materials)
                        {
                            std::string key = material.name + '\n' + hex64(material.guid);
                            for (auto &dir : metadata.material_search_paths)
                                key += '\n' + dir;
                            auto &group = groups[key];
                            group.name = material.name;
                            group.guid = material.guid;
                            group.dirs = metadata.material_search_paths;
                            group.models.insert(a.name);
                        }
                    }
                    catch (const std::exception &e)
                    {
                        std::lock_guard lock(mutex);
                        readErrors[a.name] = e.what();
                    }
                }
            });
    }
    auto gpu = create_map_hardware_device();
    Microsoft::WRL::ComPtr<ID3D11Device> device = gpu.device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context = gpu.context;
    ModelMaterialLibrary library(packages, device.Get());
    std::size_t ready = 0;
    std::set<std::string> blockedModels;
    std::map<std::string, std::size_t> failures;
    std::ostringstream rows;
    bool comma = false;
    // RSR_MATERIAL_TRACE: list materials whose preview runs live time
    // (VMT proxies/VTF frames, or a game PS reading c_gameTime).
    const bool traceAnimated = static_cast<bool>(rsr::env_setting("RSR_MATERIAL_TRACE"));
    for (const auto &[key, group] : groups)
    {
        auto binding = group.guid ? library.resolve(group.guid) : library.resolve_vpk(group.name, group.dirs);
        if (binding && binding.animated && traceAnimated)
            std::fprintf(stderr, "[material-animated] %s model %s\n", key.c_str(),
                         group.models.empty() ? "?" : group.models.begin()->c_str());
        if (binding)
            ++ready;
        else
        {
            blockedModels.insert(group.models.begin(), group.models.end());
            auto reason = binding.blocker;
            if (auto at = reason.find(": "); at != std::string::npos)
                reason.resize(at);
            ++failures[reason];
        }
        if (comma)
            rows << ',';
        comma = true;
        rows << "{\"declared\":" << json_string(group.name) << ",\"resolved\":" << json_string(binding.name)
             << ",\"ready\":" << (binding ? "true" : "false") << ",\"blocker\":" << json_string(binding.blocker)
             << ",\"modelCount\":" << group.models.size() << ",\"models\":[";
        bool first = true;
        for (auto &model : group.models)
        {
            if (!first)
                rows << ',';
            first = false;
            rows << json_string(model);
        }
        rows << "]}";
    }
    std::vector<std::pair<std::string, std::size_t>> ranked(failures.begin(), failures.end());
    std::sort(ranked.begin(), ranked.end(), [](auto &a, auto &b) { return a.second > b.second; });
    std::ostringstream out;
    out << "{\"readySemantics\":\"Local static material binding; advanced VMT shaders and proxies may use declared "
           "base-texture defaults, not full native game shading.\","
           "\"schema\":\"resource-model-material-census-v1\",\"modelCount\":"
        << models.size() << ",\"parsedModels\":" << parsed << ",\"modelReadFailures\":" << readErrors.size()
        << ",\"uniqueMaterials\":" << groups.size() << ",\"readyMaterials\":" << ready
        << ",\"modelsWithUnresolvedMaterials\":" << blockedModels.size() << ",\"packages\":[";
    comma = false;
    for (auto &p : packages)
    {
        if (comma)
            out << ',';
        comma = true;
        out << json_string(path_text(p.path));
    }
    out << "],\"failures\":[";
    comma = false;
    for (auto &[reason, count] : ranked)
    {
        if (comma)
            out << ',';
        comma = true;
        out << "{\"reason\":" << json_string(reason) << ",\"materials\":" << count << '}';
    }
    out << "],\"materials\":[" << rows.str() << "],\"modelErrors\":[";
    comma = false;
    for (auto &[model, error] : readErrors)
    {
        if (comma)
            out << ',';
        comma = true;
        out << "{\"model\":" << json_string(model) << ",\"error\":" << json_string(error) << '}';
    }
    out << "]}\n";
    if (report.empty())
        std::cout << out.str();
    else
    {
        fs::create_directories(fs::absolute(report).parent_path());
        std::ofstream file(report, std::ios::binary);
        auto text = out.str();
        if (!file.write(text.data(), text.size()))
            throw Error("Cannot save material census");
        std::cout << "{\"report\":" << json_string(path_text(report)) << ",\"models\":" << models.size()
                  << ",\"readyMaterials\":" << ready << ",\"uniqueMaterials\":" << groups.size() << "}\n";
    }
    return 0;
}
}

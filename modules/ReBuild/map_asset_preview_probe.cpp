// Original positive-data diagnostic over the same editor worker/cache APIs.
#include "modules/ReBuild/map_asset_preview_probe.hpp"
#include "engine/map_asset_preview.hpp"
#include "formats/map_particle_precache.hpp"
#include "engine/map_graphics_device.hpp"
#include "engine/scene_view.hpp"
#include "formats/map_model_thumbnails.hpp"
#include "formats/animation_preview.hpp"
#include <d3d11.h>
#include <chrono>
#include <charconv>
#include <thread>
#include <iostream>
#include <sstream>
#include <locale>
#include <map>
#include <set>
#include <wrl/client.h>
namespace rsr::map
{
namespace
{
std::string material_json(const ModelMaterialBinding &material)
{
    std::ostringstream report;
    report.imbue(std::locale::classic());
    report << "{\"name\":" << json_string(material.name) << ",\"guid\":" << json_string(hex64(material.guid))
           << ",\"shader_family\":" << json_string(material.shader_family)
           << ",\"textured\":" << (material.textured ? "true" : "false")
           << ",\"transparent\":" << (material.transparent ? "true" : "false")
           << ",\"additive\":" << (material.additive ? "true" : "false")
           << ",\"decal\":" << (material.decal ? "true" : "false") << ",\"gpu_texture_roles\":[";
    bool comma = false;
    for (unsigned role = 0; role < 4; ++role)
        if (material.texture_view(role))
        {
            if (comma)
                report << ',';
            comma = true;
            report << role;
        }
    report << "],\"texture_views\":[";
    comma = false;
    for (unsigned role = 0; role < 4; ++role)
        if (auto *view = material.texture_view(role))
        {
            if (comma)
                report << ',';
            comma = true;
            Microsoft::WRL::ComPtr<ID3D11Resource> resource;
            view->GetResource(&resource);
            Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
            report << "{\"role\":" << role;
            if (SUCCEEDED(resource.As(&texture)))
            {
                D3D11_TEXTURE2D_DESC desc{};
                texture->GetDesc(&desc);
                report << ",\"width\":" << desc.Width << ",\"height\":" << desc.Height << ",\"mips\":" << desc.MipLevels
                       << ",\"format\":" << unsigned(desc.Format);
            }
            report << '}';
        }
    report << "],\"warnings\":[";
    comma = false;
    for (auto &warning : material.warnings)
    {
        if (comma)
            report << ',';
        comma = true;
        report << json_string(warning);
    }
    report << "]}";
    return report.str();
}
struct ModelMaterialProbe
{
    std::uint64_t guid{};
    std::string name, package, blocker, category, binding;
    std::set<std::size_t> slots;
    bool ready{};
};
}
int run_map_asset_preview_probe(const std::vector<std::string> &args)
{
    struct Cleanup
    {
        ~Cleanup() { shutdown_map_assets(); }
    } cleanup;
    try
    {
        std::vector<fs::path> paths;
        std::string model, material, particle;
        fs::path thumbnail;
        unsigned timeout = 30;
        bool inspect_model_materials = false, catalog_problems = false;
        for (std::size_t i = 1; i < args.size(); ++i)
        {
            auto flag = args[i];
            if (flag == "--catalog-problems")
            {
                catalog_problems = true;
                continue;
            }
            if (flag == "--model-materials")
            {
                inspect_model_materials = true;
                continue;
            }
            if (++i == args.size())
                throw Error("Missing asset preview diagnostic option value");
            if (flag == "--provider")
            {
                paths.push_back(path_utf8(args[i]));
            }
            else if (flag == "--model")
                model = args[i];
            else if (flag == "--material")
                material = args[i];
            else if (flag == "--particle")
                particle = args[i];
            else if (flag == "--thumbnail")
                thumbnail = path_utf8(args[i]);
            else if (flag == "--timeout-seconds")
            {
                auto text = std::string_view(args[i]);
                auto parsed = std::from_chars(text.data(), text.data() + text.size(), timeout);
                if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || timeout < 1)
                    throw Error("Diagnostic timeout requires a whole number of seconds (1 or more)");
            }
            else
                throw Error("Unknown asset preview diagnostic option");
        }
        if (paths.empty() || (!catalog_problems && model.empty() && material.empty() && particle.empty()))
            throw Error(
                "map-asset-preview-probe --provider FILE.rpak... [--model EXACT.rmdl] [--material EXACT_MATERIAL] "
                "[--particle EXACT_EFFECT] [--model-materials] [--thumbnail OUT.png] [--catalog-problems] "
                "[--timeout-seconds 30]");
        if (inspect_model_materials && model.empty())
            throw Error("--model-materials requires --model");
        // Reuse the existing bounded native RPAK8 loader: declared decoded sizes,
        // asset totals and aggregate stored/decoded bytes are checked before parsing.
        auto packages = std::make_shared<const std::vector<Package>>(load_particle_provider_packages(paths));
        auto gpu = create_map_hardware_device();
        map_assets_poll(gpu.device.Get());
        map_assets_set_packages(packages);
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeout);
        if (catalog_problems)
        {
            // The same rows the ReBuild Problems panel lists under "catalog assets unavailable".
            MapAssetLoadingSummary summary;
            for (;;)
            {
                map_assets_poll(gpu.device.Get());
                summary = map_assets_loading_summary();
                if (summary.catalog_ready || !summary.catalog_error.empty())
                    break;
                if (std::chrono::steady_clock::now() >= deadline)
                    throw Error("Catalog indexing timed out");
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            if (!summary.catalog_error.empty())
                throw Error("Catalog: " + summary.catalog_error);
            std::cout << "{\"packages\":" << summary.packages << ",\"blocked\":[";
            for (std::size_t i = 0; i < summary.blocked.size(); ++i)
                std::cout << (i ? "," : "") << json_string(summary.blocked[i]);
            std::cout << "]}\n";
            return 0;
        }
        std::shared_ptr<const ModelPreview> loaded_model;
        const ModelMaterialBinding *loaded_material = nullptr;
        std::shared_ptr<const MapParticlePreview> loaded_particle;
        for (;;)
        {
            map_assets_poll(gpu.device.Get());
            if (!model.empty())
                map_assets_request_model(model);
            if (!material.empty())
                map_assets_request_material(material);
            if (!particle.empty())
                map_assets_request_particle(particle);
            loaded_particle = particle.empty() ? nullptr : map_assets_get_particle(particle);
            loaded_model = model.empty() ? nullptr : map_assets_get_model(model);
            loaded_material = material.empty() ? nullptr : map_assets_get_material(material);
            if ((model.empty() || loaded_model) && (material.empty() || loaded_material) &&
                (particle.empty() || loaded_particle))
                break;
            if (map_assets_pending() == 0)
            {
                if (!model.empty() && !loaded_model)
                {
                    auto status = map_assets_status(model, MapAssetKind::Model);
                    throw Error("Model: " + status.blocker);
                }
                if (!material.empty() && !loaded_material)
                {
                    auto status = map_assets_status(material, MapAssetKind::Material);
                    throw Error("Material: " + status.blocker);
                }
                if (!particle.empty() && !loaded_particle)
                {
                    auto status = map_assets_status(particle, MapAssetKind::Particle);
                    throw Error("Particle: " + status.blocker);
                }
            }
            if (std::chrono::steady_clock::now() >= deadline)
                throw Error("Native asset preview diagnostic exceeded bounded wait");
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        // Capture the explicit material now: later cache polling may evict its
        // raw binding pointer. The diagnostic retains metadata, not GPU ownership.
        const std::string explicit_material = loaded_material ? material_json(*loaded_material) : "null";
        std::string particle_report = "null";
        if (loaded_particle)
        {
            SceneCreateOptions options;
            options.offscreen = true;
            options.shared_device = gpu.device.Get();
            options.shared_context = gpu.context.Get();
            auto view = create_scene_view(HWND_MESSAGE, 0, options);
            struct SceneCleanup
            {
                HWND view;
                ~SceneCleanup()
                {
                    if (view)
                        DestroyWindow(view);
                }
            } scene_cleanup{view};
            render_scene_canvas(view, 320, 240);
            const auto baseline = read_scene_view(view);
            auto mismatched = loaded_particle->materials;
            mismatched.front().name = "__incorrect_material_identity_ptcu";
            auto refused = set_scene_effect_prepared(view, loaded_particle->program, loaded_particle, mismatched,
                                                     loaded_particle->guid);
            if (refused.ready || refused.blocker.find("identity") == std::string::npos)
                throw Error("Prepared particle route accepted a mismatched layer material");
            auto ready = set_scene_effect_prepared(view, loaded_particle->program, loaded_particle,
                                                   loaded_particle->materials, loaded_particle->guid);
            if (!ready.ready)
                throw Error("Particle GPU preparation: " + ready.blocker);
            set_scene_playing(view, false);
            seek_scene_view(view, std::min(.1, ready.window));
            SceneReadback picture;
            for (unsigned i = 0; i < 12; ++i)
            {
                render_scene_canvas(view, 320, 240);
                picture = read_scene_view(view);
            }
            auto observed = scene_view_status(view);
            std::size_t changed = 0;
            if (picture.rgba.size() != baseline.rgba.size())
                throw Error("Particle preview diagnostic image dimensions changed");
            for (std::size_t i = 0; i < picture.rgba.size(); i += 4)
                changed += std::abs(int(picture.rgba[i]) - int(baseline.rgba[i])) > 3 ||
                           std::abs(int(picture.rgba[i + 1]) - int(baseline.rgba[i + 1])) > 3 ||
                           std::abs(int(picture.rgba[i + 2]) - int(baseline.rgba[i + 2])) > 3;
            std::ostringstream part;
            part << "{\"name\":" << json_string(particle) << ",\"guid\":" << json_string(hex64(loaded_particle->guid))
                 << ",\"cpu_program_admitted\":true,\"gpu_materials_prepared\":" << loaded_particle->materials.size()
                 << ",\"gpu_ready\":true,\"live_particles\":" << observed.live_particles
                 << ",\"pixels_changed\":" << changed << ",\"visible_at_sample\":" << (changed ? "true" : "false")
                 << ",\"sample_seconds\":" << observed.time << ",\"in_game_validated\":false}";
            particle_report = part.str();
        }

        // --thumbnail: the browser's model thumbnail through the same service, written once complete.
        std::string thumbnail_report = "null";
        if (!thumbnail.empty())
        {
            if (!loaded_model)
                throw Error("--thumbnail requires --model");
            const auto thumbnail_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeout);
            std::uint64_t frame = 0;
            ModelThumbnailResult shot;
            for (;;)
            {
                map_assets_poll(gpu.device.Get());
                shot = map_model_thumbnail(gpu.device.Get(), loaded_model, map_assets_catalog_revision(), ++frame);
                if (!shot.blocker.empty())
                    throw Error("Thumbnail: " + shot.blocker);
                if (shot.complete || std::chrono::steady_clock::now() >= thumbnail_deadline)
                    break;
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            if (!shot.image)
                throw Error("Thumbnail did not render within the diagnostic timeout");
            Microsoft::WRL::ComPtr<ID3D11Resource> resource;
            shot.image->GetResource(&resource);
            Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
            if (FAILED(resource.As(&texture)))
                throw Error("Thumbnail texture type");
            D3D11_TEXTURE2D_DESC desc{};
            texture->GetDesc(&desc);
            // The displayed image is the texture's last mip (the supersampled raster sits above it and a disk-cache
            // hit uploads only the displayed level), so that level is read back.
            const unsigned shown = desc.MipLevels ? desc.MipLevels - 1 : 0;
            desc.Width = std::max(1u, desc.Width >> shown);
            desc.Height = std::max(1u, desc.Height >> shown);
            desc.MipLevels = 1;
            desc.ArraySize = 1;
            desc.MiscFlags = 0;
            desc.BindFlags = 0;
            desc.Usage = D3D11_USAGE_STAGING;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
            if (FAILED(gpu.device->CreateTexture2D(&desc, nullptr, &staging)))
                throw Error("Thumbnail staging failed");
            gpu.context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, texture.Get(), shown, nullptr);
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(gpu.context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)))
                throw Error("Thumbnail readback failed");
            SceneReadback image{desc.Width, desc.Height, Bytes(std::size_t(desc.Width) * desc.Height * 4)};
            for (unsigned y = 0; y < desc.Height; ++y)
                std::copy_n(static_cast<const std::uint8_t *>(mapped.pData) + std::size_t(y) * mapped.RowPitch,
                            desc.Width * 4, image.rgba.data() + std::size_t(y) * desc.Width * 4);
            gpu.context->Unmap(staging.Get(), 0);
            save_preview_png(image, thumbnail);
            thumbnail_report = std::string("{\"path\":") + json_string(path_text(thumbnail)) +
                               ",\"complete\":" + (shot.complete ? "true" : "false") +
                               ",\"pose\":" + json_string(shot.pose) + ",\"frames\":" + std::to_string(frame) + "}";
        }
        std::map<std::uint64_t, ModelMaterialProbe> model_materials;
        if (inspect_model_materials)
        {
            for (const auto &mesh : loaded_model->submeshes)
            {
                if (mesh.lod != 0 || mesh.bodymodel != 0 || !mesh.index_count)
                    continue;
                std::size_t slot = mesh.material_slot;
                if (!loaded_model->skin_families.empty())
                {
                    if (slot >= loaded_model->skin_families.front().size())
                        throw Error("Default model skin material slot is out of bounds");
                    slot = loaded_model->skin_families.front()[slot];
                }
                if (slot >= loaded_model->materials.size())
                    throw Error("Visible model submesh material is out of bounds");
                const auto &reference = loaded_model->materials[slot];
                auto &row = model_materials[reference.guid];
                row.guid = reference.guid;
                row.name = reference.name;
                row.slots.insert(slot);
            }
            for (auto &[guid, row] : model_materials)
            {
                if (!guid)
                {
                    row.category = "missing_material_identity";
                    row.blocker = "Visible native model material has no exact GUID";
                    continue;
                }
                std::vector<const MapAssetEntry *> providers;
                for (const auto &entry : map_assets_catalog())
                    if (entry.kind == MapAssetKind::Material && entry.guid == guid)
                        providers.push_back(&entry);
                if (providers.empty())
                {
                    row.category = "missing_material_provider";
                    row.blocker = "Exact material GUID is absent from explicitly loaded packages";
                    continue;
                }
                if (providers.size() != 1)
                {
                    row.category = "ambiguous_material_provider";
                    row.blocker = "Exact material GUID has multiple loaded package providers";
                    continue;
                }
                row.name = providers.front()->name;
                row.package = providers.front()->package;
                if (!providers.front()->blocker.empty())
                {
                    row.category = "ambiguous_material_provider";
                    row.blocker = providers.front()->blocker;
                    continue;
                }
                // One active material request at a time avoids cache-budget eviction
                // concealing a successful earlier result on texture-heavy models.
                for (;;)
                {
                    map_assets_poll(gpu.device.Get());
                    map_assets_request_material_guid(guid);
                    if (auto *binding = map_assets_get_material_guid(guid))
                    {
                        row.ready = true;
                        row.category = "ready";
                        row.binding = material_json(*binding);
                        break;
                    }
                    auto status = map_assets_status(row.name, MapAssetKind::Material);
                    if (!status.pending && map_assets_pending() == 0)
                    {
                        row.blocker = status.blocker;
                        row.category = "binding_blocked";
                        if (row.blocker.find("dependency") != std::string::npos &&
                            (row.blocker.find("absent") != std::string::npos ||
                             row.blocker.find("not loaded") != std::string::npos ||
                             row.blocker.find("missing") != std::string::npos))
                            row.category = "missing_dependency_provider";
                        else if (row.blocker.find("verified model surface") != std::string::npos ||
                                 row.blocker.find("unverified") != std::string::npos ||
                                 row.blocker.find("unsupported") != std::string::npos)
                            row.category = "unsupported_preview_contract";
                        break;
                    }
                    if (std::chrono::steady_clock::now() >= deadline)
                        throw Error("Model-material completeness diagnostic exceeded bounded wait");
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
            }
        }
        std::ostringstream report;
        report.imbue(std::locale::classic());
        report
            << "{\"success\":true,\"hardware_gpu\":true,\"visible_window_created\":false,\"game_launched\":false,"
               "\"viewport_render_validated\":false,\"catalog_entries\":"
            << map_assets_catalog().size() << ",\"model\":";
        if (loaded_model)
        {
            report << "{\"name\":" << json_string(loaded_model->name)
                   << ",\"source_guid\":" << json_string(hex64(loaded_model->source_guid))
                   << ",\"vertices\":" << loaded_model->vertices.size()
                   << ",\"indices\":" << loaded_model->indices.size()
                   << ",\"submeshes\":" << loaded_model->submeshes.size()
                   << ",\"materials\":" << loaded_model->materials.size() << ",\"bounds_min\":["
                   << loaded_model->bounds_min[0] << ',' << loaded_model->bounds_min[1] << ','
                   << loaded_model->bounds_min[2] << "],\"bounds_max\":[" << loaded_model->bounds_max[0] << ','
                   << loaded_model->bounds_max[1] << ',' << loaded_model->bounds_max[2]
                   << "],\"bones\":" << loaded_model->bones.size();
            if (!loaded_model->bones.empty())
            {
                const auto &root = loaded_model->bones.front();
                report << ",\"root_bone\":{\"name\":" << json_string(root.name) << ",\"world\":[";
                for (std::size_t i = 0; i < root.world.size(); ++i)
                    report << (i ? "," : "") << root.world[i];
                report << "]}";
            }
            {
                std::size_t sequences = 0;
                std::string blocker;
                try
                {
                    for (const auto &p : *packages)
                    {
                        for (const auto &a : p.assets)
                            if (a.guid == loaded_model->source_guid && a.type == "mdl_")
                            {
                                sequences = model_animation_guids(*packages, p, a).size();
                                break;
                            }
                    }
                }
                catch (const std::exception &e)
                {
                    blocker = e.what();
                }
                report << ",\"sequences\":" << sequences;
                if (!blocker.empty())
                    report << ",\"sequence_blocker\":" << json_string(blocker);
            }
            report << '}';
        }
        else
            report << "null";
        report << ",\"material\":" << explicit_material << ",\"particle\":" << particle_report
               << ",\"thumbnail\":" << thumbnail_report;
        if (inspect_model_materials)
        {
            std::size_t ready = 0;
            for (auto &[unused, row] : model_materials)
                ready += row.ready ? 1 : 0;
            report << ",\"model_materials_profile\":\"LOD0/bodymodel0/defaultskin\",\"model_materials_ready\":" << ready
                   << ",\"model_materials_blocked\":" << model_materials.size() - ready
                   << ",\"model_materials_preview_complete\":" << (ready == model_materials.size() ? "true" : "false")
                   << ",\"model_materials\":[";
            bool comma = false;
            for (auto &[guid, row] : model_materials)
            {
                if (comma)
                    report << ',';
                comma = true;
                report << "{\"guid\":" << json_string(hex64(guid)) << ",\"name\":" << json_string(row.name)
                       << ",\"package\":" << json_string(row.package) << ",\"ready\":" << (row.ready ? "true" : "false")
                       << ",\"category\":" << json_string(row.category) << ",\"blocker\":" << json_string(row.blocker)
                       << ",\"material_slots\":[";
                bool slot_comma = false;
                for (auto slot : row.slots)
                {
                    if (slot_comma)
                        report << ',';
                    slot_comma = true;
                    report << slot;
                }
                report << "],\"binding\":" << (row.ready ? row.binding : "null") << '}';
            }
            report << ']';
        }
        report << "}\n";
        std::cout << report.str();
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cout << "{\"success\":false,\"window_created\":false,\"game_launched\":false,\"error\":"
                  << json_string(e.what()) << "}\n";
        return 1;
    }
}
}

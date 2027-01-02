// Split from main.cpp (no behaviour change): the asset CLI (parse, run, self-test, inventory and export helpers)
// and its rsr::run_cli / run_cli_checked / load_profile entry points. Only the headers this code uses are included,
// so map-editor header edits no longer recompile it; wmain stays in main.cpp.
#include "engine/ui_kit.hpp"
#include "foundation/close_questions.hpp"
#include "foundation/target_game.hpp"
#include "foundation/steady_space.hpp"
#include "foundation/load_trace.hpp"
#include "foundation/part_version.hpp"
#include "foundation/local_folder.hpp"
#include "foundation/map_vpk_source.hpp"
#include "engine/ui_thumbnails.hpp"
#include "engine/ui_command_palette.hpp"
#include "formats/parallel_open.hpp"
#include "formats/bc_decode.hpp"
#include <format>
#include <charconv>
#include "formats/file_stat_cache.hpp"
#include "formats/game_material_packages.hpp"
#include "formats/material_references.hpp"
#include "engine/model_material.hpp"
#include "rapidjson/document.h"
#include "foundation/resource_pool.hpp"
#include "foundation/process_lock.hpp"
#include <wrl/client.h>
#include "formats/atlas.hpp"
#include "modules/ReBuild/map_geometry_transform_ui.hpp"
#include "modules/ReDesign/camo/camo_design.hpp"
#include "modules/RePort/recolor_kernels.hpp"
#include "engine/scene_view.hpp"
#include "foundation/universal.hpp"
#include "formats/contextual_export.hpp"
#include "formats/model_metadata.hpp"
#include "formats/rig_profile.hpp"
#include "formats/datapoint_animation.hpp"
#include "foundation/core.hpp"
#include "formats/staging.hpp"
#include "formats/datatable.hpp"
#include "foundation/text.hpp"
#include "formats/efct.hpp"
#include "formats/efct_edit.hpp"
#include "foundation/guid.hpp"
#include "formats/rpak_codec.hpp"
#include "formats/patch_document.hpp"
#include "engine/package_saving.hpp"
#include "formats/rpak_chain.hpp"
#include "formats/scratch.hpp"
#include "formats/stream_dedup.hpp"
#include "formats/audio.hpp"
#include "formats/settings.hpp"
#include "formats/native_blocks.hpp"
#include "formats/rpak_resident_models.hpp"
#include "formats/wrap.hpp"
#include "formats/blender_bridge.hpp"
#include "formats/cast_export.hpp"
#include "formats/rmax_export.hpp"
#include "formats/model_script_export.hpp"
#include "formats/asset_locator.hpp"
#include "formats/collision.hpp"
#include "formats/texture_export_options.hpp"
#include "formats/efct_pipeline.hpp"
#include "formats/alpha_cli_formats.hpp"
#include "formats/export_dedup.hpp"
#include "formats/sequence_context.hpp"
#include "formats/sequence.hpp"
#include "formats/sequence_root_repair.hpp"
#include "foundation/map_parallel.hpp"
#include "formats/tf2_model_preview.hpp"
#include <cmath>
#include <limits>
#include <atomic>
#include <chrono>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <thread>
#include <mutex>
#include "formats/native_package_revision.hpp"
#include "engine/map_asset_preview.hpp"
#include "formats/rpak.hpp"
#include "formats/map_material_roles.hpp"
#include "formats/material.hpp"
#include "formats/animation_preview.hpp"
#include "foundation/keybindings.hpp"
#include <memory>
#include <unordered_map>
#include <future>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace rsr
{
void test_game_material_packages();
void test_material_references();
void test_job_queue();
void test_port_selection();
void test_prepared_record();
void test_asset_locator_order();
}
namespace
{
using namespace rsr;
constexpr std::string_view version = "1.0.0";
struct Options
{
    std::string command = "help", output, report, list_file, list_format = "json", audio_codec, wrap_codec, settings,
                model_format = "native", cache_path, dep_file, dep_format = "adjlist";
    bool legacy_cli = false, list_format_explicit = false;
    unsigned model_lod = 0, model_skin = 0;
    TextureExportOptions texture_options;
    bool texture_requested = false;
    EfctPipelineOptions probe_options;
    std::optional<std::size_t> effect_package;
    std::map<std::string, std::string> type_formats;
    bool material_textures = false, rig_sequences = false;
    std::vector<std::string> inputs, names, types, exact_names, edits, edit_files, puts, takes;
    std::vector<std::string> expand_types; /* locate: follow dependencies of the queried assets and of these types */
    // No default caps: whole maps exceed any fixed size. The --*-limit flags still set an explicit cap.
    std::size_t dependency_asset_limit = SIZE_MAX, dependency_edge_limit = SIZE_MAX,
                dependency_package_limit = SIZE_MAX;
    std::uint64_t export_byte_limit = UINT64_MAX;
    bool overwrite = false, next_patch = false, auto_dependencies = true;
    std::vector<std::string> dependency_roots;
    std::string primary_package;
    std::set<std::uint64_t> guids;
    std::map<std::uint64_t, std::size_t> guid_inputs; // --guid ID@N: only the Nth input, counted from 1, supplies it
    unsigned threads = map::map_available_cpus();
    std::optional<double> sample_time;
    std::uint32_t seed = 0;
    bool all = false, raw = false, dependencies = false, dds = false, payloads = false;
};
// The user's --export-size-limit-mib aborts the whole export; every other per-asset failure only skips that asset.
struct ExportLimitError : Error
{
    using Error::Error;
};
constexpr std::string_view export_failed_prefix = "Export failed: ";
std::vector<std::string> split(std::string text)
{
    std::vector<std::string> result;
    std::size_t at = 0;
    for (;;)
    {
        auto end = text.find(',', at);
        if (end == std::string::npos)
            end = text.size();
        if (end > at)
            result.push_back(text.substr(at, end - at));
        if (end == text.size())
            return result;
        at = end + 1;
    }
}
std::uint64_t guid(std::string value)
{
    if (value.starts_with("0x") || value.starts_with("0X"))
        value.erase(0, 2);
    if (value.empty() || value.size() > 16 || value.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
        throw Error("GUID must be at most 16 hexadecimal digits");
    return std::stoull(value, nullptr, 16);
}
bool interchange_asset(const Package &p, const Asset &a)
{
    return (p.format == "rpak" && (a.type == "mdl_" || a.type == "arig" || a.type == "aseq")) ||
           (is_vpk_package(p) && a.type == "mdl");
}
struct InterchangeRig
{
    std::string name;
    std::size_t package;
    std::uint64_t guid;
    std::shared_ptr<const ModelPreview> model;
};
using InterchangeRigs = std::map<std::uint64_t, std::vector<InterchangeRig>>;
// Several rigs can own one animation (e.g. first-person arm variants sharing a skeleton). Choose one deterministically:
// a rig whose bone count matches the sequence's native layout (legacy packed weight span; r5apex decodes with the
// owning group's bone count), then a rig in the animation's own package, then by name. Selecting a rig with the
// animation still forces it.
const InterchangeRig &choose_owning_rig(std::span<const Package> packages, const std::vector<InterchangeRig> &owners,
                                        const Package &p, const Asset &animation, std::string &note)
{
    const auto own = std::size_t(&p - packages.data());
    const InterchangeRig *best = nullptr;
    const unsigned layout = sequence_weight_span_bones(p, animation);
    auto fits = [&](const InterchangeRig &rig) {
        return layout && rig.model && rig.model->bones.size() == layout;
    };
    for (const auto &rig : owners)
    {
        if (!best)
        {
            best = &rig;
            continue;
        }
        const bool f = fits(rig), g = fits(*best);
        if (f != g)
        {
            if (f)
                best = &rig;
            continue;
        }
        const bool a = rig.package == own, b = best->package == own;
        if (a != b)
        {
            if (a)
                best = &rig;
            continue;
        }
        if (rig.name < best->name)
            best = &rig;
    }
    if (owners.size() > 1)
    {
        std::string others;
        for (const auto &rig : owners)
            if (&rig != best)
            {
                if (!others.empty())
                    others += ", ";
                others += rig.name;
            }
        note = "exported against rig " + best->name + "; also owned by " + others +
               ". To use another rig, select it together with the animation";
    }
    return *best;
}
ExportResult interchange_export_inner(std::span<const Package> packages, const InterchangeRigs &owners,
                                      const Package &p, const Asset &a, std::string_view format,
                                      BlenderTransferOptions options, std::string &rig_note)
{
    if (format == "obj" || format == "stl")
    {
        if (p.format != "rpak" || a.type != "mdl_")
            throw Error("Collision export requires a native RPAK model with declared physics");
        return export_collision(model_collision(p, a), a.name, format);
    }
    BlenderTransferAsset item;
    item.name = a.name;
    if (is_vpk_package(p))
        item.model = std::make_shared<ModelPreview>(preview_tf2_model(p, a));
    else if (a.type == "mdl_")
        item.model = std::make_shared<ModelPreview>(preview_model(p, a));
    else if (a.type == "arig")
        item.model = std::make_shared<ModelPreview>(preview_rig(p, a));
    else
    {
        auto found = owners.find(a.guid);
        if (found == owners.end() || found->second.empty())
            throw Error("Animation export requires its declared owning rig");
        item.model = choose_owning_rig(packages, found->second, p, a, rig_note).model;
        item.animation = load_animation(packages, p, a, *item.model);
    }
    if (item.animation && (format == "qc" || format == "qci" || format == "smd"))
    {
        options.bake_delta_reference = true;
        ExportResult output;
        const auto count = std::max(1u, animation_info(*item.animation).blends);
        const auto stem = path_text(path_utf8(a.name).stem());
        for (unsigned blend = 0; blend < count; ++blend)
        {
            auto variant = item;
            if (blend)
            {
                variant.animation = load_animation(packages, p, a, *item.model, blend);
                variant.name = stem + "_blend_" + std::to_string(blend);
            }
            auto smd = export_blender_smd(variant, options);
            for (auto &file : smd.files)
            {
                output.files.push_back(std::move(file));
            }
            output.warnings.insert(output.warnings.end(), smd.warnings.begin(), smd.warnings.end());
        }
        try
        {
            (void)animation_events(*item.animation);
        }
        catch (const std::exception &e)
        {
            auto native = export_rpak(p, a, false);
            for (auto &file : native.files)
                output.files.push_back(std::move(file));
            output.warnings.push_back(
                a.name +
                ": unrepresentable native event timing retained in original RSEQ; QC event omitted: " + e.what());
        }
        return output;
    }
    if (format == "smd")
        return export_blender_smd(item, options);
    if (format == "cast")
        return export_blender_cast(item, options);
    if (format == "rmax")
        return export_blender_rmax(item, options);
    auto script = export_model_script(p, a, item, options, format == "qci" && a.type != "arig");
    if (a.type == "arig")
    {
        auto quote = [](std::string value) {
            if (value.find(char(34)) != std::string::npos || value.find_first_of("\r\n") != std::string::npos)
                throw Error("Unsupported QC sequence quoting");
            return std::string(1, char(34)) + value + char(34);
        };
        std::map<std::string, std::pair<float, float>> blend_ranges;
        std::ostringstream sequences;
        sequences.imbue(std::locale::classic());
        sequences.precision(std::numeric_limits<float>::max_digits10);
        sequences << "\n// Declared rig animation library. Additive SMDs are baked against the rig reference pose.\n";
        // One pass indexes every sequence provider: the first provider wins unless the rig's own package declares it.
        std::unordered_map<std::uint64_t, std::pair<const Package *, const Asset *>> sequence_providers;
        for (const auto &candidate : packages)
            for (const auto &asset : candidate.assets)
                if (asset.type == "aseq")
                {
                    auto [slot, inserted] = sequence_providers.try_emplace(asset.guid, &candidate, &asset);
                    if (!inserted && &candidate == &p)
                        slot->second = {&candidate, &asset};
                }
        for (auto id : model_animation_guids(packages, p, a))
        {
            const auto provider = sequence_providers.find(id);
            if (provider == sequence_providers.end())
                throw Error("Rig QC requires missing animation 0x" + hex64(id));
            const Package *owner = provider->second.first;
            const Asset *sequence = provider->second.second;
            std::shared_ptr<const AnimationClip> clip;
            try
            {
                clip = load_animation(packages, *owner, *sequence, *item.model);
            }
            catch (const std::exception &e)
            {
                throw Error("QC animation " + sequence->name + ": " + e.what());
            }
            const auto &info = animation_info(*clip);
            const auto stem = path_text(path_utf8(sequence->name).stem());
            sequences << "$sequence " << quote(stem) << "\n{\n    " << quote(stem + ".smd") << '\n';
            const auto blend_count = std::max(1u, info.blends);
            for (unsigned blend = 1; blend < blend_count; ++blend)
                sequences << "    " << quote(stem + "_blend_" + std::to_string(blend) + ".smd") << '\n';
            if (blend_count > 1)
            {
                const auto grid = animation_blend_grid(*clip);
                sequences << "    blendwidth " << grid.axes[0].count << '\n';
                const auto &parameters = animation_pose_parameters(*clip);
                for (const auto &axis : grid.axes)
                    if (axis.count > 1)
                    {
                        if (axis.name.empty())
                            throw Error("QC blend axis has no declared pose-parameter name: " + sequence->name);
                        auto [range, inserted] = blend_ranges.try_emplace(axis.name, std::min(axis.start, axis.end),
                                                                          std::max(axis.start, axis.end));
                        if (!inserted)
                        {
                            range->second.first = std::min(range->second.first, std::min(axis.start, axis.end));
                            range->second.second = std::max(range->second.second, std::max(axis.start, axis.end));
                        }
                        sequences << "    blend " << quote(axis.name) << ' ' << axis.start << ' ' << axis.end << '\n';
                        if (axis.parameter >= 0 && std::size_t(axis.parameter) < parameters.size() &&
                            parameters[axis.parameter].loop > 0)
                            sequences << "    blendloop " << quote(axis.name) << ' ' << parameters[axis.parameter].loop
                                      << '\n';
                        if (!axis.keys.empty())
                        {
                            sequences << "    blendkeys " << quote(axis.name) << ' ' << axis.keys.size();
                            for (auto key : axis.keys)
                                sequences << ' ' << key;
                            sequences << '\n';
                        }
                    }
            }
            sequences << "    fps " << info.fps << '\n';
            if (info.looping)
                sequences << "    loop\n";
            if (info.delta)
                sequences << "    subtract " << quote(path_text(path_utf8(item.name).stem()) + "_bind.smd") << " 0\n";
            if (!info.activity.empty())
                sequences << "    activity " << quote(info.activity) << " 1\n";
            std::vector<AnimationEvent> events;
            try
            {
                events = animation_events(*clip);
            }
            catch (const std::exception &e)
            {
                script.warnings.push_back("QC animation events " + sequence->name + ": " + e.what() +
                                          "; native RSEQ retained beside the SMD export");
                sequences << "    // Native event timing cannot be represented here; see preserved RSEQ.\n";
            }
            for (const auto &event : events)
            {
                const auto frame =
                    std::lround(std::clamp(event.cycle, 0.f, 1.f) * float(info.frames ? info.frames - 1 : 0));
                sequences << "    { event " << (event.name.empty() ? std::to_string(event.event) : quote(event.name))
                          << ' ' << frame << ' ' << quote(event.options) << " }\n";
            }
            sequences << "}\n";
        }
        const auto rig_stem = path_text(path_utf8(item.name).stem());
        const auto native_name = rig_stem + ".native.rrig";
        auto native = export_rpak(p, a, false);
        bool retained = false;
        for (auto &file : native.files)
            if (path_utf8(file.path).extension() == ".rrig")
            {
                file.path = native_name;
                script.files.push_back(std::move(file));
                retained = true;
                break;
            }
        if (!retained)
            throw Error("QC rig export did not preserve its native rig template");
        std::ostringstream definitions;
        definitions.imbue(std::locale::classic());
        definitions.precision(std::numeric_limits<float>::max_digits10);
        definitions << "// ReMDL rig authoring input. Original metadata is retained in " << native_name
                    << " and metadata JSON.\n$rig " << quote(rig_stem + "_bind.smd") << "\n";
        const auto metadata = model_metadata(p, a);
        for (const auto &parameter : metadata.pose_parameters)
        {
            float start = parameter.start, end = parameter.end;
            if (auto bounds = blend_ranges.find(parameter.name); bounds != blend_ranges.end())
            {
                start = std::min(start, bounds->second.first);
                end = std::max(end, bounds->second.second);
                if (start != parameter.start || end != parameter.end)
                    script.warnings.push_back(
                        "QC authoring pose range " + parameter.name +
                        " widened to cover every native blend grid; original domain retained in metadata JSON and "
                        "native RRIG");
            }
            definitions << "$poseparameter " << quote(parameter.name) << ' ' << start << ' ' << end;
            if (parameter.loop > 0)
                definitions << " loop " << parameter.loop;
            definitions << '\n';
        }
        definitions << "$sequence \"reference\" " << quote(rig_stem + "_bind.smd") << " fps 1\n" << sequences.str();
        const auto body = definitions.str();
        auto model_name = path_utf8(item.name);
        model_name.replace_extension(".mdl");
        const auto qc = std::string("$modelname ") + quote(path_text(model_name)) + "\n" + body;
        for (auto &file : script.files)
        {
            const auto extension = path_utf8(file.path).extension();
            if (extension == ".qci")
                file.bytes.assign(body.begin(), body.end());
            else if (extension == ".qc")
                file.bytes.assign(qc.begin(), qc.end());
        }
        script.warnings.erase(std::remove_if(script.warnings.begin(), script.warnings.end(),
                                             [](const auto &warning) {
                                                 return warning.find(
                                                            "animation libraries must be exported separately") !=
                                                        std::string::npos;
                                             }),
                              script.warnings.end());
    }
    return script;
}
ExportResult interchange_export(std::span<const Package> packages, const InterchangeRigs &owners, const Package &p,
                                const Asset &a, std::string_view format, BlenderTransferOptions options)
{
    std::string note;
    auto result = interchange_export_inner(packages, owners, p, a, format, options, note);
    if (!note.empty())
        result.warnings.push_back(a.name + ": " + note);
    return result;
}
Options parse(const std::vector<std::string> &args)
{
    Options o;
    if (args.empty())
        return o;
    std::size_t at = 0;
    const std::set<std::string> commands{
        "list",        "inspect",         "plan",        "export",      "validate",   "capabilities", "self-test",
        "texture",     "material-report", "efct-report", "efct-export", "efct-probe", "efct-new",     "efct-pack",
        "efct-unpack", "efct-templates",  "patch",       "flatten",     "index",      "locate",       "help",       "water-materials",
        "water-library", "wrap-pak",      "dedupe-streams", "animation-roots", "material-references", "packages",
        "part-versions"};
    bool asked_help = args[0] == "help";
    if (commands.contains(args[0]))
        o.command = args[at++];
    else if (args[0] == "--version")
    {
        o.command = "version";
        ++at;
    }
    for (; at < args.size(); ++at)
    {
        const auto &a = args[at];
        auto value = [&]() -> std::string {
            if (++at == args.size())
                throw Error("Missing value after " + a);
            return args[at];
        };
        if (a == "--help" || a == "-h")
        {
            o.command = "help";
            asked_help = true;
        }
        else if (a == "-nogui" || a == "-exportfullpaths")
        {
            o.legacy_cli = true;
        }
        else if (a == "-export")
        {
            o.command = "export";
            o.legacy_cli = true;
        }
        else if (a == "--all")
            o.all = true;
        else if (a == "--set")
            o.edits.push_back(value());
        else if (a == "--set-file")
            o.edit_files.push_back(value());
        else if (a == "--put")
            o.puts.push_back(value());
        else if (a == "--take")
            o.takes.push_back(value());
        else if (a == "--next-patch")
            o.next_patch = true;
        else if (a == "--overwrite")
            o.overwrite = true;
        else if (a == "--audio-codec")
            o.audio_codec = value();
        else if (a == "--oodle-library")
            o.wrap_codec = value();
        else if (a == "--settings")
            o.settings = value();
        else if (a == "--texture-format")
        {
            auto type = lower(value());
            if (type == "dds")
                o.texture_options.format = TextureExportFormat::dds;
            else if (type == "png")
                o.texture_options.format = TextureExportFormat::png;
            else if (type == "metadata")
                o.texture_options.format = TextureExportFormat::metadata;
            else
                throw Error("Texture format must be dds, png or metadata");
            o.texture_requested = true;
        }
        else if (a == "--texture-alpha")
        {
            auto type = lower(value());
            if (type == "preserve")
                o.texture_options.alpha = TextureExportAlpha::preserve;
            else if (type == "opaque")
                o.texture_options.alpha = TextureExportAlpha::opaque;
            else if (type == "invert")
                o.texture_options.alpha = TextureExportAlpha::invert;
            else
                throw Error("Texture alpha must be preserve, opaque or invert");
            o.texture_requested = true;
        }
        else if (a == "--no-texture-metadata")
        {
            o.texture_options.include_metadata = false;
            o.texture_requested = true;
        }
        else if (a == "--mip" || a == "--layer" || a == "--face" || a == "--slice" || a == "--resolution" ||
                 a == "--expected-effects" || a == "--effect-package")
        {
            auto text = value();
            if (a == "--mip" && text == "all")
            {
                o.texture_options.all_mips = true;
                o.texture_requested = true;
                continue;
            }
            if (text.empty() || text.find_first_not_of("0123456789") != std::string::npos)
                throw Error("Invalid nonnegative option value");
            auto n = std::stoull(text);
            if (n > (std::numeric_limits<unsigned>::max)())
                throw Error("Option value exceeds bound");
            if (a == "--resolution")
                o.probe_options.resolution = unsigned(n);
            else if (a == "--expected-effects")
                o.probe_options.expected_effects = std::size_t(n);
            else if (a == "--effect-package")
                o.effect_package = std::size_t(n);
            else
            {
                if (a == "--mip")
                {
                    o.texture_options.mip = unsigned(n);
                    o.texture_options.all_mips = false;
                }
                else if (a == "--layer")
                    o.texture_options.layer = unsigned(n);
                else if (a == "--face")
                    o.texture_options.face = unsigned(n);
                else
                    o.texture_options.slice = unsigned(n);
                o.texture_requested = true;
            }
        }
        else if (a == "--model-format")
            o.model_format = lower(value());
        else if (a == "--cache")
            o.cache_path = value();
        else if (a == "--dependency-root")
            o.dependency_roots.push_back(value());
        else if (a == "--primary-package")
        {
            if (!o.primary_package.empty())
                throw Error("Choose one primary package");
            o.primary_package = value();
            if (o.primary_package.empty())
                throw Error("Empty primary package path");
        }
        else if (a == "--no-auto-dependencies")
            o.auto_dependencies = false;
        else if (a == "--dependency-asset-limit" || a == "--dependency-edge-limit" ||
                 a == "--dependency-package-limit" || a == "--export-size-limit-mib")
        {
            auto text = value();
            if (text.empty() || text.find_first_not_of("0123456789") != std::string::npos)
                throw Error("Export limits require positive integers");
            auto count = std::stoull(text);
            // Limits are opt-in (unlimited by default); only zero and values the byte total cannot hold are rejected.
            if (!count || (a == "--export-size-limit-mib" && count > UINT64_MAX / (1024 * 1024)))
                throw Error("Export limit is outside supported bounds");
            if (a == "--dependency-asset-limit")
                o.dependency_asset_limit = std::size_t(count);
            else if (a == "--dependency-edge-limit")
                o.dependency_edge_limit = std::size_t(count);
            else if (a == "--dependency-package-limit")
                o.dependency_package_limit = std::size_t(count);
            else
                o.export_byte_limit = count * 1024 * 1024;
        }
        else if (a == "--model-lod" || a == "--model-skin")
        {
            auto text = value();
            if (text.empty() || text.find_first_not_of("0123456789") != std::string::npos)
                throw Error("Invalid model selection");
            auto n = std::stoul(text);
            if (n > 65535)
                throw Error("Model selection exceeds 65535");
            (a == "--model-lod" ? o.model_lod : o.model_skin) = unsigned(n);
        }
        else if (a == "--raw")
            o.raw = true;
        else if (a == "--dds")
            o.dds = true;
        else if (a == "--payloads")
            o.payloads = true;
        else if (a == "--with-dependencies" || a == "-exportdependencies")
            o.dependencies = true;
        else if (a == "--out" || a == "--exportdir")
            o.output = value();
        else if (a == "--report" || a == "--porting-export-report")
            o.report = value();
        else if (a == "--list")
        {
            o.list_file = value();
            if (o.command == "help")
            {
                o.command = "list";
                o.legacy_cli = true;
            }
        }
        else if (a == "--depfilepath")
        {
            o.dep_file = value();
            if (o.command == "help")
            {
                o.command = "list";
                o.legacy_cli = true;
            }
        }
        else if (a == "--depfileformat")
        {
            o.dep_format = lower(value());
            o.legacy_cli = true;
        }
        else if (a == "--listformat" || a == "--format")
        {
            o.list_format = lower(value());
            o.list_format_explicit = true;
            if (a == "--listformat")
                o.legacy_cli = true;
        }
        else if (a == "--guid" || a == "--exportguid")
        {
            auto id = value();
            if (const auto mark = id.find('@'); mark != std::string::npos)
            {
                std::size_t place = 0;
                const auto *end = id.data() + id.size();
                const auto [last, wrong] = std::from_chars(id.data() + mark + 1, end, place);
                if (wrong != std::errc() || last != end || !place)
                    throw Error("Expected --guid ID@N with the number of an input, counted from 1: " + id);
                id.resize(mark);
                o.guid_inputs[guid(id)] = place - 1;
            }
            o.guids.insert(guid(id));
        }
        else if (a == "--match" || a == "--exportfilter")
        {
            auto v = split(value());
            o.names.insert(o.names.end(), v.begin(), v.end());
        }
        else if (a == "--name-exact")
            o.exact_names.push_back(value());
        else if (a == "--expand-types")
        {
            auto v = split(value());
            o.expand_types.insert(o.expand_types.end(), v.begin(), v.end());
        }
        else if (a == "--type" || a == "--exporttypes")
        {
            auto v = split(value());
            o.types.insert(o.types.end(), v.begin(), v.end());
        }
        else if (a == "--threads")
        {
            auto v = value();
            if (v.empty() || v.find_first_not_of("0123456789") != std::string::npos)
                throw Error("Invalid worker count");
            // 0 = auto: the default of one worker per hardware thread (then the CPU budget clamp below).
            const auto n = std::stoul(v);
            o.threads = n ? static_cast<unsigned>(n) : map::map_available_cpus();
        }
        else if (a == "--sample-time")
        {
            const auto text = value();
            std::size_t end = 0;
            const double time = std::stod(text, &end);
            if (end != text.size() || !std::isfinite(time) || time < 0)
                throw Error("Sample time must be finite and nonnegative");
            o.sample_time = time;
        }
        else if (a == "--seed")
        {
            const auto text = value();
            if (text.empty() || text.find_first_not_of("0123456789") != std::string::npos)
                throw Error("Seed must be an unsigned 32-bit integer");
            const auto number = std::stoull(text);
            if (number > UINT32_MAX)
                throw Error("Seed exceeds 32 bits");
            o.seed = static_cast<std::uint32_t>(number);
        }
        else if (a == "--porting-capabilities")
        {
            o.command = "capabilities";
            o.report = value();
        }
        else if (a == "--material-report")
        {
            o.command = "material-report";
            o.report = value();
        }
        else if (a == "--exportformats")
        {
            (void)value();
        }
        else if (a == "-matltextures")
            o.material_textures = true;
        else if (a == "-exportrigsequences" || a == "--rig-animations")
            o.rig_sequences = true;
        else if (a.starts_with('-'))
            throw Error("Unknown option: " + a);
        else
            o.inputs.push_back(a);
    }
    o.type_formats =
        parse_alpha_export_formats(args, {{"mdl_", {"RMDL", "CAST", "SMD", "RMAX", "QC", "QCI", "OBJ", "STL"}},
                                          {"mdl", {"MDL", "CAST", "SMD", "RMAX", "QC", "QCI"}},
                                          {"arig", {"RRIG", "CAST", "SMD", "RMAX"}},
                                          {"aseq", {"RSEQ", "CAST", "SMD", "RMAX"}},
                                          {"txtr", {"DDS", "PNG", "JSON"}},
                                          {"vtf", {"VTF", "DDS", "PNG", "JSON"}},
                                          {"dtbl", {"CSV"}},
                                          {"wrap", {"RAW"}},
                                          {"matl", {"JSON"}},
                                          {"shdr", {"MSW"}},
                                          {"shds", {"MSW"}},
                                          {"stgs", {"JSON"}},
                                          {"stlt", {"JSON"}},
                                          {"wepn", {"JSON"}},
                                          {"impa", {"JSON"}},
                                          {"rson", {"JSON"}},
                                          {"locl", {"TXT"}},
                                          {"subt", {"CSV"}},
                                          {"rtk", {"RAW"}},
                                          {"font", {"JSON"}},
                                          {"uimg", {"JSON"}},
                                          {"asqd", {"ASQD"}},
                                          {"anir", {"ANIR"}},
                                          {"txan", {"TXAN"}}});
    if (o.command != "patch" && (!o.edits.empty() || !o.edit_files.empty() || !o.puts.empty() || !o.takes.empty() ||
                                 o.next_patch || o.overwrite))
        throw Error("--set, --set-file, --put, --take, --next-patch and --overwrite require the patch command");
    if (o.rig_sequences && o.dependencies)
        throw Error("Choose Rig + animations or All referenced assets, not both");
    if (o.model_format != "native" && o.model_format != "smd" && o.model_format != "cast" && o.model_format != "rmax" &&
        o.model_format != "qc" && o.model_format != "qci" && o.model_format != "obj" && o.model_format != "stl")
        throw Error("Model format must be native, smd, cast, rmax, qc, qci, obj or stl");
    if (o.raw && o.model_format != "native")
        throw Error("Raw export cannot be combined with model conversion");
    if (o.legacy_cli && !o.list_format_explicit && !o.list_file.empty())
        o.list_format = "txt";
    if (o.list_format != "json" && o.list_format != "csv" && o.list_format != "txt" &&
        o.list_format != "guids")
        throw Error("Output format must be json, csv, txt or guids");
    if (o.dep_format != "adjlist")
        throw Error("Dependency format must be adjlist");
    // No more than the user allows, or than the affinity of this process.
    o.threads = std::min(o.threads, native_cpu_limit());
    // Files without anything to do with them: a mistyped command, or 1 that this build does not have.
    if (o.command == "help" && !asked_help && !o.inputs.empty())
        throw Error("Unknown command: " + o.inputs.front() + ". Use help for the list");
    return o;
}
std::string selected_model_format(const Options &o, const Asset &asset)
{
    auto found = o.type_formats.find(asset.type);
    if (found == o.type_formats.end())
        return o.model_format;
    auto format = lower(found->second);
    return format == "rmdl" || format == "rrig" || format == "rseq" || format == "mdl" ? "native" : format;
}
bool selected_texture_options(const Options &o, const Asset &asset, TextureExportOptions &options)
{
    options = o.texture_options;
    auto found = o.type_formats.find(asset.type);
    if (found == o.type_formats.end())
        return o.texture_requested;
    auto format = lower(found->second);
    if (format == "vtf")
        return false;
    if (format == "dds")
        options.format = TextureExportFormat::dds;
    else if (format == "png")
        options.format = TextureExportFormat::png;
    else if (format == "json")
        options.format = TextureExportFormat::metadata;
    else
        return o.texture_requested;
    return true;
}
// Case- and separator-insensitive form shared by patterns and asset names.
std::string match_key(std::string text)
{
    text = lower(std::move(text));
    std::replace(text.begin(), text.end(), '\\', '/');
    return text;
}
// Both arguments must already be match_key() normalized.
bool match_normalized(std::string_view pattern, std::string_view text)
{
    if (pattern.find_first_of("*?") == std::string_view::npos)
        return text.find(pattern) != std::string_view::npos;
    std::size_t p = 0, t = 0, star = std::string_view::npos, retry = 0;
    while (t < text.size())
    {
        if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == text[t]))
        {
            ++p;
            ++t;
        }
        else if (p < pattern.size() && pattern[p] == '*')
        {
            star = p++;
            retry = t;
        }
        else if (star != std::string_view::npos)
        {
            p = star + 1;
            t = ++retry;
        }
        else
            return false;
    }
    while (p < pattern.size() && pattern[p] == '*')
        ++p;
    return p == pattern.size();
}
bool match(std::string pattern, std::string text)
{
    return match_normalized(match_key(std::move(pattern)), match_key(std::move(text)));
}
struct Ref
{
    std::size_t package, asset;
    auto operator<=>(const Ref &) const = default;
};
// Into a string and not a stream: every stream takes the lock of the locale, which all cores would wait for.
void append_asset_json(std::string &s, const Package &p, const Asset &a)
{
    const auto id = [&](std::uint64_t guid) { s.append("\"0x").append(hex64(guid)) += '"'; };
    s.append("{\"index\":").append(std::to_string(a.index)).append(",\"guid\":");
    p.format == "rpak" ? id(a.guid) : void(s += "null");
    s.append(",\"name\":").append(json_string(a.name)).append(",\"type\":").append(json_string(a.type));
    s.append(",\"version\":").append(std::to_string(a.version));
    s.append(",\"package\":").append(json_string(path_text(p.path, false)));
    s.append(",\"nativeExport\":").append(a.native_export ? "true" : "false");
    s.append(",\"blocker\":").append(json_string(a.blocker)).append(",\"dependencies\":[");
    bool comma = false;
    const auto next = [&] {
        if (comma)
            s += ',';
        comma = true;
    };
    for (const auto guid : a.dependencies)
        next(), id(guid);
    for (const auto &name : a.dependency_names)
        next(), s += json_string(name);
    s += "]}";
}
std::string asset_json(const Package &p, const Asset &a)
{
    std::string text;
    append_asset_json(text, p, a);
    return text;
}
std::string csv(std::string_view text)
{
    std::string out = "\"";
    for (char c : text)
    {
        out.push_back(c);
        if (c == '"')
            out.push_back(c);
    }
    return out + '"';
}
// "PACKAGE|GUID[=GUID],...": the assets of the package, each under its own GUID or the one behind "=".
PackagePut package_put(const std::string &text)
{
    const auto bar = text.find('|');
    PackagePut put{path_utf8(text.substr(0, bar)), {}};
    for (auto at = bar; at != text.npos;)
    {
        const auto end = text.find(',', at + 1);
        const auto pair = text.substr(at + 1, end == text.npos ? end : end - at - 1);
        const auto equal = pair.find('=');
        const auto there = guid(pair.substr(0, equal));
        put.assets.emplace_back(there, equal == pair.npos ? there : guid(pair.substr(equal + 1)));
        at = end;
    }
    return put;
}
void run_package_edit_cli(const Options &o)
{
    PackageChange change{path_utf8(o.inputs.front()), {}, {}};
    for (const auto &put : o.puts)
        change.put.push_back(package_put(put));
    for (const auto &take : o.takes)
        change.take.push_back(guid(take));
    const auto edited = edit_package(change);
    if (o.overwrite)
        std::cout << "{\"passed\":true,\"backup\":" << json_string(path_text(overwrite_package(edited))) << "}\n";
    else if (!o.next_patch)
        std::cout << "{\"passed\":true,\"output\":"
                  << json_string(path_text(save_package_copy(edited, path_utf8(o.output)))) << "}\n";
    else
    {
        const auto saved = save_next_patch(edited, path_utf8(o.output));
        std::cout << "{\"passed\":true,\"output\":" << json_string(path_text(saved.file))
                  << ",\"catalogue\":" << json_string(path_text(saved.catalogue)) << ",\"loads_after_mods\":"
                  << (loads_after_mods(change.package, path_utf8(o.output)) ? "true" : "false")
                  << ",\"note\":" << json_string(join_patch_lists(saved.file)) << "}\n";
    }
}
void text_file(const fs::path &path, std::string_view text)
{
    if (fs::exists(path))
        throw Error("Refusing to replace existing output: " + path_text(path));
    if (!path.parent_path().empty())
        fs::create_directories(path.parent_path());
    std::ofstream s(path, std::ios::binary);
    if (!s || !s.write(text.data(), static_cast<std::streamsize>(text.size())))
        throw Error("Cannot write output: " + path_text(path));
}
// The inputs that could not be read, each with its cause, while the others go on.
class InputFailures
{
  public:
    explicit InputFailures(const std::vector<std::string> &inputs) : inputs(inputs), causes(inputs.size())
    {
    }
    // Runs work for input i on any thread. False, with the cause kept, when it fails.
    template <class Work> bool guard(std::size_t i, Work &&work)
    {
        try
        {
            work();
            return true;
        }
        catch (const std::exception &error)
        {
            causes[i] = error.what();
            if (causes[i]->empty())
                causes[i] = "Unknown error";
            return false;
        }
    }
    std::vector<std::pair<std::string, std::string>> all() const
    {
        std::vector<std::pair<std::string, std::string>> found;
        for (std::size_t i = 0; i < causes.size(); ++i)
            if (causes[i])
                found.push_back({inputs[i], *causes[i]});
        return found;
    }
    // Nothing was read: that is a failure of the command, not a result with gaps.
    void require_any() const
    {
        const auto found = all();
        if (found.empty() || found.size() < causes.size())
            return;
        if (found.size() == 1)
            throw Error(found.front().second);
        std::string text = "None of the packages can be read.";
        for (const auto &[input, cause] : found)
            text += '\n' + input + ": " + cause;
        throw Error(text);
    }
    // Members for the end of a JSON result; nothing when every input was read.
    std::string json() const
    {
        const auto found = all();
        if (found.empty())
            return {};
        std::string text = ",\"passed\":false,\"unread\":[";
        for (std::size_t i = 0; i < found.size(); ++i)
            text += std::string(i ? "," : "") + "{\"package\":" + json_string(found[i].first) +
                    ",\"error\":" + json_string(found[i].second) + '}';
        return text + ']';
    }
    // Names them on the error stream. The exit code: 0, or 2 for a result with gaps.
    int report() const
    {
        const auto found = all();
        for (const auto &[input, cause] : found)
            std::cerr << "Not read: " << input << ": " << cause << '\n';
        return found.empty() ? 0 : 2;
    }

  private:
    const std::vector<std::string> &inputs;
    std::vector<std::optional<std::string>> causes;
};
// The estimate for a package that cannot be read is its size: why it cannot be read is found when it is opened.
std::uint64_t listed_memory_cost(const fs::path &path)
{
    try
    {
        return package_memory_cost(path);
    }
    catch (const std::exception &)
    {
        return package_file_cost(path);
    }
}
// The rows of a list, made by slices side by side and joined in their order.
template <class Row> void append_rows(std::string &text, std::size_t count, Row &&row)
{
    constexpr std::size_t slice = 512;
    std::vector<std::string> made((count + slice - 1) / slice);
    parallel_for_budgeted(made.size(), {}, 0, [&](std::size_t i) {
        for (auto at = i * slice; at < std::min(count, (i + 1) * slice); ++at)
            row(made[i], at);
    });
    std::vector<std::size_t> starts(made.size() + 1, text.size());
    for (std::size_t i = 0; i < made.size(); ++i)
        starts[i + 1] = starts[i] + made[i].size();
    text.resize(starts.back());
    parallel_for_budgeted(made.size(), {}, 0, [&](std::size_t i) {
        std::ranges::copy(made[i], text.begin() + std::ptrdiff_t(starts[i]));
        std::string().swap(made[i]);
    });
}
std::string inventory_text(const std::vector<Package> &packages, const std::vector<Ref> &selected, bool as_csv,
                           const std::string &missing = {})
{
    std::string out = as_csv ? "type,guid,file_name,asset_name\r\n"
                             : "{\"schema\":\"resource-explorer-inventory-v1\",\"assets\":[";
    append_rows(out, selected.size(), [&](std::string &text, std::size_t i) {
        const auto &p = packages[selected[i].package];
        const auto &a = p.assets[selected[i].asset];
        if (as_csv)
            text += csv(a.type) + ',' + csv(p.format == "rpak" ? "0x" + hex64(a.guid) : "") + ',' +
                    csv(path_text(p.path.filename())) + ',' + csv(a.name) + "\r\n";
        else
            append_asset_json(i ? text += ',' : text, p, a);
    });
    if (!as_csv)
        out += "],\"count\":" + std::to_string(selected.size()) + missing + '}';
    return out;
}
// The packages of a list of which only the asset table can be read, each with its cause; nothing without one.
std::string tables_only(const std::vector<Package> &packages)
{
    std::string text;
    for (const auto &package : packages)
        if (package.storage_encoding == patch_table_only)
            text += std::string(text.empty() ? ",\"tables_only\":[" : ",") + "{\"package\":" + json_string(path_text(package.path, false)) +
                    ",\"cause\":" + json_string(package.warnings.front()) + '}';
    return text.empty() ? text : text + ']';
}
std::string selected_inventory_text(const std::vector<Package> &packages, const std::vector<Ref> &selected,
                                    const Options &options, const std::string &missing = {})
{
    if (options.list_format == "json")
        return inventory_text(packages, selected, false, missing);
    if (options.list_format == "csv" && !options.legacy_cli)
        return inventory_text(packages, selected, true);
    std::string out;
    if (options.list_format == "csv")
        out = "type,guid,file_name,asset_name\n";
    append_rows(out, selected.size(), [&](std::string &text, std::size_t i) {
        const auto &p = packages[selected[i].package];
        const auto &a = p.assets[selected[i].asset];
        if (options.list_format == "csv")
            text += a.type + ',' + std::format("{:x}", a.guid) + ',' + path_text(p.path.filename()) + ',';
        text += a.name;
        if (i + 1 < selected.size())
            text += '\n';
    });
    return out;
}
std::string dependency_adjacency(const std::vector<Package> &packages, const std::vector<Ref> &selected)
{
    std::map<std::uint64_t, const Asset *> names;
    for (const auto &p : packages)
        if (p.format == "rpak")
            for (const auto &a : p.assets)
                names.try_emplace(a.guid, &a);
    std::ostringstream out;
    bool row = false;
    for (auto ref : selected)
    {
        const auto &p = packages[ref.package];
        if (p.format != "rpak")
            continue;
        const auto &a = p.assets[ref.asset];
        if (row)
            out << '\n';
        row = true;
        out << a.name;
        for (auto guid : a.dependencies)
        {
            auto found = names.find(guid);
            out << ',' << (found != names.end() ? found->second->name : hex64(guid) + "*");
        }
    }
    return out.str();
}
void write_inventory_output(const Options &options, const fs::path &path, std::string_view content)
{
    if (!options.legacy_cli || !fs::exists(path))
    {
        text_file(path, content);
        return;
    }
    for (const auto &input : options.inputs)
    {
        std::error_code error;
        if (fs::equivalent(path, path_utf8(input), error) && !error)
            throw Error("Inventory report cannot replace its source input");
    }
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file || !file.write(content.data(), std::streamsize(content.size())))
        throw Error("Cannot write inventory report");
}
std::string capabilities()
{
    return "{\"schema\":\"resource-explorer-capabilities-v1\",\"tool\":\"ReSource ReSearch\",\"version\":\"" +
           std::string(version) +
           "\",\"implementation\":\"Original C++ application and assistant-authored "
        "Alpha extensions; Dear ImGui (MIT), Zstandard (BSD), Windows SDK; optional user-supplied codec "
        "DLLs\",\"rsxDependency\":false,\"dropInRsxReplacement\":false,"
        "\"exactGuidSelection\":true,\"selection\":[\"guid\",\"name\",\"type\"],"
        "\"parallelBatchExport\":true,\"rpak\":{\"version\":8,\"compression\":\"raw, native RTech and "
        "Zstandard; optional user-supplied Oodle\",\"patchChains\":true,\"nativeTypes\":[\"wrap v7 plain "
        "inline\",\"matl v12/v15\\u201323 JSON + Uber\",\"txtr v8\\u201310 DDS with arrays\","
        "\"CPU-backed shdr v8/v12\\u201317/v19/v21 MSW\",\"shds v8/v11\\u201315 MSW\",\"profiled ARIG4-7 "
        "RRIG and reference metadata\",\"version-profiled ASEQ structural RSEQ export\","
        "\"version-profiled MDL v8-21 native components/groups\",\"dtbl v1 CSV\","
        "\"stgs/stlt/wepn/impa/rson typed inspection JSON\",\"locl/subt/rtk/uimg/font decoded exports\","
        "\"WRAP v1/v7 inline/streamed/optional external Oodle\",\"cube and volume texture DDS\",\"typed "
        "UI arguments and companion assets\"],\"rawHeaderExport\":true,\"versions\":[6,7,8],"
        "\"maximumRtechBytes\":8589934592,\"nativeProfiles\":{\"txtr\":[8,9,10],\"matl\":[12,15,16,17,18,"
        "19,20,21,22,23],\"shdr\":[8,12,13,14,15,16,17,19,21],\"shds\":[8,11,12,13,14,15],\"arig\":[4,5,"
        "6,7],\"aseq\":[7,8,10,11,12,13,14,16],\"mdl_\":[8,9,10,11,12,13,14,15,16,17,18,19,20,21]}},"
        "\"vpk\":{\"versions\":[\"Valve 1\",\"Valve 2\",\"Respawn 2.3\"],\"lzham\":true,"
        "\"maximumMemberBytes\":" +
           std::to_string(vpk_maximum_member_bytes()) +
           "},\"gui\":true,\"editing\":{\"directPreview\":true,\"saveCopy\":true,"
               "\"overwriteWithBackup\":true,\"types\":[\"stgs\",\"wepn\",\"impa\",\"dtbl\",\"wrap\"]},"
               "\"efct\":{\"cpuRuntime\":true,\"materialRenderer\":true,\"playback\":true},"
               "\"missing\":[\"unrecognized native subprofiles and nonempty auxiliary structures: inspect "
               "per-asset blocker\",\"codecs absent from the selected user environment\"],"
               "\"audio\":{\"wav\":{\"pcmBits\":[8,16,24,32],\"floatBits\":[32,64],\"playback\":true,"
               "\"export\":\"PCM16 WAV\"},\"miles40\":\"Sources and events, LZB actions, Bink PCM/WAV and "
               "deterministic mixing through optional user-owned codec modules\","
               "\"radAudio\":{\"requiresExternalDecoder\":true,\"genuinePcmValidated\":false,\"adapter\":true}},"
               "\"guiFeatures\":[\"multi-package sessions\",\"decoded table and text previews\",\"direct field "
               "and VScript editing\",\"3D EFCT playback\",\"model geometry preview\",\"texture layers and "
               "mips\",\"WAV playback\",\"file associations\",\"Alpha theme presets and custom colorways\","
               "\"per-asset-type colors and column tinting\",\"Blender transfer and preview builder\",\"native "
               "and loose animation composition\",\"saved preview restoration\",\"collision geometry preview\","
               "\"highlighted text and global VScript search\",\"frame-rate and VSync controls\"],"
               "\"resourceExportAdapterV1\":true,\"exportFileOwnership\":true,\"guiBackend\":\"Dear ImGui / "
               "D3D11 / C++\",\"animation\":{\"studioRle\":true,\"additive\":true,\"gpuSkinning\":true,"
               "\"dp\":true,\"rigMapping\":true,\"dpProfiles\":[\"classic nibble DP\",\"unoptimized compact "
               "DP\"],\"playbackProfiles\":[\"ASEQ7\",\"ASEQ7.1\",\"ASEQ8\",\"ASEQ10\",\"ASEQ11\",\"ASEQ12 "
               "including contextual 12.1\",\"contextual ASQD-backed ASEQ13/14/16\"],"
               "\"unverifiedOrUnsupported\":[\"unknown optimized track flags\",\"unresolved or ambiguous "
               "owning-rig/data context\"]},\"profileValidation\":\"Bounded native layout and malformed-input "
               "fixtures; genuine corpus validation varies by profile. Per-asset guards remain "
               "authoritative.\"}";
}
void self_test()
{
#ifdef RUT_RELEASE
    throw Error("Self-tests require a developer build with tests/");
#else
    auto require = [](bool v) {
        if (!v)
            throw Error("Core self-test failure");
    };
    Bytes abc{'a', 'b', 'c'};
    require(sha256_hex(abc) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    Bytes digits{'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    require(crc32_hex(digits) == "cbf43926");
    require(match("*SCRIPT?", "my_scripts") && !match("a?b", "ab"));
    for (auto value : {"../escape", "C:/escape", "/root", "con.txt", "a/../b", "a/file:stream", "a/b. "})
    {
        bool rejected = false;
        try
        {
            checked_relative(value);
        }
        catch (const Error &)
        {
            rejected = true;
        }
        require(rejected);
    }
    View v{abc};
    require(v.u8(2) == 'c');
    bool rejected = false;
    try
    {
        v.slice(UINT64_MAX, 2);
    }
    catch (const Error &)
    {
        rejected = true;
    }
    require(rejected);
    std::vector<std::string> failures;
    auto check_family = [&](const char *name, auto test) {
        try
        {
            test();
        }
        catch (const std::exception &e)
        {
            failures.push_back(std::string(name) + ": " + e.what());
        }
    };
    check_family("rpak", test_rpak);
    check_family("rpak-chain", test_rpak_chain);
    check_family("process-lock", test_process_lock);
    check_family("close-questions", test_close_questions);
    check_family("target-game", test_target_game);
    check_family("map-transform-panel", map::test_map_geometry_transform_ui);
    check_family("steady-space", test_steady_space);
    check_family("stream-dedup", test_stream_dedup);
    check_family("scratch-cleanup", test_scratch);
    check_family("vpk", test_vpk);
    check_family("texture", test_texture);
    check_family("material", test_material);
    check_family("rpak-texture", test_rpak_texture);
    check_family("shader", test_shader);
    check_family("shader-context", test_shader_context);
    check_family("shader-native-framing", test_shader_native_framing);
    check_family("rig", test_model);
    check_family("compact-rig", test_rig_profiles);
    check_family("intermediate-model-metadata", test_intermediate_model_metadata);
    check_family("sequence", test_sequence);
    check_family("staging", test_staging);
    check_family("datatable", test_datatable);
    check_family("structured", test_structured);
    check_family("native-blocks", test_native_blocks);
    check_family("patch-document", test_patch_document);
    check_family("text", test_text);
    check_family("efct", test_efct);
    check_family("efct-edit", efct_edit::test_efct_edit);
    check_family("guid", test_guid);
    check_family("wrap", test_wrap);
    check_family("job-queue", test_job_queue);
    check_family("port-selection", test_port_selection);
    check_family("prepared-record", test_prepared_record);
    check_family("rpak-resident-models", test_rpak_resident_models);
    check_family("rpak-codec", test_rpak_codec);
    check_family("studio-model", test_studio_model);
    check_family("datapoint", test_datapoint_animation);
    check_family("sequence-root-repair", test_sequence_root_repair);
    check_family("datapoint-runtime", test_datapoint_runtime);
    check_family("later-animation-profiles", test_later_animation_profiles);
    check_family("compact-animation-profiles", test_compact_animation_profiles);
    check_family("compact-section-animation", test_compact_section_animation);
    check_family("asqd-animation", test_asqd_animation_playback);
    check_family("animation-auxiliary-tracks", test_animation_auxiliary_tracks);
    check_family("asset-locator-order", test_asset_locator_order);
    check_family("model-preview", test_model_preview);
    check_family("tf2-model-preview", test_tf2_model_preview);
    check_family("animation-preview", test_animation_preview);
    check_family("audio", test_audio);
    check_family("atlas", test_atlas);
    check_family("camo design", test_camo_design);
    check_family("settings", test_settings);
    check_family("game-material-packages", test_game_material_packages);
    check_family("material-references", test_material_references);
    if (!failures.empty())
    {
        std::string report = "Self-test failures";
        for (const auto &failure : failures)
            report += "\n" + failure;
        throw Error(report);
    }
#endif
}
#include "foundation/auto_export_dependencies.inl"

namespace
{
// The packages of a command in the order of its inputs, each unpacked and checked on its own.
std::vector<Package> open_packages(const Options &o, InputFailures &unread)
{
    std::vector<Package> packages;
    std::vector<fs::path> paths;
    for (const auto &input : o.inputs)
        paths.push_back(path_utf8(input));
    std::vector<std::optional<Package>> opened(paths.size());
    // Listing prints the asset tables only, so the contents of a package go as soon as its table is read.
    const bool listing = o.command == "list" || o.command == "inspect";
    const bool independent = listing || o.command == "validate";
    // A validation without payloads reads each package whole, and after that asks for its tables alone as well.
    const bool releasing = listing || (o.command == "validate" && !o.payloads);
    std::vector<ReleasedPackage> released(releasing ? paths.size() : 0);
    KeptContents contents(available_physical_memory() / 8);
    // Revisions of 1 package are rebuilt from the same files: each file is unpacked once for all of them.
    ChainDecodeCache chain_cache(available_physical_memory() / 3, paths);
    const auto &order = chain_cache.reading_order();
    // An export of named assets or types alone looks only into those. What may add others needs to know all.
    std::set<std::string, std::less<>> wanted_types;
    for (const auto &type : o.types)
        wanted_types.insert(lower(type));
    const PackageWantScope::Wanted wanted = [&](const Asset &asset) {
        return (o.guids.empty() || o.guids.contains(asset.guid)) &&
               (wanted_types.empty() || wanted_types.contains(lower(asset.type)));
    };
    const bool chosen = (o.command == "export" || o.command == "plan") && !o.auto_dependencies && !o.dependencies &&
                        !o.rig_sequences && !o.material_textures && o.model_format == "native" &&
                        o.type_formats.empty() && (!o.guids.empty() || !o.types.empty());
    parallel_for_budgeted(
        paths.size(),
        [&](std::size_t at) {
            const auto &path = paths[order[at]];
            return listing ? listed_memory_cost(path) : package_file_cost(path);
        },
        parallel_package_budget,
        [&](std::size_t at) {
            const auto i = order[at];
            ChainDecodeScope chain_scope(chain_cache);
            const PackageWantScope want_scope(chosen ? &wanted : nullptr);
            const auto &path = paths[i];
            const auto open = [&] {
                auto header = read_range(path, 0, std::min<std::uint64_t>(16, fs::file_size(path)));
                View view{header};
                if (view.size() >= 4 && view.u32(0) == 0x6b615052)
                    try
                    {
                        opened[i] = listing ? open_rpak_mapped(path) : open_rpak(path);
                    }
                    catch (const ChainMismatch &mismatch)
                    {
                        if (!listing)
                            throw;
                        opened[i] = open_patch_table(path, mismatch.what());
                    }
                else if (view.size() >= 4 && view.u32(0) == 0x55aa1234)
                    opened[i] = open_vpk(path);
                else if (view.size() >= 4 && (view.u32(0) == 0x46464952 || view.u32(0) == 0x43424e4b))
                    opened[i] = open_audio_package(path);
                else
                    throw Error("Unrecognized package signature: " + o.inputs[i]);
                if (releasing)
                    released[i] = release_contents(*opened[i], &contents);
            };
            if (!independent)
                open();
            else if (!unread.guard(i, open))
            { // Its place stays, because selections name packages by their number.
                opened[i].emplace();
                opened[i]->path = path;
                opened[i]->storage = make_storage({});
            }
            chain_cache.finished(path);
        },
        o.threads);
    unread.require_any();
    packages.reserve(opened.size());
    for (auto &package : opened)
        packages.push_back(std::move(*package));
    load_trace("packages open");
    if (releasing)
        refresh_released_eligibility(packages, released, [&](const fs::path &path) { return listing ? open_rpak_mapped(path) : open_rpak(path); });
    else
        refresh_contextual_eligibility(packages);
    return packages;
}
// The assets that the options ask for, of the primary package alone when there is one.
std::vector<Ref> selected_assets(const Options &o, const std::vector<Package> &packages, std::optional<std::size_t> primary)
{
    std::vector<Ref> roots;
    // Filters are normalized once, not per asset.
    std::set<std::string, std::less<>> type_filter, exact_filter;
    for (const auto &type : o.types)
        type_filter.insert(lower(type));
    for (const auto &name : o.exact_names)
        exact_filter.insert(lower(name));
    std::vector<std::string> name_patterns;
    for (const auto &pattern : o.names)
        name_patterns.push_back(match_key(pattern));
    for (std::size_t p = 0; p < packages.size(); ++p)
        if (!primary || p == *primary)
            for (std::size_t a = 0; a < packages[p].assets.size(); ++a)
            {
                const auto &asset = packages[p].assets[a];
                // An effect inside a particle file is listed, and taken when it is asked for by name; everything
                // else takes the file, which holds it.
                if (asset.part && o.command != "list" && name_patterns.empty() && exact_filter.empty())
                    continue;
                if (!o.guids.empty() && (packages[p].format != "rpak" || !o.guids.contains(asset.guid)))
                    continue;
                if (const auto only = o.guid_inputs.find(asset.guid);
                    only != o.guid_inputs.end() && packages[p].format == "rpak" && only->second != p)
                    continue;
                if (!type_filter.empty() && !type_filter.contains(lower(asset.type)))
                    continue;
                if (!name_patterns.empty())
                {
                    const auto key = match_key(asset.name);
                    if (std::none_of(name_patterns.begin(), name_patterns.end(),
                                     [&](const auto &pattern) { return match_normalized(pattern, key); }))
                        continue;
                }
                if (!exact_filter.empty() && !exact_filter.contains(lower(asset.name)))
                    continue;
                roots.push_back({p, a});
            }
    return roots;
}
// GUIDs and types stand in the package tables, so nothing behind the tables is unpacked for them.
int list_guids(const Options &o)
{
    std::vector<std::string> rows(o.inputs.size()), types;
    InputFailures unread(o.inputs);
    for (const auto &type : o.types)
        types.push_back(lower(type));
    parallel_for_budgeted(
        rows.size(), [&](std::size_t i) { return listed_memory_cost(path_utf8(o.inputs[i])); },
        parallel_package_budget,
        [&](std::size_t i) {
            unread.guard(i, [&] {
                const auto path = path_utf8(o.inputs[i]);
                const auto file = path_text(path.filename());
                std::string found;
                for (const auto &[guid, type] : rpak_asset_ids(path))
                    if (o.types.empty() || std::find(types.begin(), types.end(), type) != types.end())
                        found += type + ",0x" + hex64(guid) + ',' + file + '\n';
                rows[i] = std::move(found);
            });
        },
        o.threads);
    unread.require_any();
    std::string text = "type,guid,file_name\n";
    for (const auto &row : rows)
        text += row;
    if (!o.list_file.empty())
        write_inventory_output(o, path_utf8(o.list_file), text);
    std::cout << text;
    return unread.report();
}
}
RUT_VERSIONED_PART(list, (const void *)open_packages, (const void *)selected_assets, (const void *)selected_inventory_text,
                   (const void *)tables_only, (const void *)list_guids);
int run(Options o)
{
    const auto started = std::chrono::steady_clock::now();
    if (o.command == "part-versions") // of the parts whose results are kept between runs
    {
        std::cout << part_versions() << '\n';
        return 0;
    }
    if (o.command == "version")
    {
        std::cout << version << '\n';
        return 0;
    }
    if (o.command == "help")
    {
        std::cout
            << "ReSource ReSearch " << version
            << " (independent original implementation)\n"
               "  capabilities [--report FILE]\n  list|inspect|validate PACKAGE... [--match PATTERN] [--type TYPE] "
               "[--guid HEX]\n"
               "  list|plan|validate|export PACKAGE... [--primary-package INPUT_PATH]  (select roots from that input, "
               "retain every dependency provider)\n"
               "  plan|export PACKAGE... --all|--match PATTERN|--guid HEX "
                   "[--with-dependencies|--rig-animations] [--dependency-root FOLDER] [--no-auto-dependencies] "
                   "[--raw] [--dds]\n"
               "  export ... --out NEW_DIRECTORY [--threads N] [--model-format "
                   "native|smd|cast|rmax|qc|qci|obj|stl] [--model-lod N] [--model-skin N] [--report FILE]\n"
               "  list ... [--format json|csv|guids] [--list FILE]\n  validate ... [--payloads] [--threads N]\n  texture "
               "FILE.vtf --out NEW_FILE.dds\n  self-test\n"
               "  maps capabilities|inspect|recover|resolve [OPTIONS]\n  map-editor [MAP.rmap|MAP.map|MAP.bsp]\n"
                   "  map-import-bsp INPUT.bsp NEW_OUTPUT.rmap\n  map-bsp-inventory INPUT.bsp\n  map-recover-bsp "
                   "INPUT.bsp NEW_DIRECTORY [--partition-root DIR]\n  map-material-source-report INPUT.bsp "
                   "PACKAGE... [--gpu]\n  map-navmesh-from-bsp BSP MAP_NAME NEW_DIRECTORY\n  map-ai-graph-bake BSP "
                   "LARGE.nm MAP_NAME OUT_DIR\n  map-compile-plan MAP [--threads N]\n  map-compile-candidate MAP "
                   "NEW_DIRECTORY mp_NAME [--threads N] [--memory-mib N] [--gpu-preview] [--particle-provider "
                   "RPAK]...\n  map-compile-candidate ... [--bake-lighting --luxel-size N --ambient N] "
                   "[--isolate-assets --asset-provider RPAK] [--navmesh --nav-hulls MASK --nav-memory-mib N "
                   "--nav-gpu] [--ai-graph]\n  map-compile-candidate ... --s3-mod MOD_PARENT MOD_FOLDER VERSION "
                   "MATCH.gnut [--residency-contract JSON] [--cube-provider SAMPLES.bin CUBEMAPS.vtf] [--mod-asset "
                   "RPAK_OR_STARPAK]...\n  map-ai-graph-validate FILE.ain\n  map-navmesh-generate MAP NEW_DIR "
                   "mp_NAME [--hulls MASK] [--threads N]\n  map-navmesh-validate FILE.nm\n  map-navmesh-query "
                   "FILE.nm SX SY SZ EX EY EZ\n  map-isolate-assets MAP --map-name mp_NAME --provider RPAK... --out "
                   "NEW_DIR\n  map-validate-candidate FILE.bsp\n  map-particle-precache MAP --map-name mp_NAME "
                   "[--provider RPAK]... [--out NEW_DIRECTORY]\n  map-package-mod --candidate DIR --parent DIR "
                   "--folder NAME --map mp_NAME --version V [--asset RPAK_OR_STARPAK]... [--particle-contract JSON] "
                   "[--files vpk|rpak] [--game-folder DIR]\n"
                   "  map-mod-to-rpak --mod DIR | --mods DIR [--dry-run] (moves the files in the VPKs of installed map "
                   "mods into RPAKs; needs the RPAK-Only Maps plugin)\n"
               "  patch PACKAGE [--guid HEX] [--set INDEX=VALUE | --set-file INDEX=FILE] [--out DIRECTORY | "
               "--overwrite]\n"
               "  patch PACKAGE [--put PACKAGE[|GUID[=GUID],...]]... [--take GUID]... [--next-patch] --out DIRECTORY | "
               "--overwrite (assets of any type)\n"
               "  flatten PACKAGE --out NEW_DIRECTORY\n"
               "  dedupe-streams PACKAGE...\n"
               "  wrap-pak FOLDER --out NEW_FILE.rpak\n"
               "  animation-roots PACKAGE... --guid RIG (animations that lost the rotation of the root bone)\n"
               "  setup [--game FOLDER] [--python FILE] (only when RUT did not find them itself)\n"
               "  index [FOLDER_OR_PACKAGE...] [--cache FILE] [--threads N] (the game folder is indexed by itself)\n"
               "  packages FOLDER... (the RPAKs in these folders that the game opens, without the files of older patches)\n"
               "  material-references [--report FILE] (1 game material for each shader type and shader set)\n"
               "  locate [--cache FILE] --guid "
                   "HEX|--name-exact NAME\n  efct-probe COMMON EFFECTS --out NEW_JSONL [--effect-package N] "
                   "[--resolution N]\n  efct-templates\n  efct-new --template ID --name NAME --out "
                   "FILE.rpak|FILE.json [--force]\n  efct-pack IN.json OUT.rpak [--force]\n  efct-unpack IN.rpak "
                   "[--asset NAME|GUID] OUT.json [--force]\n  export ... [--texture-format dds|png|metadata] [--mip "
                   "all|N] [--layer N] [--face N] [--slice N] [--texture-alpha preserve|opaque|invert]\n  "
                   "efct-report PACKAGE... [--threads N] [--seed N] [--sample-time SECONDS] [--report FILE]\n"
               "  water-materials PACKAGE...\n  water-library PACKAGE...\n  map-tf2-s3-lighting SOURCE.bsp "
                   "OUTPUT.lighting.bsp\n  map-harvest-presets MAP... [--game DIR] [--out DIR] [--coverage F]\n"
               "  map-material-plan BSP\n  map-material-probe BSP PACKAGE...\n  map-face-surface IN.rmap OUT.rmap BRUSH FACE "
                   "[options]\n  map-rebuilder-collision-scene PROJECT MODEL_ROOT\n"
               "Module groups: [--project FILE] GROUP [ARGUMENTS] (GROUP --help for usage)\n  project pipeline maps "
                   "audio research porting models studio shaders materials material-buffer shader-native\n  "
                   "shader-design atlas particles packing rui rui-project conversion-batch catalog native-analysis "
                   "\n  menu-lighting runtime-diagnostics source-bloom source-customization camos\n"
                   "  redeploy plugins mods relocalize rearmory cleanup sequence interact efct-edit source-exposure\n"
               "Exit codes: 0 success, 2 rejected input/unsupported route/failure. Raw export is forensic data, not "
               "conversion-ready.\n";
        return 0;
    }
    if (o.command == "capabilities")
    {
        auto text = capabilities();
        if (!o.report.empty())
            text_file(path_utf8(o.report), text);
        std::cout << text << '\n';
        return 0;
    }
    if (o.command == "self-test")
    {
        self_test();
        std::cout
            << "{\"passed\":true,\"testFamilies\":[\"core\",\"rpak\",\"vpk\",\"texture\",\"material\","
                "\"rpak-texture\",\"shader\",\"shader-context\",\"shader-native-framing\",\"rig\","
                "\"compact-rig\",\"intermediate-model-metadata\",\"sequence\",\"staging\",\"datatable\","
                "\"structured\",\"patch-document\",\"text\",\"efct\",\"efct-edit\",\"guid\",\"rpak-codec\","
                "\"studio-model\",\"datapoint\",\"datapoint-runtime\",\"later-animation-profiles\","
                "\"compact-animation-profiles\",\"compact-section-animation\",\"asqd-animation\","
                "\"animation-auxiliary-tracks\",\"asset-locator-order\",\"model-preview\",\"tf2-model-preview\",\"animation-preview\","
                "\"audio\",\"atlas\",\"settings\",\"game-material-packages\"]}\n";
        return 0;
    }
    const auto module_directory = [] {
        std::array<wchar_t, 32768> module{};
        GetModuleFileNameW(nullptr, module.data(), DWORD(module.size()));
        return fs::path(module.data()).parent_path();
    };
    {
        const auto settings =
            o.settings.empty()
                ? rsr::adopt_renamed_file(module_directory() / "resource-retriever.ini",
                                          module_directory() / /*kRenamed*/ "resource-explorer.ini")
                : path_utf8(o.settings);
        try
        {
            const auto prefs = load_preferences(settings);
            if (o.audio_codec.empty() && !prefs.audio_codec.empty())
                set_audio_codec_path(path_utf8(prefs.audio_codec));
            if (o.wrap_codec.empty() && !prefs.wrap_codec.empty() && fs::is_regular_file(path_utf8(prefs.wrap_codec)))
                set_wrap_oodle_library(path_utf8(prefs.wrap_codec));
        }
        catch (const std::exception &)
        {
            if (!o.settings.empty())
                throw;
        }
    }
    if (!o.audio_codec.empty())
        set_audio_codec_path(path_utf8(o.audio_codec));
    if (!o.wrap_codec.empty())
        set_wrap_oodle_library(path_utf8(o.wrap_codec));
    if (o.command == "water-materials")
    {
        for (const auto &input : o.inputs)
            for (const auto &name : rsr::map::map_water_materials_in(path_utf8(input), {}))
                std::cout << input << '\t' << name << '\n';
        return 0;
    }
    if (o.command == "water-library")
    {
        // The ReBuild material-library scan (water material lookup) over the given packages, headless.
        std::vector<fs::path> packages;
        for (const auto &input : o.inputs)
            packages.push_back(path_utf8(input));
        const auto start = std::chrono::steady_clock::now();
        rsr::map::MapWaterScanView view;
        for (;;)
        {
            rsr::map::map_water_scan(packages, view);
            if (view.done)
                break;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        std::cout << "{\"packages\":" << view.total << ",\"water_materials\":" << view.materials.size()
                  << ",\"seconds\":"
                  << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() << "}\n";
        return 0;
    }
    if (o.command == "material-references")
    {
        std::jthread progress([](std::stop_token stop) {
            std::size_t shown = 0;
            while (!stop.stop_requested())
            {
                if (const auto now = material_references_status(); now.reading && now.done != shown)
                    std::cerr << "Reading game materials: " << (shown = now.done) << " of " << now.total << std::endl;
                std::this_thread::sleep_for(std::chrono::seconds(1));
            }
        });
        std::string why;
        const auto references = wait_material_references(&why);
        progress.request_stop();
        if (!references)
            throw Error(why);
        if (const auto notice = material_references_status().notice; !notice.empty())
            std::cerr << "Game materials with problems:\n" << notice << std::endl;
        std::ostringstream result;
        result << "{\"schema\":\"resource-material-references-v1\",\"references\":[";
        for (std::size_t i = 0; i < references->size(); ++i)
        {
            const auto &r = (*references)[i];
            result << (i ? "," : "") << "{\"family\":" << json_string(r.group.family)
                   << ",\"shaderSet\":" << json_string(hex64(r.group.shader_set))
                   << ",\"material\":" << json_string(r.group.material)
                   << ",\"guid\":" << json_string(hex64(r.group.guid)) << ",\"materials\":" << r.group.materials
                   << ",\"textures\":" << r.group.textures.size()
                   << ",\"package\":" << json_string(path_text(r.package))
                   << ",\"shaderPackage\":" << json_string(path_text(r.shader_package)) << ",\"packages\":[";
            for (std::size_t k = 0; k < r.packages.size(); ++k)
                result << (k ? "," : "") << json_string(path_text(r.packages[k]));
            result << "]}";
        }
        result << "]}";
        if (!o.report.empty())
            text_file(path_utf8(o.report), result.str());
        else
            std::cout << result.str() << '\n';
        return 0;
    }
    if (o.command == "packages")
    {
        if (o.inputs.empty())
            throw Error("packages requires a folder");
        for (const auto &input : o.inputs)
        {
            std::set<fs::path> found;
            for (const auto &entry : fs::directory_iterator(path_utf8(input)))
                if (entry.is_regular_file() && lower(path_text(entry.path().extension())) == ".rpak" && game_opens(entry.path()))
                    found.insert(entry.path());
            for (const auto &package : found)
                std::cout << path_text(package) << '\n';
        }
        return 0;
    }
    if (o.command == "index" || o.command == "locate")
    {
        const auto installed = installed_asset_index_file();
        const auto cache = o.cache_path.empty() ? installed : path_utf8(o.cache_path);
        std::error_code same;
        // The index of the installed game keeps itself up to date; another cache file holds only what index put there.
        if (cache == installed || fs::equivalent(cache, installed, same))
        {
            std::string why;
            if (!wait_installed_asset_index(&why) && !(o.command == "index" && !o.inputs.empty()))
                throw Error(why);
        }
        const auto shared = shared_asset_locator(cache);
        auto &locator = *shared;
        locator.ensure_loaded();
        std::ostringstream result;
        if (o.command == "index")
        {
            std::vector<fs::path> roots;
            if (o.inputs.empty())
                roots.push_back(map::environment_game_folder());
            if (o.inputs.empty() && roots.front().empty())
                throw Error(map::game_folder_missing_text());
            for (const auto &input : o.inputs)
                roots.push_back(path_utf8(input));
            LocatorScanOptions options;
            options.workers = o.threads;
            auto progress = locator.scan(roots, options);
            // What was read from the file and not changed since is in it already.
            if (const auto why = locator.persist(); !why.empty())
                throw Error(why);
            auto stats = locator.stats();
            result << "{\"schema\":\"resource-locator-index-v1\",\"passed\":" << (progress.rejected ? "false" : "true")
                   << ",\"packages\":" << stats.packages << ",\"assets\":" << stats.assets
                   << ",\"indexed\":" << progress.indexed << ",\"reused\":" << progress.reused << ",\"errors\":[";
            for (std::size_t i = 0; i < progress.errors.size(); ++i)
            {
                if (i)
                    result << ',';
                result << json_string(progress.errors[i]);
            }
            result << "],\"outdated\":[";
            for (std::size_t i = 0; i < progress.outdated.size(); ++i)
                result << (i ? "," : "") << json_string(progress.outdated[i]);
            result << "]}";
            if (!o.report.empty())
                text_file(path_utf8(o.report), result.str());
            std::cout << result.str() << '\n';
            return progress.rejected ? 2 : 0;
        }
        if (o.guids.empty() && o.exact_names.empty())
            throw Error("locate requires --guid or --name-exact");
        result << "{\"schema\":\"resource-locator-query-v1\",\"queries\":[";
        bool comma = false;
        auto emit = [&](const std::string &query, const LocatorLookup &found) {
            if (comma)
                result << ',';
            comma = true;
            result << "{\"query\":" << json_string(query) << ",\"ambiguous\":" << (found.ambiguous ? "true" : "false")
                   << ",\"stalePackages\":" << found.stale_packages << ",\"candidates\":[";
            for (std::size_t i = 0; i < found.candidates.size(); ++i)
            {
                if (i)
                    result << ',';
                const auto &asset = found.candidates[i];
                result << "{\"package\":" << json_string(path_text(asset.source.package))
                       << ",\"guid\":" << json_string(hex64(asset.guid)) << ",\"name\":" << json_string(asset.name)
                       << ",\"type\":" << json_string(asset.type) << ",\"version\":" << asset.version << '}';
            }
            result << "]}";
        };
        std::map<std::uint64_t, LocatorLookup> located;
        std::map<fs::path, std::vector<std::uint64_t>> seeded;
        std::vector<std::uint64_t> frontier;
        for (auto id : o.guids)
        {
            auto found = locator.find_guid(id);
            emit(hex64(id), found);
            located.emplace(id, found);
            frontier.push_back(id);
        }
        for (const auto &name : o.exact_names)
        {
            auto found = locator.find_name(name);
            emit(name, found);
            for (const auto &c : found.candidates)
            {
                located.emplace(c.guid, found);
                seeded[c.source.package].push_back(c.guid); /* every copy: callers rank copies themselves */
            }
        }
        /* --expand-types: the dependency closure in this one call (the locator loads once, each package opens once,
           packages of a round open in parallel): the queried assets and every dependency whose type is listed are
           expanded; every dependency is located and reported. A package that cannot be opened is skipped for the
           next copy of the same asset. */
        std::ostringstream deps;
        bool depComma = false;
        if (!o.expand_types.empty())
        {
            const std::set<std::string> expand(o.expand_types.begin(), o.expand_types.end());
            std::map<fs::path, std::shared_ptr<const Package>> opened;
            std::set<fs::path> failed;
            std::set<std::uint64_t> expanded;
            std::set<fs::path> preferred;
            for (const auto &input : o.inputs)
                preferred.insert(path_utf8(input));
            while (!frontier.empty() || !seeded.empty())
            {
                std::map<fs::path, std::vector<std::uint64_t>> want = std::exchange(seeded, {});
                for (auto g : frontier)
                {
                    if (expanded.count(g))
                        continue;
                    const auto &c = located[g].candidates;
                    /* the caller's packages first (the copy it uses), then the first readable copy in locator
                       order, the copy a per-round lookup takes */
                    auto pick = std::find_if(c.begin(), c.end(), [&](const LocatedAsset &x) {
                        return preferred.count(x.source.package) > 0 && !failed.count(x.source.package);
                    });
                    if (pick == c.end())
                        pick = std::find_if(c.begin(), c.end(),
                                            [&](const LocatedAsset &x) { return !failed.count(x.source.package); });
                    if (pick != c.end())
                        want[pick->source.package].push_back(g);
                }
                std::vector<fs::path> jobs;
                for (const auto &[path, ids] : want)
                    if (!opened.count(path))
                        jobs.push_back(path);
                std::vector<std::shared_ptr<const Package>> read(jobs.size());
                parallel_for_budgeted(
                    jobs.size(), [&](std::size_t i) { return listed_memory_cost(jobs[i]); }, parallel_package_budget,
                    [&](std::size_t i) {
                        try
                        {
                            /* the closure reads only asset tables (GUIDs, types, dependencies): an RPAK opens
                               metadata-only, mapped when uncompressed, without the per-asset inspection pass */
                            const auto &path = jobs[i];
                            const auto head = read_range(path, 0, std::min<std::uint64_t>(4, fs::file_size(path)));
                            read[i] = std::make_shared<const Package>(head.size() == 4 && View{head}.u32(0) == 0x6b615052
                                                                          ? rsr::open_rpak_metadata(path)
                                                                          : rsr::map::open_package_file(path));
                        }
                        catch (const std::exception &)
                        { /* another copy next round */
                        }
                    });
                for (std::size_t i = 0; i < jobs.size(); ++i)
                    if (read[i])
                        opened[jobs[i]] = std::move(read[i]);
                    else
                        failed.insert(jobs[i]);
                std::vector<std::uint64_t> next;
                for (const auto &[path, ids] : want)
                {
                    const auto it = opened.find(path);
                    if (it == opened.end())
                    {
                        next.insert(next.end(), ids.begin(), ids.end()); /* another copy next round */
                        continue;
                    }
                    for (auto g : ids)
                    {
                        const auto a = std::find_if(it->second->assets.begin(), it->second->assets.end(),
                                                    [&](const Asset &x) { return x.guid == g; });
                        if (a == it->second->assets.end())
                            continue;
                        expanded.insert(g);
                        if (depComma)
                            deps << ',';
                        depComma = true;
                        deps << "{\"package\":" << json_string(path_text(path)) << ",\"guid\":" << json_string(hex64(g))
                             << ",\"dependencies\":[";
                        for (std::size_t i = 0; i < a->dependencies.size(); ++i)
                        {
                            const auto d = a->dependencies[i];
                            deps << (i ? "," : "") << json_string(hex64(d));
                            if (located.count(d))
                                continue;
                            auto found = locator.find_guid(d);
                            emit(hex64(d), found);
                            if (!found.candidates.empty() && expand.count(found.candidates.front().type))
                                next.push_back(d);
                            located.emplace(d, std::move(found));
                        }
                        deps << "]}";
                    }
                }
                frontier = std::move(next);
            }
        }
        result << "]";
        if (!o.expand_types.empty())
            result << ",\"dependencies\":[" << deps.str() << "]";
        result << "}";
        if (!o.report.empty())
            text_file(path_utf8(o.report), result.str());
        std::cout << result.str() << '\n';
        return 0;
    }
    if (o.inputs.empty())
        throw Error("At least one input is required");

    if (o.command == "flatten")
    {
        if (o.inputs.size() != 1 || o.output.empty())
            throw Error("flatten requires one package and --out NEW_DIRECTORY");
        auto chain = reconstruct_rpak_chain(path_utf8(o.inputs.front()));
        const auto output = save_flattened_rpak_chain(chain, path_utf8(o.output));
        std::cout << "{\"passed\":true,\"output\":" << json_string(path_text(output)) << "}\n";
        return 0;
    }
    if (o.command == "dedupe-streams")
        return run_stream_dedup_cli(o.inputs);
    if (o.command == "animation-roots")
    {
        if (o.guids.empty())
            throw Error("animation-roots requires the packages of a rig and its animations, and --guid RIG");
        std::vector<Package> packages(o.inputs.size());
        rsr::map::map_parallel_for(packages.size(), {}, [&](std::size_t i) {
            packages[i] = rsr::map::open_package_file(path_utf8(o.inputs[i]));
        });
        const auto index = loaded_guid_index(packages);
        std::string rows;
        for (const auto rig : o.guids)
        {
            const auto refs = index->find(rig);
            const auto chosen = canonical_provider(packages, refs);
            if (chosen == SIZE_MAX)
                throw Error("No given package holds the rig " + hex64(rig));
            const auto &asset = packages[refs[chosen].first].assets[refs[chosen].second];
            if (asset.type != "arig")
                throw Error("\"" + asset.name + "\" is not a rig");
            for (const auto &clip : check_sequence_roots(packages, refs[chosen].first, asset)->clips)
                rows += std::string(rows.empty() ? "" : ",") + "{\"rig\":" + json_string(hex64(rig)) +
                        ",\"guid\":" + json_string(hex64(clip.guid)) + ",\"name\":" + json_string(clip.name) +
                        ",\"lost\":" + (clip.lost ? "true" : "false") + ",\"note\":" + json_string(clip.note) + "}";
        }
        std::cout << "{\"passed\":true,\"clips\":[" << rows << "]}\n";
        return 0;
    }
    if (o.command == "wrap-pak")
    {
        if (o.inputs.size() != 1 || o.output.empty())
            throw Error("wrap-pak requires one folder of game-relative files and --out NEW_FILE.rpak");
        const auto root = path_utf8(o.inputs.front()), output = path_utf8(o.output);
        std::vector<WrapSource> sources;
        for (const auto &entry : fs::recursive_directory_iterator(root))
            if (entry.is_regular_file())
                sources.push_back({path_text(entry.path().lexically_relative(root)), read_file(entry.path())});
        std::sort(sources.begin(), sources.end(), [](const auto &a, const auto &b) { return a.path < b.path; });
        FILETIME now{};
        GetSystemTimeAsFileTime(&now);
        const auto pak = write_wrap_pak(sources, std::uint64_t(now.dwHighDateTime) << 32 | now.dwLowDateTime);
        text_file(output, {reinterpret_cast<const char *>(pak.data()), pak.size()});
        std::cout << "{\"passed\":true,\"files\":" << sources.size() << ",\"output\":" << json_string(path_text(output))
                  << "}\n";
        return 0;
    }
    if (o.command == "patch")
    {
        if (o.inputs.size() != 1)
            throw Error("patch requires exactly one package");
        if (o.overwrite && !o.output.empty())
            throw Error("Choose --overwrite or --out, not both");
        if (!o.puts.empty() || !o.takes.empty())
        {
            if (!o.edits.empty() || !o.edit_files.empty())
                throw Error("Change fields and assets in 2 steps");
            if (o.overwrite == !o.output.empty() || (o.overwrite && o.next_patch))
                throw Error("Changed assets require --out DIRECTORY, --next-patch --out DIRECTORY or --overwrite");
            run_package_edit_cli(o);
            return 0;
        }
        PatchDocument document;
        document.open(path_utf8(o.inputs.front()));
        auto assign = [&](const std::string &assignment, bool from_file) {
            const auto equal = assignment.find('=');
            if (equal == std::string::npos || !equal)
                throw Error("Field assignment requires INDEX=VALUE");
            const auto index_text = assignment.substr(0, equal);
            if (index_text.find_first_not_of("0123456789") != std::string::npos)
                throw Error("Invalid field index");
            const auto index = std::stoull(index_text);
            if (index >= document.fields().size())
                throw Error("Field index out of range");
            if (!o.guids.empty() && !o.guids.contains(document.fields()[index].asset_guid))
                throw Error("Assigned field is outside --guid selection");
            auto value = assignment.substr(equal + 1);
            if (from_file)
            {
                const auto bytes = read_file(path_utf8(value));
                value.assign(reinterpret_cast<const char *>(bytes.data()), bytes.size());
            }
            if (!document.stage(index, value))
                throw Error("Invalid field draft; no package was saved");
        };
        for (const auto &edit : o.edits)
            assign(edit, false);
        for (const auto &edit : o.edit_files)
            assign(edit, true);
        const bool changed = !o.edits.empty() || !o.edit_files.empty();
        if (changed && o.output.empty() && !o.overwrite)
            throw Error("Edits require --out DIRECTORY or --overwrite");
        // Printed before the save, a failed one would leave half a line in front of its error.
        const auto changes = document.change_count();
        std::ostringstream saved;
        if (changed)
        {
            const auto output = o.next_patch  ? save_edited_package(document.edited(), {PackageSave::next_patch, path_utf8(o.output)}).file
                                : o.overwrite ? document.overwrite_original()
                                              : document.save_copy(path_utf8(o.output));
            saved << (o.overwrite ? ",\"backup\":" : ",\"output\":") << json_string(path_text(output));
        }
        std::cout << "{\"passed\":true,\"changes\":" << changes << saved.str();
        std::cout << ",\"fields\":[";
        bool comma = false;
        for (std::size_t i = 0; i < document.fields().size(); ++i)
        {
            const auto &field = document.fields()[i];
            if (!o.guids.empty() && !o.guids.contains(field.asset_guid))
                continue;
            if (comma)
                std::cout << ',';
            comma = true;
            std::cout << "{\"index\":" << i << ",\"guid\":" << json_string("0x" + hex64(field.asset_guid))
                      << ",\"name\":" << json_string(field.name) << ",\"value\":" << json_string(field.text)
                      << ",\"growable\":" << (field.growable ? "true" : "false") << '}';
        }
        std::cout << "]}\n";
        return 0;
    }

    if (o.command == "texture")
    {
        // texture recolor-kernels: requests of recolor_native.py on standard input until it ends.
        if (o.inputs.size() == 1 && o.inputs[0] == "recolor-kernels")
            return rsr::recolor::serve();
        // texture decode-bc bc1|bc2|bc3 WIDTH HEIGHT BLOCKS.bin --out NEW_FILE.rgba [--threads N]
        // Raw BC blocks of one surface to tightly packed RGBA8 (same bytes as port_vtf_atlas.decode_frame).
        if (!o.inputs.empty() && o.inputs[0] == "decode-bc")
        {
            if (o.inputs.size() != 5 || o.output.empty())
                throw Error("texture decode-bc requires bc1|bc2|bc3 WIDTH HEIGHT BLOCKS.bin and --out NEW_FILE.rgba");
            const auto kind = lower(o.inputs[1]);
            if (kind != "bc1" && kind != "bc2" && kind != "bc3")
                throw Error("texture decode-bc format must be bc1, bc2 or bc3");
            const auto format = kind == "bc1" ? rsr::bc::Format::BC1
                                : kind == "bc2" ? rsr::bc::Format::BC2
                                                : rsr::bc::Format::BC3;
            const auto dimension = [](const std::string &text) {
                std::uint32_t value = 0;
                const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
                if (error != std::errc{} || end != text.data() + text.size() || !value)
                    throw Error("texture decode-bc dimensions must be positive 32-bit integers");
                return value;
            };
            const auto width = dimension(o.inputs[2]), height = dimension(o.inputs[3]);
            const auto blocks = read_file(path_utf8(o.inputs[4]));
            if (blocks.size() != rsr::bc::encoded_size(format, width, height))
                throw Error("texture decode-bc payload size differs from its format and dimensions");
            const auto pixels = rsr::bc::decode_rgba8(blocks, width, height, format, o.threads);
            auto target = path_utf8(o.output);
            if (fs::exists(target))
                throw Error("Texture destination exists");
            if (!target.parent_path().empty())
                fs::create_directories(target.parent_path());
            std::ofstream stream(target, std::ios::binary);
            if (!stream || !stream.write(reinterpret_cast<const char *>(pixels.data()),
                                         static_cast<std::streamsize>(pixels.size())))
                throw Error("RGBA output failed");
            std::cout << "{\"passed\":true,\"bytes\":" << pixels.size() << "}\n";
            return 0;
        }
        if (o.inputs.size() != 1 || o.output.empty())
            throw Error("texture requires one VTF input and --out NEW_FILE.dds");
        const auto bytes = read_file(path_utf8(o.inputs[0]));
        auto result = export_vtf_dds(bytes, path_text(path_utf8(o.output).filename()));
        if (result.files.size() != 1)
            throw Error("Texture exporter did not produce one DDS");
        const auto &file = result.files.front();
        auto target = path_utf8(o.output);
        if (fs::exists(target))
            throw Error("Texture destination exists");
        if (!target.parent_path().empty())
            fs::create_directories(target.parent_path());
        std::ofstream stream(target, std::ios::binary);
        if (!stream || !stream.write(reinterpret_cast<const char *>(file.bytes.data()),
                                     static_cast<std::streamsize>(file.bytes.size())))
            throw Error("DDS output failed");
        std::cout << "{\"passed\":true,\"bytes\":" << file.bytes.size()
                  << ",\"sha256\":" << json_string(sha256_hex(file.bytes)) << "}\n";
        return 0;
    }
    if (o.command == "list" && o.list_format == "guids")
        return list_guids(o);
    std::vector<Package> packages;
    // What reads packages for their own sake goes on without one that cannot be read, and names it at the end. An export
    // or a plan needs all of them: a missing package would only show as missing dependencies.
    InputFailures unread(o.inputs);
    struct ReleaseTogether
    { // Unpacked packages are large; freeing them 1 after the other holds the process up when it is done.
        std::vector<Package> &packages;
        ~ReleaseTogether()
        {
            parallel_for_budgeted(packages.size(), {}, 0, [&](std::size_t i) { packages[i] = Package{}; });
        }
    } release{packages};
    std::optional<CompanionReadScope> companion_reads;
    if (o.command == "export" || o.command == "plan" || o.command == "validate")
        companion_reads.emplace();
    packages = open_packages(o, unread);
    load_trace("packages checked together");
    std::vector<Ref> roots;
    std::optional<std::size_t> primary;
    if (!o.primary_package.empty())
    {
        const auto requested = path_utf8(o.primary_package);
        for (std::size_t i = 0; i < packages.size(); ++i)
            if (std::error_code same_error; fs::equivalent(requested, path_utf8(o.inputs.at(i)), same_error))
            {
                if (primary)
                    throw Error("Multiple inputs refer to the same primary package");
                primary = i;
            }
        if (!primary)
            throw Error("Primary package must be one of the explicit inputs");
    }
    roots = selected_assets(o, packages, primary);
    if (!o.dep_file.empty())
        write_inventory_output(o, path_utf8(o.dep_file), dependency_adjacency(packages, roots));
    if (o.command == "efct-probe")
    {
        if (o.output.empty())
            throw Error("efct-probe requires --out NEW_JSONL_FILE");
        std::size_t index = o.effect_package.value_or(packages.size() - 1);
        if (index >= packages.size())
            throw Error("Effect package index is outside the input list");
        auto receipt = run_efct_pipeline_probe(packages, index, path_utf8(o.output), o.probe_options);
        std::cout << "{\"schema\":\"resource-efct-probe-receipt-v1\",\"total\":" << receipt.total
                  << ",\"selected\":" << receipt.selected << ",\"parsed\":" << receipt.parsed
                  << ",\"simulation\":" << receipt.simulation << ",\"materials\":" << receipt.materials
                  << ",\"sampled\":" << receipt.sampled << ",\"rendered\":" << receipt.rendered
                  << ",\"pixelsVisible\":" << receipt.pixels_visible << ",\"device\":" << json_string(receipt.device)
                  << "}\n";
        return 0;
    }
    if (o.command == "efct-export")
    {
        if (o.output.empty())
            throw Error("efct-export requires --out NEW_JSON_FILE");
        if (fs::exists(path_utf8(o.output)))
            throw Error("EFCT interchange destination already exists");
        std::vector<std::pair<std::size_t, std::size_t>> selected;
        for (const auto ref : roots)
            selected.push_back({ref.package, ref.asset});
        const auto text = efct_interchange_json(packages, selected);
        text_file(path_utf8(o.output), text);
        std::cout << "{\"schema\":\"resource-efct-export-receipt-v1\",\"output\":" << json_string(o.output) << "}\n";
        return 0;
    }
    if (o.command == "efct-report")
    {
        if (!o.report.empty() && fs::exists(path_utf8(o.report)))
            throw Error("EFCT report destination already exists");
        std::vector<std::pair<std::size_t, std::size_t>> selected;
        selected.reserve(roots.size());
        for (const auto ref : roots)
            selected.push_back({ref.package, ref.asset});
        const auto report = efct_coverage_report(packages, selected, o.threads, o.sample_time, o.seed);
        if (!o.report.empty())
            text_file(path_utf8(o.report), report.json);
        std::cout << report.json << '\n';
        return report.passed ? 0 : 2;
    }
    if (o.command == "material-report")
    {
        std::ostringstream combined;
        combined << "{\"schema\":\"resource-material-report-v1\",\"materials\":[";
        bool comma = false;
        for (const auto &package : packages)
        {
            const auto text = material_report(package);
            const auto begin = text.find('['), end = text.rfind(']');
            if (begin == std::string::npos || end == std::string::npos || end < begin)
                throw Error("Invalid material report serialization");
            if (end > begin + 1)
            {
                if (comma)
                    combined << ',';
                comma = true;
                combined << text.substr(begin + 1, end - begin - 1);
            }
        }
        combined << "]}";
        if (!o.report.empty())
            text_file(path_utf8(o.report), combined.str());
        std::cout << combined.str() << '\n';
        return 0;
    }
    if (o.command == "validate")
    {
        std::size_t assets = 0, native = 0;
        for (const auto &package : packages)
            for (const auto &asset : package.assets)
            {
                if (asset.part)
                    continue;
                ++assets;
                if (asset.native_export)
                    ++native;
            }
        std::atomic_size_t crc_checked{0}, ranges_checked{0};
        std::mutex validation_mutex;
        std::vector<std::string> failures;
        if (o.payloads)
        {
            const NativeResourceLease resources(NativeResourceRequest{o.threads, 0});
            parallel_for_budgeted(
                roots.size(), {}, UINT64_MAX,
                [&](std::size_t i) {
                    const NativeResourceLease::Member member(resources);
                    auto ref = roots[i];
                    const auto &package = packages[ref.package];
                    const auto &asset = package.assets[ref.asset];
                    if (!asset.native_export)
                        return;
                    try
                    {
                        if (package.format == "rpak")
                        {
                            (void)export_contextual_rpak(packages, package, asset, false);
                            ++ranges_checked;
                        }
                        else if (package.format == "audio")
                        {
                            (void)export_audio_asset(package, asset);
                            ++ranges_checked;
                        }
                        else
                        {
                            (void)export_vpk(package, asset, false);
                            ++crc_checked;
                        }
                    }
                    catch (const std::exception &e)
                    {
                        std::scoped_lock lock(validation_mutex);
                        failures.push_back(e.what());
                    }
                },
                o.threads);
        }
        for (const auto &[input, cause] : unread.all())
            failures.push_back(input + ": " + cause);
        std::sort(failures.begin(), failures.end());
        std::cout << "{\"schema\":\"resource-explorer-validation-v1\",\"passed\":"
                  << (failures.empty() ? "true" : "false") << ",\"scope\":"
                  << json_string(o.payloads ? "structure-and-supported-native-byte-routes" : "package-structure")
                  << ",\"fullAssetValidation\":false,\"assetPayloadsChecked\":" << crc_checked + ranges_checked
                  << ",\"vpkCRCChecked\":" << crc_checked << ",\"rpakByteRangesChecked\":" << ranges_checked
                  << ",\"packages\":" << packages.size() - unread.all().size() << ",\"assets\":" << assets
                  << ",\"nativeExportEligible\":" << native << ",\"unsupportedAssets\":" << assets - native
                  << ",\"errors\":[";
        bool separator = false;
        for (const auto &failure : failures)
        {
            if (separator)
                std::cout << ',';
            separator = true;
            std::cout << json_string(failure);
        }
        std::cout
            << "],\"note\":\"Unsupported byte routes are not checked; typed asset semantic validation is not "
                "implemented.\"}\n";
        return failures.empty() ? 0 : 2;
    }
    if (o.command == "list" || o.command == "inspect")
    {
        auto text = selected_inventory_text(packages, roots, o, tables_only(packages) + unread.json());
        if (!o.list_file.empty())
            write_inventory_output(o, path_utf8(o.list_file), text);
        std::cout << text << '\n';
        load_trace("listing written");
        return unread.report();
    }
    if (!o.all && o.guids.empty() && o.names.empty() && o.exact_names.empty() && o.types.empty())
        throw Error("Export/plan requires explicit selection or --all");
    if (roots.empty())
        throw Error("No assets matched the selection");
    for (auto id : o.guids)
        if (std::none_of(roots.begin(), roots.end(),
                         [&](auto ref) { return packages[ref.package].assets[ref.asset].guid == id; }))
            throw Error("Requested GUID not found in selection: 0x" + hex64(id));
    if (!o.dependencies && std::any_of(roots.begin(), roots.end(), [&](auto ref) {
            const auto &asset = packages[ref.package].assets[ref.asset];
            const auto format = selected_model_format(o, asset);
            return asset.type == "arig" && (format == "qc" || format == "qci");
        }))
    {
        o.rig_sequences = true;
        if (o.model_format == "native" && !o.type_formats.contains("aseq"))
            o.type_formats["aseq"] = "SMD";
    }
    const auto explicit_package_count = packages.size();
    if (roots.size() > o.dependency_asset_limit)
        throw Error("Export asset-count limit exceeded before dependency expansion");
    auto export_lap = [&, last = started](const char *stage) mutable {
        auto now = std::chrono::steady_clock::now();
        if (o.command == "export")
            std::cerr << stage << " " << std::chrono::duration<double>(now - last).count() << " s\n";
        last = now;
    };
    export_lap("Load and select");
    auto auto_dependencies = [&] {
        try
        {
            return resolve_export_dependencies(packages, roots, o);
        }
        catch (...)
        {
            export_lap("Dependency discovery failed after");
            throw;
        }
    }();
    export_lap("Dependency discovery");
    if (o.dependencies || o.rig_sequences || o.material_textures)
        (void)export_dependency_frontier(packages, roots, o);
    std::vector<Ref> selected = roots;
    std::set<Ref> visited(roots.begin(), roots.end());
    std::set<std::string> missing;
    std::map<std::uint64_t, std::vector<Ref>> by_guid;
    std::map<std::string, std::vector<Ref>> by_name;
    if (o.dependencies || o.material_textures || o.rig_sequences)
        for (std::size_t p = 0; p < packages.size(); ++p)
            for (std::size_t a = 0; a < packages[p].assets.size(); ++a)
            {
                // Explicit inputs keep every provider; discovered packages only fill keys nothing provides yet.
                const auto &asset = packages[p].assets[a];
                if (packages[p].format == "rpak" && asset.guid && !asset.part)
                    if (auto [slot, inserted] = by_guid.try_emplace(asset.guid);
                        inserted || p < explicit_package_count)
                        slot->second.push_back({p, a});
                if (!asset.name.empty())
                    if (auto [slot, inserted] = by_name.try_emplace(dependency_name_key(asset.name));
                        inserted || p < explicit_package_count)
                        slot->second.push_back({p, a});
            }
    if (o.dependencies)
        for (std::size_t i = 0; i < selected.size(); ++i)
        {
            const auto &a = packages[selected[i].package].assets[selected[i].asset];
            auto add = [&](const auto &lookup, const auto &key, const std::string &label) {
                auto found = lookup.find(key);
                if (found == lookup.end())
                {
                    missing.insert(label);
                    return;
                }
                for (auto ref : found->second)
                    if (visited.insert(ref).second)
                    {
                        if (selected.size() >= o.dependency_asset_limit)
                            throw Error(
                                "Dependency asset-count limit exceeded; use a narrower export scope or increase "
                                "--dependency-asset-limit");
                        selected.push_back(ref);
                    }
            };
            for (auto id : a.dependencies)
                if (id)
                    add(by_guid, id, "0x" + hex64(id));
            for (const auto &name : a.dependency_names)
                add(by_name, dependency_name_key(name), name);
        }
    if (o.material_textures || o.rig_sequences)
        for (std::size_t i = 0; i < selected.size(); ++i)
        {
            auto ref = selected[i];
            const auto &p = packages[ref.package];
            const auto &asset = p.assets[ref.asset];
            auto add = [&](std::uint64_t id, bool textures) {
                auto found = by_guid.find(id);
                if (found == by_guid.end())
                {
                    missing.insert("0x" + hex64(id));
                    return;
                }
                for (auto candidate : found->second)
                {
                    const auto &target = packages[candidate.package].assets[candidate.asset];
                    if ((textures ? target.type == "txtr" : target.type == "aseq" || target.type == "asqd") &&
                        visited.insert(candidate).second)
                    {
                        if (selected.size() >= o.dependency_asset_limit)
                            throw Error("Dependency asset-count limit exceeded");
                        selected.push_back(candidate);
                    }
                }
            };
            // Only references that resolve to a provider of the wanted kind are followed (once per reference).
            auto provides = [&](std::uint64_t id, bool textures) {
                auto found = by_guid.find(id);
                return found != by_guid.end() &&
                       std::any_of(found->second.begin(), found->second.end(), [&](const Ref &candidate) {
                           const auto &type = packages[candidate.package].assets[candidate.asset].type;
                           return textures ? type == "txtr" : type == "aseq" || type == "asqd";
                       });
            };
            if (o.material_textures && asset.type == "matl")
                for (auto id : asset.dependencies)
                    if (provides(id, true))
                        add(id, true);
            if (o.rig_sequences && p.format == "rpak" && (asset.type == "arig" || asset.type == "mdl_"))
                for (auto id : model_animation_guids(packages, p, asset))
                    add(id, false);
            if (o.rig_sequences && (asset.type == "aseq" || asset.type == "asqd"))
                for (auto id : asset.dependencies)
                    if (provides(id, false))
                        add(id, false);
        }
    std::map<Ref, SequenceDataExport> sequence_contexts;
    { // Sequence-data contexts are independent reads; inspect them in parallel and insert in selection order.
        std::vector<Ref> sequence_data;
        for (auto ref : selected)
        {
            const auto &p = packages[ref.package];
            if (!o.raw && p.format == "rpak" && p.assets[ref.asset].type == "asqd")
                sequence_data.push_back(ref);
        }
        std::vector<std::optional<SequenceDataExport>> inspected(sequence_data.size());
        parallel_for_budgeted(
            sequence_data.size(), {}, 0,
            [&](std::size_t i) {
                const auto &p = packages[sequence_data[i].package];
                inspected[i] = inspect_sequence_data(packages, p, p.assets[sequence_data[i].asset]);
            },
            o.threads);
        for (std::size_t i = 0; i < sequence_data.size(); ++i)
            sequence_contexts.emplace(sequence_data[i], std::move(*inspected[i]));
    }
    std::ostringstream plan;
    bool comma = false;
    plan << "{\"schema\":\"resource-explorer-plan-v1\",\"roots\":" << roots.size()
         << ",\"selected\":" << selected.size() << ",\"raw\":" << (o.raw ? "true" : "false") << ",\"blocked\":[";
    std::size_t blocked = 0;
    const auto no_exporter = [&](const Ref &ref) {
        const auto &p = packages[ref.package];
        const auto &a = p.assets[ref.asset];
        return !o.raw && !a.native_export && !sequence_contexts.contains(ref) &&
               !(selected_model_format(o, a) != "native" && interchange_asset(p, a));
    };
    for (auto ref : selected)
    {
        const auto &p = packages[ref.package];
        const auto &a = p.assets[ref.asset];
        if (no_exporter(ref))
        {
            if (comma)
                plan << ',';
            comma = true;
            ++blocked;
            plan << asset_json(p, a);
        }
    }
    plan << "],\"missingDependencies\":[";
    comma = false;
    for (const auto &name : missing)
    {
        if (comma)
            plan << ',';
        comma = true;
        plan << json_string(name);
    }
    const auto export_scope = o.rig_sequences       ? "rig-animations"
                              : o.dependencies      ? "all-references"
                              : o.material_textures ? "material-textures"
                                                    : "selected";
    std::ostringstream export_limits;
    export_limits << "{\"assets\":" << o.dependency_asset_limit << ",\"edges\":" << o.dependency_edge_limit
                  << ",\"addedPackages\":" << o.dependency_package_limit << ",\"outputBytes\":" << o.export_byte_limit
                  << '}';
    plan << "],\"automaticDependencies\":" << auto_dependencies.json()
         << ",\"exportScope\":" << json_string(export_scope) << ",\"limits\":" << export_limits.str()
         << ",\"ready\":" << (!blocked && missing.empty() ? "true" : "false") << '}';
    if (o.command == "plan")
    {
        std::cout << plan.str() << '\n';
        return blocked || !missing.empty() ? 2 : 0;
    }
    // What has no exporter or is missing is named in the result; the other assets are exported.
    const bool incomplete = blocked || !missing.empty();
    if (blocked == selected.size())
    {
        std::cout << plan.str() << '\n';
        std::ostringstream reason;
        reason << "Export blocked: " << blocked << " unsupported asset routes, " << missing.size()
               << " missing dependencies.";
        std::size_t shown = 0;
        for (auto ref : selected)
        {
            const auto &asset = packages[ref.package].assets[ref.asset];
            if (no_exporter(ref))
            {
                if (shown++ < 6)
                    reason << "\n" << asset.name << ": " << asset.blocker;
            }
        }
        if (shown > 6)
            reason << "\n... and " << shown - 6 << " more blocked routes.";
        shown = 0;
        for (const auto &name : missing)
            if (shown++ < 6)
                reason << "\nMissing: " << name;
        if (missing.size() > 6)
            reason << "\n... and " << missing.size() - 6 << " more missing dependencies.";
        if (o.dependencies)
            reason
                << "\nTo export only the selected assets, turn off Include referenced assets. To export the full "
                    "dependency closure, load the missing source packages.";
        for (const auto &warning : auto_dependencies.errors)
            reason << "\nDiscovery: " << warning;
        throw Error(reason.str());
    }
    if (o.output.empty())
        throw Error("Export requires --out NEW_DIRECTORY");
    const auto destination = fs::absolute(path_utf8(o.output)).lexically_normal();
    if (fs::exists(destination) && !fs::is_directory(destination))
        throw Error("Export destination is a file");
    std::set<std::string> metadata_paths;
    for (const auto &item : {o.report, o.list_file})
        if (!item.empty())
        {
            const auto target = fs::absolute(path_utf8(item)).lexically_normal();
            const auto target_key = lower(path_text(target));
            const auto output_key = lower(path_text(destination));
            if (target_key == output_key || target_key.starts_with(output_key + '/'))
                throw Error(
                    "External report/list destinations must be outside the export directory; use its built-in "
                    "resource-export.json manifest");
            if (!metadata_paths.insert(target_key).second)
                throw Error("Report/list destinations must be distinct");
            if (fs::exists(target))
            {
                if (o.legacy_cli && item == o.list_file)
                    continue;
                if (fs::is_directory(target))
                    throw Error("Report/list destination is a directory");
            }
            // Establish writability before decoding assets or publishing the export.
            if (!target.parent_path().empty())
                fs::create_directories(target.parent_path());
            auto trial = target;
            trial += ".rsr-write-check-" + std::to_string(GetCurrentProcessId());
            text_file(trial, "");
            fs::remove(trial);
        }
    InterchangeRigs interchange_rigs;
    std::set<std::uint64_t> selected_rigs;
    for (auto ref : roots)
    {
        const auto &asset = packages[ref.package].assets[ref.asset];
        if (asset.type == "arig")
            selected_rigs.insert(asset.guid);
    }
    {
        std::set<std::uint64_t> wanted;
        for (auto ref : selected)
        {
            const auto &a = packages[ref.package].assets[ref.asset];
            if (a.type == "aseq" && selected_model_format(o, a) != "native")
                wanted.insert(a.guid);
        }
        if (!wanted.empty())
        {
            // Find the owning rigs first (cheap header reads), then decode their skeletons in parallel.
            struct Needed
            {
                std::size_t package;
                const Asset *asset;
                std::vector<std::uint64_t> owned;
            };
            std::vector<Needed> needed;
            std::set<std::uint64_t> queued;
            for (std::size_t pi = 0; pi < packages.size(); ++pi)
            {
                const auto &package = packages[pi];
                for (const auto &asset : package.assets)
                {
                    if (asset.type != "arig" || asset.version < 4 || asset.version > 7 ||
                        (!selected_rigs.empty() && !selected_rigs.contains(asset.guid)))
                        continue;
                    std::vector<std::uint64_t> owned;
                    try
                    {
                        for (auto id : model_animation_guids(packages, package, asset))
                            if (wanted.contains(id))
                                owned.push_back(id);
                    }
                    catch (const std::exception &)
                    {
                        continue;
                    }
                    if (owned.empty() || !queued.insert(asset.guid).second)
                        continue;
                    needed.push_back({pi, &asset, std::move(owned)});
                }
            }
            std::vector<std::shared_ptr<const ModelPreview>> rigs(needed.size());
            parallel_for_budgeted(
                needed.size(), {}, 0,
                [&](std::size_t i) {
                    try
                    {
                        rigs[i] = std::make_shared<ModelPreview>(
                            preview_rig(packages[needed[i].package], *needed[i].asset));
                    }
                    catch (const std::exception &)
                    {
                    }
                },
                o.threads); // honor --threads and the inherited CPU budget like every other export stage
            for (std::size_t i = 0; i < needed.size(); ++i)
            {
                if (!rigs[i])
                    continue;
                for (auto id : needed[i].owned)
                    interchange_rigs[id].push_back(
                        {needed[i].asset->name, needed[i].package, needed[i].asset->guid, rigs[i]});
            }
        }
    }
    std::vector<std::uint8_t> skipped(selected.size(), 0);
    std::vector<std::string> skip_reasons(selected.size());
    std::vector<ExportDedupInput> dedup_inputs;
    std::vector<std::size_t> exportable; // the place in selected of each input
    dedup_inputs.reserve(selected.size());
    for (std::size_t i = 0; i < selected.size(); ++i)
    {
        const auto ref = selected[i];
        const auto &asset = packages[ref.package].assets[ref.asset];
        if (no_exporter(ref))
        {
            skipped[i] = 1;
            skip_reasons[i] = std::string(export_failed_prefix) + asset.blocker;
            continue;
        }
        exportable.push_back(i);
        TextureExportOptions texture;
        const bool requested = selected_texture_options(o, asset, texture);
        auto number = [](const std::optional<unsigned> &value) {
            return value ? std::to_string(*value) : "all";
        };
        std::string identity = "raw=" + std::to_string(o.raw) + ";dds=" + std::to_string(o.dds) +
                               ";model=" + selected_model_format(o, asset) + ";lod=" + std::to_string(o.model_lod) +
                               ";skin=" + std::to_string(o.model_skin) + ";texture=" + std::to_string(requested) + ":" +
                               std::to_string(int(texture.format)) + ":" + std::to_string(int(texture.alpha)) + ":" +
                               std::to_string(texture.all_mips) + ":" + std::to_string(texture.include_metadata) + ":" +
                               number(texture.mip) + ":" + number(texture.layer) + ":" + number(texture.face) + ":" +
                               number(texture.slice);
        dedup_inputs.push_back({ref.package, ref.asset, std::move(identity)});
    }
    auto dedup = plan_export_dedup(packages, dedup_inputs);
    for (auto &group : dedup.groups)
    {
        group.canonical_input = exportable[group.canonical_input];
        for (auto &input : group.input_indices)
            input = exportable[input];
    }
    for (auto &conflict : dedup.conflicts)
    {
        conflict.first_input = exportable[conflict.first_input];
        conflict.second_input = exportable[conflict.second_input];
        skipped[conflict.second_input] = 1;
        skip_reasons[conflict.second_input] =
            std::string(export_failed_prefix) + "The one in " +
            path_text(packages[selected[conflict.first_input].package].path.filename()) + " was exported, not the one in " +
            path_text(packages[selected[conflict.second_input].package].path.filename()) + ": " + conflict.reason;
    }
    std::vector<std::size_t> producer_inputs;
    for (const auto &group : dedup.groups)
        producer_inputs.push_back(group.canonical_input);
    export_lap("Plan and deduplicate");
    StagedExport staging(destination);
    std::map<std::pair<std::string, std::string>, std::set<std::uint64_t>> named; // GUIDs by type and name
    for (const auto i : producer_inputs)
        if (const auto &p = packages[selected[i].package]; p.format == "rpak")
            if (const auto &a = p.assets[selected[i].asset]; !a.name.empty())
                named[{a.type, lower(a.name)}].insert(a.guid);
    std::vector<std::string> folders(selected.size()); // of assets whose files would have the names of another one's
    {
        std::vector<std::size_t> of;
        std::vector<std::pair<std::string, std::uint64_t>> by_last_part;
        for (const auto i : producer_inputs)
        {
            const auto &p = packages[selected[i].package];
            const auto &a = p.assets[selected[i].asset];
            if (!a.name.empty() && !sequence_contexts.contains(selected[i]) && selected_model_format(o, a) != "native" && interchange_asset(p, a))
                of.push_back(i), by_last_part.push_back({a.name, a.guid});
        }
        const auto found = folders_of_shared_names(by_last_part);
        for (std::size_t at = 0; at < of.size(); ++at)
            folders[of[at]] = found[at];
    }
    std::atomic_size_t completed{0};
    std::vector<std::vector<std::string>> generated_files(selected.size());
    std::atomic_uint64_t staged_bytes{0};
    std::atomic_bool failed{false};
    std::mutex error_mutex;
    std::string error;
    const NativeResourceLease resources(NativeResourceRequest{o.threads, 0});
    // Each thread of the pool keeps its texture decoder for the next textures.
    parallel_for_budgeted(
        producer_inputs.size(), {}, UINT64_MAX,
        [&](std::size_t producer) {
            if (failed)
                return;
            const NativeResourceLease::Member member(resources);
            const auto i = producer_inputs[producer];
            // Progress counts every finished producer (staged, skipped or failed) so the final line always prints.
            struct ProgressOnExit
            {
                std::atomic_size_t &completed;
                std::mutex &mutex;
                std::size_t total;
                ~ProgressOnExit()
                {
                    const auto done = ++completed;
                    if (done % 32 == 0 || done == total)
                    {
                        std::lock_guard lock(mutex);
                        std::cerr << "Processed " << done << "/" << total << " assets\n";
                    }
                }
            } progress_on_exit{completed, error_mutex, producer_inputs.size()};
            try
            {
                auto ref = selected[i];
                const auto &p = packages[ref.package];
                const auto &a = p.assets[ref.asset];
                TextureExportOptions texture_options;
                const auto model_format = selected_model_format(o, a);
                ExportResult result;
                if (auto context = sequence_contexts.find(ref); context != sequence_contexts.end())
                {
                    if (context->second.skipped_unbound)
                    {
                        skipped[i] = 1;
                        skip_reasons[i] = context->second.reason;
                        return;
                    }
                    result = export_sequence_data(packages, p, a).output;
                }
                else
                    result = ((p.format == "rpak" && a.type == "txtr") ||
                              (is_vpk_package(p) && (lower(a.type) == "vtf" || lower(a.type) == "dds"))) &&
                                     selected_texture_options(o, a, texture_options)
                                 ? export_texture_asset_options(p, a, texture_options)
                             : model_format != "native" && interchange_asset(p, a)
                                 ? interchange_export(packages, interchange_rigs, p, a, model_format,
                                                      BlenderTransferOptions{false, o.model_lod, o.model_skin})
                             : p.format == "rpak"  ? export_contextual_rpak(packages, p, a, o.raw)
                             : p.format == "audio" ? export_audio_asset(p, a, o.raw)
                                                   : export_vpk(p, a, o.raw);
                if (result.files.empty())
                    throw Error("Exporter produced no files");
                if (o.dds && !o.raw)
                    for (auto &file : result.files)
                        if (lower(path_text(path_utf8(file.path).extension())) == ".vtf")
                        {
                            auto converted = export_vtf_dds(
                                file.bytes, path_text(path_utf8(file.path).replace_extension(".dds")));
                            if (converted.files.size() != 1)
                                throw Error("DDS conversion did not produce one file");
                            result.warnings.insert(result.warnings.end(), converted.warnings.begin(),
                                                   converted.warnings.end());
                            file = std::move(converted.files.front());
                        }
                if (const auto same = named.find({a.type, lower(a.name)});
                    same != named.end() && same->second.size() > 1 && string_to_guid(a.name) != a.guid)
                    name_files_by_guid(result, a.name, a.guid);
                if (!folders[i].empty())
                    for (auto &file : result.files)
                        file.path = folders[i] + '/' + file.path;
                for (const auto &file : result.files)
                    generated_files[i].push_back(path_text(checked_relative(file.path)));
                std::uint64_t produced = 0;
                for (const auto &file : result.files)
                {
                    if (file.bytes.size() > o.export_byte_limit - produced)
                        throw ExportLimitError("Export size limit exceeded; no files were published");
                    produced += file.bytes.size();
                }
                const auto previous = staged_bytes.fetch_add(produced);
                if (previous > o.export_byte_limit || produced > o.export_byte_limit - previous)
                    throw ExportLimitError("Export size limit exceeded; staged files will be removed");
                staging.accept(std::move(result));
            }
            catch (const ExportLimitError &e)
            {
                std::scoped_lock lock(error_mutex);
                if (!failed.exchange(true))
                {
                    const auto ref = selected[i];
                    error = packages[ref.package].assets[ref.asset].name + ": " + e.what();
                }
                return;
            }
            catch (const std::exception &e)
            {
                generated_files[i].clear();
                skipped[i] = 1;
                skip_reasons[i] = std::string(export_failed_prefix) + e.what();
            }
        },
        o.threads);
    if (failed)
        throw Error(error);
    const auto export_failure = [&](std::size_t i) -> std::optional<std::string_view> {
        if (!std::string_view(skip_reasons[i]).starts_with(export_failed_prefix))
            return std::nullopt;
        return std::string_view(skip_reasons[i]).substr(export_failed_prefix.size());
    };
    {
        std::size_t failures = 0, exported = 0;
        std::string first;
        for (std::size_t i = 0; i < selected.size(); ++i)
        {
            if (const auto reason = export_failure(i))
            {
                if (!failures++)
                {
                    const auto ref = selected[i];
                    first = packages[ref.package].assets[ref.asset].name + ": " + std::string(*reason);
                }
            }
            else if (!skipped[i])
                ++exported;
        }
        if (failures && !exported)
            throw Error(failures == 1 ? first
                                      : std::to_string(failures) + " assets failed to export; first: " + first);
    }
    for (const auto &group : dedup.groups)
        for (auto alias : group.input_indices)
            if (alias != group.canonical_input)
            {
                generated_files[alias] = generated_files[group.canonical_input];
                skipped[alias] = skipped[group.canonical_input];
                skip_reasons[alias] = skip_reasons[group.canonical_input];
            }
    verify_export_dedup_sources(dedup);
    if (staged_bytes.load() > o.export_byte_limit)
        throw Error("Export size limit exceeded before publication");
    export_lap("Produce and stage");
    const auto files = staging.files();
    std::map<std::string, std::string> published_paths;
    for (const auto &file : files)
        published_paths.emplace(lower(file.path), file.path);
    std::ostringstream report;
    report << "{\"schema\":\"resource-explorer-export-v1\",\"passed\":true,\"mode\":"
           << json_string(o.raw ? "raw-forensic" : "native") << ",\"assets\":[";
    comma = false;
    for (std::size_t i = 0; i < selected.size(); ++i)
    {
        auto ref = selected[i];
        if (comma)
            report << ',';
        comma = true;
        auto asset = asset_json(packages[ref.package], packages[ref.package].assets[ref.asset]);
        asset.pop_back();
        report << asset << ",\"skipped\":" << (skipped[i] ? "true" : "false")
               << ",\"skipReason\":" << json_string(skip_reasons[i]) << ",\"generated_files\":[";
        bool file_comma = false;
        for (const auto &file : generated_files[i])
        {
            const auto found = published_paths.find(lower(file));
            if (found == published_paths.end())
                throw Error("Export file ownership is not in the published transaction");
            if (file_comma)
                report << ',';
            file_comma = true;
            report << json_string(found->second);
        }
        report << "]}";
    }
    report << "],\"files\":[";
    comma = false;
    for (const auto &file : files)
    {
        if (comma)
            report << ',';
        comma = true;
        report << "{\"path\":" << json_string(file.path) << ",\"bytes\":" << file.bytes
               << ",\"sha256\":" << json_string(file.sha256) << '}';
    }
    report << "],\"warnings\":[";
    comma = false;
    std::set<std::string> warnings;
    for (const auto &package : packages)
        warnings.insert(package.warnings.begin(), package.warnings.end());
    const auto staged_warnings = staging.warnings();
    warnings.insert(staged_warnings.begin(), staged_warnings.end());
    for (std::size_t i = 0; i < selected.size(); ++i)
        if (const auto reason = export_failure(i))
        {
            const auto ref = selected[i];
            warnings.insert("Skipped " + packages[ref.package].assets[ref.asset].name + ": " + std::string(*reason));
        }
    for (const auto &name : missing)
        warnings.insert("Missing: " + name + ". No open package has it.");
    for (const auto &warning : warnings)
    {
        if (comma)
            report << ',';
        comma = true;
        report << json_string(warning);
    }
    const auto skipped_count = std::size_t(std::count(skipped.begin(), skipped.end(), std::uint8_t(1)));
    report << "],\"automaticDependencies\":" << auto_dependencies.json()
           << ",\"exportScope\":" << json_string(export_scope) << ",\"limits\":" << export_limits.str()
           << ",\"rootCount\":" << roots.size() << ",\"exportedAssetCount\":" << selected.size() - skipped_count
           << ",\"skippedAssetCount\":" << skipped_count << ",\"missingDependencyCount\":" << missing.size()
           << ",\"complete\":" << (incomplete || !dedup.conflicts.empty() ? "false" : "true")
           << ",\"producerCount\":" << dedup.groups.size() << ",\"deduplicatedAssetCount\":" << dedup.aliases
           << ",\"dedupBytesHashed\":" << dedup.bytes_hashed << ",\"uniqueFileCount\":" << files.size()
           << ",\"elapsedSeconds\":"
           << std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count() << '}';
    staging.publish(report.str());
    export_lap("Manifest and publish");
    if (!o.report.empty())
    {
        fs::remove(path_utf8(o.report));
        text_file(path_utf8(o.report), report.str());
    }
    if (!o.list_file.empty() && !o.legacy_cli)
        fs::remove(path_utf8(o.list_file));
    if (!o.list_file.empty())
        write_inventory_output(o, path_utf8(o.list_file), selected_inventory_text(packages, roots, o));
    std::cout << report.str() << '\n';
    return incomplete || !dedup.conflicts.empty() ? 2 : 0;
}
}
namespace rsr
{
int run_cli_checked(const std::vector<std::string> &arguments)
{
    return ::run(::parse(arguments));
}
// Diagnostic: replays the GUI's package-load sequence and times each stage.
// load-profile LOCATOR_CACHE PACKAGE...
int load_profile(const std::vector<std::string> &args)
{
    using clock = std::chrono::steady_clock;
    auto t = clock::now();
    const auto begin = t;
    auto lap = [&](const char *stage) {
        auto n = clock::now();
        std::cout << stage << ": " << std::chrono::duration<double>(n - t).count() << " s\n" << std::flush;
        t = n;
    };
    if (args.size() < 3)
        throw Error("load-profile LOCATOR_CACHE PACKAGE...");
    std::vector<fs::path> paths;
    for (std::size_t i = 2; i < args.size(); ++i)
        paths.push_back(path_utf8(args[i]));
    paths = discover_vpk_material_packages(paths);
    lap("discover material packages");
    std::cout << "  inputs " << paths.size() << "\n";
    auto locator = std::make_shared<AssetLocator>(path_utf8(args[1]));
    try
    {
        locator->load();
    }
    catch (const std::exception &e)
    {
        std::cout << "  cache load failed: " << e.what() << "\n";
    }
    lap("load locator cache");
    std::vector<std::optional<Package>> opened(paths.size());
    parallel_for_budgeted(
        paths.size(), [&](std::size_t i) { return package_file_cost(paths[i]); }, parallel_package_budget,
        [&](std::size_t i) {
            const auto &p = paths[i];
            auto h = read_range(p, 0, 4);
            View v{h};
            if (v.u32(0) == 0x6b615052)
                opened[i] = open_rpak(p);
            else if (v.u32(0) == 0x55aa1234)
                opened[i] = open_vpk(p);
            else
                opened[i] = open_audio_package(p);
        });
    std::vector<Package> packages;
    for (auto &package : opened)
        packages.push_back(std::move(*package));
    lap("open packages");
    const auto before = packages.size();
    // Saved again below with every open package, so only that result is reported.
    (void)recover_model_material_packages(packages, *locator, {},
                                          fs::path(path_utf8(args[1])).replace_extension(".materials.cache"));
    lap("recover model material packages");
    std::cout << "  appended " << packages.size() - before << " package(s)\n";
    refresh_contextual_eligibility(packages);
    lap("contextual eligibility");
    locator->index(packages);
    lap("locator index");
    if (const auto unsaved = locator->persist(); !unsaved.empty())
        std::cout << "  locator cache not saved: " << unsaved << "\n";
    lap("locator save");
    auto missing = locator->missing_dependencies(packages);
    lap("missing dependencies");
    std::cout << "  missing " << missing.size()
              << "\ntotal: " << std::chrono::duration<double>(clock::now() - begin).count() << " s\n";
    return 0;
}
int run_cli(const std::vector<std::string> &arguments)
{
    try
    {
        if (!arguments.empty() && arguments.front() == "load-profile")
            return load_profile(arguments);
        return ::run(::parse(arguments));
    }
    catch (const std::exception &e)
    {
        std::cerr << "{\"passed\":false,\"error\":" << json_string(e.what()) << "}\n";
        return 2;
    }
}
}

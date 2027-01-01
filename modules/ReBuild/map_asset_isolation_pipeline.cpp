#include "formats/map_asset_isolation_pipeline.hpp"
#include "formats/file_stat_cache.hpp"
#include "foundation/map_naming.hpp"
#include "foundation/map_parallel.hpp"
#include "foundation/map_material_binding.hpp"
#include "formats/map_material_audit.hpp"
#include "formats/map_material_names.hpp"
#include "formats/map_material_roles.hpp"
#include "formats/map_scripts.hpp"
#include "formats/sequence_root_repair.hpp"
#include "formats/shader_vertex_alpha.hpp"
#include "modules/ReBuild/map_baked_cache.hpp"
#include "modules/ReBuild/map_entity_io_partition.hpp"
#include "modules/ReBuild/map_script_model_names.hpp"
#include "modules/ReBuild/map_terrain_blend.hpp"
#include "modules/ReBuild/map_skin_variants.hpp"
#include "modules/ReBuild/map_light_mask.hpp"
#include "modules/ReBuild/map_surface_colors.hpp"
#include "modules/ReBuild/map_surface_types.hpp"
#include <string_view>
#include <array>
#include <charconv>
#include <cmath>
#include "foundation/guid.hpp"
#include "foundation/package_time.hpp"
#include "foundation/rb_entity_schema_s3.hpp"
#include "formats/material.hpp"
#include "formats/model_metadata.hpp"
#include "formats/model_preview.hpp"
#include <algorithm>
#include <exception>
#include <map>
#include <optional>
#include <set>
#include <unordered_map>

namespace rsr::map
{
namespace
{
// A literal costs nothing while the check passes; a string is read only after the check has filled it.
void need(bool x, const char *s)
{
    if (!x)
        throw Error(std::string(s));
}
void need(bool x, const std::string &s)
{
    if (!x)
        throw Error(std::string(s));
}
std::string normalized(std::string s)
{
    std::replace(s.begin(), s.end(), '\\', '/');
    return lower(std::move(s));
}
std::string surface(std::string s)
{
    s = normalized(std::move(s));
    while (MapMaterialNames::strip_front(s, map_material_names().source_prefixes))
    {
    }
    return world_material_name(s);
}
}
bool isolation_tool_surface(const std::string &s)
{
    // One shared rule with the material audit: editor roles (format placeholders, embedded tool surfaces).
    return world_material_editor_only(s);
}
namespace
{
struct ProvidedAsset
{
    MapAssetRoot root;
    const Asset *asset{};
    std::string problem; // non-empty: no usable provider (asset stays null)
};
// Resolved through the shared per-package-set GUID index (package then asset order,
// the same order the former full rescan visited), so every entity/material lookup is
// O(1) instead of O(all loaded assets).
ProvidedAsset provider(std::span<const Package> packages, const LoadedGuidIndex &index, std::uint64_t guid,
                       std::string_view type)
{
    ProvidedAsset out;
    const auto refs = index.find(guid);
    for (const auto &[package, asset] : refs)
        if (packages[package].assets[asset].type != type)
        {
            out.problem = "its asset id " + hex64(guid) + " is a " + packages[package].assets[asset].type +
                          " asset in the loaded game packages, not " + std::string(type);
            return out;
        }
    // Copies of one GUID in several loaded packages are one asset: the shared canonical copy.
    const auto chosen = canonical_provider(packages, refs);
    if (chosen == SIZE_MAX)
    {
        out.problem = "it is not in the loaded game packages (asset id " + hex64(guid) + ")";
        return out;
    }
    out.root = {refs[chosen].first, guid};
    out.asset = &packages[refs[chosen].first].assets[refs[chosen].second];
    return out;
}
// Packed names a surface can have: the world family first, then every other shader family. Tool surfaces ship outside
// the world family, and only their surface type matters to a map.
std::vector<std::string> surface_type_candidates(const std::string &key)
{
    const auto &names = map_material_names();
    std::vector<std::string> out{names.packed_path(key, names.world_family)};
    for (const auto &family : material_shader_families())
        if (family.code != names.world_family)
            out.push_back(names.packed_path(key, family.code));
    return out;
}
// Every surface material name the document uses, as authored.
std::set<std::string> surface_names(const Document &source)
{
    std::set<std::string> out;
    for (const auto &e : source.entities)
    {
        if (e.property("classname") == "resource_water_volume")
            out.insert(e.property("water_material"));
        for (const auto &b : e.brushes)
            for (const auto &f : b.faces)
                out.insert(f.material);
    }
    for (const auto &t : source.terrains)
    {
        out.insert(t.materials.begin(), t.materials.end());
        out.insert(t.material_layers.begin(), t.material_layers.end());
    }
    out.erase(std::string{});
    return out;
}
}
MapDocumentAssetRoots document_asset_roots(const Document &source)
{
    // Same roots isolate_document_assets and plan_particle_precache resolve.
    std::set<std::uint64_t> guids;
    std::set<std::string> effects, seen;
    std::vector<std::vector<std::string>> surface_types;
    auto material = [&](const std::string &name) {
        auto key = surface(name);
        if (!seen.insert(key).second)
            return;
        if (isolation_tool_surface(key))
        {
            // Not packed with the map: only its surface type is read (surface_only_materials).
            if (!world_material_placeholder(key))
                surface_types.push_back(surface_type_candidates(key));
            return;
        }
        WorldMaterialBindingPlan plan;
        std::string why;
        if (plan_world_material_bindings(std::vector<std::string>{key}, plan, why) && !plan.requirements.empty())
            guids.insert(plan.requirements[0].guid);
    };
    for (const auto &e : source.entities)
    {
        const auto classname = e.property("classname");
        if (classname == "resource_water_volume")
            material(e.property("water_material"));
        if (classname == "info_particle_system" || classname == "info_particle_system_clientside")
            if (auto effect = e.property("effect_name"); !effect.empty())
                effects.insert(std::move(effect));
        auto name = normalized(e.property("model"));
        if (!name.empty() && !name.starts_with("*"))
            guids.insert(string_to_guid(name));
        for (const auto &b : e.brushes)
            for (const auto &f : b.faces)
                material(f.material);
    }
    for (const auto &t : source.terrains)
    {
        // Decal meshes bind like world surfaces (the game's maps carry decal texdata resolved through _wldc).
        for (const auto &triangle : t.triangles)
            if (triangle.material < t.materials.size())
                material(t.materials[triangle.material]);
        if (t.kind != TerrainMeshKind::Decal)
            for (const auto &layer : t.material_layers)
                material(layer);
    }
    for (const auto &model : map_scripts::scene_models(source))
        guids.insert(string_to_guid(normalized(model)));
    for (const auto &model : map_scripts::plain_script_models(source))
        guids.insert(string_to_guid(normalized(model)));
    guids.erase(0);
    std::sort(surface_types.begin(), surface_types.end());
    return {{guids.begin(), guids.end()}, {effects.begin(), effects.end()}, std::move(surface_types)};
}
bool isolate_document_assets(const Document &source, std::string_view map_name, std::span<const Package> packages,
                             MapDocumentAssetIsolation &out, std::string &error, const std::atomic_bool *cancel,
                             bool bind_terrain_blends, const std::set<ObjectId> *keep_static,
                             std::vector<CubemapProjection> cubemap_projections,
                             const std::set<std::string> &carried)
{
    try
    {
        // Every step below reads streams of the same companion files (model meshes, texture mips): the model checks,
        // the isolation, its probes, the shapes and the colours. One batch for all of them keeps each file open and
        // mapped once, so their workers read side by side instead of opening and closing the file for every stream.
        const CompanionReadScope companions;
        std::vector<PhaseTiming> phases;
        PhaseClock clock{phases};
        MapAssetIsolationOptions options;
        options.map_name = map_name;
        options.created = package_time_now();
        options.cubemap_projections = std::move(cubemap_projections);
        options.cancel = cancel;
        need(map_name_valid(map_name), map_name_problem(map_name));
        auto guid_index = loaded_guid_index(packages);
        clock.mark("package index");
        // Loaded packages followed by the generated terrain blend materials (only when there are any).
        std::vector<Package> combined;
        std::set<std::pair<std::size_t, std::uint64_t>> roots;
        std::map<std::string, std::uint64_t> models, materials;
        // Models found in the loaded packages but refused by the isolation writer: they keep their original
        // name in the runtime document, and their native bounds/contents are still read from the provider.
        std::map<std::string, std::uint64_t> refused_models;
        // First object using each root GUID, for the per-object warning when that root cannot be isolated.
        std::map<std::uint64_t, ObjectId> first_use;
        auto root = [&](std::uint64_t guid, std::string_view type, ObjectId owner) -> std::string {
            auto found = provider(packages, *guid_index, guid, type);
            if (!found.asset)
                return found.problem;
            first_use.try_emplace(guid, owner);
            if (roots.insert({found.root.package_index, guid}).second)
                options.roots.push_back(found.root);
            return {};
        };
        // A surface material the loaded game packages cannot provide does not stop the build: the surface
        // keeps its name and the game draws its missing-material look. Authors get one warning per material,
        // tied to the first object that uses it. Editor roles (placeholders, tool surfaces) are silent.
        struct Unbound
        {
            std::string reason;
            ObjectId first{};
            std::size_t uses{};
        };
        std::map<std::string, Unbound> unbound;
        // A model the loaded game packages cannot provide keeps its name (the game resolves it from its own
        // packages or shows its missing-model look); one warning per model, tied to the first object using it.
        std::map<std::string, Unbound> unbound_models;
        // A surface that names a material which is only the colour pass of another one binds to that owner, the way
        // the game's own maps name it: alone the pass never draws. The owners are read only when a map needs them.
        std::optional<std::unordered_map<std::uint64_t, std::vector<LoadedGuidIndex::Ref>>> colour_owners;
        std::map<std::string, std::string> pass_owner_used;
        auto drawing_material = [&](const std::string &key, std::uint64_t guid, std::string &problem) {
            const auto found = provider(packages, *guid_index, guid, "matl");
            if (!found.asset)
                return guid; // root() reports it
            try
            {
                if (material_draws_alone(
                        material_preview_info(packages, packages[found.root.package_index], *found.asset)))
                    return guid;
            }
            catch (const std::exception &)
            {
                return guid; // unreadable state: the isolation writer decides
            }
            if (!colour_owners)
                colour_owners = colour_pass_owners(packages);
            const Asset *owner = nullptr;
            const auto suffix = map_material_names().world_suffix() + map_material_names().packed;
            if (const auto refs = colour_owners->find(guid); refs != colour_owners->end())
                for (const auto &[p, a] : refs->second)
                    if (const auto &asset = packages[p].assets[a];
                        normalized(asset.name).ends_with(suffix) && (!owner || asset.name < owner->name))
                        owner = &asset;
            if (!owner)
            {
                problem = "it is only the colour pass of another material, and that material is not loaded";
                return guid;
            }
            pass_owner_used[key] = owner->name;
            return owner->guid;
        };
        auto material = [&](const std::string &name, ObjectId owner) {
            auto key = surface(name);
            if (materials.contains(key))
                return;
            if (auto known = unbound.find(key); known != unbound.end())
            {
                ++known->second.uses;
                return;
            }
            if (isolation_tool_surface(key))
                return;
            WorldMaterialBindingPlan plan;
            std::string why;
            if (!plan_world_material_bindings(std::vector<std::string>{key}, plan, why))
            {
                // The planner names the material in its reason; the warning below already does.
                if (const auto named = "Material \"" + key + "\": "; why.starts_with(named))
                    why.erase(0, named.size());
                unbound.emplace(key, Unbound{why, owner, 1});
                return;
            }
            auto guid = plan.requirements[0].guid;
            if (guid_index->find(guid).size() == 0)
            {
                unbound.emplace(key, Unbound{{}, owner, 1});
                return;
            }
            std::string problem;
            guid = drawing_material(key, guid, problem);
            if (problem.empty())
                problem = root(guid, "matl", owner);
            if (!problem.empty())
            {
                unbound.emplace(key, Unbound{std::move(problem), owner, 1});
                return;
            }
            materials[key] = guid;
        };
        for (const auto &e : source.entities)
        {
            if (e.property("classname") == "resource_water_volume")
                material(e.property("water_material"), e.id);
            auto name = normalized(e.property("model"));
            if (!name.empty() && !name.starts_with("*"))
            {
                auto guid = string_to_guid(name);
                if (auto known = unbound_models.find(name); known != unbound_models.end())
                    ++known->second.uses;
                else if (!models.contains(name))
                {
                    if (auto problem = root(guid, "mdl_", e.id); !problem.empty())
                        unbound_models.emplace(name, Unbound{std::move(problem), e.id, 1});
                    else
                        models[name] = guid;
                }
            }
            for (const auto &b : e.brushes)
                for (const auto &f : b.faces)
                    material(f.material, b.id);
        }
        // Scene scripts create their actors by model name. A model whose animations need their root rotation back is
        // packed like a placed one, and the scene names the packed model. So is every model the game does not load on
        // this map by itself (carried): it comes from a mod or from a package of another level, which whoever gets the
        // map may not have. The others stay the game's own. A script that is no scene may build or compare names in any
        // way, so a carried model it names is packed under its own name.
        std::set<std::string> scene_models, repaired_models, named_models;
        std::vector<std::string> next_notes;
        for (const auto &model : map_scripts::scene_models(source))
            scene_models.insert(normalized(model));
        auto script_models = scene_models;
        for (const auto &model : map_scripts::plain_script_models(source))
        {
            named_models.insert(normalized(model));
            script_models.insert(normalized(model));
        }
        for (const auto &name : script_models)
        {
            const auto guid = string_to_guid(name);
            const auto found = provider(packages, *guid_index, guid, "mdl_");
            const bool lost = scene_models.contains(name) && found.asset &&
                              model_lost_sequence_root(packages, found.root.package_index, *found.asset);
            if (!found.asset || (!lost && !carried.contains(name)))
            {
                scene_models.erase(name);
                named_models.erase(name);
                continue;
            }
            if (!models.contains(name))
            {
                if (const auto problem = root(guid, "mdl_", ObjectId{}); !problem.empty())
                {
                    next_notes.push_back("Model \"" + name + "\" of a script is not packed with this map: " + problem + ".");
                    scene_models.erase(name);
                    named_models.erase(name);
                    continue;
                }
                models[name] = guid;
            }
            if (lost)
                repaired_models.insert(name);
            if (!carried.contains(name))
                named_models.erase(name);
        }
        // Decal meshes bind, pack and rename through the same world (_wldc) material path as every surface: the
        // game's own maps list decal materials in texdata and resolve them as type7 world materials.
        for (const auto &t : source.terrains)
            for (const auto &triangle : t.triangles)
            {
                need(triangle.material < t.materials.size(), "Terrain triangle material index is invalid");
                material(t.materials[triangle.material], t.id);
            }
        // Painted layers are used by the triangles that keep one layer (and by the generated blends).
        for (const auto &t : source.terrains)
            if (t.kind != TerrainMeshKind::Decal)
                for (const auto &layer : t.material_layers)
                    material(layer, t.id);
        clock.mark("roots");
        MapDocumentAssetIsolation next;
        next.warnings = std::move(next_notes);
        // Two-layer blends of painted terrain: the layer pair of every triangle (terrain_triangle_layers, the rule
        // CompileScene uses) gets one generated material in the private package.
        struct BlendUse
        {
            std::array<std::uint64_t, 2> guids{};
            ObjectId first{};
        };
        std::map<std::array<std::string, 2>, BlendUse> blend_uses;
        for (const auto &t : source.terrains)
        {
            if (t.kind != TerrainMeshKind::Surface || t.material_layers.size() < 2)
                continue;
            for (const auto &triangle : t.triangles)
            {
                const auto layers = terrain_triangle_layers(t, triangle);
                if (layers.top == kNoTerrainLayer)
                    continue;
                std::array<std::string, 2> key{surface(t.material_layers[layers.base]),
                                               surface(t.material_layers[layers.top])};
                auto a = materials.find(key[0]), b = materials.find(key[1]);
                if (a != materials.end() && b != materials.end())
                    blend_uses.try_emplace(key, BlendUse{{a->second, b->second}, t.id});
            }
        }
        TerrainBlendSynthesis blends;
        // A blend material is only packed (and named in the runtime references) when CompileScene can draw it:
        // the game's blend shader reads the top-layer weight from COLOR.a of the native32 baked world vertices.
        // Without that path no triangle uses it, so it would be a private material missing from the BSP texture data.
        if (!blend_uses.empty() && !bind_terrain_blends)
            for (const auto &[layers, use] : blend_uses)
            {
                auto text = "Terrain layers \"" + layers[0] + "\" + \"" + layers[1] +
                            "\" compile with their strongest layer (hard edges): painted blends need baked lighting "
                            "(the game's blend shader reads the vertex alpha of baked world vertices). Fix: Build "
                            "panel > Lighting > Baked.";
                next.warnings.push_back(text);
                next.diagnostics.push_back({CompileDiagnostic::Severity::Warning, use.first, std::move(text)});
            }
        else if (!blend_uses.empty())
        {
            std::vector<std::array<std::string, 2>> pairs;
            std::vector<std::array<std::uint64_t, 2>> pair_guids;
            for (const auto &[key, use] : blend_uses)
            {
                pairs.push_back(key);
                pair_guids.push_back(use.guids);
            }
            need(synthesize_terrain_blend_materials(packages, map_name, pairs, pair_guids, blends, error, cancel),
                 error);
            for (const auto &problem : blends.problems)
            {
                auto text = problem.text + ". Triangles painted with them compile with their strongest layer (hard "
                                           "edges). Fix: load the game packages with world blend materials in the "
                                           "ReSearch, or paint other layer materials.";
                next.warnings.push_back(text);
                next.diagnostics.push_back(
                    {CompileDiagnostic::Severity::Warning, blend_uses.at(problem.layers).first, std::move(text)});
            }
            if (!blends.materials.empty())
            {
                combined.reserve(packages.size() + blends.packages.size());
                combined.assign(packages.begin(), packages.end());
                const auto first_derived = combined.size();
                for (auto &derived : blends.packages)
                    combined.push_back(std::move(derived));
                packages = std::span<const Package>(combined);
                guid_index = loaded_guid_index(packages);
                for (auto &blend : blends.materials)
                {
                    blend.package += first_derived;
                    if (roots.insert({blend.package, blend.guid}).second)
                        options.roots.push_back({blend.package, blend.guid});
                }
            }
        }
        clock.mark("terrain blends");
        // A placed skin that ships as a flat placeholder colour is packed as a textured variant of its base material.
        {
            std::map<std::pair<std::uint64_t, std::uint32_t>, ObjectId> placed;
            for (const auto &e : source.entities)
                if (const auto model = models.find(normalized(e.property("model"))); model != models.end())
                {
                    const auto text = e.property("skin");
                    std::uint32_t skin = 0;
                    if (std::from_chars(text.data(), text.data() + text.size(), skin).ec == std::errc{} && skin)
                        placed.try_emplace({model->second, skin}, e.id);
                }
            std::vector<ModelSkinUse> uses;
            std::vector<ObjectId> owners;
            for (const auto &[use, owner] : placed)
            {
                uses.push_back({use.first, use.second});
                owners.push_back(owner);
            }
            SkinVariantSynthesis variants;
            need(synthesize_skin_variants(packages, map_name, uses, variants, error, cancel), error);
            for (const auto &note : variants.notes)
            {
                const auto &use = uses[note.use];
                const auto name = std::find_if(models.begin(), models.end(),
                                               [&](const auto &row) { return row.second == use.model; });
                auto text = "Skin " + std::to_string(use.skin) + " of model \"" + name->first + "\" ";
                if (note.problem.empty())
                {
                    next.warnings.push_back(
                        text + "is a flat placeholder colour in the game files, so it is packed " +
                        (note.finished.empty() ? "as the model's own texture with its paint in that colour."
                                               : "with the look of the game's finished material \"" + note.finished +
                                                     "\"."));
                    continue;
                }
                text += "is packed as it is in the game files; it could not be checked for a placeholder colour: " +
                        note.problem;
                next.warnings.push_back(text);
                next.diagnostics.push_back(
                    {CompileDiagnostic::Severity::Warning, owners[note.use], std::move(text)});
            }
            if (!variants.packages.empty())
            {
                std::vector<Package> grown;
                grown.reserve(packages.size() + variants.packages.size());
                grown.assign(packages.begin(), packages.end());
                for (auto &derived : variants.packages)
                    grown.push_back(std::move(derived));
                combined = std::move(grown);
                packages = std::span<const Package>(combined);
                guid_index = loaded_guid_index(packages);
            }
            options.material_patches = std::move(variants.patches);
        }
        clock.mark("skin variants");
        for (const auto &[key, owner] : pass_owner_used)
            next.warnings.push_back("Material \"" + key + "\" is only the colour pass of \"" + owner +
                                    "\" and shows nothing by itself, so its surfaces use \"" + owner + "\".");
        for (const auto &[key, missing] : unbound)
        {
            next.unpacked.push_back({"material", key, missing.first, missing.uses});
            const auto surfaces = std::to_string(missing.uses) + (missing.uses == 1 ? " surface" : " surfaces");
            auto text = missing.reason.empty()
                            ? "Material \"" + key + "\" is not in the loaded game packages, so " + surfaces +
                                  " using it will show the game's missing-texture look. Fix: pick another material "
                                  "for the selected object, or load the package that has it in the ReSearch."
                            : "Material \"" + key + "\" cannot be used here: " + missing.reason + ". " + surfaces +
                                  " using it will show the game's missing-texture look.";
            next.warnings.push_back(text);
            next.diagnostics.push_back({CompileDiagnostic::Severity::Warning, missing.first, std::move(text)});
        }
        for (const auto &[name, missing] : unbound_models)
        {
            next.unpacked.push_back({"model", name, missing.first, missing.uses});
            auto text = "Model \"" + name + "\" cannot be packed with this map because " + missing.reason + ". " +
                        std::to_string(missing.uses) + (missing.uses == 1 ? " object keeps" : " objects keep") +
                        " its original name, which loads only if the game already has it. Fix: load the game "
                        "packages that contain it in the ReSearch, or replace the model.";
            next.warnings.push_back(text);
            next.diagnostics.push_back({CompileDiagnostic::Severity::Warning, missing.first, std::move(text)});
        }
        next.runtime_document = source;
        if (options.roots.empty())
        {
            next.warnings.push_back("No non-tool material or model references require isolation.");
            out = std::move(next);
            error.clear();
            return true;
        }
        options.read_stream = [packages](std::size_t i, const Asset &a, std::uint64_t bytes, bool optional) {
            need(i < packages.size(), "Isolation stream provider is invalid");
            return read_asset_stream(packages[i], a, bytes, optional);
        };
        options.read_stream_into = [packages](std::size_t i, const Asset &a, std::span<std::uint8_t> out,
                                              bool optional) {
            need(i < packages.size(), "Isolation stream provider is invalid");
            read_asset_stream_into(packages[i], a, out, optional);
        };
        // A game whose files cannot be read only means that everything is packed.
        try
        {
            options.game_streams = game_streams_for({});
        }
        catch (const std::exception &problem)
        {
            next.warnings.push_back(std::string("Streamed data the game already has is packed again: ") +
                                    problem.what());
        }
        clock.mark("game streams");
        const auto is_static = [](const Entity &e) {
            return entity_io::partition_profile().static_props(lower(e.property("classname")));
        };
        // A skinned model whose materials exist only for skinned meshes has no static-prop version that draws right.
        // The game shows such a model through an entity, which poses it with its own weights and materials.
        {
            const std::string entity_class = "prop_dynamic";
            const auto becomes_entity = [&](const Entity &e) {
                return is_static(e) && e.brushes.empty() && !(keep_static && keep_static->contains(e.id));
            };
            std::set<std::uint64_t> candidates;
            for (const auto &e : next.runtime_document.entities)
                if (becomes_entity(e))
                    if (const auto it = models.find(normalized(e.property("model"))); it != models.end())
                        candidates.insert(it->second);
            const auto skinned_only = models_without_static_materials(packages, candidates, options.read_stream);
            std::map<std::string, std::size_t> changed;
            if (!skinned_only.empty())
                for (auto &e : next.runtime_document.entities)
                {
                    const auto it = models.find(normalized(e.property("model")));
                    if (it == models.end() || !skinned_only.contains(it->second) || !becomes_entity(e))
                        continue;
                    e.set_property("classname", entity_class);
                    next.reclassed[e.id] = entity_class;
                    // An entity names its fade distance differently; without a positive one both fade automatically.
                    const std::string fade(e.property("fademaxdist"));
                    double distance = 0;
                    const auto read = std::from_chars(fade.data(), fade.data() + fade.size(), distance);
                    if (read.ec == std::errc{} && std::isfinite(distance) && distance > 0 &&
                        e.property("fadedist").empty())
                        e.set_property("fadedist", fade);
                    for (const auto &[key, value] : rb_class_placement_keys_s3(entity_class))
                        if (e.property(std::string(key)).empty())
                            e.set_property(std::string(key), std::string(value));
                    ++changed[it->first];
                }
            for (const auto &[name, uses] : changed)
                next.warnings.push_back("Model \"" + name + "\" has materials for animated meshes only, so its " +
                                        std::to_string(uses) + (uses == 1 ? " static prop is" : " static props are") +
                                        " compiled as " + entity_class +
                                        " to look right. Each one counts as an entity in game.");
        }
        // Models placed only as static props are packed as their static-prop version (the writer adds the
        // static-prop Studio flag when the source lacks it). A model also used by another class keeps one
        // animated copy, which a static-prop draw cannot pose; that is reported per model.
        {
            std::set<std::string> placed_static, placed_other = scene_models;
            placed_other.insert(named_models.begin(), named_models.end());
            for (const auto &e : next.runtime_document.entities)
                if (auto name = normalized(e.property("model")); !name.empty() && !name.starts_with("*"))
                    (is_static(e) ? placed_static : placed_other).insert(name);
            for (const auto &[name, guid] : models)
                if (placed_static.contains(name))
                {
                    if (!placed_other.contains(name))
                        options.static_prop_models.insert(guid);
                    else
                    {
                        const auto found = provider(packages, *guid_index, guid, "mdl_");
                        const auto studio = native_model_studio_bytes(packages[found.root.package_index], *found.asset);
                        if (studio.size() < 548 || (View{studio}.u32(156) & 0x10))
                            continue;
                        auto text = "Model \"" + name +
                                    "\" is used both as a static prop and by another entity class, so it is packed "
                                    "once as an animated model, which static props cannot draw. Fix: use it only as "
                                    "static props or only as dynamic props.";
                        next.warnings.push_back(text);
                        next.diagnostics.push_back(
                            {CompileDiagnostic::Severity::Warning, first_use[guid], std::move(text)});
                    }
                }
        }
        clock.mark("model classes");
        // A model whose name a game script compares keeps its shipped name, or the script never recognises it.
        if (!models.empty())
        {
            const auto compared = compared_model_names(source);
            for (const auto &[name, guid] : models)
            {
                if (!compared->compares(name) && !named_models.contains(name))
                    continue;
                if (repaired_models.contains(name))
                {
                    next.warnings.push_back("Model \"" + name +
                                            "\" is compared by name in a game script, but a scene of this map needs its "
                                            "repaired animations, so it is packed under another name and the script "
                                            "does not recognise it.");
                    continue;
                }
                if (options.static_prop_models.contains(guid))
                {
                    const auto found = provider(packages, *guid_index, guid, "mdl_");
                    const auto studio = native_model_studio_bytes(packages[found.root.package_index], *found.asset);
                    if (studio.size() < 548 || !(View{studio}.u32(156) & 0x10))
                    {
                        // The changed copy cannot share the shipped identity. Only scripts that read static props
                        // miss the name; the others ask script entities.
                        if (!compared->compares_static_prop(name))
                            continue;
                        auto text = "Model \"" + name +
                                    "\" is compared by name in a game script, but it is an animated model placed as a "
                                    "static prop, so it is packed as a changed copy under another name and the script "
                                    "does not recognise it. Fix: place it as a dynamic prop.";
                        next.warnings.push_back(text);
                        next.diagnostics.push_back(
                            {CompileDiagnostic::Severity::Warning, first_use[guid], std::move(text)});
                        continue;
                    }
                }
                options.kept_models.insert(guid);
                const auto found = provider(packages, *guid_index, guid, "mdl_");
                if (!options.static_prop_models.contains(guid) && found.asset &&
                    model_lost_sequence_root(packages, found.root.package_index, *found.asset))
                    next.warnings.push_back("Model \"" + name +
                                            "\" has animations without a root rotation. It keeps its name for a game "
                                            "script, so the game may play its own copies, which lie on their side.");
            }
        }
        clock.mark("compared model names");
        // A root the native writer cannot pack must not stop the map: it is left out with its reason
        // (MapAssetIsolationOptions::dropped), keeps its original references and warns, and the rest is packed.
        std::vector<MapAssetDropped> dropped;
        options.dropped = &dropped;
        need(isolate_map_assets(packages, options, next.assets, error), error);
        clock.mark("isolation").parts = next.assets.phases;
        if (!dropped.empty())
        {
            std::map<std::uint64_t, std::string> refused;
            for (auto &left_out : dropped)
                refused.emplace(left_out.root.guid, std::move(left_out.reason));
            auto refuse = [&](std::string what, ObjectId owner, const std::string &why) {
                auto text = what + " cannot be packed with this map (" + why +
                            "). It keeps its original name, which loads only if the game already has it.";
                next.warnings.push_back(text);
                next.diagnostics.push_back({CompileDiagnostic::Severity::Warning, owner, std::move(text)});
            };
            for (auto it = models.begin(); it != models.end();)
                if (auto r = refused.find(it->second); r != refused.end())
                {
                    refuse("Model \"" + it->first + "\"", first_use[it->second], r->second);
                    refused_models.insert(*it);
                    it = models.erase(it);
                }
                else
                    ++it;
            for (auto it = materials.begin(); it != materials.end();)
                if (auto r = refused.find(it->second); r != refused.end())
                {
                    refuse("Material \"" + it->first + "\"", first_use[it->second], r->second);
                    it = materials.erase(it);
                }
                else
                    ++it;
            // A generated blend whose own package or either layer was not isolated cannot bind: those triangles
            // compile with their strongest layer, the same outcome as a pair that could not be generated.
            std::erase_if(blends.materials, [&](const TerrainBlendMaterial &blend) {
                const auto r = refused.find(blend.guid);
                if (r == refused.end() && materials.contains(blend.layers[0]) && materials.contains(blend.layers[1]))
                    return false;
                const auto use = blend_uses.find(blend.layers);
                auto text = "Terrain layers \"" + blend.layers[0] + "\" + \"" + blend.layers[1] +
                            "\" compile with their strongest layer (hard edges): their generated blend " +
                            (r != refused.end() ? "cannot be packed (" + r->second + ")."
                                                : "uses a layer material that cannot be packed.");
                next.warnings.push_back(text);
                next.diagnostics.push_back({CompileDiagnostic::Severity::Warning,
                                            use == blend_uses.end() ? ObjectId{} : use->second.first,
                                            std::move(text)});
                return true;
            });
        }
        options.dropped = nullptr;
        std::map<std::uint64_t, std::string> private_names;
        for (const auto &i : next.assets.identities)
            // Nothing names a shader, and 1 can be packed once per package whose materials use it.
            if (i.type != "shds" && i.type != "shdr")
                need(private_names.emplace(i.source_guid, i.private_name).second, "Ambiguous source identity remapping");
        for (const auto &name : scene_models)
            if (const auto model = models.find(name); model != models.end() && private_names.at(model->second) != name)
                next.script_models[name] = private_names.at(model->second);
        next.warnings.insert(next.warnings.end(), next.assets.notes.begin(), next.assets.notes.end());
        // Static-prop visibility borrows exact native provider bounds, not an editor
        // preview cube. Decode only models actually authored as static props, then
        // retain the private runtime identity attached to those unchanged bounds.
        std::set<std::string> static_models;
        for (const auto &entity : next.runtime_document.entities)
            if (is_static(entity))
                static_models.insert(normalized(entity.property("model")));
        // A static prop whose model has no readable native bounds is kept: it gets no bounds/collision entry
        // (the compile keeps such a prop non-solid and says so) and the reason is reported here.
        std::map<std::string, ObjectId> static_owner;
        for (const auto &entity : next.runtime_document.entities)
            if (is_static(entity))
                static_owner.try_emplace(normalized(entity.property("model")), entity.id);
        // A refused model keeps each authored spelling in the runtime document; its bounds are keyed by those.
        std::map<std::string, std::set<std::string>> authored_names;
        for (const auto &entity : next.runtime_document.entities)
            if (is_static(entity))
                authored_names[normalized(entity.property("model"))].insert(entity.property("model"));
        std::unordered_map<std::uint64_t, std::optional<bool>> translucent_materials;
        auto draws_translucent = [&](std::uint64_t material) -> std::optional<bool> {
            const auto [row, added] = translucent_materials.try_emplace(material);
            if (added)
                if (const auto used = provider(packages, *guid_index, material, "matl"); used.asset)
                    row->second = material_draws_translucent(
                        material_preview_info(packages, packages[used.root.package_index], *used.asset).glue_flags);
            return row->second;
        };
        for (const auto &source_name : static_models)
        {
            auto known = models.find(source_name);
            const bool isolated = known != models.end();
            if (!isolated)
                known = refused_models.find(source_name);
            if (!isolated && known == refused_models.end())
                continue; // already reported: the model is not in the loaded packages
            const auto guid = known->second;
            const auto found = provider(packages, *guid_index, guid, "mdl_");
            const auto &owner = packages[found.root.package_index];
            const auto *asset = found.asset;
            auto studio = native_model_studio_bytes(owner, *asset);
            auto profile = native_model_profile(*asset, studio);
            auto skip = [&](const std::string &why) {
                auto text = "Static prop model \"" + source_name + "\" " + why +
                            ", so its props get no bounds or collision from it.";
                next.warnings.push_back(text);
                next.diagnostics.push_back({CompileDiagnostic::Severity::Warning,
                                            static_owner.contains(source_name) ? static_owner.at(source_name)
                                                                               : ObjectId{},
                                            std::move(text)});
            };
            if (!(profile.studio_header == 548 && !profile.compact && profile.vg_revision == 1))
            {
                skip("is not the S3 classic native model profile RUT reads static bounds from");
                continue;
            }
            auto metadata = static_model_bounds(studio);
            // An isolated static-prop-only model is written as its static-prop version (flag added).
            if ((metadata.flags & 0x10) == 0 && !(isolated && options.static_prop_models.contains(guid)))
                next.warnings.push_back("Static prop model \"" + source_name +
                                        "\" is not declared static in its native Studio header; its native bounds "
                                        "are used as is.");
            bsp::StaticPropModelBounds model;
            if (isolated)
                model.model = private_names.at(guid);
            bool inverted = false;
            for (unsigned axis = 0; axis < 3; ++axis)
                inverted |= !(metadata.hull_min[axis] <= metadata.hull_max[axis] &&
                              metadata.view_min[axis] <= metadata.view_max[axis]);
            if (inverted)
            {
                skip("has inverted native bounds");
                continue;
            }
            model.bounds.minimum = {std::min(metadata.hull_min[0], metadata.view_min[0]),
                                    std::min(metadata.hull_min[1], metadata.view_min[1]),
                                    std::min(metadata.hull_min[2], metadata.view_min[2])};
            model.bounds.maximum = {std::max(metadata.hull_max[0], metadata.view_max[0]),
                                    std::max(metadata.hull_max[1], metadata.view_max[1]),
                                    std::max(metadata.hull_max[2], metadata.view_max[2])};
            if (!(model.bounds.minimum.x < model.bounds.maximum.x || model.bounds.minimum.y < model.bounds.maximum.y ||
                  model.bounds.minimum.z < model.bounds.maximum.z))
            {
                skip("has empty native bounds");
                continue;
            }
            View view{studio};
            auto families = view.u32(228);
            // Real field width: the sprp skin index cannot address more families than bsp::static_prop_skin_limit.
            need(families <= bsp::static_prop_skin_limit, "Static-prop native skin count exceeds the sprp skin field");
            model.skins = families ? families : 1u;
            model.contents = metadata.contents;
            // Studio header values behind the engine's fade distance for a row without an authored one.
            model.studio_flags = metadata.flags;
            model.fade_distance = metadata.fade_distance;
            // The game's own rule: only opaque materials draw in the opaque pass, only translucent ones in the
            // translucent pass, and a model with both (or with RUI meshes) in both.
            const auto drawn = static_model_materials(studio);
            std::size_t unread = 0;
            for (const auto &skin : drawn.skins)
            {
                bool opaque = false, translucent = false;
                for (const auto material : skin)
                    if (!material)
                        continue;
                    else if (const auto pass = draws_translucent(material))
                        (*pass ? translucent : opaque) = true;
                    else
                        ++unread;
                translucent |= drawn.rui_meshes;
                model.render_groups.push_back(!translucent ? 0 : opaque ? 1 : 2);
            }
            if (unread)
                next.warnings.push_back("Static prop model \"" + source_name + "\" uses " + std::to_string(unread) +
                                        " materials that are not in the loaded game packages, so its draw pass comes "
                                        "from the others.");
            if (isolated)
                next.static_prop_models.push_back(std::move(model));
            else
                for (const auto &name : authored_names[source_name])
                {
                    model.model = name;
                    next.static_prop_models.push_back(model);
                }
        }
        clock.mark("static prop bounds");
        // The game lights every placed model at a point the model states, whatever class places it.
        {
            std::set<std::string> read;
            for (const auto &entity : next.runtime_document.entities)
            {
                const std::string authored(entity.property("model"));
                const auto source_name = normalized(authored);
                auto known = models.find(source_name);
                const bool isolated = known != models.end();
                if (!isolated)
                    known = refused_models.find(source_name);
                if (!isolated && known == refused_models.end())
                    continue; // a brush model, or already reported as not in the loaded packages
                const auto &name = isolated ? private_names.at(known->second) : authored;
                if (!read.insert(name).second)
                    continue;
                try
                {
                    const auto found = provider(packages, *guid_index, known->second, "mdl_");
                    const auto studio = native_model_studio_bytes(packages[found.root.package_index], *found.asset);
                    const auto profile = native_model_profile(*found.asset, studio);
                    need(profile.studio_header == 548 && !profile.compact, "it is not an S3 classic native model");
                    const auto metadata = static_model_bounds(studio);
                    const auto vec = [](const PreviewVec3 &v) { return Vec3{v[0], v[1], v[2]}; };
                    next.model_lighting.push_back(
                        {name, vec(model_lighting_origin(studio)), {vec(metadata.hull_min), vec(metadata.hull_max)}});
                }
                catch (const std::exception &problem)
                {
                    auto text = "Model \"" + source_name + "\" does not say where it is lit (" + problem.what() +
                                "), so it takes the light of the nearest surface.";
                    next.warnings.push_back(text);
                    next.diagnostics.push_back({CompileDiagnostic::Severity::Warning, entity.id, std::move(text)});
                }
            }
        }
        clock.mark("model lighting");
        // What light meets on its way through the map: the shape of every static prop, and the colour each material
        // sends it on in.
        const auto provided = [&](std::uint64_t guid, std::string_view type) -> SurfaceColors::Provided {
            const auto found = provider(packages, *guid_index, guid, type);
            if (!found.asset)
                return {nullptr, nullptr};
            return {&packages[found.root.package_index], found.asset};
        };
        SurfaceColors colors(packages, provided);
        LightMasks masks(packages, provided);
        ParallelOptions reading;
        reading.cancel = cancel;
        const auto colorless = [&](const std::string &what, const std::string &problem) {
            next.warnings.push_back(what + " sends no light on to its surroundings: " + problem + ".");
        };
        const auto solid = [&](const std::string &what, const std::string &problem) {
            next.warnings.push_back(what + " blocks all light, also where it may be see-through: " + problem + ".");
        };
        {
            // Each static prop model is read into its shape by its own worker, and so is the surface of each shape.
            // The warnings and the surfaces follow in model order, as when the models were read one after another.
            struct Shape
            {
                std::uint64_t guid{};
                std::optional<ModelPreview> preview;
                std::optional<std::string> problem;
            };
            std::vector<Shape> read(next.static_prop_models.size());
            for (std::size_t i = 0; i < read.size(); ++i)
            {
                const auto &model = next.static_prop_models[i];
                need(!(cancel && cancel->load()), "Asset isolation cancelled");
                std::uint64_t guid = 0;
                for (const auto &[source_name, id] : models)
                    if (const auto packed = private_names.find(id); packed != private_names.end() &&
                                                                    packed->second == model.model)
                        guid = id;
                if (!guid)
                    if (const auto refused = refused_models.find(normalized(model.model)); refused != refused_models.end())
                        guid = refused->second;
                read[i].guid = guid;
            }
            const auto reads = map_parallel_for(read.size(), reading, [&](std::size_t i) {
                try
                {
                    const auto found = provider(packages, *guid_index, read[i].guid, "mdl_");
                    need(found.asset != nullptr, found.problem);
                    auto shape = preview_model(packages[found.root.package_index], *found.asset);
                    shape.name = next.static_prop_models[i].model;
                    read[i].preview = std::move(shape);
                }
                catch (const std::exception &problem)
                {
                    read[i].problem = problem.what();
                }
            });
            need(reads.completed == read.size(), "Asset isolation cancelled");
            std::vector<ModelPreview> shapes;
            std::set<std::uint64_t> used;
            for (std::size_t i = 0; i < read.size(); ++i)
            {
                if (read[i].problem)
                {
                    next.warnings.push_back("Model \"" + next.static_prop_models[i].model +
                                            "\" neither blocks nor sends on light in the bake: " + *read[i].problem +
                                            ".");
                    continue;
                }
                for (const auto &skin : read[i].preview->materials)
                    used.insert(skin.guid);
                shapes.push_back(std::move(*read[i].preview));
            }
            colors.read(std::vector<std::uint64_t>(used.begin(), used.end()), reading);
            masks.read(std::vector<std::uint64_t>(used.begin(), used.end()), reading);
            std::vector<CompileModelSurface> surfaces(shapes.size());
            const auto drawn = map_parallel_for_ordered(
                shapes.size(), reading, [&](std::size_t i) { surfaces[i] = colors.surface(shapes[i], masks); });
            need(drawn.completed == shapes.size(), "Asset isolation cancelled");
            std::set<std::uint64_t> told, told_solid;
            for (std::size_t i = 0; i < shapes.size(); ++i)
            {
                for (const auto &skin : shapes[i].materials)
                    if (!colors.color(skin.guid) && told.insert(skin.guid).second)
                        colorless("Model material \"" + skin.name + "\"", colors.problem(skin.guid));
                for (const auto &skin : shapes[i].materials)
                    if (const auto problem = masks.problem(skin.guid);
                        !problem.empty() && told_solid.insert(skin.guid).second)
                        solid("Model material \"" + skin.name + "\"", problem);
                next.model_surfaces.push_back(std::move(surfaces[i]));
            }
        }
        clock.mark("static prop surfaces");
        // Surface types travel to the collision as the ids of the game's own table.
        const auto surface_types = game_surface_types();
        std::set<std::string> unknown_types;
        const auto surface_id = [&](const std::string &type, const std::string &material_name) -> std::uint8_t {
            const auto known = surface_type_id(surface_types, type.empty() ? "default" : type);
            if (known)
                return *known;
            if (const auto *parent = surface_type_parent(surface_types, type))
            {
                if (unknown_types.insert(type).second)
                    next.warnings.push_back("Surface type \"" + type + "\" of material \"" + material_name +
                                            "\" does not exist in this game, so it uses the game's \"" + parent->name +
                                            "\" type.");
                return *parent->id;
            }
            if (!surface_types.empty() && unknown_types.insert(type).second)
            {
                next.warnings.push_back("Surface type \"" + type + "\" of material \"" + material_name +
                                        "\" is not in the game's surface type list, so it sounds like the default "
                                        "surface.");
                next.alerts.push_back(next.warnings.back());
            }
            return surface_type_id(surface_types, "default").value_or(std::uint8_t{});
        };
        const auto set_surface = [&](CompileMaterial &to, const MaterialSurfaceProps &props) {
            to.surface_id = surface_id(props.primary, to.name);
            if (!props.secondary.empty())
                to.low_alpha_surface_id = surface_id(props.secondary, to.name);
        };
        if (surface_types.empty() && !materials.empty())
        {
            next.warnings.push_back("The game's surface type list (" + std::string(surface_types_path) +
                                    ") was not found, so every surface has the default footsteps and impacts. Fix: "
                                    "set the game folder.");
            next.alerts.push_back(next.warnings.back());
        }
        // Names that keep their original material (tool surfaces, and materials that cannot be packed): no texture
        // size or package, only the surface type of whichever packed form the loaded packages hold.
        for (const auto &authored : surface_names(source))
        {
            const auto key = surface(authored);
            if (materials.contains(key))
                continue;
            for (const auto &candidate : surface_type_candidates(key))
                if (const auto found = provider(packages, *guid_index, string_to_guid(candidate), "matl"); found.asset)
                {
                    CompileMaterial only;
                    only.name = authored;
                    set_surface(only, material_surface_props(packages[found.root.package_index], *found.asset));
                    next.surface_only_materials.push_back(std::move(only));
                    break;
                }
        }
        // A generated blend draws its second layer where COLOR.a is high (terrain_triangle_layers).
        std::map<std::uint64_t, MaterialSurfaceProps> blend_surfaces;
        const auto layer_surface = [&](const std::string &layer) {
            const auto found = provider(packages, *guid_index, materials.at(layer), "matl");
            const auto type = found.asset ? material_surface_props(packages[found.root.package_index], *found.asset).primary
                                          : std::string{};
            return type.empty() ? std::string("default") : type;
        };
        for (const auto &blend : blends.materials)
            blend_surfaces[blend.guid] = {layer_surface(blend.layers[1]), layer_surface(blend.layers[0])};
        // Materials decals are drawn with: their shaders say which vertex alpha shows them.
        std::set<std::uint64_t> decal_guids;
        for (const auto &t : source.terrains)
            if (t.kind == TerrainMeshKind::Decal)
                for (const auto &name : t.materials)
                    if (const auto it = materials.find(surface(name)); it != materials.end())
                        decal_guids.insert(it->second);
        std::set<std::uint64_t> dimension_guids;
        std::vector<std::uint64_t> dimension_sources;
        for (const auto &[source_name, guid] : materials)
            dimension_sources.push_back(guid);
        for (const auto &blend : blends.materials)
            dimension_sources.push_back(blend.guid);
        colors.read(dimension_sources, reading);
        masks.read(dimension_sources, reading);
        // What a material's row takes from the packages alone (its header, whether its shaders drop pixels, how a
        // decal shows) is read for every material on all workers. The rows and their warnings follow in the order of
        // the list, and what cannot be read fails where it stands in that order, as when each material was read after
        // the one before.
        struct Sized
        {
            std::uint64_t guid{};
            const Package *owner{};
            const Asset *asset{};
            std::exception_ptr unread, unshown;
            MaterialPreviewInfo info;
            CompileMaterial shown;     // its `opaque` and `unpainted_alpha`
            std::string decal_problem; // why the vertex alpha that shows a decal is unknown
        };
        std::vector<Sized> sized;
        for (const auto guid : dimension_sources)
            if (dimension_guids.insert(guid).second)
                sized.emplace_back().guid = guid;
        const auto show = [&](Sized &row) {
            const auto &owner = *row.owner;
            const auto &info = row.info;
            auto &dimension = row.shown;
            if (info.shader_set && !info.render_states.empty() && material_draws_alone(info))
            {
                const auto &state = info.render_states.front();
                dimension.opaque =
                    !((state.blend_states[0] >> 1) & 1) && !(state.rasterizer_flags & kMaterialRasterizerDepthBias);
                try
                {
                    // Cutouts drop their pixels in the depth prepass, which can be a material of its own.
                    if (dimension.opaque)
                        dimension.opaque = !shader_discards(native_pixel_shader_code(packages, info.shader_set, &owner));
                    if (const auto pass = info.pass_materials[unsigned(MaterialPass::depth_prepass)];
                        dimension.opaque && pass)
                    {
                        const auto prepass = provider(packages, *guid_index, pass, "matl");
                        dimension.opaque = prepass.asset != nullptr;
                        if (prepass.asset)
                        {
                            const auto &from = packages[prepass.root.package_index];
                            const auto set = material_preview_info(packages, from, *prepass.asset).shader_set;
                            dimension.opaque =
                                !set || !shader_discards(native_pixel_shader_code(packages, set, &from));
                        }
                    }
                }
                catch (const std::exception &)
                {
                    dimension.opaque = false; // not known to be solid
                }
            }
            if (decal_guids.contains(row.guid) && info.shader_set)
            {
                try
                {
                    const auto opacity = vertex_alpha_opacity(
                        native_vertex_shader_code(packages, info.shader_set, {}, &owner),
                        native_pixel_shader_code(packages, info.shader_set, &owner));
                    dimension.unpainted_alpha = unpainted_vertex_alpha(opacity);
                    if (opacity == VertexAlphaOpacity::Unknown)
                        row.decal_problem = "its shader uses the vertex alpha in more than 1 direction";
                }
                catch (const std::exception &e)
                {
                    row.decal_problem = e.what();
                }
            }
        };
        const auto sizing = map_parallel_for(sized.size(), reading, [&](std::size_t i) {
            auto &row = sized[i];
            try
            {
                const auto found = provider(packages, *guid_index, row.guid, "matl");
                row.owner = &packages[found.root.package_index];
                row.asset = found.asset;
                row.info = material_preview_info(packages, *row.owner, *row.asset);
            }
            catch (...)
            {
                row.unread = std::current_exception();
                return;
            }
            try
            {
                show(row);
            }
            catch (...)
            {
                row.unshown = std::current_exception();
            }
        });
        need(sizing.completed == sized.size(), "Asset isolation cancelled");
        for (const auto &row : sized)
        {
            if (row.unread)
                std::rethrow_exception(row.unread);
            const auto guid = row.guid;
            const auto *it = row.asset;
            const auto &info = row.info;
            auto route = private_names.at(guid);
            CompileMaterial dimension;
            dimension.name = route.substr(9, route.size() - 9 - 5);
            const auto blended = blend_surfaces.find(guid);
            set_surface(dimension, blended != blend_surfaces.end()
                                       ? blended->second
                                       : MaterialSurfaceProps{info.surface_prop, info.surface_prop2});
            if (info.width && info.height && info.width <= 16384 && info.height <= 16384)
            {
                dimension.width = info.width;
                dimension.height = info.height;
            }
            else
            {
                next.warnings.push_back(
                    "Material dimensions unavailable/outside16384 profile; explicit256 pixel UV normalization retained "
                    "for " +
                    dimension.name);
                next.alerts.push_back(next.warnings.back());
            }
            if (const auto blend = std::find_if(blends.materials.begin(), blends.materials.end(),
                                                [&](const auto &x) { return x.guid == guid; });
                blend != blends.materials.end())
            {
                dimension.color = colors.color(materials.at(blend->layers[0]));
                dimension.top_color = colors.color(materials.at(blend->layers[1]));
            }
            else if (!(dimension.color = colors.color(guid)))
                colorless("Material \"" + it->name + "\"", colors.problem(guid));
            dimension.light_mask = masks.mask(guid);
            if (const auto problem = masks.problem(guid); !problem.empty())
            {
                solid("Material \"" + it->name + "\"", problem);
                if (dimension.color)
                    dimension.color->coverage = 1;
            }
            if (row.unshown)
                std::rethrow_exception(row.unshown);
            dimension.opaque = row.shown.opaque;
            dimension.unpainted_alpha = row.shown.unpainted_alpha;
            if (!row.decal_problem.empty())
            {
                next.warnings.push_back("Decal material \"" + it->name + "\": the vertex alpha that shows it is "
                                        "unknown (" + row.decal_problem + "), so its decals may not appear in game.");
                next.alerts.push_back(next.warnings.back());
            }
            next.material_dimensions.push_back(std::move(dimension));
        }
        clock.mark("surface types and material sizes");
        auto runtime_material = [&](std::uint64_t guid) {
            auto route = private_names.at(guid);
            const auto &names = map_material_names();
            need(MapMaterialNames::strip_front(route, names.prefixes) &&
                     MapMaterialNames::strip_back(route, names.packed) && route.ends_with(names.world_suffix()),
                 "World material private identity does not use native type7");
            return route;
        };
        auto rewrite_material = [&](std::string &name) {
            auto key = surface(name);
            auto it = materials.find(key);
            if (it == materials.end())
                return;
            name = runtime_material(it->second);
        };
        for (auto &e : next.runtime_document.entities)
        {
            if (e.property("classname") == "resource_water_volume")
            {
                auto water = e.property("water_material");
                rewrite_material(water);
                e.set_property("water_material", water);
            }
            auto model = normalized(e.property("model"));
            if (auto it = models.find(model); it != models.end())
                e.set_property("model", private_names.at(it->second));
            for (auto &b : e.brushes)
                for (auto &f : b.faces)
                    rewrite_material(f.material);
        }
        for (auto &t : next.runtime_document.terrains)
        {
            for (auto &name : t.materials)
                rewrite_material(name);
            for (auto &name : t.material_layers)
                rewrite_material(name);
        }
        // Generated blends bind to the runtime (rewritten) layer names CompileScene sees.
        for (const auto &blend : blends.materials)
        {
            CompileTerrainBlendProvider bound;
            bound.layers = {runtime_material(materials.at(blend.layers[0])),
                            runtime_material(materials.at(blend.layers[1]))};
            bound.material = runtime_material(blend.guid);
            next.terrain_blend_providers.push_back(std::move(bound));
            next.warnings.push_back("Terrain layers \"" + blend.layers[0] + "\" + \"" + blend.layers[1] +
                                    "\" blend through a generated material using the game blend shader of \"" +
                                    blend.template_name + "\".");
        }
        for (const auto &text : next.assets.warnings)
        {
            next.warnings.push_back(text);
            next.diagnostics.push_back({CompileDiagnostic::Severity::Warning, ObjectId{}, text});
        }
        if (!next.assets.receipt_json.empty())
        {
            auto &receipt = next.assets.receipt_json;
            receipt.pop_back();
            receipt += ",\"runtime_references\":[";
            bool comma = false;
            auto reference = [&](const std::string &source_name, std::uint64_t guid, bool model) {
                if (comma)
                    receipt += ',';
                comma = true;
                auto name = private_names.at(guid);
                auto runtime_name = model ? name : name.substr(9, name.size() - 9 - 5);
                receipt += "{\"kind\":" + json_string(model ? "model" : "world-material") +
                           ",\"source_name\":" + json_string(source_name) + ",\"private_name\":" + json_string(name) +
                           ",\"runtime_name\":" + json_string(runtime_name) +
                           ",\"private_guid\":" + json_string(hex64(string_to_guid(name))) + "}";
            };
            for (auto &[name, guid] : models)
                reference(name, guid, true);
            // One definition per runtime material: several surface names can bind to one (a material and its pass).
            std::set<std::uint64_t> referenced;
            for (auto &[name, guid] : materials)
                if (referenced.insert(guid).second)
                    reference(name, guid, false);
            for (const auto &blend : blends.materials)
                reference(blend.layers[0] + "+" + blend.layers[1], blend.guid, false);
            receipt += "]}";
        }
        next.warnings.push_back(
            "Used visual references were remapped in the runtime document only; original authoring data remains "
            "unchanged.");
        next.warnings.push_back(
            "Native private packages pass offline pointer/identity checks; engine loading and appearance remain "
            "unverified.");
        clock.mark("runtime document");
        next.phases = std::move(phases);
        out = std::move(next);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bsp::CandidateAssetIsolationCallback make_candidate_asset_isolation_callback(
    std::shared_ptr<const std::vector<Package>> packages, std::filesystem::path keep)
{
    // ReSearch may also hold VPKs and other unrelated file formats. The snapshot is
    // immutable, so its RPAK subset is selected once here, not copied on every compile.
    if (packages && std::any_of(packages->begin(), packages->end(), [](auto &p) { return p.format != "rpak"; }))
    {
        auto rpaks = std::make_shared<std::vector<Package>>();
        for (const auto &p : *packages)
            if (p.format == "rpak")
                rpaks->push_back(p);
        packages = std::move(rpaks);
    }
    return [packages = std::move(packages), keep = std::move(keep)](const Document &document, std::string_view map_name,
                                            bsp::CandidateAssetIsolationOutput &out, std::string &error,
                                            const std::atomic_bool *cancel) {
        if (cancel && cancel->load())
        {
            error = "Asset isolation cancelled";
            return false;
        }
        // No loaded packages is an empty provider set: every used model/material is reported as not in the
        // loaded packages and keeps its name, instead of the build stopping.
        static const auto none = std::make_shared<const std::vector<Package>>();
        const auto &snapshot = packages ? packages : none;
        std::vector<PhaseTiming> phases;
        PhaseClock clock{phases};
        std::shared_ptr<const std::vector<Package>> complete;
        std::string notice;
        try
        {
            complete = complete_document_providers(document, snapshot, &notice);
        }
        catch (const std::exception &e)
        {
            error = e.what();
            return false;
        }
        clock.mark("providers");
        std::span<const Package> sources(*complete);
        MapDocumentAssetIsolation isolated;
        const bool bind_terrain_blends = out.bind_terrain_blends;
        const auto keep_static = out.keep_static;
        // What the game lacks on this map by itself is part of the ticket below: a mod that is added, removed or turned
        // off changes it.
        out.carried_models = script_models_to_carry(document, installed_model_sources(cancel, std::string(map_name)));
        clock.mark("models the map carries");
        // The assets of an earlier build that read the same are taken back instead of packed again.
        const auto ticket = baked_cache::admit_assets(keep, document, map_name, sources, out, cancel);
        std::string changed;
        const bool kept = baked_cache::load_assets(ticket, document, out, cancel, changed);
        clock.mark("kept assets");
        const auto tell = [&](bsp::CandidateAssetIsolationOutput &to) {
            if (notice.empty())
                return;
            to.warnings.push_back(notice);
            to.alerts.push_back(notice);
        };
        if (kept)
        {
            tell(out);
            out.phases = std::move(phases);
            return true;
        }
        if (!isolate_document_assets(document, map_name, sources, isolated, error, cancel, bind_terrain_blends,
                                     &keep_static, out.cubemap_projections, out.carried_models))
            return false;
        clock.mark("document assets").parts = std::move(isolated.phases);
        bsp::CandidateAssetIsolationOutput next;
        next.bind_terrain_blends = bind_terrain_blends;
        next.runtime_document = std::move(isolated.runtime_document);
        next.reclassed = std::move(isolated.reclassed);
        next.script_models = std::move(isolated.script_models);
        next.warnings = std::move(isolated.warnings);
        next.alerts = std::move(isolated.alerts);
        next.diagnostics = std::move(isolated.diagnostics);
        next.unpacked = std::move(isolated.unpacked);
        next.assets = isolated.assets.identities.size();
        next.projected_shaders = isolated.assets.projected_shaders;
        next.material_dimensions = std::move(isolated.material_dimensions);
        next.surface_only_materials = std::move(isolated.surface_only_materials);
        next.static_prop_models = std::move(isolated.static_prop_models);
        next.model_lighting = std::move(isolated.model_lighting);
        next.model_surfaces = std::move(isolated.model_surfaces);
        next.terrain_blend_providers = std::move(isolated.terrain_blend_providers);
        next.manifest_json = isolated.assets.receipt_json;
        for (auto &file : isolated.assets.files)
            next.files.push_back({map_layout_folder("pakFolder") + file.path, std::move(file.bytes)});
        // Keeping them is no part of the build: a build whose assets could not be kept is still whole.
        std::string unkept;
        if (!baked_cache::store_assets(ticket, document, next, unkept) && !unkept.empty())
            next.warnings.push_back("The packed assets were not kept for the next build: " + unkept + ".");
        clock.mark("keeping the assets");
        tell(next);
        if (!changed.empty())
            next.warnings.push_back(std::move(changed));
        next.phases = std::move(phases);
        out = std::move(next);
        return true;
    };
}
}

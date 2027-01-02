// Original exact-effect planning and SDK-supported initialization output.
#include "formats/package_parts.hpp"
#include "formats/map_particle_precache.hpp"
#include "foundation/map_naming.hpp"
#include "foundation/map_vpk_source.hpp"
#include "formats/map_asset_isolation_pipeline.hpp"
#include "formats/efct.hpp"
#include "formats/material.hpp"
#include "formats/shader.hpp"
#include "formats/companion.hpp"
#include "formats/studio_model.hpp"
#include "formats/rig_profile.hpp"
#include "formats/model_metadata.hpp"
#include "formats/animation_preview.hpp"
#include <string_view>
#include <rapidjson/document.h>
#include <array>
#include <map>
#include <optional>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <sstream>
#include <locale>
namespace rsr::map
{
namespace
{
void need(bool good, const char *why)
{
    if (!good)
        throw Error(why);
}
void need(bool good, const std::string &why)
{
    if (!good)
        throw Error(std::string(why));
}
bool token(std::string_view s, bool dots, std::size_t limit)
{
    if (s.empty() || s.size() > limit || !((s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= 'a' && s[0] <= 'z') || s[0] == '_'))
        return false;
    for (unsigned char c : s)
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' ||
              (dots && c == '.')))
            return false;
    return true;
}
bool effect_name(std::string_view s)
{
    if (s.empty() || s.size() > 1023)
        return false;
    for (unsigned char c : s)
        if (c < 32 || c >= 127 || c == '"' || c == '\\')
            return false;
    return true;
}
std::string normalize_material(std::string value)
{
    value = lower(value);
    std::replace(value.begin(), value.end(), '\\', '/');
    if (value.starts_with("materials/"))
        value.erase(0, 10);
    else if (value.starts_with("material/"))
        value.erase(0, 9);
    for (auto suffix : {".rpak", ".vmt", ".rson"})
        if (value.ends_with(suffix))
        {
            value.resize(value.size() - std::string_view(suffix).size());
            break;
        }
    return value;
}
// Particle shader-family suffixes of native MATL names; an EFCT reference names the family-free material.
constexpr std::string_view particle_material_families[] = {"_ptcu", "_ptcs"};
// Native suffix order for an element's material reference: the exact name, then the element's
// shader family (_ptcs when it draws a trail, else _ptcu), then the other family.
std::array<std::string_view, 3> particle_material_order(const EfctElement &element)
{
    bool trail = false;
    for (const auto &group : element.groups)
        for (const auto &op : group)
            trail |= op.name == "render_sprite_trail";
    return trail ? std::array<std::string_view, 3>{"", particle_material_families[1], particle_material_families[0]}
                 : std::array<std::string_view, 3>{"", particle_material_families[0], particle_material_families[1]};
}
std::string familyless(std::string value)
{
    for (auto suffix : particle_material_families)
        if (value.ends_with(suffix))
        {
            value.resize(value.size() - 5);
            break;
        }
    return value;
}
struct Ref
{
    std::size_t p{}, a{};
    auto operator<=>(const Ref &) const = default;
};
std::uint64_t guid_field(const rapidjson::Document &doc, const char *key)
{
    need(doc.IsObject() && doc.HasMember(key) && doc[key].IsString(), "Shader set dependency metadata is unavailable");
    std::string s = doc[key].GetString();
    need(!s.empty() && s.size() <= 16 && s.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos,
         "Invalid shader set dependency GUID");
    return std::stoull(s, nullptr, 16);
}
void shader_admission(const Package &p, const Asset &a)
{
    need(a.version == 12 && a.header.size == 32, "Particle provider requires S3 SHDR12/header32");
    auto v = p.view();
    v.require(a.header.offset, 32);
    auto h = a.header.offset;
    auto stage = v.u8(h + 8);
    need(stage <= 1 || stage == 255, "Unexpected particle shader stage");
    unsigned count = v.u8(h + 9);
    if (count == 255)
    {
        count = v.u8(h + 10) ? 2 : 1;
        for (unsigned n : {11u, 12u, 15u})
            if (v.u8(h + n))
                count *= 2;
    }
    else
        need(count <= 127, "Invalid shader permutation count");
    need(count <= 255, "Particle shader permutation count exceeds 255");
    auto stride = stage == 1 ? 24u : 16u;
    v.require(a.data.offset, std::uint64_t(count) * stride);
    std::uint64_t bytes = 0;
    for (unsigned i = 0; i < count; ++i)
    {
        auto size = v.u32(a.data.offset + std::uint64_t(i) * stride + 8);
        if (size <= 0x7fffffffu)
        {
            bytes += size;
        }
    }
}
}
void compose_mod_scripts(ParticlePrecachePlan &plan, std::string_view match_script)
{
    plan.files.clear();
    std::string normalized = plan.mod_id;
    std::replace(normalized.begin(), normalized.end(), '.', '_');
    plan.callback_name = "CodeCallback_" + normalized + "_ModInit";
    auto filename = particle_precache_script_filename(plan.mod_id, plan.map_name);
    std::string script =
        "// Original generated particle initialization; providers must already be resident.\n#if SERVER\nglobal "
        "function " +
        plan.callback_name + "\nvoid function " + plan.callback_name +
        "()\n{\n    if ( GetMapName() != " + json_string(plan.map_name) + " )\n        return\n";
    for (auto &model : plan.models)
        script += "    PrecacheModel( $" + json_string(model) + " )\n";
    for (auto &request : plan.effects)
        if (request.server && request.precached)
            script += "    PrecacheParticleSystem( $" + json_string(request.effect_name) + " )\n";
    if (!match_script.empty())
        script += "    ReSourceMatchInit()\n";
    script += "}\n";
    if (!match_script.empty())
        script += std::string(match_script) + "\n";
    script += "#endif\n\n#if CLIENT\nglobal function ClientCodeCallback_" + normalized +
              "_ModInit\nvoid function ClientCodeCallback_" + normalized + "_ModInit()\n{\n";
    if (!plan.models.empty() ||
        std::any_of(plan.effects.begin(), plan.effects.end(),
                    [](const auto &request) { return request.client && request.precached; }))
        script += "    if ( GetMapName() != " + json_string(plan.map_name) + " )\n        return\n";
    for (auto &model : plan.models)
        script += "    PrecacheModel( $" + json_string(model) + " )\n";
    for (auto &request : plan.effects)
        if (request.client && request.precached)
            script += "    PrecacheParticleSystem( $" + json_string(request.effect_name) + " )\n";
    script += "}\n#endif\n\n#if UI\nglobal function UICodeCallback_" + normalized +
              "_ModInit\nvoid function UICodeCallback_" + normalized + "_ModInit()\n{\n}\n#endif\n";
    std::string list =
        "// Original standalone-mod compile list; compose with existing modules.\nWhen: \"SERVER || CLIENT || "
        "UI\"\nScripts:\n[\n    " +
        filename + "\n]\n";
    plan.files.push_back({"scripts/vscripts/" + filename, Bytes(script.begin(), script.end())});
    plan.files.push_back({"scripts/vscripts/scripts.rson", Bytes(list.begin(), list.end())});
    plan.precache_scripts_ready = true;
}
// Which elements of the file play. The file as a whole: all. 1 effect of it (Asset::part): the first element, its
// children and the effects that take over from them. The other effects of the file have nothing to do with it.
static std::vector<bool> played_elements(const EfctDefinition &definition, bool one_effect)
{
    const auto &elements = definition.elements;
    std::vector<bool> played(elements.size(), !one_effect);
    if (!one_effect || elements.empty())
        return played;
    std::vector<std::size_t> open{0};
    const auto reach = [&](std::size_t at) {
        if (at < elements.size() && !played[at])
        {
            played[at] = true;
            open.push_back(at);
        }
    };
    played[0] = true;
    while (!open.empty())
    {
        const auto &element = elements[open.back()];
        open.pop_back();
        for (const auto &child : element.children)
            reach(child.index);
        if (!element.fallback.empty())
            for (std::size_t at = 0; at < elements.size(); ++at)
                if (lower(elements[at].name) == lower(element.fallback))
                    reach(at);
    }
    return played;
}
EfctProviderReferences efct_provider_references(const Package &package, const Asset &asset)
{
    EfctProviderReferences out;
    auto definition = inspect_efct(package, asset);
    std::set<std::vector<std::string>> materials;
    std::set<std::string> models;
    const auto played = played_elements(definition, asset.part != 0);
    for (std::size_t at = 0; at < definition.elements.size(); ++at)
    {
        if (!played[at])
            continue;
        const auto &element = definition.elements[at];
        for (const auto &group : element.groups)
            for (const auto &op : group)
                if (lower(op.name) == "render models" && op.payload.size() >= 256)
                {
                    auto end = std::find(op.payload.begin(), op.payload.begin() + 256, 0);
                    std::string path(op.payload.begin(), end);
                    std::replace(path.begin(), path.end(), '\\', '/');
                    if (!path.empty())
                        models.insert(lower(path));
                }
        if (element.material.empty())
            continue;
        // The native MATL names the planner accepts for this reference: exact, then each shader family.
        auto key = normalize_material(element.material);
        std::vector<std::string> alternatives;
        for (auto suffix : particle_material_order(element))
            alternatives.push_back("material/" + key + std::string(suffix) + ".rpak");
        materials.insert(std::move(alternatives));
    }
    out.materials.assign(materials.begin(), materials.end());
    out.models.assign(models.begin(), models.end());
    return out;
}
bsp::CandidatePrecacheCallback make_candidate_particle_precache_callback(
    std::shared_ptr<const std::vector<Package>> packages, std::string match_script)
{
    need(bool(packages), "Particle provider callback requires an owned immutable package snapshot");
    return [packages = std::move(packages),
            match_script = std::move(match_script)](const Document &document, std::string_view mapname,
                                                    bsp::CandidatePrecacheOutput &output, std::string &error) {
        ParticlePrecachePlan plan;
        std::shared_ptr<const std::vector<Package>> complete;
        std::string notice;
        try
        {
            complete = without_own_build(complete_document_providers(document, packages, &notice), mapname);
        }
        catch (const std::exception &e)
        {
            error = e.what();
            return false;
        }
        if (!plan_particle_precache(document, mapname, bsp::default_map_mod_id(mapname), *complete, plan, error))
            return false;
        if (plan.precache_scripts_ready && !match_script.empty())
            compose_mod_scripts(plan, match_script);
        bsp::CandidatePrecacheOutput staged;
        staged.map_name = plan.map_name;
        staged.mod_id = plan.mod_id;
        staged.effects = plan.effects.size();
        staged.providers_ready = plan.providers_ready;
        staged.scripts_ready = plan.precache_scripts_ready;
        staged.manifest_json = particle_precache_manifest(plan);
        staged.warnings = plan.warnings;
        staged.alerts = plan.alerts;
        if (!notice.empty())
        {
            staged.warnings.push_back(notice);
            staged.alerts.push_back(std::move(notice));
        }
        for (auto &file : plan.files)
            staged.files.push_back({std::move(file.path), std::move(file.bytes)});
        // Incomplete providers withhold only the affected effects' precache calls; plan.alerts name each one.
        output = std::move(staged);
        return true;
    };
}
std::string particle_precache_script_filename(std::string_view mod_id, std::string_view map_name)
{
    std::string identity(mod_id);
    identity.push_back('\0');
    identity.append(map_name);
    auto hash = sha256_hex(
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(identity.data()), identity.size()));
    return "resource_particles_" + hash.substr(0, 24) + ".gnut";
}
bool plan_particle_precache(const Document &document, std::string_view mapname, std::string_view modid,
                            std::span<const Package> packages, ParticlePrecachePlan &out, std::string &error)
{
    error.clear();
    try
    {
        need(map_name_valid(mapname), "Particle plan: " + map_name_problem(mapname));
        need(token(modid, true, 64) && modid.back() != '.' && modid.find("..") == std::string_view::npos,
             "Particle plan requires an SDK-compatible mod ID");
        Editor validator;
        if (!validator.load_document(document, error))
            return false;
        ParticlePrecachePlan result;
        result.map_name = mapname;
        result.mod_id = modid;
        std::map<std::string, std::pair<std::vector<ObjectId>, unsigned>> requests;
        for (auto &e : document.entities)
            if (e.property("classname") == "info_particle_system" ||
                e.property("classname") == "info_particle_system_clientside")
            {
                auto name = e.property("effect_name");
                requests[name].first.push_back(e.id);
                requests[name].second |= e.property("classname") == "info_particle_system"
                                             ? (e.property("ClientSide") == "1" ? 3u : 1u)
                                             : 2u;
            }
        for (auto &[name, entry] : requests)
            result.effects.push_back({name, std::move(entry.first), bool(entry.second & 1), bool(entry.second & 2)});
        // Effects that cannot be precached are kept in the map (their entities are untouched) and reported;
        // only the precache call is withheld, so the generated script never names an asset it cannot resolve.
        std::map<std::string, std::vector<std::string>> withheld;
        // Lookup-only catalogs (never iterated), so hashed containers keep results identical.
        std::unordered_map<std::uint64_t, std::vector<Ref>> guids;
        std::unordered_map<std::string, std::vector<Ref>> names, materials, models;
        std::size_t assets = 0, edges = 0, s3packages = 0, ignored = 0;
        std::uint64_t storage = 0;
        for (std::size_t p = 0; p < packages.size(); ++p)
        {
            auto &package = packages[p];
            if (package.format != "rpak" || package.version != 8)
            {
                ++ignored;
                continue;
            }
            ++s3packages;
            need(bool(package.storage), "Particle providers require actual decoded S3 RPAK8 packages");
            assets += whole_assets(package);
            const auto divided = divided_assets(package);
            storage += package.storage->size();
            for (std::size_t a = 0; a < package.assets.size(); ++a)
            {
                auto &asset = package.assets[a];
                if (!asset.part)
                    edges += asset.dependencies.size();
                if (asset.guid && !asset.part)
                    guids[asset.guid].push_back({p, a});
                if (asset.type == "efct" && (asset.part || !divided.contains(a)))
                    names[asset.name].push_back({p, a});
                if (asset.type == "mdl_")
                {
                    auto key = lower(asset.name);
                    std::replace(key.begin(), key.end(), '\\', '/');
                    models[key].push_back({p, a});
                }
                if (asset.type == "matl")
                {
                    auto name = normalize_material(asset.name);
                    materials[name].push_back({p, a});
                    auto shortname = familyless(name);
                    if (shortname != name)
                        materials[shortname].push_back({p, a});
                }
            }
        }
        std::set<std::string> blockers, usedpackages;
        // Blockers are attributed to the provider being inspected (current) so each effect is judged by its own
        // dependency closure: dependency edges are recorded as they are enqueued.
        std::uint64_t current = 0;
        std::unordered_map<std::uint64_t, std::vector<std::string>> bad;
        std::unordered_map<std::uint64_t, std::vector<std::uint64_t>> blocker_edges;
        std::map<std::string, std::uint64_t> effect_roots;
        auto block = [&](std::string text) {
            if (current)
                bad[current].push_back(text);
            blockers.insert(std::move(text));
        };
        // The chosen game has its own effects as they are and plays them so: a part they name that is nowhere is missing
        // in the game too. It is told, and is no reason to leave the effect out.
        std::set<std::string> gaps;
        const auto own_paks = environment_game_folder() / "paks" / "Win64";
        const auto missing = [&](const Package &owner, const std::string &effect, const std::string &element,
                                 std::string text) {
            std::error_code ec;
            if (std::filesystem::equivalent(owner.path.parent_path(), own_paks, ec) && !ec)
                gaps.insert("Element \"" + element + "\" of the game's own effect \"" + effect + "\": " + text +
                            ". The game plays it without that part.");
            else
                block(std::move(text));
        };
        std::vector<std::pair<std::uint64_t, std::string>> pending;
        // Copies of one GUID in several loaded packages are one asset: the shared canonical copy
        // (canonical_provider). Matches that are different GUIDs stay ambiguous.
        auto canonical = [&](const std::vector<Ref> &refs) -> std::optional<Ref> {
            if (refs.empty())
                return std::nullopt;
            std::vector<LoadedGuidIndex::Ref> copies;
            const auto guid = packages[refs.front().p].assets[refs.front().a].guid;
            for (const auto &r : refs)
            {
                if (packages[r.p].assets[r.a].guid != guid)
                    return std::nullopt;
                copies.push_back({r.p, r.a});
            }
            if (refs.size() == 1)
                return refs.front();
            return refs[canonical_provider(packages, copies)];
        };
        auto enqueue = [&](std::uint64_t guid, std::string type) {
            if (!guid)
                return;
            if (current)
                blocker_edges[current].push_back(guid);
            pending.emplace_back(guid, std::move(type));
        };
        for (auto &request : result.effects)
        {
            auto withhold = [&](std::string text) {
                withheld[request.effect_name].push_back(text);
                block(std::move(text));
            };
            if (!effect_name(request.effect_name))
            {
                withhold("Effect name \"" + request.effect_name +
                         "\" is not an exact printable name without quotes/backslashes");
                continue;
            }
            auto found = names.find(request.effect_name);
            if (found == names.end())
            {
                withhold("Missing EFCT provider for exact effect " + request.effect_name);
                continue;
            }
            auto chosen = canonical(found->second);
            if (!chosen)
            {
                withhold("Ambiguous EFCT providers for exact effect " + request.effect_name);
                continue;
            }
            auto ref = *chosen;
            auto guid = packages[ref.p].assets[ref.a].guid;
            if (!guid)
                withhold("EFCT provider has zero GUID for exact effect " + request.effect_name);
            else
            {
                effect_roots[request.effect_name] = guid;
                enqueue(guid, "efct");
            }
        }
        std::unordered_map<std::uint64_t, std::string> seen;
        struct RigOwner
        {
            const Package *package;
            const Asset *asset;
        };
        std::optional<std::unordered_map<std::uint64_t, std::vector<RigOwner>>> rig_owners;
        // Decoded shader-set metadata and rig skeletons are pure functions of their asset; many materials share
        // one shader set and many animations share one rig, so each is decoded once per plan.
        std::unordered_map<const Asset *, std::string> shader_json_cache;
        auto shader_json = [&](const Package &owner, const Asset &a) -> const std::string & {
            auto it = shader_json_cache.find(&a);
            if (it == shader_json_cache.end())
                it = shader_json_cache.emplace(&a, shader_preview_json(owner, a)).first;
            return it->second;
        };
        std::unordered_map<const Asset *, ModelPreview> rig_cache;
        for (std::size_t cursor = 0; cursor < pending.size(); ++cursor)
        {
            auto [guid, expected] = pending[cursor];
            current = guid;
            auto found = guids.find(guid);
            if (found == guids.end())
            {
                block("Missing dependency provider 0x" + hex64(guid));
                continue;
            }
            auto chosen = canonical(found->second);
            if (!chosen)
            {
                block("Ambiguous dependency providers 0x" + hex64(guid));
                continue;
            }
            auto ref = *chosen;
            auto &package = packages[ref.p];
            auto &asset = package.assets[ref.a];
            if (!expected.empty() && asset.type != expected)
            {
                block("Dependency type mismatch 0x" + hex64(guid) + ": expected " + expected + ", found " + asset.type);
                continue;
            }
            if (seen.contains(guid))
                continue;
            seen.emplace(guid, asset.type);
            result.providers.push_back({guid, asset.type, asset.name, ref.p, ref.a});
            usedpackages.insert(path_text(package.path));
            for (auto dependency : asset.dependencies)
                enqueue(dependency, "");
            try
            {
                if (asset.type == "efct")
                {
                    auto definition = inspect_efct(package, asset);
                    need(definition.name == asset.name, "EFCT decoded name differs from provider catalog");
                    for (auto &element : definition.elements)
                    {
                        for (auto &group : element.groups)
                            for (auto &op : group)
                                if (lower(op.name) == "render models")
                                {
                                    need(op.payload.size() >= 256, "Render models payload lacks the native model path");
                                    auto end = std::find(op.payload.begin(), op.payload.begin() + 256, 0);
                                    need(end != op.payload.begin() + 256, "Render models path is not terminated");
                                    std::string path(op.payload.begin(), end);
                                    std::replace(path.begin(), path.end(), '\\', '/');
                                    need(effect_name(path) && path.starts_with("mdl/") && path.ends_with(".rmdl") &&
                                             path.find("..") == std::string::npos,
                                         "Invalid native particle model path");
                                    auto match = models.find(lower(path));
                                    auto model = match == models.end() ? std::nullopt : canonical(match->second);
                                    need(model.has_value(), "Particle model provider is missing or ambiguous");
                                    auto selected = *model;
                                    enqueue(packages[selected.p].assets[selected.a].guid, "mdl_");
                                    if (std::find(result.models.begin(), result.models.end(), path) ==
                                        result.models.end())
                                        result.models.push_back(path);
                                }
                        if (!element.material.empty())
                        {
                            auto key = normalize_material(element.material);
                            auto match = materials.find(key);
                            if (match == materials.end())
                                match = materials.find(familyless(key));
                            if (match == materials.end())
                            {
                                missing(package, asset.name, element.name,
                                        "Missing material provider for EFCT reference " + element.material);
                                continue;
                            }
                            // The bound copy: the exact name, then the element's shader family, then the other
                            // family (EfctMaterialLibrary::resolve). One GUID in several packages is one asset.
                            std::vector<Ref> unique;
                            for (const auto &r : std::set<Ref>(match->second.begin(), match->second.end()))
                                unique.push_back(r);
                            std::optional<Ref> chosen;
                            bool tiered = false;
                            for (auto suffix : particle_material_order(element))
                            {
                                std::vector<Ref> tier;
                                for (const auto &r : unique)
                                    if (normalize_material(packages[r.p].assets[r.a].name) ==
                                        match->first + std::string(suffix))
                                        tier.push_back(r);
                                if (tier.empty())
                                    continue;
                                chosen = canonical(tier);
                                tiered = true;
                                break;
                            }
                            if (!tiered)
                                chosen = canonical(unique);
                            if (!chosen)
                            {
                                block("Ambiguous material providers for EFCT reference " + element.material);
                                continue;
                            }
                            auto selected = *chosen;
                            enqueue(packages[selected.p].assets[selected.a].guid, "matl");
                        }
                    }
                }
                else if (asset.type == "mdl_")
                {
                    need(asset.version == 10, "Particle model provider requires native MDL10");
                    auto studio = native_model_studio_bytes(package, asset);
                    (void)native_model_profile(asset, studio);
                }
                else if (asset.type == "arig")
                {
                    need(asset.version == 4 && asset.header.size == 40,
                         "Particle model rig requires S3 ARIG4/header40");
                    (void)model_metadata(package, asset);
                }
                else if (asset.type == "aseq")
                {
                    // Every rig's animation list is decoded once per plan, not once per animation dependency.
                    if (!rig_owners)
                    {
                        std::unordered_map<std::uint64_t, std::vector<RigOwner>> index;
                        for (auto &candidate_package : packages)
                            for (auto &candidate : candidate_package.assets)
                                if (candidate.type == "arig")
                                    for (auto animation : model_animation_guids(packages, candidate_package, candidate))
                                    {
                                        auto &owners = index[animation];
                                        if (owners.empty() || owners.back().asset != &candidate)
                                            owners.push_back({&candidate_package, &candidate});
                                    }
                        rig_owners = std::move(index);
                    }
                    auto owners = rig_owners->find(asset.guid);
                    need(owners != rig_owners->end() && !owners->second.empty(),
                         "Particle animation lacks an owning native rig");
                    need(owners->second.size() == 1, "Particle animation has ambiguous owning rigs");
                    const auto &owner = owners->second.front();
                    auto rig = rig_cache.find(owner.asset);
                    if (rig == rig_cache.end())
                        rig = rig_cache.emplace(owner.asset, preview_rig(*owner.package, *owner.asset)).first;
                    (void)inspect_animation(packages, package, asset, rig->second);
                }
                else if (asset.type == "matl")
                {
                    need(asset.version == 15 && asset.header.size == 256,
                         "Particle material provider requires S3 MATL15/header256");
                    package.view().require(asset.data.offset, 16);
                    auto material = material_preview_info(packages, package, asset);
                    need(material.shader_set != 0, "Particle material has no shader set");
                    need(!material.render_states.empty() && material.render_states.size() <= 2,
                         "Particle material native render states are unresolved");
                    for (const auto &state : material.render_states)
                        need(state.targets > 0 && state.targets <= 8,
                             "Particle material native render-state target count is invalid");
                    auto set_provider = guids.find(material.shader_set);
                    auto set_chosen = set_provider == guids.end() ? std::nullopt : canonical(set_provider->second);
                    need(set_chosen.has_value(), "Particle material shader set provider is missing or ambiguous");
                    auto set_ref = *set_chosen;
                    auto &set_asset = packages[set_ref.p].assets[set_ref.a];
                    need(set_asset.type == "shds", "Particle material shader set GUID has wrong provider type");
                    const auto &set_json = shader_json(packages[set_ref.p], set_asset);
                    rapidjson::Document counts;
                    counts.Parse(set_json.data(), set_json.size());
                    need(!counts.HasParseError() && counts.IsObject() && counts.HasMember("resourceCountsKnown") &&
                             counts["resourceCountsKnown"].IsBool() && counts["resourceCountsKnown"].GetBool() &&
                             counts.HasMember("pixelTextures") && counts["pixelTextures"].IsUint() &&
                             counts.HasMember("vertexTextures") && counts["vertexTextures"].IsUint(),
                         "Particle material shader stage texture counts are unverified");
                    auto required =
                        std::uint64_t(counts["pixelTextures"].GetUint()) + counts["vertexTextures"].GetUint();
                    need(
                        required <= 65536 && material.textures.size() >= required,
                        "Particle material texture-handle capacity is smaller than combined shader stage requirements");
                    enqueue(material.shader_set, "shds");
                    enqueue(material.snapshot, "");
                    enqueue(material.texture_animation, "txan");
                    for (auto texture : material.textures)
                        enqueue(texture, "txtr");
                }
                else if (asset.type == "shds")
                {
                    const auto &json = shader_json(package, asset);
                    rapidjson::Document doc;
                    doc.Parse(json.data(), json.size());
                    need(!doc.HasParseError(), "Invalid shader set metadata JSON");
                    auto vertex = guid_field(doc, "vertexShader"), pixel = guid_field(doc, "pixelShader");
                    need(vertex && pixel, "Particle shader set lacks required stage GUIDs");
                    enqueue(vertex, "shdr");
                    enqueue(pixel, "shdr");
                }
                else if (asset.type == "shdr")
                {
                    shader_admission(package, asset);
                    auto why = shader_blocker(package, asset);
                    if (!why.empty())
                        throw Error(why);
                }
                else if (asset.type == "txtr")
                {
                    auto why = rpak_texture_blocker(package, asset);
                    if (!why.empty())
                        throw Error(why);
                }
                else if (companion_type(asset.type))
                {
                    auto companion = inspect_companion(package, asset);
                    if (!companion.blocker.empty())
                        throw Error(companion.blocker);
                    for (auto dependency : companion.dependencies)
                        enqueue(dependency, "");
                }
                else
                    block("Unsupported particle dependency validation profile " + asset.type + "0x" + hex64(guid));
            }
            catch (const std::exception &e)
            {
                block("Provider 0x" + hex64(guid) + " " + asset.type + ": " + e.what());
            }
        }
        current = 0;
        // An effect is precached only when its whole dependency closure resolved.
        for (const auto &[name, root] : effect_roots)
        {
            std::vector<std::uint64_t> stack{root};
            std::unordered_set<std::uint64_t> visited;
            while (!stack.empty())
            {
                auto at = stack.back();
                stack.pop_back();
                if (!visited.insert(at).second)
                    continue;
                if (auto it = bad.find(at); it != bad.end())
                    for (const auto &text : it->second)
                        withheld[name].push_back(text);
                if (auto it = blocker_edges.find(at); it != blocker_edges.end())
                    stack.insert(stack.end(), it->second.begin(), it->second.end());
            }
        }
        for (auto &request : result.effects)
            request.precached = !withheld.contains(request.effect_name);
        result.provider_packages.assign(usedpackages.begin(), usedpackages.end());
        result.blockers.assign(blockers.begin(), blockers.end());
        result.providers_ready = result.blockers.empty();
        if (!result.effects.empty())
            compose_mod_scripts(result, {});
        result.warnings = {
            "Source dependency closure is separate from runtime package residency; precache does not load an RPAK",
            "No original map RPAK is automatically preloaded or duplicated; packaging must supply isolated/native "
            "providers before ModInit",
            "Generated scripts.rson and ModInit callbacks are standalone-mod output; compose existing module "
            "lists/entrypoints instead of replacing them",
            "CPU particle-preview operator admission is not used as an engine-provider capability test"};
        result.warnings.insert(result.warnings.end(), gaps.begin(), gaps.end());
        for (const auto &[name, reasons] : withheld)
        {
            std::set<std::string> unique(reasons.begin(), reasons.end());
            std::string text = "Particle effect \"" + name +
                               "\" stays in the map but is not precached, so it will not show in game:";
            for (const auto &reason : unique)
                text += "\n" + reason;
            result.warnings.push_back(text);
            result.alerts.push_back(std::move(text));
        }
        if (ignored)
        {
            result.warnings.push_back(std::to_string(ignored) +
                                      " non-S3/non-RPAK source packages were excluded from particle provider lookup");
            result.alerts.push_back(result.warnings.back());
        }
        out = std::move(result);
        return true;
    }
    catch (const std::exception &e)
    {
        if (error.empty())
            error = e.what();
        return false;
    }
}
std::string particle_precache_manifest(const ParticlePrecachePlan &p)
{
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << "{\"schema\":\"resource-map-particle-precache-v1\",\"map\":" << json_string(p.map_name)
      << ",\"mod_id\":" << json_string(p.mod_id) << ",\"callback\":" << json_string(p.callback_name)
      << ",\"providers_ready\":" << (p.providers_ready ? "true" : "false")
      << ",\"precache_scripts_ready\":" << (p.precache_scripts_ready ? "true" : "false")
      << ",\"runtime_residency_verified\":false,\"engine_ready\":false,\"effects\":[";
    bool comma = false;
    for (auto &e : p.effects)
    {
        if (comma)
            s << ',';
        comma = true;
        s << "{\"name\":" << json_string(e.effect_name) << ",\"server_precache\":" << (e.server ? "true" : "false")
          << ",\"client_precache\":" << (e.client ? "true" : "false")
          << ",\"precached\":" << (e.precached ? "true" : "false") << ",\"entities\":[";
        for (std::size_t i = 0; i < e.entities.size(); ++i)
        {
            if (i)
                s << ',';
            s << e.entities[i];
        }
        s << "]}";
    }
    s << "],\"models\":[";
    comma = false;
    for (auto &model : p.models)
    {
        if (comma)
            s << ',';
        comma = true;
        s << json_string(model);
    }
    s << "],\"providers\":[";
    comma = false;
    for (auto &r : p.providers)
    {
        if (comma)
            s << ',';
        comma = true;
        s << "{\"guid\":" << json_string(hex64(r.guid)) << ",\"type\":" << json_string(r.type)
          << ",\"name\":" << json_string(r.name) << ",\"package_index\":" << r.package << ",\"asset_index\":" << r.asset
          << '}';
    }
    s << "],\"provider_packages\":[";
    comma = false;
    for (auto &name : p.provider_packages)
    {
        if (comma)
            s << ',';
        comma = true;
        s << json_string(name);
    }
    s << "],\"blockers\":[";
    comma = false;
    for (auto &name : p.blockers)
    {
        if (comma)
            s << ',';
        comma = true;
        s << json_string(name);
    }
    s << "],\"warnings\":[";
    comma = false;
    for (auto &name : p.warnings)
    {
        if (comma)
            s << ',';
        comma = true;
        s << json_string(name);
    }
    s << "],\"files\":[";
    comma = false;
    for (auto &f : p.files)
    {
        if (comma)
            s << ',';
        comma = true;
        s << "{\"path\":" << json_string(f.path) << ",\"bytes\":" << f.bytes.size()
          << ",\"sha256\":" << json_string(sha256_hex(f.bytes)) << '}';
    }
    s << "]}";
    return s.str();
}
}

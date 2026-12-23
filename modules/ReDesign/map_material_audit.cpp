// Original offline material audit. No package decoding or game residency claims.
#include "formats/map_material_audit.hpp"
#include "foundation/map_material_binding.hpp"
#include "modules/ReDesign/map_material_audit_tool_names.hpp"
#include <algorithm>
#include <map>
#include <set>
#include <stdexcept>
#include <unordered_map>

namespace rsr::map
{
namespace
{
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
std::string normalized(std::string_view input)
{
    std::string result(input);
    for (auto &c : result)
    {
        if (c == '\\')
            c = '/';
        if (c >= 'A' && c <= 'Z')
            c = char(c - 'A' + 'a');
    }
    if (result.starts_with("textures/"))
        result.erase(0, 9);
    return result;
}
bool tool(std::string_view name)
{
    return world_material_editor_only(name);
}
struct Index
{
    const MaterialAuditCatalog &source;
    std::unordered_map<std::string, std::vector<const MaterialAuditProvider *>> paths;
    explicit Index(const MaterialAuditCatalog &catalog) : source(catalog)
    {
        for (const auto &item : catalog.providers)
            paths[normalized(item.path)].push_back(&item);
    }
    MaterialAuditEntry assess(std::string name, bool decal) const
    {
        MaterialAuditEntry result;
        result.material = std::move(name);
        result.decal = decal;
        auto finish = [&](MaterialAuditStatus status, std::string detail) {
            result.status = status;
            result.detail = std::move(detail);
            return result;
        };
        auto key = normalized(result.material);
        if (key.empty() || key == "null" ||
            std::all_of(key.begin(), key.end(), [](unsigned char c) { return c == ' ' || c == '\t'; }))
            return finish(MaterialAuditStatus::Unassigned, "No assigned material (empty or NULL placeholder).");
        if (tool(key))
            return finish(
                MaterialAuditStatus::EditorTool,
                "Known embedded editor tool material; no ReSearch provider is required for this audit. This does not "
                "certify compiler behavior for every tool.");
        WorldMaterialBindingPlan plan;
        std::string error;
        std::vector<std::string> names{key};
        if (!plan_world_material_bindings(names, plan, error))
        {
            // Native decal shader-family selection is not the world _wldc contract.
            // Do not falsely classify an otherwise valid non-world family as missing.
            if (decal)
            {
                bool clean =
                    !key.empty() && key.front() != '/' && key.back() != '/' && key.find("//") == key.npos &&
                    std::all_of(key.begin(), key.end(), [](unsigned char c) {
                        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '/';
                    });
                if (clean)
                    return finish(
                        MaterialAuditStatus::DecalUnverified,
                        "Decal material family lookup is not validated; not classified as missing by the "
                        "world-material audit.");
            }
            return finish(MaterialAuditStatus::InvalidName, error);
        }
        result.required_path = plan.requirements.front().asset_path;
        result.required_guid = plan.requirements.front().guid;
        if (!source.packages_loaded)
            return finish(MaterialAuditStatus::Unknown,
                          "No ReSearch packages loaded; provider availability is unknown, not missing.");
        if (!source.ready)
            return finish(MaterialAuditStatus::Unknown,
                          "ReSearch catalog is indexing or unavailable; scan again when it is ready.");
        if (decal)
            return finish(
                MaterialAuditStatus::DecalUnverified,
                "This is a decal-layer slot. The world shader binding contract does not establish decal compatibility; "
                "no missing-provider inference was made.");
        auto found = paths.find(result.required_path);
        if (found == paths.end())
            return finish(MaterialAuditStatus::MissingProvider,
                          "Exact world material provider is absent from the currently loaded ReSearch snapshot.");
        // Copies of one GUID in several loaded packages are one asset (the shared canonical copy);
        // only providers of this exact path that disagree on the GUID are ambiguous.
        if (std::any_of(found->second.begin(), found->second.end(),
                        [&](const MaterialAuditProvider *p) { return p->guid != found->second.front()->guid; }))
            return finish(MaterialAuditStatus::AmbiguousProvider,
                          "Loaded providers of this exact material path have different GUIDs.");
        const auto &provider = *found->second.front();
        if (provider.guid != result.required_guid || !provider.guid)
            return finish(MaterialAuditStatus::MetadataBlocked,
                          "Loaded material path does not have the exact expected native GUID.");
        if (!provider.blocker.empty())
            return finish(MaterialAuditStatus::MetadataBlocked, provider.blocker);
        if (!provider.dependency_blocker.empty())
            return finish(MaterialAuditStatus::MetadataBlocked, provider.dependency_blocker);
        if (provider.missing_dependencies || provider.ambiguous_dependencies)
            return finish(MaterialAuditStatus::MissingDependencies,
                          "Direct dependencies unavailable: " + std::to_string(provider.missing_dependencies) +
                              " missing, " + std::to_string(provider.ambiguous_dependencies) + " ambiguous.");
        return finish(MaterialAuditStatus::Available,
                      "Exact offline provider: " + provider.package +
                          ". Runtime residency and transitive/stream dependencies are not established by this scan.");
    }
};
struct Targets
{
    std::set<std::pair<ObjectId, std::size_t>> faces, slots;
    std::set<ObjectId> objects;
};
Targets targets(const Document &document, const MaterialAuditReport &report, std::span<const std::size_t> entries)
{
    need(report.complete, "Material audit is incomplete; scan again");
    std::unordered_map<ObjectId, const Brush *> brushes;
    std::unordered_map<ObjectId, const TerrainMesh *> terrains;
    for (auto &entity : document.entities)
        for (auto &brush : entity.brushes)
            need(brushes.emplace(brush.id, &brush).second, "Duplicate brush identity in audit document");
    for (auto &terrain : document.terrains)
        need(terrains.emplace(terrain.id, &terrain).second, "Duplicate terrain identity in audit document");
    Targets out;
    std::set<std::size_t> seen;
    for (auto index : entries)
    {
        need(index < report.entries.size() && seen.insert(index).second, "Invalid or duplicate material audit row");
        const auto &entry = report.entries[index];
        for (auto ref : entry.faces)
        {
            auto found = brushes.find(ref.brush_id);
            need(found != brushes.end() && ref.face_index < found->second->faces.size(),
                 "Material audit face no longer exists");
            const auto &face = found->second->faces[ref.face_index];
            need(face.material == entry.material && out.faces.emplace(ref.brush_id, ref.face_index).second,
                 "Material audit face changed or was duplicated");
            out.objects.insert(ref.brush_id);
        }
        for (auto ref : entry.terrain_slots)
        {
            auto found = terrains.find(ref.terrain);
            need(found != terrains.end() && ref.slot < found->second->materials.size(),
                 "Material audit terrain slot no longer exists");
            const auto &terrain = *found->second;
            need((terrain.kind == TerrainMeshKind::Decal) == entry.decal, "Material audit terrain role changed");
            const auto &slot = terrain.materials[ref.slot];
            need(slot == entry.material && out.slots.emplace(ref.terrain, ref.slot).second,
                 "Material audit terrain slot changed or was duplicated");
            out.objects.insert(ref.terrain);
        }
    }
    need(!out.objects.empty(), "Selected material rows contain no face or terrain references");
    return out;
}
void revision(const Editor &editor, const MaterialAuditReport &report, std::uint64_t catalog)
{
    need(report.document_revision == editor.revision() && report.catalog_revision == catalog,
         "Material audit is stale; scan the current document and catalog again");
}
void copy_budget(const Document &document)
{
    std::size_t bytes = sizeof(Document);
    auto add = [&](std::size_t count, std::size_t size) {
        need(count <= (Editor::history_budget - bytes) / size,
             "Material repair document exceeds the editor history budget");
        bytes += count * size;
    };
    add(document.entities.size(), sizeof(Entity));
    add(document.terrains.size(), sizeof(TerrainMesh));
    for (const auto &entity : document.entities)
    {
        add(entity.properties.size(), sizeof(std::pair<std::string, std::string>));
        for (const auto &[key, value] : entity.properties)
        {
            add(key.size(), 1);
            add(value.size(), 1);
        }
        add(entity.brushes.size(), sizeof(Brush));
        for (const auto &brush : entity.brushes)
        {
            add(brush.faces.size(), sizeof(Face));
            for (const auto &face : brush.faces)
                add(face.material.size(), 1);
        }
    }
    for (const auto &mesh : document.terrains)
    {
        add(mesh.vertices.size(), sizeof(TerrainVertex));
        add(mesh.triangles.size(), sizeof(TerrainTriangle));
        add(mesh.materials.size(), sizeof(std::string));
        for (const auto &material : mesh.materials)
            add(material.size(), 1);
    }
}
}
const char *material_audit_status_label(MaterialAuditStatus status)
{
    switch (status)
    {
    case MaterialAuditStatus::Unassigned:
        return "Unassigned";
    case MaterialAuditStatus::InvalidName:
        return "Invalid name";
    case MaterialAuditStatus::MissingProvider:
        return "Provider unavailable";
    case MaterialAuditStatus::AmbiguousProvider:
        return "Ambiguous provider";
    case MaterialAuditStatus::MissingDependencies:
        return "Dependencies unavailable";
    case MaterialAuditStatus::MetadataBlocked:
        return "Metadata blocked";
    case MaterialAuditStatus::Unknown:
        return "Unknown";
    case MaterialAuditStatus::Available:
        return "Offline provider found";
    case MaterialAuditStatus::EditorTool:
        return "Editor tool";
    case MaterialAuditStatus::DecalUnverified:
        return "Decal role unverified";
    }
    return "Unknown";
}
bool material_audit_problem(MaterialAuditStatus status)
{
    return status == MaterialAuditStatus::Unassigned || status == MaterialAuditStatus::InvalidName ||
           status == MaterialAuditStatus::MissingProvider || status == MaterialAuditStatus::AmbiguousProvider ||
           status == MaterialAuditStatus::MissingDependencies || status == MaterialAuditStatus::MetadataBlocked;
}
bool scan_material_audit(const Document &document, std::uint64_t revision, const MaterialAuditCatalog &catalog,
                         MaterialAuditReport &output, std::string &error)
{
    try
    {
        Index index(catalog);
        MaterialAuditReport next;
        next.document_revision = revision;
        next.catalog_revision = catalog.revision;
        std::map<std::pair<std::string, bool>, std::size_t> rows;
        auto row = [&](const std::string &name, bool decal) -> MaterialAuditEntry & {
            auto key = std::make_pair(name, decal);
            auto found = rows.find(key);
            if (found != rows.end())
                return next.entries[found->second];
            auto n = next.entries.size();
            rows.emplace(std::move(key), n);
            next.entries.push_back(index.assess(name, decal));
            return next.entries.back();
        };
        for (const auto &entity : document.entities)
        {
            for (const auto &brush : entity.brushes)
                for (std::size_t face = 0; face < brush.faces.size(); ++face)
                {
                    row(brush.faces[face].material, false).faces.push_back({brush.id, face});
                    ++next.face_count;
                }
        }
        for (const auto &mesh : document.terrains)
            for (std::size_t slot = 0; slot < mesh.materials.size(); ++slot)
            {
                row(mesh.materials[slot], mesh.kind == TerrainMeshKind::Decal).terrain_slots.push_back({mesh.id, slot});
                ++next.terrain_slot_count;
            }
        next.complete = true;
        output = std::move(next);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool select_material_audit(Editor &editor, const MaterialAuditReport &report, std::span<const std::size_t> entries,
                           std::uint64_t catalog, std::string &error)
{
    try
    {
        revision(editor, report, catalog);
        auto selected = targets(editor.document(), report, entries);
        std::vector<ObjectId> ids(selected.objects.begin(), selected.objects.end());
        return editor.select_many(ids, error);
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool repair_material_audit(Editor &editor, const MaterialAuditReport &report, std::span<const std::size_t> entries,
                           std::string replacement, const MaterialAuditCatalog &catalog, std::string &error)
{
    try
    {
        revision(editor, report, catalog.revision);
        Index index(catalog);
        auto assessed = index.assess(replacement, false);
        need(assessed.status == MaterialAuditStatus::Available || assessed.status == MaterialAuditStatus::EditorTool,
             "Replacement requires an exact available world provider or a known editor tool material");
        replacement = normalized(replacement);
        for (auto row : entries)
        {
            need(row < report.entries.size(), "Invalid material audit repair row");
            need(!report.entries[row].decal,
                 "Decal material repair requires its own validated shader-role workflow; this world repair refuses it");
        }
        auto selected = targets(editor.document(), report, entries);
        copy_budget(editor.document());
        auto next = editor.document();
        bool changed = false;
        for (auto &entity : next.entities)
            for (auto &brush : entity.brushes)
                for (std::size_t face = 0; face < brush.faces.size(); ++face)
                    if (selected.faces.contains({brush.id, face}))
                    {
                        changed |= brush.faces[face].material != replacement;
                        brush.faces[face].material = replacement;
                    }
        for (auto &terrain : next.terrains)
            for (std::size_t slot = 0; slot < terrain.materials.size(); ++slot)
                if (selected.slots.contains({terrain.id, slot}))
                {
                    changed |= terrain.materials[slot] != replacement;
                    terrain.materials[slot] = replacement;
                }
        if (!changed)
        {
            error.clear();
            return false;
        }
        return editor.apply_document(std::move(next), error);
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
namespace
{
// Same spelling rules as the audit: lower case, forward slashes, no textures/ prefix.
std::string editor_role_key(std::string_view input)
{
    std::string name(input);
    for (auto &c : name)
        c = c == '\\' ? '/' : (c >= 'A' && c <= 'Z') ? char(c - 'A' + 'a') : c;
    if (name.starts_with("textures/"))
        name.erase(0, 9);
    return name;
}
}
bool world_material_placeholder(std::string_view input)
{
    // Document format placeholders: what a new brush face or terrain mesh carries before a material is chosen.
    const auto name = editor_role_key(input);
    return name == editor_role_key(Face{}.material) || name == editor_role_key(terrain_default_material);
}
std::string world_material_tool_name(std::string_view input)
{
    const auto name = editor_role_key(input);
    // The editor's embedded tool surfaces, and their short "<folder>/<leaf>" aliases ("tools/tools<leaf>").
    const auto &tools = detail::material_audit_tool_names;
    if (std::find(tools.begin(), tools.end(), name) != tools.end())
        return name;
    const auto slash = name.rfind('/');
    if (slash == std::string::npos || slash + 1 == name.size() || name.find('/') != slash)
        return {};
    auto alias = "tools/tools" + name.substr(slash + 1);
    return std::find(tools.begin(), tools.end(), alias) != tools.end() ? alias : std::string{};
}
bool world_material_editor_only(std::string_view input)
{
    return world_material_placeholder(input) || !world_material_tool_name(input).empty();
}
}

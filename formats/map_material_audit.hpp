#pragma once
#include "formats/map_document.hpp"
#include <span>

namespace rsr::map
{
enum class MaterialAuditStatus
{
    Unassigned,
    InvalidName,
    MissingProvider,
    AmbiguousProvider,
    MissingDependencies,
    MetadataBlocked,
    Unknown,
    Available,
    EditorTool,
    DecalUnverified
};
struct MaterialAuditProvider
{
    std::string path, package, blocker, dependency_blocker;
    std::uint64_t guid{};
    std::size_t missing_dependencies{}, ambiguous_dependencies{};
};
struct MaterialAuditCatalog
{
    std::uint64_t revision{};
    bool packages_loaded{}, ready{};
    std::span<const MaterialAuditProvider> providers;
};
struct TerrainMaterialRef
{
    ObjectId terrain{};
    std::size_t slot{};
};
struct MaterialAuditEntry
{
    std::string material, detail, required_path;
    std::uint64_t required_guid{};
    MaterialAuditStatus status{};
    bool decal{};
    std::vector<FaceRef> faces;
    std::vector<TerrainMaterialRef> terrain_slots;
};
struct MaterialAuditReport
{
    std::uint64_t document_revision{}, catalog_revision{};
    std::vector<MaterialAuditEntry> entries;
    std::size_t face_count{}, terrain_slot_count{};
    bool complete{};
};
const char *material_audit_status_label(MaterialAuditStatus);
bool material_audit_problem(MaterialAuditStatus);
// Surface materials that are editor roles, not game assets: the document formats' own unassigned placeholders
// (default brush face material, terrain default) and the editor's embedded tool surfaces. They never need a
// game package provider, are never asset problems and never block a build.
bool world_material_editor_only(std::string_view name);
// The embedded tool surface a name stands for ("common/clip" is "tools/toolsclip"); empty for anything else.
std::string world_material_tool_name(std::string_view name);
// The unassigned placeholders alone (no material chosen yet). The compiler draws such faces with the game's
// missing-material look, so builds report them even though they need no package provider.
bool world_material_placeholder(std::string_view name);
bool scan_material_audit(const Document &, std::uint64_t revision, const MaterialAuditCatalog &, MaterialAuditReport &,
                         std::string &error);
bool select_material_audit(Editor &, const MaterialAuditReport &, std::span<const std::size_t> entries,
                           std::uint64_t current_catalog_revision, std::string &error);
bool repair_material_audit(Editor &, const MaterialAuditReport &, std::span<const std::size_t> entries,
                           std::string replacement, const MaterialAuditCatalog &, std::string &error);
struct MapMaterialAuditState
{
    MaterialAuditReport report;
    std::vector<std::size_t> selected;
    std::string status, replacement;
    bool scanned{}, issues_only{true};
};
enum class MaterialAuditAction
{
    None,
    Selected,
    Repaired
};
MaterialAuditAction draw_map_material_audit_panel(Editor &, MapMaterialAuditState &,
                                                  const std::string &selected_material);
void test_map_material_audit();
}

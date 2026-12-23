// Original regression checks for precise offline material diagnosis and repair.
#include "formats/map_material_audit.hpp"
#include "foundation/map_material_binding.hpp"
#include <algorithm>
#include <stdexcept>

namespace rsr::map
{
namespace
{
void check_audit(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
MaterialAuditProvider provider(std::string material)
{
    WorldMaterialBindingPlan plan;
    std::string error;
    std::vector<std::string> names{material};
    check_audit(plan_world_material_bindings(names, plan, error), error.c_str());
    return {plan.requirements[0].asset_path, "fixture/provider.rpak", {}, {}, plan.requirements[0].guid, 0, 0};
}
const MaterialAuditEntry &entry(const MaterialAuditReport &report, std::string_view material)
{
    auto found = std::find_if(report.entries.begin(), report.entries.end(),
                              [&](const auto &item) { return item.material == material && !item.decal; });
    check_audit(found != report.entries.end(), "Material audit fixture entry missing");
    return *found;
}
std::size_t row(const MaterialAuditReport &report, std::string_view material)
{
    return std::size_t(&entry(report, material) - report.entries.data());
}
}
void test_map_material_audit()
{
    Editor editor;
    std::string error;
    auto brush = editor.add_box({0, 0, 0}, {64, 64, 64}, "NULL");
    check_audit(brush != 0, "Cannot prepare material audit brush");
    auto doc = editor.document();
    doc.entities[0].brushes[0].faces[0].material = "world/good";
    doc.entities[0].brushes[0].faces[1].material = "world/absent";
    auto mesh = make_flat_terrain_grid(1, 1, 16, "textures/NULL");
    check_audit(editor.load_document(doc, error) && editor.add_terrain(mesh, error) != 0, error.c_str());
    check_audit(editor.load_document(editor.document(), error), error.c_str());
    const auto original = editor.document();
    auto providers = std::vector<MaterialAuditProvider>{provider("world/good")};
    MaterialAuditCatalog catalog{7, true, true, providers};
    MaterialAuditReport report;
    check_audit(scan_material_audit(editor.document(), editor.revision(), catalog, report, error), error.c_str());
    check_audit(report.complete && report.face_count == 6 && report.terrain_slot_count == 1,
                "Material audit lost exact reference counts");
    check_audit(entry(report, "NULL").status == MaterialAuditStatus::Unassigned &&
                    entry(report, "NULL").faces.size() == 4 &&
                    entry(report, "textures/NULL").status == MaterialAuditStatus::Unassigned,
                "NULL material assignments were not identified");
    check_audit(entry(report, "world/good").status == MaterialAuditStatus::Available &&
                    entry(report, "world/absent").status == MaterialAuditStatus::MissingProvider,
                "Exact world provider lookup failed");
    std::vector<std::size_t> chosen{row(report, "NULL"), row(report, "textures/NULL")};
    const auto revision = editor.revision();
    check_audit(select_material_audit(editor, report, chosen, 7, error) && editor.revision() == revision &&
                    !editor.can_undo() && editor.selection().size() == 2,
                "Material audit selection edited the document or lost brush/terrain identities");
    auto forged = report;
    forged.entries[chosen[0]].faces[0].face_index = 999;
    const auto selection = editor.selection();
    check_audit(!select_material_audit(editor, forged, chosen, 7, error) && editor.selection() == selection &&
                    !editor.can_undo(),
                "Invalid material face selection was not atomic");
    check_audit(!repair_material_audit(editor, forged, chosen, "common/nodraw", catalog, error) &&
                    editor.revision() == revision,
                "Invalid material face repair edited document");
    check_audit(!repair_material_audit(editor, report, chosen, "world/absent", catalog, error) &&
                    editor.revision() == revision,
                "Unavailable replacement provider admitted");
    check_audit(!repair_material_audit(editor, report, chosen, "world/good_rgdu", catalog, error) &&
                    editor.revision() == revision,
                "Unsupported world shader family admitted");
    check_audit(repair_material_audit(editor, report, chosen, "common/nodraw", catalog, error), error.c_str());
    const auto &repaired = editor.document();
    check_audit(repaired.entities[0].brushes[0].faces[0].material == "world/good" &&
                    repaired.entities[0].brushes[0].faces[1].material == "world/absent" &&
                    repaired.entities[0].brushes[0].faces[2].material == "common/nodraw" &&
                    repaired.terrains[0].materials[0] == "common/nodraw",
                "Material repair changed unrelated faces or failed terrain slot");
    check_audit(!repair_material_audit(editor, report, chosen, "common/clip", catalog, error),
                "Stale document audit repair admitted");
    check_audit(editor.undo() && !editor.can_undo() &&
                    editor.document().entities[0].brushes[0].faces[2].material == "NULL" &&
                    editor.document().terrains[0].materials[0] == "textures/NULL",
                "Mixed material repair was not exactly one undo step");
    check_audit(!select_material_audit(editor, report, chosen, 8, error), "Stale catalog audit selection admitted");
    auto diagnostics = original;
    auto &faces = diagnostics.entities[0].brushes[0].faces;
    faces[0].material = "world/good";
    faces[1].material = "world/dependencies";
    faces[2].material = "world/ambiguous";
    faces[3].material = "world/blocked";
    faces[4].material = "../invalid";
    faces[5].material = "tools/toolsclip_human";
    providers.push_back(provider("world/dependencies"));
    providers.back().missing_dependencies = 2;
    providers.push_back(provider("world/ambiguous"));
    providers.push_back(providers.back());
    providers.back().guid ^= 1; // same path, different GUID: ambiguous (identical copies are one asset)
    providers.push_back(provider("world/blocked"));
    providers.back().dependency_blocker = "bounded metadata refusal";
    catalog.providers = providers;
    check_audit(scan_material_audit(diagnostics, 42, catalog, report, error), error.c_str());
    check_audit(entry(report, "world/dependencies").status == MaterialAuditStatus::MissingDependencies &&
                    entry(report, "world/ambiguous").status == MaterialAuditStatus::AmbiguousProvider &&
                    entry(report, "world/blocked").status == MaterialAuditStatus::MetadataBlocked &&
                    entry(report, "../invalid").status == MaterialAuditStatus::InvalidName &&
                    entry(report, "tools/toolsclip_human").status == MaterialAuditStatus::EditorTool,
                "Material issue categories were conflated");
    catalog.packages_loaded = false;
    check_audit(scan_material_audit(diagnostics, 42, catalog, report, error) &&
                    entry(report, "world/good").status == MaterialAuditStatus::Unknown &&
                    entry(report, "tools/toolsclip_human").status == MaterialAuditStatus::EditorTool,
                "No ReSearch snapshot falsely labeled materials missing");
    catalog.packages_loaded = true;
    catalog.ready = false;
    check_audit(scan_material_audit(diagnostics, 42, catalog, report, error) &&
                    entry(report, "world/good").status == MaterialAuditStatus::Unknown,
                "Pending ReSearch catalog falsely labeled materials missing");
    catalog.ready = true;
    auto wrong_identity = providers;
    wrong_identity[0].guid = 1;
    catalog.providers = wrong_identity;
    check_audit(scan_material_audit(diagnostics, 42, catalog, report, error) &&
                    entry(report, "world/good").status == MaterialAuditStatus::MetadataBlocked,
                "Mismatched provider GUID was not diagnosed");
    catalog.providers = providers;
    diagnostics.terrains[0].kind = TerrainMeshKind::Decal;
    diagnostics.terrains[0].materials[0] = "world/decal_rgdu";
    check_audit(scan_material_audit(diagnostics, 42, catalog, report, error), error.c_str());
    auto decal =
        std::find_if(report.entries.begin(), report.entries.end(), [](const auto &item) { return item.decal; });
    check_audit(decal != report.entries.end() && decal->status == MaterialAuditStatus::DecalUnverified,
                "World audit inferred missing decal shader compatibility");
    diagnostics.terrains[0].materials.clear();
    for (unsigned i = 0; i < 4097; ++i)
        diagnostics.terrains[0].materials.push_back("world/material_" + std::to_string(i));
    check_audit(scan_material_audit(diagnostics, 99, catalog, report, error) && report.document_revision == 99 &&
                    report.entries.size() >= 4097,
                "Audit refused a large terrain material list");
    Editor batch;
    auto first = batch.add_box({0, 0, 0}, {16, 16, 16});
    auto second = batch.add_point_entity("info_player_start", {0, 0, 32});
    batch.select(first);
    const auto batch_revision = batch.revision();
    const auto old_selection = batch.selection();
    const std::array<ObjectId, 2> bad_ids{first, max_object_id};
    check_audit(!batch.select_many(bad_ids, error) && batch.selection() == old_selection &&
                    batch.revision() == batch_revision,
                "Missing bulk selection ID partially changed the current selection");
    const std::array<ObjectId, 2> duplicate{first, first};
    check_audit(!batch.select_many(duplicate, error) && batch.selection() == old_selection,
                "Duplicate bulk selection IDs were silently admitted");
    const std::array<ObjectId, 2> wanted{second, first};
    check_audit(batch.select_many(wanted, error) && batch.selection() == std::vector<ObjectId>{second, first} &&
                    batch.revision() == batch_revision,
                "Bulk selection lost order or created a document edit");
    check_audit(batch.select_many({}, error) && batch.selection().empty() && batch.revision() == batch_revision,
                "Empty bulk selection did not clear without editing the document");
}
}

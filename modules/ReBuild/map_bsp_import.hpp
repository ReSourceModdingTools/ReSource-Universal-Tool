#pragma once
// Original compiled-world recovery into editable native mesh objects.
#include "formats/map_document.hpp"
#include "modules/ReBuild/map_bsp_import_render.hpp"
#include <filesystem>
namespace rsr::map
{
struct BspImportReport
{
    std::uint32_t version{}, revision{};
    std::size_t source_bytes{}, meshes{}, vertices{}, triangles{}, degenerate_triangles{}, entities{},
        omitted_submodel_meshes{};
    std::string source_sha256;
    std::vector<std::string> warnings;
};
// First input profile: internal, uncompressed Titanfall2 rBSP37 world meshes.
// Shared budgets (MapImportBudgets) are unbounded unless RESOURCE_MAP_IMPORT_MAX_* sets a cap.
// Recovered render surfaces are not original brush solids or source collision.
bool import_titanfall2_bsp(std::span<const std::uint8_t>, Document &, BspImportReport &, std::string &,
                           BspImportRenderAttributes *render_attributes = nullptr);
bool load_titanfall2_bsp(const std::filesystem::path &, Document &, BspImportReport &, std::string &,
                         BspImportRenderAttributes *render_attributes = nullptr);
// Respawn retail Apex Legends S3 rBSP47: header-only .bsp with sibling
// <map>.bsp.%04x.bsp_lump files (or internal lumps), <map>_*.ent partitions.
bool is_apex_s3_bsp(const std::filesystem::path &);
bool load_apex_s3_bsp(const std::filesystem::path &, Document &, BspImportReport &, std::string &);
// Entities, partitions and static props only (no geometry, collision or lighting) from an Apex S3 rBSP47 map.
bool load_apex_s3_bsp_entities(const std::filesystem::path &, Document &, std::string &);
int run_map_bsp_import_cli(const std::vector<std::string> &);
void test_map_bsp_import();
}

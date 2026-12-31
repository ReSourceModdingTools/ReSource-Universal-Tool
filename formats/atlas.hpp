#pragma once
#include "foundation/core.hpp"
#include <functional>
namespace rsr
{
enum class AtlasMode
{
    ui,
    particles
};
// The largest 2D texture edge D3D11 accepts (D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION; atlas.cpp asserts the match).
inline constexpr unsigned atlas_dimension_limit = 16384;
// UI images the game can hold at the same time, over all loaded sheets.
constexpr unsigned atlas_ui_capacity(bool expanded)
{
    return expanded ? 32768 : 8192;
}
// The plugin that raises it, as in its plugin.json (plugins/s3-atlas-limit).
struct UiImageLimitPlugin
{
    static constexpr const char *label = "UI Image Limit";
    static constexpr const char *file = "resource_s3_atlas_limit.dll";
};
struct AtlasOptions
{
    AtlasMode mode = AtlasMode::ui;
    // Automatic sizing grows the sheet only as far as the sources need; the default cap is the device limit.
    unsigned size = 0, maximum = atlas_dimension_limit, padding = 4, extrusion = 4;
    unsigned custom_width = 0, custom_height = 0;
    float duration = 1;
    bool srgb = true, loop = true, expanded_ui_registry = false;
    unsigned existing_ui_entries = 0;
    bool operator==(const AtlasOptions &) const = default;
};
struct AtlasImage
{
    std::string name;
    fs::path source;
    unsigned width = 0, height = 0;
    Bytes rgba;
};
struct AtlasRect
{
    unsigned input = 0, x = 0, y = 0, width = 0, height = 0;
};
struct AtlasResult
{
    AtlasOptions options;
    unsigned width = 0, height = 0;
    std::vector<AtlasImage> images;
    std::vector<AtlasRect> rects;
    Bytes rgba;
    double occupancy = 0;
};
using AtlasProgress = std::function<void(unsigned, unsigned, std::string_view)>;
std::vector<AtlasImage> load_atlas_images(const std::vector<fs::path> &, AtlasProgress = {});
AtlasResult create_atlas(std::vector<AtlasImage>, AtlasOptions = {});
Bytes atlas_dds(unsigned width, unsigned height, std::span<const std::uint8_t> rgba, bool srgb, unsigned layers = 1);
std::string atlas_metadata(const AtlasResult &, std::string_view name);
void export_atlas(const AtlasResult &, const fs::path &new_directory, std::string_view name,
                  std::vector<OutputFile> companions = {});
// A saved sheet, read from the .atlas.json that export_atlas writes: its settings and images, ready to edit again.
struct SavedAtlas
{
    AtlasOptions options;
    std::string name;
    std::vector<fs::path> sources; // the image files in the order of the sheet, each once
    std::vector<std::string> names; // the name of each file's image
    std::vector<std::string> missing; // images whose file is gone
};
SavedAtlas open_atlas(const fs::path &file);
int run_atlas_cli(const std::vector<std::string> &);
void test_atlas();
}

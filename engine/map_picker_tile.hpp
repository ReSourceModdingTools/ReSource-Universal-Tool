#pragma once
// The picker tile every ReBuild picker grid draws (entities, NPCs, triggers, models, materials, presets), shared with
// other modules' pickers (ReDirect). Sizes come from the shared picker tile size (rsr/map_asset_browser.hpp).
#include <functional>
#include "engine/ui_kit.hpp"

namespace rsr::map
{
// Image tiles reserve 2 caption lines so names wrap under a full-size image; longer names wrap further (ui kit).
inline constexpr int map_picker_caption_lines = 2;
float map_picker_tile_height(float edge, int caption_lines = map_picker_caption_lines);
// Columns of square tiles of this edge that fit the current content width.
int map_picker_tile_columns(float edge);
// Image tile with caption under it and the selection frame. Returns true when clicked. failed: the image cannot be
// made (red frame, warning icon; the caller's tooltip says why). large: an image made for the hover preview's size.
bool map_picker_image_tile(const char *id, ImTextureRef texture, bool has_texture, const char *caption, bool selected,
                           float edge, rsr::ui::Icon fallback = rsr::ui::Icon::Image, bool slash = false,
                           int caption_lines = map_picker_caption_lines, bool failed = false,
                           const std::function<ImTextureRef(float)> &large = {});
} // namespace rsr::map

#pragma once
// Shared ReBuild tool-panel kit: compact rows, asset pickers that open the loaded catalog
// with thumbnails, and viewport handles. Every Tools-tab panel builds on these.
// Text sizes come only from ui_kit; ranges come from the data each caller passes in.
// Loads the packages every map shares so pickers have a catalog without a map open. True while loading.
namespace preset_pool
{
bool ensure_game_catalog();
}
namespace tool_kit
{
// Caption band of a whole grid: the most lines any of its captions wraps into (at least tile_caption_lines), so every
// tile of the grid keeps the same image size and row height whatever its name.
template <class Captions>
int grid_caption_lines(const Captions &captions, float edge)
{
    int lines = tile_caption_lines;
    for (const auto &c : captions)
        lines = std::max(lines, kit::thumb_caption_lines(c.c_str(), edge));
    return lines;
}
}

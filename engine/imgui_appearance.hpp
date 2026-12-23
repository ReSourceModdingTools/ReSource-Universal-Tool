#pragma once
#include <imgui.h>
#include <string_view>
namespace rsr
{
// Register after the application's initial palette and before first INI load.
void appearance_register();
void appearance_begin_frame();
void draw_appearance_settings();
ImVec4 appearance_asset_color(std::string_view raw_type, bool vpk = false);
void appearance_table_headers();
void appearance_table_row();
void appearance_table_hover();
}

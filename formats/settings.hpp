#pragma once
#include "foundation/core.hpp"
#include <array>
#include <optional>
#include <span>
#include <variant>
#include "foundation/runtime_settings.hpp"

namespace rsr
{
enum class Theme
{
    dark,
    light,
    custom
};
enum class AssetFamily : unsigned
{
    other,
    models,
    textures,
    animations,
    materials,
    scripts,
    effects
};
struct Palette
{
    // Portable RRGGBB values, deliberately independent of Windows COLORREF.
    std::uint32_t background = 0x171a20, pane = 0x22262d, text = 0xdce2eb;
    std::uint32_t editor = 0x15181d, editor_text = 0xe2e8f0, splitter = 0x52677a;
    std::array<std::uint32_t, 7> types{0xc1cedd, 0x77b5ff, 0x6acfa1, 0xc8a0ff, 0xdbc585, 0xffb576, 0xf58dc0};
    bool operator==(const Palette &) const = default;
};
struct Preferences
{
    Theme theme = Theme::dark;
    std::string audio_codec;
    std::string wrap_codec;
    std::string porting_tool;
    Palette custom;
    std::uint32_t texture_background = 0x23262b;
    std::uint32_t scene_background = 0x25282d; // ReSearch backdrop before the preview filmic curve.
    // 0: hold left mouse, 1: hold right mouse. Shared by every module's free-roam viewport.
    unsigned free_roam_button = 1;
    // Set only by an explicit user choice; unchosen saved values follow the default.
    bool free_roam_button_chosen = false;
    unsigned split_permille = 560, text_height = 500, window_width = 1320, window_height = 820;
    // ReSearch asset row thumbnail edge in logical pixels: from the UI kit row thumbnail (44) up to the
    // largest thumbnail render (256), so a thumbnail is never shown larger than it was rendered.
    unsigned asset_thumbnail = 96;
    unsigned animation_volume = 50; // percent
    std::array<unsigned, 5> column_widths{80, 65, 390, 160, 160}, column_order{0, 1, 2, 3, 4};
    // The options of the Settings page and the view choices of ReSearch. Each one has a row in settings_table, which is what saves it.
    bool full_paths = false, rui_package_copies = false, status_bar = true, details_table = false;
    bool hide_silent_events = false, asset_info = true, animation_audio = true, animation_simulation = true;
    bool texture_alpha = true, texture_invert = false, texture_checker = true;
    bool export_raw = false, export_all_mips = true;
    int export_scope = 0, texture_format = 0, model_format = 0;
    bool operator==(const Preferences &) const = default;
};
// 1 option: its key in the preference file, its label and its field. The Settings page draws an option through its row
// and the file is read and written through the same row, so an option cannot be shown without being saved.
struct Setting
{
    const char *key, *label;
    std::variant<bool Preferences::*, int Preferences::*> field;
    const char *choices = nullptr; // of an int: names, each ended by a 0, as ImGui::Combo takes them
    int choice_count() const;
};
std::span<const Setting> settings_table();
const Setting &setting(std::string_view key);
Palette palette_for(const Preferences &preferences);
AssetFamily asset_family(std::string_view raw_type);
std::string friendly_asset_type(std::string_view raw_type);
Preferences parse_preferences(std::string_view text);
std::string serialize_preferences(const Preferences &preferences);
Preferences load_preferences(const fs::path &path);
void save_preferences(const fs::path &path, const Preferences &preferences);
// Preserve the latest saved mouse choice during unrelated/session-end saves.
void save_preferences_preserving_roam(const fs::path &path, Preferences &preferences);
// Free-roam look button for every module viewport (0 left, 1 right). The shell publishes the loaded preference;
// until then it is the Preferences default.
unsigned free_roam_look_button();
void publish_free_roam_look_button(unsigned button);
// The scene backdrop the user chose in Preferences (0xRRGGBB), published for every module's scene views.
std::uint32_t scene_background_color();
void publish_scene_background(std::uint32_t rgb);
void test_settings();
}

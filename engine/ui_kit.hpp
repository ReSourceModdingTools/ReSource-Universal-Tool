// Shared RUT UI kit (ui3 S0): one theme, one widget set and one icon set for every module.
// Single source of truth for ui1 (ReBuild), ui2 (ReMDL, ReShader, ReIgnite) and ui3 (shell and
// the remaining modules). Widgets allocate nothing per frame; icons are original vector strokes.
// Usage notes for module packages: see scratchpad s0/API.md.
#pragma once
#include <imgui.h>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct ImGuiErrorRecoveryState; // imgui_internal.h

namespace rsr::ui
{

// ---------------------------------------------------------------- theme tokens
// Colours follow ui1 design section 4 (dark). Surfaces switch to a light set when the active
// colorway is light; the accent follows the colorway's CheckMark colour (blue #4c8dff by default).
struct Tokens
{
    ImU32 bg, panel, raised, hover, line, text, dim, faint, accent, accent_soft, on_accent, ok, warn, err, popup;
    ImU32 tile_top, tile_bottom, tile_edge; // lit backdrop of thumbnails; 0 keeps the plain raised tile
};
// Spacing, radii and type sizes. Values are pixels at the 19 px body font and scale with it.
struct Metrics
{
    float scale;
    float space_xs, space_s, space_m, space_l, space_xl;   // 4 8 12 16 24 scale
    float gutter;                                          // between regions and cards (12)
    float pad;                                             // panel padding (16)
    float row_h;                                           // list and form rows (36)
    float header_h;                                        // area header row 1 (40)
    float header2_h;                                       // area header row 2 (40)
    float strip_h;                                         // identity strip on top of a header (2)
    float control_h;                                       // dropdowns, segmented, fields inside headers (30)
    float button_h;                                        // primary and secondary buttons (32)
    float icon_button;                                     // square icon buttons (30)
    float chip_h;                                          // chips and badges (24)
    float ribbon_w;                                        // vertical tool ribbon (44)
    float tab_strip_w;                                     // properties icon tab strip (40)
    float label_w;                                         // property label column (124)
    float thumb;                                           // thumbnail size in rows (44)
    float radius_s, radius_m, radius_l;                    // 4 6 8
    float type_body, type_small, type_title, type_display; // 19 16 15 (semibold caps) 28
    float type_heading; // 22: module page titles (approved mockups)
    float type_mono;    // 16: monospace values, ids and paths (push_font_mono)
    float type_map_editor; // 20: dedicated map editor text, matches the offscreen reference renderer
};
const Tokens &tok();
const Metrics &met();
// Temporarily adapt dimensions to a dense workspace. Nested scopes restore their caller.
struct MetricsScope
{
    Metrics saved;
    MetricsScope();
    ~MetricsScope();
    MetricsScope(const MetricsScope &) = delete;
    MetricsScope &operator=(const MetricsScope &) = delete;
    Metrics &values();
};
// Colours of 1 module page. tune runs after every token refresh inside the scope; light: the theme is a light one.
// Nested scopes restore their caller.
struct TokensScope
{
    using Tune = void (*)(Tokens &tokens, bool light);
    Tune saved;
    explicit TokensScope(Tune tune);
    ~TokensScope();
    TokensScope(const TokensScope &) = delete;
    TokensScope &operator=(const TokensScope &) = delete;
};
// The backdrop pictures and icons stand on: lit where the page's tokens say so, else the raised colour.
void tile_backdrop(ImDrawList *draw, ImVec2 min, ImVec2 max, float rounding, bool hovered = false);
// Called once per frame by appearance_begin_frame (cheap: copies a few colours).
void kit_begin_frame();
// Exception-safe UI scopes: ImGui::ErrorRecoveryStoreState(&state) at the start of a try block that
// draws ImGui; in its catch, recover_after_exception(state) closes every window/child and pops every
// stack the unwound code left open. The caught exception is the reported failure, so recovery never
// asserts (an assert aborts RUT) and shows no ImGui error tooltip.
void recover_after_exception(const ImGuiErrorRecoveryState &state);
// Applies the spacing tokens to ImGuiStyle (WindowPadding, FramePadding, rounding...).
void apply_style_metrics(ImGuiStyle &style);
bool style_metrics_applied(const ImGuiStyle &style);
// Writes the "ReSource Studio" colour palette (ImGuiCol_COUNT entries) for the theme preset.
void studio_palette(ImVec4 *colors);
inline constexpr const char *kStudioThemeName = "ReSource Studio";

// Optional font registration. Without it the kit finds segoeui/seguisb/consola in the atlas.
void set_fonts(ImFont *body, ImFont *semibold, ImFont *mono);
// The one kit font loader: adds segoeui/seguisb/consola from the Windows font folder to the current
// context's atlas at the kit's base type sizes, sets io.FontDefault and returns the body font.
ImFont *load_fonts();
// Adds the map editor font (segoeui at type_map_editor) to the current atlas; never null.
ImFont *load_map_editor_font();
void push_font_small();    // 16 px body
void push_font_title();    // 15 px semibold, use with UPPERCASE text (section titles)
void push_font_semibold(); // body size semibold
void push_font_mono();     // 16 px mono, values and key caps
void push_font_display();  // 28 px semibold, empty-state headings
// Call before drawing each log entry: thin full-width theme line between entries. Takes no layout space
// (drawn inside the item spacing), so list clippers and scroll heights are unaffected.
void log_entry_separator(bool first);
inline void pop_font()
{
    ImGui::PopFont();
}

enum class Tone : std::uint8_t
{
    Neutral,
    Accent,
    Ok,
    Warn,
    Err,
    Dim
};
ImU32 tone_color(Tone tone);
ImU32 with_alpha(ImU32 color, float alpha);

// ---------------------------------------------------------------- icons
// Original line icons drawn with ImDrawList (no font, no Blender artwork).
enum class Icon : std::uint8_t
{
    None,
    // modules
    ReSearch,
    RePort,
    RePackage,
    ReIgnite,
    Project,
    ReMDL,
    Converter,
    ReShader,
    RePaint,
    ReDesign,
    Buffers,
    Atlas,
    ReBuild,
    ReInterface,
    NativeRui,
    ReAudition,
    ReEngineer,
    Settings,
    // generic
    Wrench,
    Gear,
    Shield,
    Search,
    ChevronDown,
    ChevronRight,
    ChevronUp,
    ChevronLeft,
    Plus,
    Minus,
    Close,
    Check,
    Warning,
    Error,
    Info,
    Filter,
    Log,
    Play,
    Pause,
    Stop,
    Folder,
    File,
    Eye,
    EyeOff,
    Grid,
    List,
    Camera,
    Maximize,
    Graph,
    Locate,
    Refresh,
    Download,
    Upload,
    More,
    Bell,
    Jobs,
    Home,
    Pin,
    Link,
    Trash,
    Edit,
    Copy,
    Image,
    Cube,
    Sphere,
    Sequence,
    Texture,
    Material,
    Code,
    Lock,
    Unlock,
    Layers,
    Sliders,
    Wave,
    Target,
    Magnet,
    Sun,
    Clock,
    Door,
    Flag,
    Bolt,
    Person,
    Crouch,
    Push,
    Wind,
    Snow,
    Exit,
    Hook,
    Teleport,
    Gravity,
    Cylinder,
    Torch,
    Gun,
    Rope,
    Brush,
    Water,
    ReConnect,
    ReWire,
    ReDeploy,
    ReLocalize,
    ReArmory,
    RePlug,
    Eraser,
    Eyedropper,
    ModBrowser,
    Heart,
    SmallGrid,
    Count
};
void draw_icon(ImDrawList *draw, Icon icon, ImVec2 center, float size, ImU32 color);
// Single-line path field. While it is not being edited, a path wider than the field is shown with its middle elided
// (root and file or folder name stay readable) instead of being clipped. Flags are ImGuiInputTextFlags.
bool path_input(const char *id, const char *hint, std::string *value, int flags = 0);
// The text of path_input: a path no wider than width in the current font, with its middle elided. The whole path is
// wider than width.
std::string elide_path(const std::string &path, float width);
// Text at pos in colour; ends with an ellipsis at max_x instead of clipping mid-glyph (current font).
void text_fit(ImDrawList *draw, ImVec2 pos, float max_x, ImU32 color, const char *text, const char *text_end = nullptr);
// The next item goes on the same line at the right edge, width wide, and never over the item before it.
void same_line_right(float width, float gap = 0);
// The same over at most `lines` lines; the last one takes the rest of the text and ends with an ellipsis if it is longer.
void text_fit_lines(ImDrawList *draw, ImVec2 pos, float width, int lines, ImU32 color, const char *text);
// Greedy wrap of text into lines no wider than width in the current font: breaks at a space, then a name separator
// (_ / - . \), then any character, so long names never clip. Lines point into text.
std::vector<std::pair<const char *, const char *>> wrap_lines(const char *text, float width);
// Icon by its enum name ("Door", "Layers"), for icons chosen in profile data; None when unknown.
Icon icon_named(std::string_view name);
// Inline icon item at the cursor (size defaults to the current font size).
void icon(Icon icon, ImU32 color = 0, float size = 0);

// ---------------------------------------------------------------- module identity (ui3 3.7)
enum class Module : std::uint8_t
{
    ReSearch,
    ModBrowser,
    RePort,
    RePackage,
    ReIgnite,
    Project,
    ReMDL,
    ModelConverter,
    ReShader,
    RePaint,
    ReDesign,
    Buffers,
    Atlas,
    ReBuild,
    ReInterface,
    ReLocalize,
    NativeRui,
    ReAudition,
    ReDirect,
    ReWire,
    ReEngineer,
    ReConnect,
    ReArmory,
    ReDeploy,
    RePlug,
    Settings,
    Count
};
struct ModuleInfo
{
    const char *name;
    const char *group;
    Icon icon;
    ImU32 color;
    const char *description;
    bool listed = true; // false keeps a module id valid (saved ids, project maps) but out of every module list
};
const ModuleInfo &module_info(Module module);
// Ribbon, grid, palette, home, tour and dropdown loops skip modules that are not listed.
bool module_listed(Module module);
inline ImU32 module_color(Module module)
{
    return module_info(module).color;
}
// Brand art for a module, supplied by the shell. Without it (or without a PNG) the line glyph is drawn.
using ModuleArt = ImTextureID (*)(Module module, float size);
void set_module_art(ModuleArt art);
void draw_module_icon(ImDrawList *draw, Module module, ImVec2 center, float size, ImU32 color, float alpha = 1);
// Temporary page colors. The saved colorway stays untouched.
class ModuleAccent
{
    int count_ = 0;

  public:
    explicit ModuleAccent(Module module);
    ~ModuleAccent();
    ModuleAccent(const ModuleAccent &) = delete;
    ModuleAccent &operator=(const ModuleAccent &) = delete;
};
inline constexpr int kModuleCount = int(Module::Count);

// ---------------------------------------------------------------- area header (ui3 3.2)
// Row 1: identity strip, module dropdown, flat menus, segmented, toggles, then the tail
// (log chip and the one primary action) drawn right-aligned by area_header_end.
// Returns false only when the window is collapsed/clipped; always call area_header_end.
// switch_to receives a module picked in the dropdown (unchanged otherwise).
bool compact_module_dropdown(Module module, Module *switch_to);
bool area_header_begin(const char *id, Module module, Module *switch_to = nullptr);
struct HeaderTail
{
    const char *log_label = nullptr; // e.g. "Log 3 lines"; nullptr hides the chip
    Tone log_tone = Tone::Dim;
    const char *primary_label = nullptr; // e.g. "Port 9 assets"; nullptr hides it
    Icon primary_icon = Icon::Play;
    bool primary_enabled = true;
    const char *primary_tooltip = nullptr;
    const char *secondary_label = nullptr; // quieter action left of the primary; nullptr hides it
    bool secondary_enabled = true;
    const char *secondary_tooltip = nullptr;
    const char *extra_label = nullptr; // a third action left of the secondary, with an icon; nullptr hides it
    Icon extra_icon = Icon::Plus;
    bool extra_enabled = true;
    const char *extra_tooltip = nullptr;
};
enum HeaderResult : int
{
    HeaderNone = 0,
    HeaderLogClicked = 1,
    HeaderPrimaryClicked = 2,
    HeaderSecondaryClicked = 4,
    HeaderExtraClicked = 8
};
int area_header_end(const HeaderTail &tail = {});
// Optional row 2 (filter field, filter chips, essential fields).
void area_header_row2_begin(const char *id);
void area_header_row2_end();
// Flat header menu: a text button that opens a one-level popup. Call header_menu_end if true.
bool header_menu_begin(const char *label);
void header_menu_end();
// Horizontal 12 px gap between header groups (no separators).
void header_gap();

// ---------------------------------------------------------------- controls
// Segmented buttons. labels[i] may be nullptr when icons[i] is set. Returns true on change. width > 0 fills that
// width: equal segments, or every segment's own width plus an equal share when the text does not fit equal ones.
// enabled[i] false shows a choice that cannot be picked now.
bool segmented(const char *id, int *value, const char *const *labels, int count, const Icon *icons = nullptr,
               const char *const *tips = nullptr, float width = 0, const bool *enabled = nullptr);
// On/off switch: a sliding knob, accent when on. Returns true on change.
bool toggle_switch(const char *id, bool *on);
float toggle_switch_width();
// Square icon toggle; with chevron_popup a small chevron opens that popup (BeginPopup it after).
bool icon_toggle(const char *id, Icon icon, bool *on, const char *tooltip = nullptr,
                 const char *chevron_popup = nullptr);
bool icon_button(const char *id, Icon icon, const char *tooltip = nullptr, bool active = false,
                 Tone tone = Tone::Neutral);
// Rounded pill. dot draws a tone-coloured status dot first. Returns true when clicked.
bool chip(const char *label, Tone tone = Tone::Neutral, bool dot = false, const char *tooltip = nullptr);
// Count badge "12" used next to titles and tabs.
void count_badge(int count, Tone tone = Tone::Neutral);
void status_dot(Tone tone, float radius = 0);
bool primary_button(const char *label, Icon icon = Icon::None, ImVec2 size = {0, 0}, bool enabled = true);
bool secondary_button(const char *label, Icon icon = Icon::None, ImVec2 size = {0, 0}, bool enabled = true);
bool link_button(const char *label, Icon icon = Icon::None);
// Key cap plus verb for the status bar ("LMB Orbit"). 16 px apart between hints.
void status_hint(const char *key, const char *verb);
void key_cap(const char *key);
// Thin progress bar; width 0 fills the remaining row.
void progress_bar(float fraction, float width = 0, Tone tone = Tone::Accent);
// Search field with magnifier and optional key cap ("F3"). Returns true when text changed.
bool search_field(const char *id, char *buffer, int buffer_size, const char *hint = "Filter", const char *key = nullptr,
                  float width = 0);

// ---------------------------------------------------------------- panels
// Small-caps section title (non collapsible), optional count badge and right-side icon button.
// Returns true when the action icon is clicked.
bool section_title(const char *label, int count = -1, Icon action = Icon::None, const char *action_tooltip = nullptr);
// Collapsible flat section with chevron and count (state kept in ImGui storage).
bool section_header(const char *label, int count = -1, bool default_open = true);
// "More options 6" link that toggles inline disclosure. Returns current open state.
bool more_options(const char *id, int count = -1, const char *label = "More options");
// Property row: dim label in the fixed label column; the next item fills the row.
void prop_label(const char *label);
// Plain-language hint for the selected item only.
void hint_box(const char *text, Tone tone = Tone::Warn, Icon icon = Icon::Warning);

// Vertical tool ribbon (Blender style), 44 px wide.
void tool_ribbon_begin(const char *id, float height = 0);
bool ribbon_tool(const char *id, Icon icon, const char *tooltip, bool active, bool has_variants = false);
void ribbon_gap();
void tool_ribbon_end();

// Properties column with vertical icon tabs (Blender properties editor).
struct PropTab
{
    Icon icon;
    const char *tooltip;
    int badge = 0;
    Tone badge_tone = Tone::Accent;
};
// Draws the tab strip on the left of the column and opens a child for the content.
// Always call properties_column_end. Returns the active tab index.
int properties_column_begin(const char *id, const PropTab *tabs, int count, int *active, ImVec2 size = {0, 0});
void properties_column_end();
// Strip only (when the caller owns the layout). Returns true on change.
bool properties_tabs(const char *id, const PropTab *tabs, int count, int *active, float height = 0);

// ---------------------------------------------------------------- cards and lists
// Thumbnail list row: thumb (texture or icon; side px, 0 = the kit's 44 px metric), title, subtitle, right status.
struct ThumbRow
{
    float side = 0;
    ImTextureRef texture = {};
    bool has_texture = false;
    Icon icon = Icon::File;
    ImU32 icon_color = 0;
    const char *title = "";
    const char *subtitle = nullptr;
    const char *status = nullptr;
    Tone status_tone = Tone::Ok;
    bool status_dot_only = false;
    bool selected = false;
};
bool thumb_row(const char *id, const ThumbRow &row, float width = 0);
// Thumbnail card for grids (material balls, LOD strips, texture slots).
struct ThumbCard
{
    ImTextureRef texture = {};
    bool has_texture = false;
    float aspect = 0; // width / height of the texture, shown whole in the middle; 0 = it was made for this well
    Icon icon = Icon::Image;
    ImU32 icon_color = 0;
    const char *caption = nullptr;
    bool selected = false;
    Tone tone = Tone::Neutral; // Err draws a red frame
    bool slash = false;        // crosses the icon out ("no grapple")
    int caption_lines = 1;     // caption band the caller reserved in size.y (thumb_caption_height)
    bool bone = false;         // light plate with an ink caption around a dark picture well (asset pickers)
    const char *reason = nullptr; // why there is no picture: written in the well in place of the icon
};
// The caption wraps (at spaces, then _ / - . and finally any character) instead of clipping; lines beyond the
// caller's one-line allowance come out of the tile, the image keeps its aspect. Size a grid with
// thumb_caption_height(n) to reserve n caption lines below an unchanged tile.
bool thumb_card(const char *id, const ThumbCard &card, ImVec2 size);
float thumb_caption_height(int lines);
// Lines thumb_card wraps this caption into on a tile this wide. A grid reserves the most any of its captions needs
// (thumb_caption_height) so every tile keeps the same image size.
int thumb_caption_lines(const char *caption, float tile_width);
// Stage or status card (ReEngineer stages, job cards).
enum class StageState : std::uint8_t
{
    Pending,
    Running,
    Done,
    Failed,
    Skipped
};
struct StageCard
{
    const char *title = "";
    const char *detail = nullptr;
    StageState state = StageState::Pending;
    float progress = -1;
    Icon icon = Icon::None;
};
bool stage_card(const char *id, const StageCard &card, ImVec2 size = {0, 0});

// ---------------------------------------------------------------- drop and empty states
// Dashed drop zone. Returns true while something is being dragged over it.
bool drop_zone(const char *id, const char *label, ImVec2 size = {0, 0});
bool drop_zone(const char *id, const char *label, ImVec2 size, bool stack_icon);
// OS file drag state, set by the shell's drop target. ImGui payloads count too.
void set_os_drag_active(bool active);
void set_os_drag_count(unsigned count);
unsigned os_drag_count();
void packing_drop_overlay(const char *label);
bool drag_active();
// Full-window overlay shown only while dragging. Returns true when visible.
bool drop_overlay(const char *label);
// Greeting, description, large drop zone (optional) and up to 3 start buttons (first is primary).
// Returns the clicked button index or -1.
int empty_state(const char *id, Icon icon, const char *title, const char *body, const char *const *buttons,
                int button_count, const char *drop_label = nullptr);
// The picture of an asset that could not be found or drawn, inside a..b: a crossed-out image on a dark plate, with
// `caption` under it where it fits. Draws only; the caller's item carries the tooltip that names the asset and why.
void missing_picture(ImDrawList *draw, ImVec2 a, ImVec2 b, const char *caption = "Not found");

// ---------------------------------------------------------------- RUT brand kit (engine/ui_brand.cpp)
// Industrial brand widgets: crisp vector geometry, chamfered corners, the kit fonts,
// tick rulers and hazard stripes. Grit (deliberate print wear)
// only on large display elements (signage, caution plates) and switchable with set_brand_grit.
struct BrandTokens
{
    ImU32 orange, orange_deep, ink, bone, white, go, stop;
    ImU32 stage[4]; // severity stages: blue, orange, yellow, red
    ImU32 rank[7];  // stage chevron ramp 0..6
};
const BrandTokens &brand_tok();
ImU32 brand_stage_color(int stage);
ImU32 brand_rank_color(int rank);
void set_brand_grit(bool on);
bool brand_grit();
// Font roles. The main interface stays on the kit fonts (Segoe UI, Segoe UI Semibold, Consolas).
// Brand: Saira (SemiBold titles and digits, Medium section heads) for brand-kit headings and labels.
// Sign: Saira Stencil One for signage numerals, logo and splash lettering. Both load from fonts/ next
// to the exe (OFL, copied by build.ps1) and fall back to the kit fonts when a file is missing.
enum class FontRole : std::uint8_t
{
    Ui,
    Sign,
    Brand
};
void set_role_font(FontRole role, ImFont *font); // Sign only; nullptr restores Saira Stencil One
ImFont *role_font(FontRole role);
void font_roles_ensure(); // called by kit_begin_frame before NewFrame
// The Re mark (R plus e with return arrow). size is the 64 unit design box in pixels.
void draw_re_mark(ImDrawList *draw, ImVec2 center, float size, ImU32 r_color, ImU32 e_color);
// Hazard stripe divider (orange on ink). width 0 fills the row, height 0 is 6 px.
void hazard_stripe(float width = 0, float height = 0);
void draw_hazard_stripe(ImDrawList *draw, ImVec2 min, ImVec2 max, ImU32 stripe = 0, ImU32 base = 0, float period = 0);
// HUD progress ring: 24 segments, rays that multiply with the stage (0 blue, 1 orange, 2 yellow,
// 3 red), Re mark or an icon in the centre. fraction < 0 animates (time based, stepped).
// Below 56 px it drops rays and the mark and uses 12 segments.
void progress_ring(const char *id, float fraction, int stage = 0, float diameter = 0, Icon centre = Icon::None);
void draw_progress_ring(ImDrawList *draw, ImVec2 center, float diameter, float fraction, int stage = 0,
                        Icon centre = Icon::None, bool re_mark = true);
// Stage chevron badge 0..6 on the colour ramp. height 0 is 40 px.
void stage_chevron(int rank, float height = 0, const char *tooltip = nullptr);
void draw_stage_chevron(ImDrawList *draw, ImVec2 top_left, float height, int rank);
// State plates: Access (green, chevrons), Inactive (red, cross), Caution and Danger (orange, hazard
// triangle; Danger adds a hazard band). size 0 is auto; negative x fills minus that. Returns clicked.
enum class PlateKind : std::uint8_t
{
    Access,
    Inactive,
    Caution,
    Danger
};
bool state_plate(const char *id, PlateKind kind, const char *title, const char *subtitle = nullptr,
                 ImVec2 size = {0, 0}, const char *code = nullptr); // code: small reference print
// Two-part job card: status glyph, tick divider, title and subtitle, module glyph block on the right.
enum class JobState : std::uint8_t
{
    Queued,
    Running,
    Done,
    Failed
};
enum class JobStyle : std::uint8_t
{
    Base,
    Tinted,
    TwoColour,
    Alert
};
struct JobCard
{
    const char *title = "";
    const char *subtitle = nullptr;
    JobState state = JobState::Queued;
    float progress = -1; // -1 spins
    Module module = Module::Count;
    Icon icon = Icon::None; // module glyph wins when set
    JobStyle style = JobStyle::Base;
    bool compact = false;
    bool selected = false;
    const char *tooltip = nullptr;
    const char *code = nullptr; // small reference print beside the title (not in compact)
};
bool job_card(const char *id, const JobCard &card, ImVec2 size = {0, 0}); // returns clicked; height 66, compact 46
void draw_job_glyph(ImDrawList *draw, ImVec2 center, float size, JobState state, float progress, ImU32 color);
// Signage for About and Home: stencil number, hazard band and a version plate.
void signage(const char *number, const char *title, const char *line2 = nullptr, const char *line3 = nullptr,
             float height = 0, const char *code = nullptr);

// ---------------------------------------------------------------- self-test
// Headless: draws every widget in a temporary context, checks ID/stack balance and zero
// steady-state allocations. If png_path is set, rasterises a gallery to that PNG.
void test_ui_kit(const char *png_path = nullptr);
// Test helpers for other headless self-tests (command palette and so on): mark the font atlas uploaded
// after ImGui::Render, and rasterise the draw data on the CPU into a PNG (clear 0 = kit background).
void test_honor_textures(ImDrawData *data);
bool test_write_png(ImDrawData *data, int width, int height, const char *png_path, ImU32 clear = 0);
// Headless module page renders: a module registers a draw callback that fills the current full-window
// ImGui window. `ui-kit-self-test out.png` renders that page instead of the gallery when the environment
// variable RSR_UI_KIT_PAGE names it; RSR_UI_KIT_VARIANT (default 0) selects a page state.
using TestPage = void (*)(int variant, int frame);
void register_test_page(const char *name, TestPage page);
// ---------------------------------------------------------------- notifications (ui3 3.5, shell S3)
// Toast bottom-right plus an entry in the bell's notification center (last 100). Title is 2 to 5
// words, detail one short line. Info/Ok toasts hide after 4 s; Err stays until dismissed.
// action_label ("Show", "Locate", "Details") adds a link; action runs on the UI thread when clicked.
// Strings are copied once into a fixed ring; nothing is formatted per frame. Drawn by the shell.
enum class NotifyKind : std::uint8_t
{
    Info,
    Ok,
    Warn,
    Err
};
void notify(NotifyKind kind, const char *title, const char *detail = nullptr, const char *action_label = nullptr,
            void (*action)(void *) = nullptr, void *action_data = nullptr);
// Command palette hook for the shell's search pill and Edit menu (S1 registers its opener).
void set_palette_opener(void (*open)());
bool open_palette(); // false when no palette is registered
}

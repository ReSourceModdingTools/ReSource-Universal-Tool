// Shared RUT UI kit (ui3 S0). Original code: theme tokens, vector icons and widgets.
// Rules: no per-frame heap allocation, no separators in UI text, flat fills and 1 px lines only.
#include "engine/ui_kit.hpp"
#include "foundation/ui_tutorial.hpp"
#include "foundation/ui_drive.hpp"
#include "formats/settings.hpp"
#include <imgui_internal.h>
#include <misc/cpp/imgui_stdlib.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <iterator>

namespace rsr::ui
{
namespace
{
constexpr ImU32 hex(unsigned rgb, unsigned a = 255)
{
    return IM_COL32((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, a);
}
constexpr float kPi = 3.14159265f;

struct KitState
{
    Tokens tokens{};
    Metrics metrics{};
    ImGuiContext *font_context = nullptr;
    ImFont *body = nullptr;
    ImFont *semibold = nullptr;
    ImFont *mono = nullptr;
    bool fonts_explicit = false;
    bool os_drag = false;
    unsigned drag_count = 0;
    // area header state (headers are not nested)
    bool header_open = false;
    ImVec2 header_start{};
    float header_width = 0;
    float header_height = 0;
    ImGuiLayoutType header_layout = 0;
    int header_vars = 0;
    bool row2_open = false;
    ImVec2 row2_start{};
    float row2_width = 0;
    ImGuiLayoutType row2_layout = 0;
};
KitState &kit()
{
    static KitState state;
    return state;
}

float luminance(ImVec4 c)
{
    return c.x * .2126f + c.y * .7152f + c.z * .0722f;
}
ImU32 mix(ImU32 a, ImU32 b, float t)
{
    auto ch = [&](int shift) {
        const float x = float((a >> shift) & 255), y = float((b >> shift) & 255);
        return unsigned(std::lround(x + (y - x) * t)) & 255u;
    };
    return (ch(IM_COL32_A_SHIFT) << IM_COL32_A_SHIFT) | (ch(IM_COL32_B_SHIFT) << IM_COL32_B_SHIFT) |
           (ch(IM_COL32_G_SHIFT) << IM_COL32_G_SHIFT) | (ch(IM_COL32_R_SHIFT) << IM_COL32_R_SHIFT);
}

void fill_metrics(Metrics &m, float s)
{
    m.scale = s;
    m.space_xs = 4 * s;
    m.space_s = 8 * s;
    m.space_m = 12 * s;
    m.space_l = 16 * s;
    m.space_xl = 24 * s;
    m.gutter = 12 * s;
    m.pad = 16 * s;
    m.row_h = 38 * s;
    m.header_h = 40 * s;
    m.header2_h = 40 * s;
    m.strip_h = std::max(2.f, std::round(2 * s));
    m.control_h = 32 * s;
    m.button_h = 34 * s;
    m.icon_button = 32 * s;
    m.chip_h = 28 * s;
    m.ribbon_w = 44 * s;
    m.tab_strip_w = 40 * s;
    m.label_w = 124 * s;
    m.thumb = 44 * s;
    m.radius_s = 4 * s;
    m.radius_m = 6 * s;
    m.radius_l = 8 * s;
    m.type_body = 19 * s;
    m.type_small = 19 * s;
    m.type_title = 19 * s;
    m.type_display = 28 * s;
    m.type_heading = 22 * s;
    m.type_mono = 16 * s;
    m.type_map_editor = 20 * s;
}
float base_font_size()
{
    auto &style = ImGui::GetStyle();
    if (style.FontSizeBase > 0)
        return style.FontSizeBase;
    auto &io = ImGui::GetIO();
    if (io.FontDefault && io.FontDefault->LegacySize > 0)
        return io.FontDefault->LegacySize;
    if (io.Fonts && io.Fonts->Fonts.Size && io.Fonts->Fonts[0]->LegacySize > 0)
        return io.Fonts->Fonts[0]->LegacySize;
    return 19.f;
}
TokensScope::Tune tokens_tune = nullptr;
void refresh_tokens()
{
    auto &t = kit().tokens;
    const auto &style = ImGui::GetStyle();
    const bool light = luminance(style.Colors[ImGuiCol_WindowBg]) > .5f;
    if (!light)
    {
        t.bg = hex(0x16181c);
        t.panel = hex(0x1e2025);
        t.raised = hex(0x26292f);
        t.hover = hex(0x2f333a);
        t.line = hex(0x2b2e34);
        t.text = hex(0xd7dae0);
        t.dim = hex(0x8b919c);
        t.faint = hex(0x626873);
        t.popup = hex(0x1b1d22);
    }
    else
    {
        t.bg = hex(0xeef0f3);
        t.panel = hex(0xf8f9fb);
        t.raised = hex(0xe6e9ee);
        t.hover = hex(0xdde1e7);
        t.line = hex(0xd3d8df);
        t.text = hex(0x1f2328);
        t.dim = hex(0x59616c);
        t.faint = hex(0x8a919b);
        t.popup = hex(0xffffff);
    }
    auto accent = style.Colors[ImGuiCol_CheckMark];
    accent.w = 1;
    t.accent = ImGui::ColorConvertFloat4ToU32(accent);
    t.accent_soft = with_alpha(t.accent, light ? .16f : .20f);
    t.on_accent = hex(0xffffff);
    t.ok = hex(0x4caf7a);
    t.warn = hex(0xd9a441);
    t.err = hex(0xe05f5f);
    if (light)
    {
        t.ok = hex(0x2e8b57);
        t.warn = hex(0xb07d12);
        t.err = hex(0xc8413f);
    }
    t.tile_top = t.tile_bottom = t.tile_edge = 0;
    if (tokens_tune)
        tokens_tune(t, light);
}
void ensure_fonts()
{
    auto &k = kit();
    auto *context = ImGui::GetCurrentContext();
    if (k.font_context == context)
        return;
    k.font_context = context;
    if (k.fonts_explicit && k.body)
        return;
    k.fonts_explicit = false;
    k.body = k.semibold = k.mono = nullptr;
    auto &io = ImGui::GetIO();
    auto has = [](ImFont *f, const char *name) {
        const char *n = f->GetDebugName();
        if (!n)
            return false;
        char lower[64]{};
        for (int i = 0; i < 63 && n[i]; ++i)
            lower[i] = char(std::tolower(static_cast<unsigned char>(n[i])));
        return std::strstr(lower, name) != nullptr;
    };
    for (ImFont *f : io.Fonts->Fonts)
    {
        if (!k.semibold && has(f, "seguisb"))
            k.semibold = f;
        else if (!k.mono && has(f, "consola"))
            k.mono = f;
        else if (!k.body && has(f, "segoeui"))
            k.body = f;
    }
    if (io.FontDefault)
        k.body = io.FontDefault;
}
ImFont *body_font()
{
    ensure_fonts();
    return kit().body ? kit().body : ImGui::GetFont();
}
ImFont *semibold_font()
{
    ensure_fonts();
    return kit().semibold ? kit().semibold : body_font();
}
ImFont *mono_font()
{
    ensure_fonts();
    return kit().mono ? kit().mono : body_font();
}

const Tokens &T()
{
    return kit().tokens;
}
const Metrics &M()
{
    return kit().metrics;
}

// Vertical offset so shorter widgets centre on the header control row.
float row_offset(float h)
{
    auto &k = kit();
    if (k.header_open || k.row2_open)
        return std::max(0.f, (M().control_h - h) * .5f);
    return 0;
}
float line_height(float h)
{
    auto &k = kit();
    return (k.header_open || k.row2_open) ? std::max(h, M().control_h) : h;
}

ImVec2 text_size(ImFont *font, float size, const char *text, const char *end = nullptr)
{
    return font->CalcTextSizeA(size, FLT_MAX, 0, text, end);
}
void draw_text(ImDrawList *d, ImFont *font, float size, ImVec2 p, ImU32 c, const char *text, const char *end = nullptr)
{
    d->AddText(font, size, ImVec2(std::floor(p.x), std::floor(p.y)), c, text, end);
}
// Copies up to cap-1 characters in upper case (section titles).
const char *upper(char *out, int cap, const char *text)
{
    int i = 0;
    for (; text && text[i] && i < cap - 1; ++i)
        out[i] = char(std::toupper(static_cast<unsigned char>(text[i])));
    out[i] = 0;
    return out;
}
const char *label_end(const char *label)
{
    return ImGui::FindRenderedTextEnd(label);
}

void tooltip(const char *text)
{
    if (ui_drive::active())
        ui_drive::hint(text);
    if (text && *text && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", text);
}

// Registers an interactive rect at bb; returns pressed.
/* Tutorial id suffix of one entry of a shared widget: "<widget id>.<entry text>", or its number when it has no
   text. Only built while a tutorial runs. */
const char *tutorial_entry(const char *id, const char *text, int index)
{
    static char key[256];
    if (text && *text)
        std::snprintf(key, sizeof key, "%s.%s", id ? id : "", text);
    else
        std::snprintf(key, sizeof key, "%s.%d", id ? id : "", index);
    return key;
}
bool behave(const ImRect &bb, ImGuiID id, bool *hovered, bool *held, ImGuiButtonFlags flags = 0)
{
    if (!ImGui::ItemAdd(bb, id))
        return false;
    return ImGui::ButtonBehavior(bb, id, hovered, held, flags);
}

void dashed_rect(ImDrawList *d, ImVec2 a, ImVec2 b, ImU32 c, float dash, float gap, float th)
{
    auto edge = [&](ImVec2 p, ImVec2 q) {
        const float len = std::hypot(q.x - p.x, q.y - p.y);
        if (len <= 0)
            return;
        const ImVec2 dir((q.x - p.x) / len, (q.y - p.y) / len);
        for (float t = 0; t < len; t += dash + gap)
        {
            const float e = std::min(len, t + dash);
            d->AddLine({p.x + dir.x * t, p.y + dir.y * t}, {p.x + dir.x * e, p.y + dir.y * e}, c, th);
        }
    };
    edge(a, {b.x, a.y});
    edge({b.x, a.y}, b);
    edge(b, {a.x, b.y});
    edge({a.x, b.y}, a);
}
}

// ---------------------------------------------------------------- theme
const Tokens &tok()
{
    return kit().tokens;
}
const Metrics &met()
{
    return kit().metrics;
}
MetricsScope::MetricsScope() : saved(met()) {}
MetricsScope::~MetricsScope()
{
    kit().metrics = saved;
}
Metrics &MetricsScope::values()
{
    return kit().metrics;
}
TokensScope::TokensScope(Tune tune) : saved(tokens_tune)
{
    tokens_tune = tune;
    refresh_tokens();
}
TokensScope::~TokensScope()
{
    tokens_tune = saved;
    refresh_tokens();
}
void tile_backdrop(ImDrawList *d, ImVec2 a, ImVec2 b, float rounding, bool hovered)
{
    const auto &t = T();
    if (!t.tile_top)
    {
        d->AddRectFilled(a, b, hovered ? t.hover : t.raised, rounding);
        return;
    }
    const int first = d->VtxBuffer.Size;
    d->AddRectFilled(a, b, IM_COL32_WHITE, rounding);
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(d, first, d->VtxBuffer.Size, a, {a.x, b.y}, t.tile_top, t.tile_bottom);
    d->AddRect(a, b, hovered ? t.text : t.tile_edge, rounding);
}
ImU32 with_alpha(ImU32 color, float alpha)
{
    const unsigned a = unsigned(std::clamp(alpha, 0.f, 1.f) * float((color >> IM_COL32_A_SHIFT) & 255) + .5f);
    return (color & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT);
}
ImU32 tone_color(Tone tone)
{
    const auto &t = T();
    switch (tone)
    {
    case Tone::Accent:
        return t.accent;
    case Tone::Ok:
        return t.ok;
    case Tone::Warn:
        return t.warn;
    case Tone::Err:
        return t.err;
    case Tone::Dim:
        return t.dim;
    default:
        return t.text;
    }
}
void recover_after_exception(const ImGuiErrorRecoveryState &state)
{
    auto &io = ImGui::GetIO();
    const bool assert_on = io.ConfigErrorRecoveryEnableAssert, tooltip_on = io.ConfigErrorRecoveryEnableTooltip;
    io.ConfigErrorRecoveryEnableAssert = false;
    io.ConfigErrorRecoveryEnableTooltip = false;
    ImGui::ErrorRecoveryTryToRecoverState(&state);
    io.ConfigErrorRecoveryEnableAssert = assert_on;
    io.ConfigErrorRecoveryEnableTooltip = tooltip_on;
}
void kit_begin_frame()
{
    ImGui::GetIO().ConfigScrollbarScrollByPage = false; /* track click jumps to that spot (huge lists) */
    fill_metrics(kit().metrics, base_font_size() / 19.f);
    refresh_tokens();
    font_roles_ensure();
}
static std::filesystem::path windows_fonts_dir()
{
    char *w = nullptr;
    size_t n = 0;
    std::filesystem::path p;
    if (_dupenv_s(&w, &n, "WINDIR") == 0 && w)
        p = std::filesystem::path(w) / "Fonts";
    std::free(w);
    return p;
}
ImFont *load_fonts()
{
    auto &io = ImGui::GetIO();
    Metrics base{};
    fill_metrics(base, 1.f);
    const std::filesystem::path fonts = windows_fonts_dir();
    auto font = [&](const char *file, float size) -> ImFont * {
        std::error_code ec;
        const auto p = fonts / file;
        return !fonts.empty() && std::filesystem::exists(p, ec) ? io.Fonts->AddFontFromFileTTF(p.string().c_str(), size)
                                                                : nullptr;
    };
    ImFont *body = font("segoeui.ttf", base.type_body);
    if (!body)
        body = io.Fonts->AddFontDefault();
    font("seguisb.ttf", base.type_body);
    font("consola.ttf", base.type_small);
    io.FontDefault = body;
    return body;
}
ImFont *load_map_editor_font()
{
    auto &io = ImGui::GetIO();
    Metrics base{};
    fill_metrics(base, 1.f);
    const std::filesystem::path fonts = windows_fonts_dir();
    std::error_code ec;
    const auto p = fonts / "segoeui.ttf";
    ImFont *f = !fonts.empty() && std::filesystem::exists(p, ec)
                    ? io.Fonts->AddFontFromFileTTF(p.string().c_str(), base.type_map_editor)
                    : nullptr;
    if (!f)
    {
        ImFontConfig config{};
        config.SizePixels = base.type_map_editor;
        f = io.Fonts->AddFontDefault(&config);
    }
    return f;
}
void set_fonts(ImFont *body, ImFont *semibold, ImFont *mono)
{
    auto &k = kit();
    k.body = body;
    k.semibold = semibold;
    k.mono = mono;
    k.fonts_explicit = true;
    k.font_context = ImGui::GetCurrentContext();
}
void push_font_small()
{
    ImGui::PushFont(body_font(), M().type_small);
}
void push_font_title()
{
    ImGui::PushFont(semibold_font(), M().type_title);
}
void push_font_semibold()
{
    ImGui::PushFont(semibold_font(), M().type_body);
}
void push_font_mono()
{
    ImGui::PushFont(mono_font(), M().type_mono);
}
void log_entry_separator(bool first)
{
    if (first)
        return;
    const float y = std::floor(ImGui::GetCursorScreenPos().y - ImGui::GetStyle().ItemSpacing.y * .5f);
    const float x = ImGui::GetWindowPos().x;
    ImGui::GetWindowDrawList()->AddRectFilled({x, y}, {x + ImGui::GetWindowWidth(), y + 1.f},
                                              ImGui::GetColorU32(ImGuiCol_Separator));
}
void push_font_display()
{
    ImGui::PushFont(semibold_font(), M().type_display);
}

void apply_style_metrics(ImGuiStyle &s)
{
    const float k = base_font_size() / 19.f;
    s.WindowPadding = {14 * k, 12 * k};
    s.FramePadding = {10 * k, 6 * k};
    s.ItemSpacing = {10 * k, 8 * k};
    s.ItemInnerSpacing = {8 * k, 6 * k};
    s.CellPadding = {10 * k, 6 * k};
    s.IndentSpacing = 20 * k;
    s.ScrollbarSize = base_font_size();
    s.GrabMinSize = base_font_size(); /* scrollbar width and minimum grab follow the body font */
    s.TouchExtraPadding = {0, 0};
    s.WindowRounding = 0;
    s.ChildRounding = 6 * k;
    s.FrameRounding = 5 * k;
    s.PopupRounding = 8 * k;
    s.TabRounding = 5 * k;
    s.GrabRounding = 4 * k;
    s.ScrollbarRounding = 6 * k;
    s.WindowBorderSize = 0;
    s.ChildBorderSize = 1;
    s.PopupBorderSize = 1;
    s.FrameBorderSize = 0;
    s.TabBorderSize = 0;
    s.TabBarBorderSize = 1;
    s.DockingSeparatorSize = 2;
    s.SelectableTextAlign = {0, .5f};
    s.SeparatorTextBorderSize = 1;
    s.SeparatorTextPadding = {0, 6 * k};
}
bool style_metrics_applied(const ImGuiStyle &s)
{
    const float k = base_font_size() / 19.f;
    return std::fabs(s.ItemSpacing.x - 10 * k) < .01f && std::fabs(s.FramePadding.x - 10 * k) < .01f &&
           std::fabs(s.WindowPadding.x - 14 * k) < .01f && s.FrameBorderSize == 0 &&
           std::fabs(s.PopupRounding - 8 * k) < .01f;
}

// Use the same slots and opacity for the base preset and live page overrides.
template <class Set> static void accent_colors(Module module, Set set)
{
    const auto accent = module_color(module);
    const auto highlight = module == Module::Settings ? hex(0xffffff) : mix(accent, hex(0xffffff), .18f);
    for (auto slot : {ImGuiCol_CheckMark, ImGuiCol_SliderGrab, ImGuiCol_SeparatorActive, ImGuiCol_ResizeGripActive,
                      ImGuiCol_TabSelectedOverline, ImGuiCol_PlotLinesHovered, ImGuiCol_PlotHistogram,
                      ImGuiCol_TextLink, ImGuiCol_DragDropTarget, ImGuiCol_NavCursor})
        set(slot, accent);
    set(ImGuiCol_SliderGrabActive, highlight);
    set(ImGuiCol_PlotHistogramHovered, highlight);
    set(ImGuiCol_Header, with_alpha(accent, .20f));
    set(ImGuiCol_HeaderHovered, with_alpha(accent, .14f));
    set(ImGuiCol_HeaderActive, with_alpha(accent, .30f));
    set(ImGuiCol_SeparatorHovered, with_alpha(accent, .70f));
    set(ImGuiCol_ResizeGripHovered, with_alpha(accent, .50f));
    set(ImGuiCol_TabDimmedSelectedOverline, with_alpha(accent, .50f));
    set(ImGuiCol_DockingPreview, with_alpha(accent, .35f));
    set(ImGuiCol_TextSelectedBg, with_alpha(accent, .30f));
    set(ImGuiCol_DragDropTargetBg, with_alpha(accent, .12f));
}
ModuleAccent::ModuleAccent(Module module)
{
    if (module == Module::Count)
        return;
    accent_colors(module, [this](ImGuiCol slot, ImU32 color) {
        ImGui::PushStyleColor(slot, color);
        ++count_;
    });
    refresh_tokens();
}
ModuleAccent::~ModuleAccent()
{
    if (count_)
    {
        ImGui::PopStyleColor(count_);
        refresh_tokens();
    }
}
void studio_palette(ImVec4 *c)
{
    auto v = [](unsigned rgb, float a = 1.f) {
        return ImVec4(float((rgb >> 16) & 255) / 255.f, float((rgb >> 8) & 255) / 255.f, float(rgb & 255) / 255.f, a);
    };
    ImGuiStyle base;
    ImGui::StyleColorsDark(&base);
    for (int i = 0; i < ImGuiCol_COUNT; ++i)
        c[i] = base.Colors[i];
    c[ImGuiCol_Text] = v(0xd7dae0);
    c[ImGuiCol_TextDisabled] = v(0x626873);
    c[ImGuiCol_WindowBg] = v(0x1e2025);
    c[ImGuiCol_ChildBg] = v(0, 0);
    c[ImGuiCol_PopupBg] = v(0x1b1d22);
    c[ImGuiCol_Border] = v(0x2b2e34);
    c[ImGuiCol_BorderShadow] = v(0, 0);
    c[ImGuiCol_FrameBg] = v(0x16181c);
    c[ImGuiCol_FrameBgHovered] = v(0x23262c);
    c[ImGuiCol_FrameBgActive] = v(0x2a2d34);
    c[ImGuiCol_TitleBg] = v(0x16181c);
    c[ImGuiCol_TitleBgActive] = v(0x1e2025);
    c[ImGuiCol_TitleBgCollapsed] = v(0x16181c);
    c[ImGuiCol_MenuBarBg] = v(0x1e2025);
    c[ImGuiCol_ScrollbarBg] = v(0, 0);
    c[ImGuiCol_ScrollbarGrab] = v(0x2f333a);
    c[ImGuiCol_ScrollbarGrabHovered] = v(0x3a3e46);
    c[ImGuiCol_ScrollbarGrabActive] = v(0x4a4f58);
    c[ImGuiCol_Button] = v(0x2f333a);
    c[ImGuiCol_ButtonHovered] = v(0x383c44);
    c[ImGuiCol_ButtonActive] = v(0x41464f);
    c[ImGuiCol_Separator] = v(0x2b2e34);
    c[ImGuiCol_ResizeGrip] = v(0, 0);
    c[ImGuiCol_InputTextCursor] = v(0xd7dae0);
    c[ImGuiCol_Tab] = v(0x1e2025);
    c[ImGuiCol_TabHovered] = v(0x2f333a);
    c[ImGuiCol_TabSelected] = v(0x26292f);
    c[ImGuiCol_TabDimmed] = v(0x1e2025);
    c[ImGuiCol_TabDimmedSelected] = v(0x23262c);
    c[ImGuiCol_DockingEmptyBg] = v(0x16181c);
    c[ImGuiCol_PlotLines] = v(0x8b919c);
    c[ImGuiCol_TableHeaderBg] = v(0x1e2025);
    c[ImGuiCol_TableBorderStrong] = v(0x2b2e34);
    c[ImGuiCol_TableBorderLight] = v(0x25282e);
    c[ImGuiCol_TableRowBg] = v(0, 0);
    c[ImGuiCol_TableRowBgAlt] = v(0xffffff, .02f);
    c[ImGuiCol_TreeLines] = v(0x2b2e34);
    c[ImGuiCol_NavWindowingHighlight] = v(0xffffff, .7f);
    c[ImGuiCol_NavWindowingDimBg] = v(0, .5f);
    c[ImGuiCol_ModalWindowDimBg] = v(0, .55f);
    accent_colors(Module::ReSearch,
                  [c](ImGuiCol slot, ImU32 color) { c[slot] = ImGui::ColorConvertU32ToFloat4(color); });
}

// ---------------------------------------------------------------- icons
void draw_icon(ImDrawList *d, Icon icon, ImVec2 center, float size, ImU32 c)
{
    if (icon == Icon::None || !d)
        return;
    const float s = size / 24.f, th = std::max(1.25f, size / 13.5f);
    auto P = [&](float x, float y) {
        return ImVec2(center.x + (x - 12) * s, center.y + (y - 12) * s);
    };
    auto line = [&](float x0, float y0, float x1, float y1) {
        d->AddLine(P(x0, y0), P(x1, y1), c, th);
    };
    auto poly = [&](std::initializer_list<float> xy, bool closed) {
        for (auto it = xy.begin(); it != xy.end(); it += 2)
            d->PathLineTo(P(it[0], it[1]));
        d->PathStroke(c, closed ? ImDrawFlags_Closed : 0, th);
    };
    auto circle = [&](float x, float y, float r) {
        d->AddCircle(P(x, y), r * s, c, 0, th);
    };
    auto dot = [&](float x, float y, float r) {
        d->AddCircleFilled(P(x, y), r * s, c);
    };
    auto rect = [&](float x0, float y0, float x1, float y1, float r) {
        d->AddRect(P(x0, y0), P(x1, y1), c, r * s, 0, th);
    };
    auto arc = [&](float x, float y, float r, float a0, float a1) {
        d->PathArcTo(P(x, y), r * s, a0, a1);
        d->PathStroke(c, 0, th);
    };
    switch (icon)
    {
    case Icon::ReSearch:
    case Icon::Layers:
        poly({12, 3.5f, 21, 8.5f, 12, 13.5f, 3, 8.5f}, true);
        poly({3, 12.5f, 12, 17.5f, 21, 12.5f}, false);
        poly({3, 16.5f, 12, 21.5f, 21, 16.5f}, false);
        break;
    case Icon::RePaint:
        d->AddQuadFilled(P(12, 3), P(21, 7.5f), P(12, 12), P(3, 7.5f), c);
        for (float y : {11.f, 15.5f})
            poly({3, y, 12, y + 4.5f, 21, y}, false);
        break;
    case Icon::RePort:
        line(3, 12, 15.5f, 12);
        poly({10.5f, 7, 15.5f, 12, 10.5f, 17}, false);
        line(20, 5, 20, 19);
        break;
    case Icon::RePackage:
        rect(3, 5, 21, 9.5f, 1.5f);
        poly({4.5f, 9.5f, 4.5f, 20, 19.5f, 20, 19.5f, 9.5f}, false);
        line(10, 13.5f, 14, 13.5f);
        break;
    case Icon::ReIgnite:
        line(12, 3, 12, 9);
        line(12, 15, 12, 21);
        line(3, 12, 9, 12);
        line(15, 12, 21, 12);
        line(6, 6, 8, 8);
        line(16, 16, 18, 18);
        line(18, 6, 16, 8);
        line(6, 18, 8, 16);
        break;
    case Icon::Project:
    case Icon::Folder:
        poly({3, 5.5f, 9.5f, 5.5f, 11.5f, 8, 21, 8, 21, 19, 3, 19}, true);
        break;
    case Icon::ReMDL:
    case Icon::Cube:
        poly({12, 3, 20.5f, 7.5f, 20.5f, 16.5f, 12, 21, 3.5f, 16.5f, 3.5f, 7.5f}, true);
        poly({3.5f, 7.5f, 12, 12, 20.5f, 7.5f}, false);
        line(12, 12, 12, 21);
        break;
    case Icon::Converter:
        line(4, 8, 18, 8);
        poly({14, 4, 18, 8, 14, 12}, false);
        line(20, 16, 6, 16);
        poly({10, 12, 6, 16, 10, 20}, false);
        break;
    case Icon::ReShader:
    case Icon::Edit:
        poly({4, 20, 5, 15.5f, 16, 4.5f, 19.5f, 8, 8.5f, 19}, true);
        line(13.5f, 7, 17, 10.5f);
        break;
    case Icon::ReDesign:
    case Icon::Sphere:
    case Icon::Material:
        circle(12, 12, 8.5f);
        arc(12, 12, 5.5f, kPi * 1.05f, kPi * 1.45f);
        dot(9.2f, 8.8f, 1.3f);
        break;
    case Icon::Buffers:
    case Icon::Sliders:
        line(4, 6, 20, 6);
        line(4, 12, 20, 12);
        line(4, 18, 20, 18);
        circle(9, 6, 2.2f);
        circle(15, 12, 2.2f);
        circle(7, 18, 2.2f);
        break;
    case Icon::Atlas:
    case Icon::Grid:
        rect(4, 4, 20, 20, 2);
        line(12, 4, 12, 20);
        line(4, 12, 20, 12);
        break;
    case Icon::ReBuild:
        poly({3, 6, 9, 4, 15, 6, 21, 4, 21, 18, 15, 20, 9, 18, 3, 20}, true);
        line(9, 4, 9, 18);
        line(15, 6, 15, 20);
        break;
    case Icon::ReInterface:
        rect(3, 4, 21, 20, 2);
        line(3, 8.5f, 21, 8.5f);
        rect(6, 11.5f, 11, 17, 1);
        line(13.5f, 12.5f, 18, 12.5f);
        line(13.5f, 16, 18, 16);
        break;
    case Icon::NativeRui:
    case Icon::Image:
        rect(3, 5, 21, 19, 2);
        circle(8.5f, 10, 1.8f);
        poly({3, 17, 9, 11.5f, 14, 16, 17, 13, 21, 17}, false);
        break;
    case Icon::ReAudition:
    case Icon::Wave:
        poly({2, 12, 5, 12, 7.5f, 6, 10.5f, 18, 13.5f, 4, 16.5f, 20, 18.5f, 10, 20, 12, 22, 12}, false);
        break;
    case Icon::ReEngineer:
    case Icon::Wrench: {
        /* open-ended ring head (gap faces up and right) plus a diagonal handle */
        arc(15.5f, 8.5f, 4.8f, kPi * .10f, kPi * 1.62f);
        d->AddLine(P(12.1f, 11.9f), P(5.2f, 18.8f), c, th * 2.1f);
        d->AddCircleFilled(P(5.2f, 18.8f), th * 1.05f, c);
        break;
    }
    case Icon::Graph:
        circle(6, 6, 2.6f);
        circle(18, 6, 2.6f);
        circle(12, 18, 2.6f);
        line(8.6f, 6, 15.4f, 6);
        line(7.3f, 8.3f, 10.7f, 15.7f);
        line(16.7f, 8.3f, 13.3f, 15.7f);
        break;
    case Icon::Settings:
    case Icon::Gear: {
        for (int i = 0; i < 8; ++i)
        {
            const float b = float(i) * kPi / 4;
            const float a[4] = {b - .30f, b - .17f, b + .17f, b + .30f};
            const float r[4] = {7.2f, 9.8f, 9.8f, 7.2f};
            for (int j = 0; j < 4; ++j)
                d->PathLineTo(P(12 + std::cos(a[j]) * r[j], 12 + std::sin(a[j]) * r[j]));
        }
        d->PathStroke(c, ImDrawFlags_Closed, th);
        if (icon == Icon::Settings && c == module_color(Module::Settings))
            c = hex(0xffffff);
        circle(12, 12, 3);
        break;
    }
    case Icon::Shield:
        d->PathLineTo(P(12, 3));
        d->PathLineTo(P(20, 6));
        d->PathLineTo(P(20, 12));
        d->PathBezierCubicCurveTo(P(20, 16.5f), P(16.5f, 19.5f), P(12, 21));
        d->PathBezierCubicCurveTo(P(7.5f, 19.5f), P(4, 16.5f), P(4, 12));
        d->PathLineTo(P(4, 6));
        d->PathStroke(c, ImDrawFlags_Closed, th);
        break;
    case Icon::Search:
        circle(10.5f, 10.5f, 6.5f);
        line(15.3f, 15.3f, 20.5f, 20.5f);
        break;
    case Icon::ChevronDown:
        poly({7, 9.5f, 12, 14.5f, 17, 9.5f}, false);
        break;
    case Icon::ChevronUp:
        poly({7, 14.5f, 12, 9.5f, 17, 14.5f}, false);
        break;
    case Icon::ChevronRight:
        poly({9.5f, 7, 14.5f, 12, 9.5f, 17}, false);
        break;
    case Icon::ChevronLeft:
        poly({14.5f, 7, 9.5f, 12, 14.5f, 17}, false);
        break;
    case Icon::Plus:
        line(12, 5, 12, 19);
        line(5, 12, 19, 12);
        break;
    case Icon::Minus:
        line(5, 12, 19, 12);
        break;
    case Icon::Close:
        line(6, 6, 18, 18);
        line(18, 6, 6, 18);
        break;
    case Icon::Check:
        poly({4.5f, 12.5f, 9.5f, 17.5f, 19.5f, 6.5f}, false);
        break;
    case Icon::Warning:
        poly({12, 3.5f, 21.5f, 20, 2.5f, 20}, true);
        line(12, 9.5f, 12, 14);
        dot(12, 17, 1.2f);
        break;
    case Icon::Error:
        circle(12, 12, 9);
        line(9, 9, 15, 15);
        line(15, 9, 9, 15);
        break;
    case Icon::Info:
        circle(12, 12, 9);
        line(12, 11, 12, 16.5f);
        dot(12, 7.8f, 1.2f);
        break;
    case Icon::Filter:
        poly({3, 5, 21, 5, 14, 13, 14, 20, 10, 18, 10, 13}, true);
        break;
    case Icon::Log:
    case Icon::List:
        line(8.5f, 6, 20, 6);
        line(8.5f, 12, 20, 12);
        line(8.5f, 18, 20, 18);
        dot(4.5f, 6, 1.3f);
        dot(4.5f, 12, 1.3f);
        dot(4.5f, 18, 1.3f);
        break;
    case Icon::Play:
        poly({7, 4.5f, 19, 12, 7, 19.5f}, true);
        break;
    case Icon::Pause:
        rect(6, 5, 10, 19, 1);
        rect(14, 5, 18, 19, 1);
        break;
    case Icon::Stop:
        rect(5.5f, 5.5f, 18.5f, 18.5f, 2);
        break;
    case Icon::File:
        poly({6, 3, 14, 3, 19, 8, 19, 21, 6, 21}, true);
        poly({14, 3, 14, 8, 19, 8}, false);
        break;
    case Icon::Eye:
    case Icon::EyeOff:
        d->PathLineTo(P(2, 12));
        d->PathBezierCubicCurveTo(P(6, 5), P(18, 5), P(22, 12));
        d->PathBezierCubicCurveTo(P(18, 19), P(6, 19), P(2, 12));
        d->PathStroke(c, ImDrawFlags_Closed, th);
        circle(12, 12, 3);
        if (icon == Icon::EyeOff)
            line(4, 4, 20, 20);
        break;
    case Icon::Camera:
        rect(3, 7, 21, 19, 2);
        poly({8, 7, 9.5f, 4.5f, 14.5f, 4.5f, 16, 7}, false);
        circle(12, 13, 3.5f);
        break;
    case Icon::Maximize:
        poly({4, 9, 4, 4, 9, 4}, false);
        poly({15, 4, 20, 4, 20, 9}, false);
        poly({20, 15, 20, 20, 15, 20}, false);
        poly({9, 20, 4, 20, 4, 15}, false);
        break;
    case Icon::Locate:
    case Icon::Target:
        circle(12, 12, 7);
        line(12, 2, 12, 6);
        line(12, 18, 12, 22);
        line(2, 12, 6, 12);
        line(18, 12, 22, 12);
        dot(12, 12, 1.8f);
        break;
    case Icon::Refresh: {
        arc(12, 12, 7.5f, -kPi * .35f, kPi * 1.4f);
        const ImVec2 e(12 + std::cos(-kPi * .35f) * 7.5f, 12 + std::sin(-kPi * .35f) * 7.5f);
        poly({e.x - 4.5f, e.y - .5f, e.x, e.y, e.x + .5f, e.y + 4.5f}, false);
        break;
    }
    case Icon::Download:
        line(12, 4, 12, 15);
        poly({7, 10, 12, 15, 17, 10}, false);
        poly({4, 16, 4, 20, 20, 20, 20, 16}, false);
        break;
    case Icon::Upload:
        line(12, 15, 12, 4);
        poly({7, 9, 12, 4, 17, 9}, false);
        poly({4, 16, 4, 20, 20, 20, 20, 16}, false);
        break;
    case Icon::More:
        dot(5.5f, 12, 1.7f);
        dot(12, 12, 1.7f);
        dot(18.5f, 12, 1.7f);
        break;
    case Icon::Bell:
        d->PathLineTo(P(5, 17));
        d->PathBezierCubicCurveTo(P(7, 15), P(6.5f, 4.5f), P(12, 4.5f));
        d->PathBezierCubicCurveTo(P(17.5f, 4.5f), P(17, 15), P(19, 17));
        d->PathStroke(c, ImDrawFlags_Closed, th);
        line(10, 20.5f, 14, 20.5f);
        break;
    case Icon::Jobs:
        line(4, 6, 20, 6);
        line(4, 12, 16, 12);
        line(4, 18, 11, 18);
        break;
    case Icon::Home:
        poly({3, 11, 12, 3.5f, 21, 11}, false);
        poly({5.5f, 9.5f, 5.5f, 20, 18.5f, 20, 18.5f, 9.5f}, false);
        break;
    case Icon::Pin:
        circle(12, 8.5f, 5);
        line(12, 13.5f, 12, 21);
        break;
    case Icon::Link:
        rect(2.5f, 8.5f, 13, 15.5f, 3.5f);
        rect(11, 8.5f, 21.5f, 15.5f, 3.5f);
        break;
    case Icon::Trash:
        line(4, 6.5f, 20, 6.5f);
        poly({9, 6.5f, 9, 3.5f, 15, 3.5f, 15, 6.5f}, false);
        poly({6, 6.5f, 7, 21, 17, 21, 18, 6.5f}, false);
        break;
    case Icon::Copy:
        rect(8, 8, 20, 20, 2);
        poly({4, 16, 4, 4, 16, 4}, false);
        break;
    case Icon::Sequence:
        poly({3, 19, 9, 11, 14, 15, 21, 5}, false);
        break;
    case Icon::ReWire: {
        const ImVec2 left[] = {P(9, 3), P(6, 5), P(6, 10), P(3, 12), P(6, 14), P(6, 19), P(9, 21)},
                     right[] = {P(15, 3), P(18, 5), P(18, 10), P(21, 12), P(18, 14), P(18, 19), P(15, 21)};
        d->AddPolyline(left, 7, c, 0, th);
        d->AddPolyline(right, 7, c, 0, th);
    }
    break;
    case Icon::ReConnect:
        rect(3, 3, 21, 21, 2);
        d->PathArcTo(P(12, 12), 5 * s, -IM_PI * .5f, IM_PI);
        d->PathStroke(c, 0, th);
        break;
    case Icon::Texture:
        rect(4, 4, 20, 20, 1.5f);
        d->AddRectFilled(P(4, 4), P(12, 12), with_alpha(c, .55f));
        d->AddRectFilled(P(12, 12), P(20, 20), with_alpha(c, .55f));
        break;
    case Icon::Code:
        poly({8, 7, 3, 12, 8, 17}, false);
        poly({16, 7, 21, 12, 16, 17}, false);
        break;
    case Icon::Lock:
        rect(5, 11, 19, 21, 2);
        arc(12, 8, 4, kPi, kPi * 2);
        line(8, 8, 8, 11);
        line(16, 8, 16, 11);
        break;
    case Icon::Unlock:
        rect(5, 11, 19, 21, 2);
        arc(12, 7, 4, kPi, kPi * 2);
        line(8, 7, 8, 11);
        break;
    case Icon::Magnet:
        arc(12, 11, 6, 0, kPi);
        line(6, 11, 6, 4);
        line(18, 11, 18, 4);
        line(3.5f, 7.5f, 8.5f, 7.5f);
        line(15.5f, 7.5f, 20.5f, 7.5f);
        break;
    case Icon::Sun:
        circle(12, 12, 4);
        for (int i = 0; i < 8; ++i)
        {
            const float a = float(i) * kPi / 4;
            line(12 + std::cos(a) * 7, 12 + std::sin(a) * 7, 12 + std::cos(a) * 9.5f, 12 + std::sin(a) * 9.5f);
        }
        break;
    case Icon::Clock:
        circle(12, 12, 9);
        poly({12, 7, 12, 12, 15.5f, 14}, false);
        break;
    case Icon::Door:
        rect(6, 3, 18, 21, 1);
        dot(15, 12.5f, 1.3f);
        break;
    case Icon::Flag:
        line(6, 3, 6, 21);
        poly({6, 4, 18, 4, 15, 8, 18, 12, 6, 12}, false);
        break;
    case Icon::Bolt:
        poly({13.5f, 3, 6, 13.5f, 11.5f, 13.5f, 10.5f, 21, 18, 10.5f, 12.5f, 10.5f}, true);
        break;
    case Icon::Person:
        circle(12, 5, 2.5f);
        line(12, 8, 12, 15);
        line(12, 15, 8, 21);
        line(12, 15, 16, 21);
        line(7, 11, 17, 11);
        break;
    case Icon::Crouch:
        circle(10, 6, 2.5f);
        poly({10, 9, 13, 15, 8, 17, 8, 21}, false);
        line(13, 15, 17, 20);
        line(6, 12, 15, 11);
        break;
    case Icon::Push:
        poly({5, 6, 11, 12, 5, 18}, false);
        poly({12, 6, 18, 12, 12, 18}, false);
        break;
    case Icon::Wind:
        line(3, 9, 16, 9);
        arc(16, 6.5f, 2.5f, kPi * .5f, -kPi);
        line(3, 15, 18, 15);
        arc(18, 17.5f, 2.5f, -kPi * .5f, kPi);
        line(3, 12, 11, 12);
        break;
    case Icon::Snow:
        line(12, 3, 12, 21);
        line(4.2f, 7.5f, 19.8f, 16.5f);
        line(4.2f, 16.5f, 19.8f, 7.5f);
        break;
    case Icon::Exit:
        poly({14, 4, 5, 4, 5, 20, 14, 20}, false);
        line(10, 12, 21, 12);
        poly({17, 8, 21, 12, 17, 16}, false);
        break;
    case Icon::Hook:
        line(12, 3, 12, 18);
        arc(12, 12, 6, 0, kPi);
        line(6, 12, 8.5f, 9.5f);
        line(18, 12, 15.5f, 9.5f);
        break;
    case Icon::Teleport:
        // jump from one pad to another
        poly({6, 16, 6, 10, 10, 6, 14, 6, 18, 10, 18, 15}, false);
        poly({15, 12, 18, 15, 21, 12}, false);
        line(3, 20, 9, 20);
        line(15, 20, 21, 20);
        break;
    case Icon::Gravity:
        line(12, 3, 12, 15);
        poly({7, 10, 12, 15, 17, 10}, false);
        line(4, 20, 20, 20);
        break;
    case Icon::Cylinder:
        d->AddEllipse(P(12, 6), ImVec2(7 * s, 2.5f * s), c, 0, 0, th);
        line(5, 6, 5, 18);
        line(19, 6, 19, 18);
        d->PathEllipticalArcTo(P(12, 18), ImVec2(7 * s, 2.5f * s), 0, 0, kPi);
        d->PathStroke(c, 0, th);
        break;
    case Icon::Torch:
        rect(2, 10, 9, 14, 1);
        poly({9, 10, 12, 8, 12, 16, 9, 14}, true);
        line(12, 8, 22, 4);
        line(12, 16, 22, 20);
        break;
    case Icon::Gun:
        poly({3, 8, 20, 8, 20, 12, 10, 12, 9, 18, 5, 18, 6, 12, 3, 12}, true);
        break;
    case Icon::ReDeploy: // brand object: install tray with a 45 degree arrow into it
        poly({3, 13, 21, 13, 15, 19, 9, 19}, true);
        line(12, 3, 12, 10);
        poly({8, 6, 12, 10, 16, 6}, false);
        break;
    case Icon::RePlug: // brand object: plugin cartridge with a 45 degree corner and 3 contacts
        poly({5, 4, 16, 4, 19, 7, 19, 15, 5, 15}, true);
        line(5, 9, 19, 9);
        line(8, 15, 8, 18);
        line(12, 15, 12, 20);
        line(16, 15, 16, 18);
        break;
    case Icon::ReLocalize: // brand object: two letter bubbles, "A" and a second script
        rect(3, 10, 13, 20, 1.5f);
        poly({5.5f, 18, 8, 12, 10.5f, 18}, false);
        line(6.5f, 16, 9.5f, 16);
        rect(15, 4, 21, 10, 1.5f);
        line(16.5f, 6, 19.5f, 6);
        line(18, 6, 18, 8.5f);
        break;
    case Icon::ReArmory: // brand object: pistol, slide over a grip raked at slope 1/4, trigger guard
        poly({3, 6, 21, 6, 21, 10, 10, 10, 8, 18, 3, 18, 5, 10, 3, 10}, true);
        poly({9.25f, 13, 14, 13, 14, 10}, false);
        break;
    case Icon::Rope:
        line(3, 5, 21, 13);
        line(12, 9, 12, 15);
        line(9, 15, 15, 15);
        break;
    case Icon::Water:
        for (float y : {8.f, 13.f, 18.f})
        {
            d->PathLineTo(P(3, y));
            d->PathBezierCubicCurveTo(P(6, y - 3), P(9, y - 3), P(12, y));
            d->PathBezierCubicCurveTo(P(15, y + 3), P(18, y + 3), P(21, y));
            d->PathStroke(c, 0, th);
        }
        break;
    case Icon::Brush:
        line(21, 3, 14.5f, 9.5f);
        poly({11.5f, 10.5f, 13.5f, 8.5f, 15.5f, 10.5f, 13.5f, 12.5f}, true);
        poly({11.5f, 12, 12, 14.5f, 8.5f, 19, 3, 21, 5, 15.5f, 9.5f, 12}, true);
        break;
    case Icon::Eraser:
        line(8, 19, 20, 19);
        poly({5, 14, 13, 5, 19, 10, 11, 19, 8, 19}, true);
        break;
    case Icon::Eyedropper:
        poly({4, 20, 5, 16, 13, 8, 16, 11, 8, 19}, true);
        line(12, 6, 18, 12);
        d->PathLineTo(P(12, 8));
        d->PathLineTo(P(15, 5));
        d->PathBezierCubicCurveTo(P(17.6f, 2.4f), P(21.6f, 6.4f), P(19, 9));
        d->PathLineTo(P(16, 12));
        d->PathStroke(c, ImDrawFlags_Closed, th);
        break;
    case Icon::ModBrowser: // brand object: a hammer crossed with a wrench
        line(5, 20, 14, 11);
        poly({11, 5, 14, 2, 21, 9, 18, 12}, true);
        line(19, 20, 10, 11);
        poly({7, 3, 9.5f, 5.5f, 9.5f, 8.5f, 6.5f, 8.5f, 4, 6, 3, 8, 5, 11, 8, 12, 10, 11, 12, 8, 11, 5}, false);
        break;
    case Icon::Heart:
        d->PathLineTo(P(12, 20));
        d->PathBezierCubicCurveTo(P(2, 13), P(3, 5), P(8, 5));
        d->PathBezierCubicCurveTo(P(10, 5), P(11, 6), P(12, 8));
        d->PathBezierCubicCurveTo(P(13, 6), P(14, 5), P(16, 5));
        d->PathBezierCubicCurveTo(P(21, 5), P(22, 13), P(12, 20));
        d->PathStroke(c, ImDrawFlags_Closed, th);
        break;
    case Icon::SmallGrid:
        for (float x : {3.f, 9.5f, 16.f})
            for (float y : {3.f, 9.5f, 16.f})
                rect(x, y, x + 5, y + 5, 0);
        break;
    default:
        circle(12, 12, 8);
        break;
    }
}
void icon(Icon id, ImU32 color, float size)
{
    if (size <= 0)
        size = ImGui::GetFontSize();
    if (!color)
        color = T().dim;
    auto *window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return;
    const float off = row_offset(size);
    const ImVec2 p(window->DC.CursorPos.x, window->DC.CursorPos.y + off);
    const ImRect bb(p, {p.x + size, p.y + size});
    ImGui::ItemSize(ImVec2(size, line_height(size)));
    if (!ImGui::ItemAdd(bb, 0))
        return;
    draw_icon(window->DrawList, id, bb.GetCenter(), size, color);
}

// ---------------------------------------------------------------- modules
const ModuleInfo &module_info(Module module)
{
    static const ModuleInfo table[kModuleCount + 1] = {
        {"ReSearch", "Browse", Icon::ReSearch, hex(0x4c8dff), "Browse packages and assets"},
        {"Mod browser", "Browse", Icon::ModBrowser, hex(0xf0566e), "Find, install and publish mods"},
        {"RePort", "Assets", Icon::RePort, hex(0x3fb8a8), "Port and convert packages, models, shaders and materials"},
        {"RePackage", "Assets", Icon::RePackage, hex(0xd9a441), "Build and edit RPAK packages"},
        {"ReIgnite", "Assets", Icon::ReIgnite, hex(0xe0773c), "Edit particle effects"},
        {"Project", "Assets", Icon::Project, hex(0x8f9bb3), "Your files, how they were made and what to make again"},
        {"ReMDL", "Models", Icon::ReMDL, hex(0x5ba3ff), "Compile and inspect models"},
        {"Model converter", "Models", Icon::Converter, hex(0x6fa8dc), "Convert models between formats", false},
        {"ReShader", "Shaders and materials", Icon::ReShader, hex(0xb07cff), "Design and generate shaders"},
        {"RePaint", "Shaders and materials", Icon::RePaint, hex(0x33d6aa),
         "Camo palettes, model skins and materials", false},
        {"ReDesign", "Shaders and materials", Icon::ReDesign, hex(0xe06c9f), "Design materials, camos and texture sheets"},
        {"Buffers", "Shaders and materials", Icon::Buffers, hex(0xc58af9), "Parameters of a material", false},
        {"Atlas", "Shaders and materials", Icon::Atlas, hex(0x7cc46a), "Texture atlases, interface pictures and flipbooks", false},
        {"ReBuild", "Editors", Icon::ReBuild, hex(0x4caf7a), "Edit maps"},
        {"ReInterface", "Editors", Icon::ReInterface, hex(0x58c4dc), "Edit RUI layouts, widgets and use prompts"},
        {"ReLocalize", "Editors", Icon::ReLocalize, hex(0xd555c8), "Load, compare, merge and check localization"},
        {"Native RUI", "Editors", Icon::NativeRui, hex(0x58c4dc), "Images inside the game's own RUI", false},
        {"ReAudition", "Editors", Icon::ReAudition, hex(0xc9962e), "Audio banks and events"},
        {"ReDirect", "Editors", Icon::Sequence, hex(0x8c7cf0), "Build in-game scenes with actors, animation and sound"},
        {"ReWire", "Editors", Icon::ReWire, hex(0xc98a5a), "Edit and check VScripts"},
        {"ReEngineer", "Analysis", Icon::ReEngineer, hex(0x4c8dff), "Look inside programs, packages and other files"},
        {"ReConnect", "Gameplay", Icon::ReConnect, hex(0xefdf4f), "Use prompts and interactable mods", false},
        {"ReArmory", "Gameplay", Icon::ReArmory, hex(0xe5484d), "Weapon configurations, mods and stats"},
        {"ReDeploy", "Gameplay", Icon::ReDeploy, hex(0xa8d13a), "Install, order and remove mods and plugins"},
        {"RePlug", "Gameplay", Icon::RePlug, hex(0xff7a1a), "Plugins of the game, in ReDeploy", false},
        {"Settings", "", Icon::Settings, hex(0xff7a1a), "Game folders, tools and appearance"},
        {"Unknown", "", Icon::None, hex(0x8b919c), ""}};
    const int i = int(module);
    return table[(i >= 0 && i < kModuleCount) ? i : kModuleCount];
}
void text_fit(ImDrawList *draw, ImVec2 pos, float max_x, ImU32 color, const char *text, const char *text_end)
{
    const ImVec2 size = ImGui::CalcTextSize(text, text_end);
    if (pos.x + size.x <= max_x)
    {
        draw->AddText(pos, color, text, text_end);
        return;
    }
    if (pos.x + ImGui::CalcTextSize("\xE2\x80\xA6").x > max_x)
        return; // no room for the ellipsis itself: half of it says nothing
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::RenderTextEllipsis(draw, pos, {max_x, pos.y + size.y}, max_x, text, text_end, &size);
    ImGui::PopStyleColor();
}
void text_fit_lines(ImDrawList *draw, ImVec2 pos, float width, int lines, ImU32 color, const char *text)
{
    const auto wrapped = wrap_lines(text, width);
    const float line = ImGui::GetTextLineHeight();
    for (int i = 0; i < std::min(int(wrapped.size()), std::max(lines, 1)); ++i)
        text_fit(draw, {pos.x, pos.y + line * i}, pos.x + width, color, wrapped[std::size_t(i)].first,
                 i + 1 >= lines ? text + std::strlen(text) : wrapped[std::size_t(i)].second);
}
void same_line_right(float width, float gap)
{
    // After an item the cursor stands at the start of the next line, so where the item ends is only known once the line
    // is taken up again.
    ImGui::SameLine(0, gap);
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), ImGui::GetWindowContentRegionMax().x - width));
}
bool module_listed(Module module)
{
    const int i = int(module);
    return i >= 0 && i < kModuleCount && module_info(module).listed;
}

namespace
{
ModuleArt module_art = nullptr;
}
void set_module_art(ModuleArt art)
{
    module_art = art;
}
void draw_module_icon(ImDrawList *d, Module module, ImVec2 c, float size, ImU32 color, float alpha)
{
    if (const ImTextureID art = module_art ? module_art(module, size) : ImTextureID{})
    {
        const ImVec2 p{std::floor(c.x - size * .5f), std::floor(c.y - size * .5f)};
        d->AddImage(ImTextureRef(art), p, {p.x + size, p.y + size}, {0, 0}, {1, 1},
                    ImGui::GetColorU32(ImVec4(1, 1, 1, alpha)));
        return;
    }
    draw_icon(d, module_info(module).icon, c, size, color);
}

// ---------------------------------------------------------------- header
namespace
{
bool module_dropdown(Module module, Module *switch_to, bool compact = false)
{
    auto *window = ImGui::GetCurrentWindow();
    const auto &t = T();
    const auto &m = M();
    const auto &info = module_info(module);
    ImFont *font = semibold_font();
    const float fs = compact ? ImGui::GetFontSize() : m.type_body;
    const char *title = module == Module::Atlas && !compact ? "Texture atlas" : info.name;
    const ImVec2 ts = text_size(font, fs, title);
    const float icon_size = std::round(fs * 1.25f), h = compact ? 24 * m.scale : m.control_h,
                w = m.space_s + (compact ? 0 : icon_size + m.space_s) + ts.x + m.space_s + fs * .7f + m.space_s;
    const ImVec2 p = window->DC.CursorPos;
    const ImRect bb(p, {p.x + w, p.y + h});
    ImGui::ItemSize(ImVec2(w, h));
    const ImGuiID id = window->GetID("##module");
    bool hovered = false, held = false;
    const bool pressed = behave(bb, id, &hovered, &held);
    auto *d = window->DrawList;
    d->AddRectFilled(bb.Min, bb.Max,
                     compact ? (hovered ? t.hover : t.raised) : with_alpha(info.color, hovered ? .28f : .18f),
                     m.radius_s);
    float x = bb.Min.x + m.space_s;
    if (!compact)
    {
        draw_module_icon(d, module, {x + icon_size * .5f, bb.GetCenter().y}, icon_size, info.color);
        x += icon_size + m.space_s;
    }
    draw_text(d, font, fs, {x, bb.Min.y + (h - ts.y) * .5f}, t.text, title);
    x += ts.x + m.space_s;
    draw_icon(d, Icon::ChevronDown, {x + fs * .35f, bb.GetCenter().y}, fs * .7f, t.dim);
    if (pressed)
        ImGui::OpenPopup("##module_menu");
    tooltip(info.description);
    bool changed = false;
    ImGui::SetNextWindowPos({bb.Min.x, bb.Max.y + m.space_xs});
    const ImGuiLayoutType saved = window->DC.LayoutType;
    if (ImGui::BeginPopup("##module_menu"))
    {
        const char *group = nullptr;
        for (int i = 0; i < kModuleCount; ++i)
        {
            const auto &mi = module_info(Module(i));
            if (Module(i) == Module::Settings || !module_listed(Module(i)))
                continue;
            if (!group || std::strcmp(group, mi.group))
            {
                if (group)
                    ImGui::Dummy({0, m.space_xs});
                group = mi.group;
                char buf[48];
                push_font_title();
                ImGui::PushStyleColor(ImGuiCol_Text, t.faint);
                ImGui::TextUnformatted(upper(buf, 48, mi.group));
                ImGui::PopStyleColor();
                pop_font();
            }
            ImGui::PushID(i);
            const ImVec2 rp = ImGui::GetCursorScreenPos();
            const float rh = m.row_h * .9f;
            if (ImGui::Selectable("##m", Module(i) == module, 0, {std::max(220 * m.scale, 0.f), rh}))
            {
                if (switch_to)
                    *switch_to = Module(i);
                changed = true;
            }
            auto *pd = ImGui::GetWindowDrawList();
            draw_icon(pd, mi.icon, {rp.x + m.space_s + fs * .5f, rp.y + rh * .5f}, fs, mi.color);
            draw_text(pd, body_font(), fs, {rp.x + m.space_s * 2 + fs, rp.y + (rh - fs) * .5f}, t.text, mi.name);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
                ImGui::SetTooltip("%s", mi.description);
            ImGui::PopID();
        }
        ImGui::EndPopup();
    }
    window->DC.LayoutType = saved;
    return changed;
}
}
bool compact_module_dropdown(Module module, Module *switch_to)
{
    return module_dropdown(module, switch_to, true);
}
bool area_header_begin(const char *id, Module module, Module *switch_to)
{
    auto &k = kit();
    IM_ASSERT(!k.header_open && "area_header_begin nested or missing area_header_end");
    ImGui::PushID(id);
    auto *window = ImGui::GetCurrentWindow();
    const auto &t = T();
    const auto &m = M();
    k.header_open = true;
    k.header_start = window->DC.CursorPos;
    k.header_width = ImGui::GetContentRegionAvail().x;
    const bool compact = module == Module::ReShader;
    k.header_height = compact ? m.control_h : m.header_h + m.strip_h;
    auto *d = window->DrawList;
    const ImVec2 a = k.header_start, b(a.x + k.header_width, a.y + k.header_height);
    d->AddRectFilled(a, b, compact ? t.bg : t.raised);
    if (!compact)
        d->AddRectFilled(a, {b.x, a.y + m.strip_h}, module_info(module).color);
    k.header_layout = window->DC.LayoutType;
    window->DC.LayoutType = ImGuiLayoutType_Horizontal;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {m.space_xs, m.space_xs});
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                        {m.space_s, std::max(0.f, (m.control_h - ImGui::GetFontSize()) * .5f)});
    k.header_vars = 2;
    window->DC.CursorPos = {a.x + m.space_s, a.y + (compact ? 0.f : m.strip_h + (m.header_h - m.control_h) * .5f)};
    window->DC.CurrLineSize = {0, 0};
    window->DC.CurrLineTextBaseOffset = ImGui::GetStyle().FramePadding.y;
    window->DC.IsSameLine = false;
    if (compact)
        window->DC.CursorPos.y += m.space_xs;
    module_dropdown(module, switch_to, compact);
    if (compact)
        window->DC.CursorPos.y = a.y;
    header_gap();
    return !window->SkipItems;
}
void header_gap()
{
    auto *window = ImGui::GetCurrentWindow();
    if (window->DC.LayoutType == ImGuiLayoutType_Horizontal)
        window->DC.CursorPos.x += M().space_m - ImGui::GetStyle().ItemSpacing.x;
    else
        ImGui::Dummy({0, M().space_m});
}
bool header_menu_begin(const char *label)
{
    auto *window = ImGui::GetCurrentWindow();
    const auto &t = T();
    const auto &m = M();
    const ImVec2 ts = ImGui::CalcTextSize(label, nullptr, true);
    const float h = m.control_h, w = ts.x + m.space_s * 2;
    const ImVec2 p(window->DC.CursorPos.x, window->DC.CursorPos.y + row_offset(h));
    const ImRect bb(p, {p.x + w, p.y + h});
    ImGui::ItemSize(ImVec2(w, line_height(h)));
    // Menus have IDs of their own: a button of the same window may carry the same word.
    const ImGuiID id = ImHashStr(label, 0, window->GetID("##header_menu"));
    bool hovered = false, held = false;
    const bool pressed = behave(bb, id, &hovered, &held);
    RSR_TUT_CONTROL_N("kit.header_menu.", label);
    const bool open = ImGui::IsPopupOpen(id, 0);
    if (hovered || open)
        window->DrawList->AddRectFilled(bb.Min, bb.Max, t.hover, m.radius_s);
    draw_text(window->DrawList, ImGui::GetFont(), ImGui::GetFontSize(),
              {bb.Min.x + m.space_s, bb.Min.y + (h - ts.y) * .5f}, t.text, label, label_end(label));
    if (pressed)
        ImGui::OpenPopupEx(id);
    ImGui::SetNextWindowPos({bb.Min.x, bb.Max.y + m.space_xs});
    const ImGuiLayoutType saved = window->DC.LayoutType;
    const bool shown = ImGui::BeginPopupEx(id, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar |
                                                   ImGuiWindowFlags_NoSavedSettings);
    if (!shown)
        window->DC.LayoutType = saved;
    return shown;
}
void header_menu_end()
{
    ImGui::EndPopup();
}
int area_header_end(const HeaderTail &tail)
{
    auto &k = kit();
    IM_ASSERT(k.header_open);
    auto *window = ImGui::GetCurrentWindow();
    const auto &t = T();
    const auto &m = M();
    int result = HeaderNone;
    const float fs = ImGui::GetFontSize();
    float log_w = 0, pri_w = 0, sec_w = 0;
    ImVec2 log_ts{}, pri_ts{}, sec_ts{};
    if (tail.log_label)
    {
        log_ts = ImGui::CalcTextSize(tail.log_label);
        log_w = m.space_s + fs * .85f + m.space_xs + log_ts.x + m.space_xs + fs * .6f + m.space_s;
    }
    if (tail.primary_label)
    {
        pri_ts = text_size(semibold_font(), fs, tail.primary_label);
        pri_w = m.space_m + (tail.primary_icon != Icon::None ? fs * .85f + m.space_s : 0) + pri_ts.x + m.space_m;
    }
    if (tail.secondary_label)
    {
        sec_ts = ImGui::CalcTextSize(tail.secondary_label);
        sec_w = m.space_m + sec_ts.x + m.space_m;
    }
    ImVec2 ext_ts{};
    float ext_w = 0;
    if (tail.extra_label)
    {
        ext_ts = ImGui::CalcTextSize(tail.extra_label);
        ext_w = m.space_m + (tail.extra_icon != Icon::None ? fs * .85f + m.space_s : 0) + ext_ts.x + m.space_m;
    }
    const float right = k.header_start.x + k.header_width - m.space_s;
    float x = right - pri_w - (log_w > 0 && pri_w > 0 ? m.space_s : 0) - log_w - (sec_w > 0 ? sec_w + m.space_s : 0) -
              (ext_w > 0 ? ext_w + m.space_s : 0);
    if (const float lacking = window->DC.CursorPos.x - x; lacking > 0)
    {
        // The menus take their room first; the main action gives up letters of its label, never its icon.
        x = window->DC.CursorPos.x;
        if (pri_w > 0)
            pri_w = std::max(pri_w - lacking, pri_w - pri_ts.x);
    }
    const float y =
        k.header_start.y + (k.header_height == m.control_h ? 0.f : m.strip_h + (m.header_h - m.control_h) * .5f);
    auto *d = window->DrawList;
    if (tail.log_label)
    {
        const ImRect bb({x, y}, {x + log_w, y + m.control_h});
        bool hovered = false, held = false;
        const bool log_hit = behave(bb, window->GetID("##header_log"), &hovered, &held);
        RSR_TUT_CONTROL("kit.header.log");
        if (log_hit)
            result |= HeaderLogClicked;
        if (hovered)
            d->AddRectFilled(bb.Min, bb.Max, t.hover, m.radius_s);
        const ImU32 c = tail.log_tone == Tone::Dim ? t.dim : tone_color(tail.log_tone);
        float cx = bb.Min.x + m.space_s;
        draw_icon(d, Icon::Log, {cx + fs * .425f, bb.GetCenter().y}, fs * .85f, c);
        cx += fs * .85f + m.space_xs;
        draw_text(d, ImGui::GetFont(), fs, {cx, bb.Min.y + (m.control_h - log_ts.y) * .5f}, c, tail.log_label);
        cx += log_ts.x + m.space_xs;
        draw_icon(d, Icon::ChevronDown, {cx + fs * .3f, bb.GetCenter().y}, fs * .6f, t.dim);
        tooltip("Open the log");
        x += log_w + m.space_s;
    }
    if (tail.extra_label)
    {
        const ImRect bb({x, y}, {x + ext_w, y + m.control_h});
        bool hovered = false, held = false;
        ImGui::BeginDisabled(!tail.extra_enabled);
        const bool hit = behave(bb, window->GetID("##header_extra"), &hovered, &held);
        RSR_TUT_CONTROL("kit.header.extra");
        if (hit)
            result |= HeaderExtraClicked;
        d->AddRectFilled(bb.Min, bb.Max, held || hovered ? t.line : t.hover, m.radius_s);
        const ImU32 c = tail.extra_enabled ? t.text : t.dim;
        float cx = bb.Min.x + m.space_m;
        if (tail.extra_icon != Icon::None)
        {
            draw_icon(d, tail.extra_icon, {cx + fs * .425f, bb.GetCenter().y}, fs * .85f, c);
            cx += fs * .85f + m.space_s;
        }
        draw_text(d, ImGui::GetFont(), fs, {cx, bb.Min.y + (m.control_h - ext_ts.y) * .5f}, c, tail.extra_label);
        ImGui::EndDisabled();
        tooltip(tail.extra_tooltip);
        x += ext_w + m.space_s;
    }
    if (tail.secondary_label)
    {
        const ImRect bb({x, y}, {x + sec_w, y + m.control_h});
        bool hovered = false, held = false;
        ImGui::BeginDisabled(!tail.secondary_enabled);
        const bool hit = behave(bb, window->GetID("##header_secondary"), &hovered, &held);
        RSR_TUT_TARGET("kit.header.secondary");
        if (hit)
            result |= HeaderSecondaryClicked;
        // the bar is t.raised: a step above it, so the button reads as one
        d->AddRectFilled(bb.Min, bb.Max, held || hovered ? t.line : t.hover, m.radius_s);
        draw_text(d, ImGui::GetFont(), fs, {bb.Min.x + m.space_m, bb.Min.y + (m.control_h - sec_ts.y) * .5f},
                  tail.secondary_enabled ? t.text : t.dim, tail.secondary_label);
        ImGui::EndDisabled();
        tooltip(tail.secondary_tooltip);
        x += sec_w + m.space_s;
    }
    if (tail.primary_label)
    {
        const ImRect bb({x, y}, {x + pri_w, y + m.control_h});
        bool hovered = false, held = false;
        ImGui::BeginDisabled(!tail.primary_enabled);
        const bool primary_hit = behave(bb, window->GetID("##header_primary"), &hovered, &held);
        RSR_TUT_TARGET("kit.header.primary"); // highlight only: a tutorial never presses a module's main action
        if (primary_hit)
            result |= HeaderPrimaryClicked;
        const ImU32 fill = !tail.primary_enabled ? with_alpha(t.accent, .35f)
                           : held                ? mix(t.accent, 0xff000000u, .15f)
                           : hovered             ? mix(t.accent, 0xffffffffu, .12f)
                                                 : t.accent;
        d->AddRectFilled(bb.Min, bb.Max, fill, m.radius_s);
        float cx = bb.Min.x + m.space_m;
        if (tail.primary_icon != Icon::None)
        {
            draw_icon(d, tail.primary_icon, {cx + fs * .425f, bb.GetCenter().y}, fs * .85f, t.on_accent);
            cx += fs * .85f + m.space_s;
        }
        ImGui::PushFont(semibold_font(), fs);
        const bool whole = cx + pri_ts.x <= bb.Max.x - m.space_m + 1;
        text_fit(d, {std::floor(cx), std::floor(bb.Min.y + (m.control_h - pri_ts.y) * .5f)},
                 whole ? bb.Max.x : bb.Max.x - m.space_s, t.on_accent, tail.primary_label);
        ImGui::PopFont();
        ImGui::EndDisabled();
        tooltip(whole ? tail.primary_tooltip : tail.primary_label);
    }
    ImGui::PopStyleVar(k.header_vars);
    k.header_vars = 0;
    window->DC.LayoutType = k.header_layout;
    window->DC.CurrLineSize = {0, 0};
    window->DC.IsSameLine = false;
    window->DC.CurrLineTextBaseOffset = 0;
    window->DC.CursorPos = k.header_start;
    ImGui::ItemSize(ImVec2(k.header_width, k.header_height - ImGui::GetStyle().ItemSpacing.y));
    window->DC.CursorPos.y = k.header_start.y + k.header_height;
    k.header_open = false;
    ImGui::PopID();
    return result;
}
void area_header_row2_begin(const char *id)
{
    auto &k = kit();
    IM_ASSERT(!k.row2_open);
    ImGui::PushID(id);
    auto *window = ImGui::GetCurrentWindow();
    const auto &t = T();
    const auto &m = M();
    k.row2_open = true;
    k.row2_start = window->DC.CursorPos;
    k.row2_width = ImGui::GetContentRegionAvail().x;
    const ImVec2 a = k.row2_start, b(a.x + k.row2_width, a.y + m.header2_h);
    window->DrawList->AddRectFilled(a, b, t.panel);
    window->DrawList->AddLine({a.x, b.y - 1}, {b.x, b.y - 1}, t.line);
    k.row2_layout = window->DC.LayoutType;
    window->DC.LayoutType = ImGuiLayoutType_Horizontal;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {m.space_s, m.space_xs});
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                        {m.space_s, std::max(0.f, (m.control_h - ImGui::GetFontSize()) * .5f)});
    window->DC.CursorPos = {a.x + m.space_m, a.y + (m.header2_h - m.control_h) * .5f};
    window->DC.CurrLineSize = {0, 0};
    window->DC.CurrLineTextBaseOffset = ImGui::GetStyle().FramePadding.y;
    window->DC.IsSameLine = false;
}
void area_header_row2_end()
{
    auto &k = kit();
    IM_ASSERT(k.row2_open);
    auto *window = ImGui::GetCurrentWindow();
    const auto &m = M();
    ImGui::PopStyleVar(2);
    window->DC.LayoutType = k.row2_layout;
    window->DC.CurrLineSize = {0, 0};
    window->DC.IsSameLine = false;
    window->DC.CurrLineTextBaseOffset = 0;
    window->DC.CursorPos = k.row2_start;
    ImGui::ItemSize(ImVec2(k.row2_width, m.header2_h - ImGui::GetStyle().ItemSpacing.y));
    window->DC.CursorPos.y = k.row2_start.y + m.header2_h;
    k.row2_open = false;
    ImGui::PopID();
}

// ---------------------------------------------------------------- controls
bool segmented(const char *id, int *value, const char *const *labels, int count, const Icon *icons,
               const char *const *tips, float width, const bool *enabled)
{
    auto *window = ImGui::GetCurrentWindow();
    if (window->SkipItems || count <= 0)
        return false;
    const auto &t = T();
    const auto &m = M();
    ImGui::PushID(id);
    const float fs = ImGui::GetFontSize(), h = m.control_h, inset = 2 * m.scale;
    // Segment width is recomputed per pass: any segment count, no fixed-size scratch, no per-frame allocation.
    auto segment_width = [&](int i) {
        const bool has_icon = icons && icons[i] != Icon::None;
        const bool has_label = labels && labels[i] && *labels[i];
        if (has_icon && !has_label)
            return h - inset * 2;
        float w = m.space_m * 2;
        if (has_icon)
            w += fs * .85f + (has_label ? m.space_xs + 2 : 0);
        if (has_label)
            w += ImGui::CalcTextSize(labels[i], nullptr, true).x;
        return w;
    };
    const int n = count;
    float total = inset * 2, widest = 0;
    for (int i = 0; i < n; ++i)
    {
        total += segment_width(i);
        widest = std::max(widest, segment_width(i));
    }
    const float equal = width > 0 ? (width - inset * 2) / float(n) : 0, share = width > 0 ? (width - total) / float(n) : 0;
    if (width > 0)
        total = width;
    auto filled_width = [&](int i) { return width <= 0 ? segment_width(i) : widest <= equal ? equal : segment_width(i) + share; };
    const ImVec2 p(window->DC.CursorPos.x, window->DC.CursorPos.y + row_offset(h));
    const ImRect all(p, {p.x + total, p.y + h});
    ImGui::ItemSize(ImVec2(total, line_height(h)));
    auto *d = window->DrawList;
    d->AddRectFilled(all.Min, all.Max, t.bg, m.radius_s + 1);
    bool changed = false;
    float x = p.x + inset;
    for (int i = 0; i < n; ++i)
    {
        const float seg_w = filled_width(i);
        const ImRect bb({x, p.y + inset}, {x + seg_w, p.y + h - inset});
        bool hovered = false, held = false;
        ImGui::BeginDisabled(enabled && !enabled[i]);
        const bool segment_hit = behave(bb, window->GetID(i), &hovered, &held);
        RSR_TUT_CONTROL_N("kit.segment.", tutorial_entry(id, labels ? labels[i] : nullptr, i));
        if (segment_hit && value && *value != i)
        {
            *value = i;
            changed = true;
        }
        if (tips && tips[i])
            tooltip(tips[i]);
        const bool on = value && *value == i;
        if (on)
            d->AddRectFilled(bb.Min, bb.Max, t.accent, m.radius_s);
        else if (hovered)
            d->AddRectFilled(bb.Min, bb.Max, t.hover, m.radius_s);
        const ImU32 shown = on ? t.on_accent : hovered ? t.text : t.dim;
        const ImU32 c = enabled && !enabled[i] ? ImGui::GetColorU32(shown) : shown;
        float cx = bb.Min.x + (icons && icons[i] != Icon::None && !(labels && labels[i] && *labels[i])
                                   ? (bb.GetWidth() - fs * .85f) * .5f
                                   : m.space_m + (seg_w - segment_width(i)) * .5f);
        if (icons && icons[i] != Icon::None)
        {
            draw_icon(d, icons[i], {cx + fs * .425f, bb.GetCenter().y}, fs * .85f, c);
            cx += fs * .85f + m.space_xs + 2;
        }
        if (labels && labels[i] && *labels[i])
        {
            const char *to = label_end(labels[i]);
            const bool whole = cx >= bb.Min.x && cx + ImGui::CalcTextSize(labels[i], to).x <= bb.Max.x;
            const float edge = whole ? 0.f : m.space_xs;
            text_fit(d, {std::floor(std::max(cx, bb.Min.x + edge)), std::floor(bb.Min.y + (bb.GetHeight() - fs) * .5f)},
                     bb.Max.x - edge, c, labels[i], to);
            if (!whole && hovered && !(tips && tips[i]))
                ImGui::SetItemTooltip("%.*s", int(to ? to - labels[i] : std::strlen(labels[i])), labels[i]);
        }
        ImGui::EndDisabled();
        x += seg_w;
    }
    ImGui::PopID();
    if (RSR_TUT_LIVE_)
        tutorial::detail::mark_group(RSR_TUT_FAMILY_("kit.segmented.", Int), id, all.Min, all.Max, changed);
    changed |= RSR_TUT_INT_N("kit.segmented.", id, value);
    return changed;
}
bool icon_button(const char *id, Icon ic, const char *tip, bool active, Tone tone)
{
    auto *window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return false;
    const auto &t = T();
    const auto &m = M();
    const float h = m.icon_button;
    const ImVec2 p(window->DC.CursorPos.x, window->DC.CursorPos.y + row_offset(h));
    const ImRect bb(p, {p.x + h, p.y + h});
    ImGui::ItemSize(ImVec2(h, line_height(h)));
    bool hovered = false, held = false;
    const bool pressed = behave(bb, window->GetID(id), &hovered, &held);
    RSR_TUT_TARGET_N("kit.icon_button.", id);
    if (active)
        window->DrawList->AddRectFilled(bb.Min, bb.Max, t.accent_soft, m.radius_s);
    else if (hovered)
        window->DrawList->AddRectFilled(bb.Min, bb.Max, t.hover, m.radius_s);
    const ImU32 c = active ? t.accent : tone != Tone::Neutral ? tone_color(tone) : hovered ? t.text : t.dim;
    draw_icon(window->DrawList, ic, bb.GetCenter(), ImGui::GetFontSize() * .9f, c);
    tooltip(tip);
    return pressed;
}
float toggle_switch_width()
{
    return M().control_h * 1.5f;
}
bool toggle_switch(const char *id, bool *on)
{
    auto *window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return false;
    const auto &t = T();
    const float h = M().control_h, w = toggle_switch_width(), track = h * .75f;
    const ImVec2 p(window->DC.CursorPos.x, window->DC.CursorPos.y + row_offset(h));
    ImGui::ItemSize(ImVec2(w, line_height(h)));
    const ImRect bb(p, {p.x + w, p.y + h});
    bool hovered = false, held = false, changed = false;
    if (behave(bb, window->GetID(id), &hovered, &held) && on)
    {
        *on = !*on;
        changed = true;
    }
    const bool active = on && *on;
    [[maybe_unused]] ImGuiContext &g = *ImGui::GetCurrentContext();
    IMGUI_TEST_ENGINE_ITEM_INFO(window->GetID(id), id,
                                g.LastItemData.StatusFlags | ImGuiItemStatusFlags_Checkable |
                                    (active ? ImGuiItemStatusFlags_Checked : 0));
    const float top = p.y + (h - track) * .5f, radius = track * .5f;
    auto *d = window->DrawList;
    d->AddRectFilled({p.x, top}, {p.x + w, top + track}, active ? t.accent : hovered ? t.hover : t.bg, radius);
    d->AddCircleFilled({active ? p.x + w - radius : p.x + radius, top + radius}, radius * .75f,
                       active ? t.bg : ImGui::GetColorU32(ImGuiCol_Text));
    return changed;
}
bool icon_toggle(const char *id, Icon ic, bool *on, const char *tip, const char *chevron_popup)
{
    auto *window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return false;
    const auto &t = T();
    const auto &m = M();
    const float h = m.icon_button, cw = chevron_popup ? h * .45f : 0;
    const ImVec2 p(window->DC.CursorPos.x, window->DC.CursorPos.y + row_offset(h));
    const ImRect bb(p, {p.x + h, p.y + h}), cb({p.x + h, p.y}, {p.x + h + cw, p.y + h});
    ImGui::ItemSize(ImVec2(h + cw, line_height(h)));
    ImGui::PushID(id);
    bool hovered = false, held = false, changed = false;
    if (behave(bb, window->GetID("##t"), &hovered, &held) && on)
    {
        *on = !*on;
        changed = true;
    }
    tooltip(tip);
    const bool active = on && *on;
    bool chov = false;
    if (chevron_popup)
    {
        bool cheld = false;
        if (behave(cb, window->GetID("##c"), &chov, &cheld))
            ImGui::OpenPopup(chevron_popup);
        tooltip("Options");
    }
    ImGui::PopID();
    auto *d = window->DrawList;
    const ImRect whole(bb.Min, cb.Max.x > bb.Max.x ? cb.Max : bb.Max);
    if (RSR_TUT_LIVE_)
        tutorial::detail::mark_group(RSR_TUT_FAMILY_("kit.icon_toggle.", Bool), id, whole.Min, whole.Max, changed);
    changed |= RSR_TUT_BOOL_N("kit.icon_toggle.", id, on);
    if (active)
        d->AddRectFilled(bb.Min, bb.Max, t.accent_soft, m.radius_s);
    if (hovered || chov)
        d->AddRectFilled(whole.Min, whole.Max, with_alpha(t.hover, active ? .6f : 1.f), m.radius_s);
    draw_icon(d, ic, bb.GetCenter(), ImGui::GetFontSize() * .9f, active ? t.accent : hovered ? t.text : t.dim);
    if (chevron_popup)
        draw_icon(d, Icon::ChevronDown, cb.GetCenter(), ImGui::GetFontSize() * .55f, chov ? t.text : t.dim);
    return changed;
}
bool chip(const char *label, Tone tone, bool dot, const char *tip)
{
    auto *window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return false;
    const auto &t = T();
    const auto &m = M();
    ImFont *font = body_font();
    const float fs = m.type_small, h = m.chip_h;
    const char *end = label_end(label);
    const ImVec2 ts = text_size(font, fs, label, end);
    const float dot_r = 3.5f * m.scale;
    const float w = m.space_s * 2 + ts.x + (dot ? dot_r * 2 + m.space_xs + 2 : 0);
    const ImVec2 p(window->DC.CursorPos.x, window->DC.CursorPos.y + row_offset(h));
    const ImRect bb(p, {p.x + w, p.y + h});
    ImGui::ItemSize(ImVec2(w, line_height(h)));
    bool hovered = false, held = false;
    const bool pressed = behave(bb, window->GetID(label), &hovered, &held);
    const ImU32 c = tone == Tone::Neutral ? t.dim : tone_color(tone);
    const ImU32 fill = tone == Tone::Accent ? t.accent_soft
                       : tone == Tone::Err  ? with_alpha(t.err, .14f)
                       : tone == Tone::Warn ? with_alpha(t.warn, .13f)
                                            : t.raised;
    auto *d = window->DrawList;
    d->AddRectFilled(bb.Min, bb.Max, hovered && tip ? mix(fill, t.hover, .5f) : fill, h * .5f);
    float x = bb.Min.x + m.space_s;
    if (dot)
    {
        d->AddCircleFilled({x + dot_r, bb.GetCenter().y}, dot_r, c);
        x += dot_r * 2 + m.space_xs + 2;
    }
    draw_text(d, font, fs, {x, bb.Min.y + (h - ts.y) * .5f}, c, label, end);
    tooltip(tip);
    return pressed;
}
void count_badge(int count, Tone tone)
{
    auto *window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return;
    const auto &t = T();
    const auto &m = M();
    char buf[16];
    std::snprintf(buf, sizeof buf, "%d", count);
    ImFont *font = body_font();
    const float fs = m.type_small, h = m.chip_h * .9f;
    const ImVec2 ts = text_size(font, fs, buf);
    const float w = std::max(h, ts.x + m.space_s * 1.5f);
    const ImVec2 p(window->DC.CursorPos.x,
                   window->DC.CursorPos.y + row_offset(h) +
                       (kit().header_open || kit().row2_open ? 0 : (ImGui::GetFrameHeight() - h) * .5f));
    const ImRect bb(p, {p.x + w, p.y + h});
    ImGui::ItemSize(ImVec2(w, line_height(h)));
    if (!ImGui::ItemAdd(bb, 0))
        return;
    const ImU32 c = tone == Tone::Neutral ? t.dim : tone_color(tone);
    const ImU32 fill = tone == Tone::Neutral ? t.raised : with_alpha(c, .18f);
    window->DrawList->AddRectFilled(bb.Min, bb.Max, fill, h * .5f);
    draw_text(window->DrawList, font, fs, {bb.Min.x + (w - ts.x) * .5f, bb.Min.y + (h - ts.y) * .5f}, c, buf);
}
void status_dot(Tone tone, float radius)
{
    auto *window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return;
    if (radius <= 0)
        radius = 3.5f * M().scale;
    const float h = line_height(ImGui::GetTextLineHeight());
    const ImVec2 p = window->DC.CursorPos;
    const ImRect bb(p, {p.x + radius * 2, p.y + h});
    ImGui::ItemSize(ImVec2(radius * 2, h));
    if (!ImGui::ItemAdd(bb, 0))
        return;
    window->DrawList->AddCircleFilled(bb.GetCenter(), radius, tone_color(tone));
}
namespace
{
bool button_impl(const char *label, Icon ic, ImVec2 size, bool enabled, int kind)
{
    auto *window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return false;
    const auto &t = T();
    const auto &m = M();
    ImFont *font = kind == 0 ? semibold_font() : body_font();
    const float fs = ImGui::GetFontSize();
    const char *end = label_end(label);
    ImVec2 ts = text_size(font, fs, label, end);
    const float icon_w = ic != Icon::None ? fs * .85f + (ts.x > 0 ? m.space_s : 0) : 0;
    const float h = size.y > 0 ? size.y : (kit().header_open || kit().row2_open ? m.control_h : m.button_h);
    const float w = size.x > 0 ? size.x
                               : (size.x < 0 ? std::max(1.f, ImGui::GetContentRegionAvail().x + size.x)
                                             : m.space_l * 2 + icon_w + ts.x);
    const ImVec2 p(window->DC.CursorPos.x, window->DC.CursorPos.y + row_offset(h));
    const ImRect bb(p, {p.x + w, p.y + h});
    ImGui::ItemSize(ImVec2(w, line_height(h)));
    // A surrounding BeginDisabled must also look disabled: the fill below is drawn by hand.
    enabled = enabled && !(ImGui::GetCurrentContext()->CurrentItemFlags & ImGuiItemFlags_Disabled);
    ImGui::BeginDisabled(!enabled);
    bool hovered = false, held = false;
    const bool pressed = behave(bb, window->GetID(label), &hovered, &held);
    RSR_TUT_TARGET_N("kit.button.", label); // highlight only
    ImGui::EndDisabled();
    ImU32 fill, text;
    if (kind == 0)
    {
        fill = !enabled  ? with_alpha(t.accent, .35f)
               : held    ? mix(t.accent, 0xff000000u, .15f)
               : hovered ? mix(t.accent, 0xffffffffu, .12f)
                         : t.accent;
        text = enabled ? t.on_accent : with_alpha(t.on_accent, .6f);
    }
    else
    {
        fill = held ? mix(t.hover, t.text, .10f) : hovered ? mix(t.hover, t.text, .05f) : t.hover;
        text = enabled ? t.text : t.faint;
    }
    auto *d = window->DrawList;
    d->AddRectFilled(bb.Min, bb.Max, fill, m.radius_s + 1);
    // Text wider than the button is cut in the middle, so the start and end of a path both stay readable.
    std::string shortened;
    const char *text_begin = label;
    const float room = w - icon_w - m.space_s * 2;
    if (ts.x > room)
    {
        std::vector<const char *> cuts;
        for (const char *c = label; c < end; ++c)
            if ((static_cast<unsigned char>(*c) & 0xc0) != 0x80)
                cuts.push_back(c);
        cuts.push_back(end);
        for (size_t keep = cuts.size() - 1; keep-- > 0;)
        {
            shortened.assign(label, cuts[keep / 2]);
            shortened += "...";
            shortened.append(cuts[cuts.size() - 1 - (keep - keep / 2)], end);
            ts = text_size(font, fs, shortened.c_str());
            if (ts.x <= room)
                break;
        }
        text_begin = shortened.c_str();
        end = text_begin + shortened.size();
    }
    const float content = icon_w + ts.x;
    float x = bb.Min.x + std::max(0.f, (w - content) * .5f);
    if (ic != Icon::None)
    {
        draw_icon(d, ic, {x + fs * .425f, bb.GetCenter().y}, fs * .85f, text);
        x += icon_w;
    }
    draw_text(d, font, fs, {x, bb.Min.y + (h - ts.y) * .5f}, text, text_begin, end);
    return pressed && enabled;
}
}
bool primary_button(const char *label, Icon ic, ImVec2 size, bool enabled)
{
    return button_impl(label, ic, size, enabled, 0);
}
bool secondary_button(const char *label, Icon ic, ImVec2 size, bool enabled)
{
    return button_impl(label, ic, size, enabled, 1);
}
bool link_button(const char *label, Icon ic)
{
    auto *window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return false;
    const auto &t = T();
    const auto &m = M();
    const float fs = ImGui::GetFontSize();
    const char *end = label_end(label);
    const ImVec2 ts = ImGui::CalcTextSize(label, end);
    const float icon_w = ic != Icon::None ? fs * .7f + m.space_xs : 0;
    const float h = ImGui::GetFrameHeight(), w = icon_w + ts.x;
    const ImVec2 p(window->DC.CursorPos.x, window->DC.CursorPos.y + row_offset(h));
    const ImRect bb(p, {p.x + w, p.y + h});
    ImGui::ItemSize(ImVec2(w, line_height(h)));
    bool hovered = false, held = false;
    const bool pressed = behave(bb, window->GetID(label), &hovered, &held);
    const ImU32 c = (ImGui::GetCurrentContext()->CurrentItemFlags & ImGuiItemFlags_Disabled) ? t.faint
                    : hovered ? mix(t.accent, 0xffffffffu, .15f)
                              : t.accent;
    float x = bb.Min.x;
    if (ic != Icon::None)
    {
        draw_icon(window->DrawList, ic, {x + fs * .35f, bb.GetCenter().y}, fs * .7f, c);
        x += icon_w;
    }
    draw_text(window->DrawList, ImGui::GetFont(), fs, {x, bb.Min.y + (h - ts.y) * .5f}, c, label, end);
    if (hovered)
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    return pressed;
}
void key_cap(const char *key)
{
    auto *window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return;
    const auto &t = T();
    const auto &m = M();
    ImFont *font = mono_font();
    const float fs = m.type_small * .92f;
    const ImVec2 ts = text_size(font, fs, key);
    const float h = fs + 4 * m.scale, w = ts.x + m.space_s;
    const float lh = ImGui::GetTextLineHeight();
    // The cap is centred on the text of its line: it follows a line aligned to frame padding, and the text after it
    // follows the cap when that is the taller one.
    const bool header = kit().header_open || kit().row2_open;
    const float above = header ? 0.f : std::max(0.f, (h - lh) * .5f);
    const float down = header ? 0.f : std::max(0.f, window->DC.CurrLineTextBaseOffset - above);
    const ImVec2 p(window->DC.CursorPos.x,
                   window->DC.CursorPos.y + std::max(0.f, (lh - h) * .5f) + down + row_offset(lh));
    const ImRect bb(p, {p.x + w, p.y + h});
    ImGui::ItemSize(ImVec2(w, line_height(std::max(lh, h))), header ? -1.f : above);
    if (!ImGui::ItemAdd(bb, 0))
        return;
    window->DrawList->AddRect(bb.Min, bb.Max, mix(t.line, t.dim, .25f), m.radius_s * .75f);
    draw_text(window->DrawList, font, fs, {bb.Min.x + (w - ts.x) * .5f, bb.Min.y + (h - ts.y) * .5f}, t.text, key);
}
void status_hint(const char *key, const char *verb)
{
    key_cap(key);
    ImGui::SameLine(0, M().space_xs + 2);
    ImGui::PushStyleColor(ImGuiCol_Text, T().dim);
    ImGui::TextUnformatted(verb);
    ImGui::PopStyleColor();
}
void progress_bar(float fraction, float width, Tone tone)
{
    auto *window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return;
    const auto &t = T();
    const auto &m = M();
    if (width <= 0)
        width = std::max(1.f, ImGui::GetContentRegionAvail().x);
    const float h = 4 * m.scale, lh = ImGui::GetFrameHeight();
    const ImVec2 p(window->DC.CursorPos.x, window->DC.CursorPos.y + (line_height(lh) - h) * .5f);
    const ImRect bb(p, {p.x + width, p.y + h});
    ImGui::ItemSize(ImVec2(width, line_height(lh)));
    if (!ImGui::ItemAdd(bb, 0))
        return;
    window->DrawList->AddRectFilled(bb.Min, bb.Max, t.raised, h * .5f);
    const float f = std::clamp(fraction, 0.f, 1.f);
    if (f > 0)
        window->DrawList->AddRectFilled(bb.Min, {bb.Min.x + width * f, bb.Max.y}, tone_color(tone), h * .5f);
}
bool search_field(const char *id, char *buffer, int buffer_size, const char *hint, const char *key, float width)
{
    auto *window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return false;
    const auto &t = T();
    const auto &m = M();
    const float fs = ImGui::GetFontSize();
    const float icon_w = fs * .85f;
    if (width <= 0)
        width = std::max(80 * m.scale, ImGui::GetContentRegionAvail().x);
    const float key_w = key ? text_size(mono_font(), m.type_small * .92f, key).x + m.space_s * 2 : 0;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {m.space_s * 2 + icon_w, ImGui::GetStyle().FramePadding.y});
    ImGui::SetNextItemWidth(width);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, t.bg);
    bool changed = ImGui::InputTextWithHint(id, hint, buffer, size_t(buffer_size));
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    changed |= RSR_TUT_TEXT_N("kit.search.", id, buffer, size_t(buffer_size));
    const ImRect bb = ImGui::GetCurrentContext()->LastItemData.Rect;
    draw_icon(window->DrawList, Icon::Search, {bb.Min.x + m.space_s + icon_w * .5f, bb.GetCenter().y}, icon_w, t.faint);
    if (key && !ImGui::IsItemActive() && !*buffer)
    {
        ImFont *mf = mono_font();
        const float kfs = m.type_small * .92f;
        const ImVec2 ts = text_size(mf, kfs, key);
        const ImVec2 kp(bb.Max.x - key_w + m.space_xs, bb.GetCenter().y - (kfs + 4 * m.scale) * .5f);
        window->DrawList->AddRectFilled(kp, {kp.x + ts.x + m.space_s, kp.y + kfs + 4 * m.scale}, t.raised,
                                        m.radius_s * .75f);
        draw_text(window->DrawList, mf, kfs, {kp.x + m.space_xs, kp.y + 2 * m.scale}, t.dim, key);
    }
    return changed;
}

// ---------------------------------------------------------------- panels
bool section_title(const char *label, int count, Icon action, const char *action_tooltip)
{
    auto *window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return false;
    const auto &t = T();
    const auto &m = M();
    char buf[96];
    upper(buf, 96, label);
    ImFont *font = semibold_font();
    const float fs = m.type_title;
    const ImVec2 ts = text_size(font, fs, buf, label_end(buf));
    const float w = ImGui::GetContentRegionAvail().x, h = m.row_h;
    const ImVec2 p = window->DC.CursorPos;
    const ImRect bb(p, {p.x + w, p.y + h});
    ImGui::ItemSize(ImVec2(w, h - ImGui::GetStyle().ItemSpacing.y));
    if (!ImGui::ItemAdd(bb, 0))
        return false;
    RSR_TUT_CONTROL_N("kit.section.", label);
    auto *d = window->DrawList;
    draw_text(d, font, fs, {p.x, p.y + (h - ts.y) * .5f}, t.dim, buf, label_end(buf));
    if (count >= 0)
    {
        char cb[16];
        std::snprintf(cb, sizeof cb, "%d", count);
        const ImVec2 cs = text_size(body_font(), m.type_small, cb);
        const float bh = m.chip_h * .85f, bw = std::max(bh, cs.x + m.space_s * 1.5f);
        const ImVec2 bp(p.x + ts.x + m.space_s, p.y + (h - bh) * .5f);
        d->AddRectFilled(bp, {bp.x + bw, bp.y + bh}, t.raised, bh * .5f);
        draw_text(d, body_font(), m.type_small, {bp.x + (bw - cs.x) * .5f, bp.y + (bh - cs.y) * .5f}, t.dim, cb);
    }
    bool clicked = false;
    if (action != Icon::None)
    {
        const float s = m.icon_button;
        const ImRect ab({bb.Max.x - s, p.y + (h - s) * .5f}, {bb.Max.x, p.y + (h + s) * .5f});
        bool hovered = false, held = false;
        ImGui::PushID(label);
        clicked = behave(ab, window->GetID("##action"), &hovered, &held);
        tooltip(action_tooltip);
        ImGui::PopID();
        if (hovered)
            d->AddRectFilled(ab.Min, ab.Max, t.hover, m.radius_s);
        draw_icon(d, action, ab.GetCenter(), ImGui::GetFontSize() * .85f, hovered ? t.text : t.dim);
    }
    return clicked;
}
bool section_header(const char *label, int count, bool default_open)
{
    auto *window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return false;
    const auto &t = T();
    const auto &m = M();
    const ImGuiID id = window->GetID(label);
    auto *storage = ImGui::GetStateStorage();
    bool open = storage->GetBool(id, default_open);
    const float w = ImGui::GetContentRegionAvail().x, h = m.row_h;
    const ImVec2 p = window->DC.CursorPos;
    const ImRect bb(p, {p.x + w, p.y + h});
    ImGui::ItemSize(ImVec2(w, h - ImGui::GetStyle().ItemSpacing.y));
    bool hovered = false, held = false;
    const bool section_hit = behave(bb, id, &hovered, &held);
    RSR_TUT_CONTROL_N("kit.section.", label);
    if (section_hit)
    {
        open = !open;
        storage->SetBool(id, open);
    }
    auto *d = window->DrawList;
    if (hovered)
        d->AddRectFilled(bb.Min, bb.Max, with_alpha(t.hover, .6f), m.radius_s);
    const float fs = ImGui::GetFontSize();
    draw_icon(d, open ? Icon::ChevronDown : Icon::ChevronRight, {p.x + fs * .4f, bb.GetCenter().y}, fs * .75f, t.dim);
    ImFont *font = semibold_font();
    const char *end = label_end(label);
    const ImVec2 ts = text_size(font, fs, label, end);
    const float tx = p.x + fs * .8f + m.space_s;
    draw_text(d, font, fs, {tx, p.y + (h - ts.y) * .5f}, t.text, label, end);
    if (count >= 0)
    {
        char cb[16];
        std::snprintf(cb, sizeof cb, "%d", count);
        draw_text(d, body_font(), m.type_small, {tx + ts.x + m.space_s, p.y + (h - m.type_small) * .5f}, t.faint, cb);
    }
    return open;
}
bool more_options(const char *id, int count, const char *label)
{
    auto *window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return false;
    const auto &t = T();
    const auto &m = M();
    const ImGuiID sid = window->GetID(id);
    auto *storage = ImGui::GetStateStorage();
    bool open = storage->GetBool(sid, false);
    const float fs = ImGui::GetFontSize();
    const ImVec2 ts = ImGui::CalcTextSize(label);
    char cb[16] = "";
    if (count >= 0)
        std::snprintf(cb, sizeof cb, "%d", count);
    const ImVec2 cs = text_size(body_font(), m.type_small, cb);
    const float h = m.row_h, w = fs * .7f + m.space_s + ts.x + (count >= 0 ? m.space_s + cs.x : 0);
    const ImVec2 p = window->DC.CursorPos;
    const ImRect bb(p, {p.x + w, p.y + h});
    ImGui::ItemSize(ImVec2(w, h - ImGui::GetStyle().ItemSpacing.y));
    bool hovered = false, held = false;
    if (behave(bb, sid, &hovered, &held))
    {
        open = !open;
        storage->SetBool(sid, open);
    }
    auto *d = window->DrawList;
    const ImU32 c = hovered ? mix(t.accent, 0xffffffffu, .15f) : t.accent;
    draw_icon(d, open ? Icon::ChevronDown : Icon::ChevronRight, {p.x + fs * .35f, bb.GetCenter().y}, fs * .7f, c);
    draw_text(d, ImGui::GetFont(), fs, {p.x + fs * .7f + m.space_s, p.y + (h - ts.y) * .5f}, c, label);
    if (count >= 0)
        draw_text(d, body_font(), m.type_small, {p.x + fs * .7f + m.space_s * 2 + ts.x, p.y + (h - cs.y) * .5f},
                  t.faint, cb);
    if (hovered)
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    return open;
}
void prop_label(const char *label)
{
    const float x = ImGui::GetCursorPosX();
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, T().dim);
    ImGui::TextUnformatted(label, label_end(label));
    ImGui::PopStyleColor();
    // A label wider than the column moves its control along instead of running under it.
    ImGui::SameLine(x + std::max(M().label_w, ImGui::CalcTextSize(label, label_end(label)).x + M().space_s));
    ImGui::SetNextItemWidth(-FLT_MIN);
}
void hint_box(const char *text, Tone tone, Icon ic)
{
    auto *window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return;
    const auto &t = T();
    const auto &m = M();
    const float w = ImGui::GetContentRegionAvail().x, fs = ImGui::GetFontSize(), icon_s = fs * .9f;
    const float wrap = std::max(40.f, w - m.space_m * 2 - icon_s - m.space_s);
    const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(fs, FLT_MAX, wrap, text);
    const float h = std::max(ts.y, icon_s) + m.space_m * 2;
    const ImVec2 p = window->DC.CursorPos;
    const ImRect bb(p, {p.x + w, p.y + h});
    ImGui::ItemSize(bb);
    if (!ImGui::ItemAdd(bb, 0))
        return;
    auto *d = window->DrawList;
    const ImU32 c = tone_color(tone);
    d->AddRectFilled(bb.Min, bb.Max, mix(t.raised, c, .06f), m.radius_m);
    draw_icon(d, ic, {p.x + m.space_m + icon_s * .5f, p.y + m.space_m + fs * .5f}, icon_s, c);
    d->AddText(ImGui::GetFont(), fs, {p.x + m.space_m + icon_s + m.space_s, p.y + m.space_m}, t.text, text, nullptr,
               wrap);
}

void tool_ribbon_begin(const char *id, float height)
{
    const auto &m = M();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {(m.ribbon_w - 32 * m.scale) * .5f, m.space_s});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 2 * m.scale});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, T().panel);
    ImGui::BeginChild(id, {m.ribbon_w, height}, ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
}
bool ribbon_tool(const char *id, Icon ic, const char *tip, bool active, bool has_variants)
{
    auto *window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return false;
    const auto &t = T();
    const auto &m = M();
    const float s = 32 * m.scale;
    const ImVec2 p = window->DC.CursorPos;
    const ImRect bb(p, {p.x + s, p.y + s});
    ImGui::ItemSize(bb);
    bool hovered = false, held = false;
    const bool pressed = behave(bb, window->GetID(id), &hovered, &held);
    RSR_TUT_CONTROL_N("kit.ribbon_tool.", id);
    auto *d = window->DrawList;
    if (active)
        d->AddRectFilled(bb.Min, bb.Max, t.accent, m.radius_m);
    else if (hovered)
        d->AddRectFilled(bb.Min, bb.Max, t.hover, m.radius_m);
    const ImU32 c = active ? t.on_accent : hovered ? t.text : t.dim;
    draw_icon(d, ic, bb.GetCenter(), s * .6f, c);
    if (has_variants)
    {
        const float k = 5 * m.scale;
        d->AddTriangleFilled({bb.Max.x - 2 * m.scale, bb.Max.y - 2 * m.scale - k},
                             {bb.Max.x - 2 * m.scale, bb.Max.y - 2 * m.scale},
                             {bb.Max.x - 2 * m.scale - k, bb.Max.y - 2 * m.scale}, c);
    }
    tooltip(tip);
    return pressed;
}
void ribbon_gap()
{
    ImGui::Dummy({1, 8 * M().scale});
}
void tool_ribbon_end()
{
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

bool properties_tabs(const char *id, const PropTab *tabs, int count, int *active, float height)
{
    auto *window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return false;
    const auto &t = T();
    const auto &m = M();
    if (height <= 0)
        height = std::max(1.f, ImGui::GetContentRegionAvail().y);
    const float w = m.tab_strip_w, s = 32 * m.scale;
    const ImVec2 p = window->DC.CursorPos;
    const ImRect strip(p, {p.x + w, p.y + height});
    ImGui::ItemSize(strip);
    if (!ImGui::ItemAdd(strip, 0))
        return false;
    auto *d = window->DrawList;
    d->AddRectFilled(strip.Min, strip.Max, t.panel);
    d->AddLine({strip.Max.x - 1, strip.Min.y}, {strip.Max.x - 1, strip.Max.y}, t.line);
    ImGui::PushID(id);
    bool changed = false;
    float y = p.y + m.space_s;
    for (int i = 0; i < count; ++i)
    {
        const ImRect bb({p.x + (w - s) * .5f, y}, {p.x + (w + s) * .5f, y + s});
        bool hovered = false, held = false;
        const bool tab_hit = behave(bb, window->GetID(i), &hovered, &held);
        RSR_TUT_CONTROL_N("kit.proptab.", tutorial_entry(id, tabs[i].tooltip, i));
        if (tab_hit && active && *active != i)
        {
            *active = i;
            changed = true;
        }
        if (tabs[i].tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
            ImGui::SetTooltip("%s", tabs[i].tooltip);
        const bool on = active && *active == i;
        if (on)
            d->AddRectFilled(bb.Min, bb.Max, t.accent_soft, m.radius_m);
        else if (hovered)
            d->AddRectFilled(bb.Min, bb.Max, t.hover, m.radius_m);
        draw_icon(d, tabs[i].icon, bb.GetCenter(), s * .56f, on ? t.accent : hovered ? t.text : t.dim);
        if (tabs[i].badge > 0)
        {
            const float r = 4 * m.scale;
            d->AddCircleFilled({bb.Max.x - r, bb.Min.y + r}, r, tone_color(tabs[i].badge_tone));
        }
        y += s + m.space_xs;
    }
    ImGui::PopID();
    return changed;
}
int properties_column_begin(const char *id, const PropTab *tabs, int count, int *active, ImVec2 size)
{
    const auto &m = M();
    ImGui::PushID(id);
    ImVec2 avail = ImGui::GetContentRegionAvail();
    if (size.x <= 0)
        size.x = avail.x;
    if (size.y <= 0)
        size.y = avail.y;
    ImGui::BeginGroup();
    properties_tabs("##tabs", tabs, count, active, size.y);
    ImGui::SameLine(0, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.pad, m.space_m});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, T().panel);
    ImGui::BeginChild("##content", {std::max(1.f, size.x - m.tab_strip_w), size.y},
                      ImGuiChildFlags_AlwaysUseWindowPadding);
    return active ? *active : 0;
}
void properties_column_end()
{
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    ImGui::EndGroup();
    ImGui::PopID();
}

// ---------------------------------------------------------------- cards and lists
namespace
{
void thumb(ImDrawList *d, ImRect r, bool has_texture, ImTextureRef tex, Icon ic, ImU32 ic_color, float rounding)
{
    const auto &t = T();
    d->AddRectFilled(r.Min, r.Max, t.bg, rounding);
    if (has_texture)
        d->AddImageRounded(tex, r.Min, r.Max, {0, 0}, {1, 1}, IM_COL32_WHITE, rounding);
    else
        draw_icon(d, ic, r.GetCenter(), r.GetHeight() * .5f, ic_color ? ic_color : t.dim);
}
}
bool thumb_row(const char *id, const ThumbRow &row, float width)
{
    auto *window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return false;
    const auto &t = T();
    const auto &m = M();
    if (width <= 0)
        width = ImGui::GetContentRegionAvail().x;
    const float side = row.side > 0 ? row.side : m.thumb, h = side + m.space_s * 2;
    const ImVec2 p = window->DC.CursorPos;
    const ImRect bb(p, {p.x + width, p.y + h});
    ImGui::ItemSize(ImVec2(width, h - ImGui::GetStyle().ItemSpacing.y + 2 * m.scale));
    bool hovered = false, held = false;
    const bool pressed = behave(bb, window->GetID(id), &hovered, &held);
    auto *d = window->DrawList;
    if (row.selected)
    {
        d->AddRectFilled(bb.Min, bb.Max, t.accent_soft, m.radius_m);
        d->AddRect(bb.Min, bb.Max, with_alpha(t.accent, .85f), m.radius_m, 0, 1.f);
    }
    else if (hovered)
        d->AddRectFilled(bb.Min, bb.Max, t.hover, m.radius_m);
    const ImRect tr({p.x + m.space_s, p.y + m.space_s}, {p.x + m.space_s + side, p.y + m.space_s + side});
    thumb(d, tr, row.has_texture, row.texture, row.icon, row.icon_color, m.radius_s);
    /* right status */
    float right = bb.Max.x - m.space_m;
    if (row.status || row.status_dot_only)
    {
        const ImU32 c = tone_color(row.status_tone);
        if (row.status_dot_only || !row.status)
        {
            const float r = 3.5f * m.scale;
            d->AddCircleFilled({right - r, bb.GetCenter().y}, r, c);
            right -= r * 2 + m.space_s;
        }
        else
        {
            const float fs = m.type_small;
            const ImVec2 ts = text_size(body_font(), fs, row.status);
            const float r = 3.5f * m.scale, ch = m.chip_h, cw = m.space_s * 2 + r * 2 + m.space_xs + 2 + ts.x;
            const ImVec2 cp(right - cw, bb.GetCenter().y - ch * .5f);
            const ImU32 fill = row.status_tone == Tone::Err      ? with_alpha(t.err, .14f)
                               : row.status_tone == Tone::Warn   ? with_alpha(t.warn, .13f)
                               : row.status_tone == Tone::Accent ? t.accent_soft
                                                                 : t.raised;
            d->AddRectFilled(cp, {cp.x + cw, cp.y + ch}, fill, ch * .5f);
            d->AddCircleFilled({cp.x + m.space_s + r, cp.y + ch * .5f}, r, c);
            draw_text(d, body_font(), fs, {cp.x + m.space_s + r * 2 + m.space_xs + 2, cp.y + (ch - ts.y) * .5f}, c,
                      row.status);
            right = cp.x - m.space_s;
        }
    }
    const float tx = tr.Max.x + m.space_m;
    const float fs = ImGui::GetFontSize();
    // A title wider than the text column wraps onto as many lines as the row height holds (taller thumbnails), then
    // ends in an ellipsis; the full text shows on hover.
    const float text_w = std::max(1.f, right - tx), below = row.subtitle ? m.type_small + 2 * m.scale : 0.f;
    const int lines = std::max(1, int((h - 2 * m.space_s - below) / fs));
    ImGui::PushFont(body_font(), fs);
    const int wrapped = int(wrap_lines(row.title, text_w).size());
    const float title_h = fs * float(std::clamp(wrapped, 1, lines));
    const float ty = bb.GetCenter().y - (title_h + below) * .5f;
    text_fit_lines(d, {std::floor(tx), std::floor(ty)}, text_w, lines, t.text, row.title);
    ImGui::PopFont();
    bool shortened = wrapped > lines;
    if (row.subtitle)
    {
        ImGui::PushFont(body_font(), m.type_small);
        shortened |= ImGui::CalcTextSize(row.subtitle).x > text_w;
        text_fit(d, {std::floor(tx), std::floor(ty + title_h + 2 * m.scale)}, tx + text_w, t.dim, row.subtitle);
        ImGui::PopFont();
    }
    if (shortened && hovered)
        ImGui::SetItemTooltip("%s%s%s", row.title, row.subtitle ? "\n" : "", row.subtitle ? row.subtitle : "");
    return pressed;
}
Icon icon_named(std::string_view name)
{
    static constexpr std::string_view names[] = {
        "None",        "ReSearch",    "RePort",      "RePackage",   "ReIgnite", "Project",   "ReMDL",       "Converter",
        "ReShader",    "RePaint",      "ReDesign",    "Buffers",     "Atlas",  "ReBuild", "ReInterface", "NativeRui",
        "ReAudition",  "ReEngineer",   "Settings",    "Wrench", "Gear",      "Shield",      "Search",
        "ChevronDown", "ChevronRight", "ChevronUp",   "ChevronLeft", "Plus",   "Minus",     "Close",       "Check",
        "Warning",     "Error",        "Info",        "Filter",      "Log",    "Play",      "Pause",       "Stop",
        "Folder",      "File",         "Eye",         "EyeOff",      "Grid",   "List",      "Camera",      "Maximize",
        "Graph",       "Locate",       "Refresh",     "Download",    "Upload", "More",      "Bell",        "Jobs",
        "Home",        "Pin",          "Link",        "Trash",       "Edit",   "Copy",      "Image",       "Cube",
        "Sphere",      "Sequence",     "Texture",     "Material",    "Code",   "Lock",      "Unlock",      "Layers",
        "Sliders",     "Wave",         "Target",      "Magnet",      "Sun",    "Clock",     "Door",        "Flag",
        "Bolt",        "Person",       "Crouch",      "Push",        "Wind",   "Snow",      "Exit",        "Hook",
        "Teleport",    "Gravity",      "Cylinder",    "Torch",       "Gun",    "Rope",      "Brush",       "Water",
        "ReConnect",   "ReWire",       "ReDeploy",    "ReLocalize",  "ReArmory",
        "RePlug",      "Eraser",       "Eyedropper", "ModBrowser", "Heart",  "SmallGrid"};
    static_assert(std::size(names) == std::size_t(Icon::Count), "icon names follow the Icon enum");
    // Icon names saved before the module renames keep resolving.
    static constexpr std::pair<std::string_view, Icon> renamed[] = {
        {/*kRenamed*/ "Retriever", Icon::ReSearch}, {/*kRenamed*/ "ReEFCT", Icon::ReIgnite},
        {/*kRenamed*/ "ReBuilder", Icon::ReBuild},   {/*kRenamed*/ "ReVerberate", Icon::ReAudition},
        {/*kRenamed*/ "Interact", Icon::ReConnect},  {/*kRenamed*/ "Squirrel", Icon::ReWire}};
    for (std::size_t i = 1; i < std::size(names); ++i)
        if (names[i] == name)
            return Icon(i);
    for (const auto &[legacy, icon] : renamed)
        if (legacy == name)
            return icon;
    return Icon::None;
}
float thumb_caption_height(int lines)
{
    const auto &m = M();
    return m.type_small + (std::max(lines, 1) - 1) * text_size(body_font(), m.type_small, "Ag").y + m.space_s;
}
namespace
{
// Greedy caption wrap into lines no wider than width: prefer a space, then a name separator (_ / - .), then any
// character, so long asset names never clip.
std::vector<std::pair<const char *, const char *>> wrap_font(ImFont *font, const char *text, float fs, float width)
{
    std::vector<std::pair<const char *, const char *>> lines;
    const char *at = text, *end = text + std::strlen(text);
    while (at < end)
    {
        while (at < end && *at == ' ')
            ++at;
        if (at == end)
            break;
        if (text_size(font, fs, at, end).x <= width)
        {
            lines.push_back({at, end});
            break;
        }
        const auto next = [&](const char *c) {
            unsigned int letter = 0;
            return c + std::max(1, ImTextCharFromUtf8(&letter, c, end));
        };
        const char *fit = next(at); // at least one character per line
        while (fit < end && text_size(font, fs, at, next(fit)).x <= width)
            fit = next(fit);
        const char *cut = nullptr;
        for (const char *c = fit; c > at && !cut; --c)
            if (c[-1] != ' ' && c < end && *c == ' ')
                cut = c;
        for (const char *c = fit; c > at + 1 && !cut; --c)
            if (std::strchr("_/-.\\", c[-1]))
                cut = c;
        if (!cut)
            cut = fit;
        lines.push_back({at, cut});
        at = cut;
    }
    return lines;
}
std::vector<std::pair<const char *, const char *>> wrap_caption(const char *text, float fs, float width)
{
    return wrap_font(body_font(), text, fs, width);
}
} // namespace
std::vector<std::pair<const char *, const char *>> wrap_lines(const char *text, float width)
{
    return wrap_font(ImGui::GetFont(), text, ImGui::GetFontSize(), width);
}
int thumb_caption_lines(const char *caption, float tile_width)
{
    if (!caption || !*caption)
        return 1;
    const auto &m = M();
    return std::max(1, int(wrap_caption(caption, m.type_small, std::max(1.f, tile_width - 2 * m.space_xs)).size()));
}
bool thumb_card(const char *id, const ThumbCard &card, ImVec2 size)
{
    auto *window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return false;
    const auto &t = T();
    const auto &m = M();
    const float fs = m.type_small, line_h = text_size(body_font(), fs, "Ag").y;
    const float allowance = card.caption ? thumb_caption_height(card.caption_lines) : 0; // reserved caption band
    auto lines = card.caption ? wrap_caption(card.caption, fs, std::max(1.f, size.x - 2 * m.space_xs))
                              : std::vector<std::pair<const char *, const char *>>{};
    // Extra caption lines come out of the tile, down to half of its one-line height; past that the last line ends
    // in an ellipsis and the full caption shows on hover.
    const float full_tile = size.y - allowance;
    const int room =
        card.caption ? std::max(card.caption_lines, 1) + int(std::max(0.f, full_tile * .5f) / line_h) : 0;
    const bool clipped = int(lines.size()) > room;
    if (clipped)
        lines.resize(std::size_t(room));
    const float cap_h = std::max(allowance, lines.empty() ? 0.f : thumb_caption_height(int(lines.size())));
    const ImVec2 p = window->DC.CursorPos;
    const ImRect bb(p, {p.x + size.x, p.y + size.y});
    ImGui::ItemSize(bb);
    bool hovered = false, held = false;
    const bool pressed = behave(bb, window->GetID(id), &hovered, &held);
    [[maybe_unused]] ImGuiContext &g = *ImGui::GetCurrentContext();
    IMGUI_TEST_ENGINE_ITEM_INFO(window->GetID(id), id, g.LastItemData.StatusFlags);
    auto *d = window->DrawList;
    const ImRect tile(p, {p.x + size.x, p.y + size.y - cap_h});
    const auto &brand = brand_tok();
    const float inset = card.bone ? m.space_xs : m.space_s;
    ImRect inner({tile.Min.x + inset, tile.Min.y + inset}, {tile.Max.x - inset, tile.Max.y - inset});
    if (card.bone)
    {
        d->AddRectFilled(bb.Min, bb.Max, hovered ? brand.white : brand.bone, m.radius_s);
        tile_backdrop(d, inner.Min, inner.Max, m.radius_s * .5f);
    }
    else
        tile_backdrop(d, tile.Min, tile.Max, m.radius_m, hovered);
    if (cap_h > allowance)
    {
        // Keep the aspect of the one-line layout: fit it into the shorter tile, centred.
        const float w = size.x - 2 * inset, h = std::max(1.f, full_tile - 2 * inset);
        const float k = std::min(1.f, inner.GetHeight() / h);
        const ImVec2 c = inner.GetCenter();
        inner = ImRect({c.x - w * k * .5f, c.y - h * k * .5f}, {c.x + w * k * .5f, c.y + h * k * .5f});
    }
    if (card.has_texture)
    {
        ImVec2 half{inner.GetWidth() * .5f, inner.GetHeight() * .5f};
        if (card.aspect > 0)
            half = {std::min(half.x, half.y * card.aspect), std::min(half.y, half.x / card.aspect)};
        const ImVec2 c = inner.GetCenter();
        d->AddImageRounded(card.texture, {c.x - half.x, c.y - half.y}, {c.x + half.x, c.y + half.y}, {0, 0}, {1, 1},
                           IM_COL32_WHITE, m.radius_s);
    }
    else if (card.reason && *card.reason)
    {
        const auto said = wrap_caption(card.reason, fs, std::max(1.f, inner.GetWidth() - 2 * m.space_xs));
        float y = std::max(inner.Min.y, inner.GetCenter().y - float(said.size()) * line_h * .5f);
        d->PushClipRect(inner.Min, inner.Max, true);
        for (const auto &[from, to] : said)
        {
            const std::string line(from, to);
            const float w = text_size(body_font(), fs, line.c_str()).x;
            draw_text(d, body_font(), fs, {inner.GetCenter().x - w * .5f, y}, t.tile_top ? t.text : t.dim, line.c_str());
            y += line_h;
        }
        d->PopClipRect();
    }
    else
        draw_icon(d, card.icon, inner.GetCenter(), std::min(inner.GetWidth(), inner.GetHeight()) * .55f,
                  card.tone == Tone::Err ? t.err
                  : card.icon_color      ? card.icon_color
                  : t.tile_top           ? t.text
                                         : t.dim);
    if (card.slash && !card.has_texture)
    {
        const float r = std::min(inner.GetWidth(), inner.GetHeight()) * .3f;
        const ImVec2 o = inner.GetCenter();
        d->AddLine({o.x - r, o.y + r}, {o.x + r, o.y - r}, card.icon_color ? card.icon_color : t.dim,
                   std::max(1.25f, r / 6.75f));
    }
    if (card.tone == Tone::Err)
        d->AddRect(tile.Min, tile.Max, t.err, m.radius_m, 0, 1.5f * m.scale);
    else if (card.selected && card.bone)
        d->AddRect(bb.Min, bb.Max, t.accent, m.radius_s, 0, 3 * m.scale);
    else if (card.selected)
        d->AddRect(tile.Min, tile.Max, t.accent, m.radius_m, 0, 1.5f * m.scale);
    if (!lines.empty())
    {
        const ImU32 color = card.bone ? brand.ink : card.selected ? t.text : t.dim;
        d->PushClipRect({bb.Min.x, tile.Max.y}, bb.Max, true);
        float y = tile.Max.y + m.space_xs;
        for (std::size_t i = 0; i < lines.size(); ++i, y += line_h)
        {
            auto [from, to] = lines[i];
            const bool last = i + 1 == lines.size();
            std::string shown(from, to);
            if (last && clipped)
            {
                // Trim the last kept line until it and the ellipsis fit.
                const float width = size.x - 2 * m.space_xs;
                shown.assign(from);
                while (!shown.empty() && text_size(body_font(), fs, (shown + "...").c_str()).x > width)
                    shown.pop_back();
                shown += "...";
            }
            const ImVec2 ts = text_size(body_font(), fs, shown.c_str());
            draw_text(d, body_font(), fs, {bb.Min.x + std::max(0.f, (size.x - ts.x) * .5f), y}, color,
                      shown.c_str());
        }
        d->PopClipRect();
        if (clipped && hovered)
            ImGui::SetTooltip("%s", card.caption);
    }
    return pressed;
}
bool stage_card(const char *id, const StageCard &card, ImVec2 size)
{
    auto *window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return false;
    const auto &t = T();
    const auto &m = M();
    const float fs = ImGui::GetFontSize();
    if (size.x <= 0)
        size.x = ImGui::GetContentRegionAvail().x;
    if (size.y <= 0)
        size.y = m.space_m * 2 + fs + m.type_small + m.space_xs + (card.progress >= 0 ? m.space_s + 4 * m.scale : 0);
    const ImVec2 p = window->DC.CursorPos;
    const ImRect bb(p, {p.x + size.x, p.y + size.y});
    ImGui::ItemSize(bb);
    bool hovered = false, held = false;
    const bool pressed = behave(bb, window->GetID(id), &hovered, &held);
    auto *d = window->DrawList;
    d->AddRectFilled(bb.Min, bb.Max, hovered ? mix(t.raised, t.hover, .5f) : t.raised, m.radius_l);
    ImU32 c = t.faint;
    Icon state_icon = Icon::None;
    switch (card.state)
    {
    case StageState::Done:
        c = t.ok;
        state_icon = Icon::Check;
        break;
    case StageState::Failed:
        c = t.err;
        state_icon = Icon::Close;
        break;
    case StageState::Running:
        c = t.accent;
        break;
    case StageState::Skipped:
        c = t.dim;
        state_icon = Icon::Minus;
        break;
    default:
        break;
    }
    const float r = fs * .75f;
    const ImVec2 cc(p.x + m.space_m + r, p.y + m.space_m + r);
    if (card.state == StageState::Running) // brand status glyph: determinate arc when progress is known
        draw_job_glyph(d, cc, r * 40.f / 13.f * .8f, JobState::Running, card.progress, c);
    else if (card.state == StageState::Pending)
        d->AddCircle(cc, r, c, 0, 1.5f * m.scale);
    else
    {
        d->AddCircleFilled(cc, r, with_alpha(c, .18f));
        draw_icon(d, state_icon, cc, r * 1.3f, c);
    }
    const float tx = cc.x + r + m.space_m;
    float ty = p.y + m.space_m;
    if (card.icon != Icon::None)
    {
        draw_icon(d, card.icon, {tx + fs * .45f, ty + fs * .5f}, fs * .9f, t.dim);
    }
    const float title_x = tx + (card.icon != Icon::None ? fs + m.space_s : 0);
    d->PushClipRect(bb.Min, {bb.Max.x - m.space_m, bb.Max.y}, true);
    draw_text(d, semibold_font(), fs, {title_x, ty}, t.text, card.title);
    if (card.detail)
        draw_text(d, body_font(), m.type_small, {tx, ty + fs + m.space_xs},
                  card.state == StageState::Failed ? t.err : t.dim, card.detail);
    d->PopClipRect();
    if (card.progress >= 0)
    {
        const float h = 4 * m.scale;
        const ImVec2 bp(tx, bb.Max.y - m.space_m - h);
        const float bw = bb.Max.x - m.space_m - tx;
        d->AddRectFilled(bp, {bp.x + bw, bp.y + h}, t.bg, h * .5f);
        d->AddRectFilled(bp, {bp.x + bw * std::clamp(card.progress, 0.f, 1.f), bp.y + h}, c, h * .5f);
    }
    return pressed;
}

// ---------------------------------------------------------------- drop and empty states
void set_os_drag_active(bool active)
{
    kit().os_drag = active;
    kit().drag_count = 0;
}
void set_os_drag_count(unsigned count)
{
    kit().drag_count = count;
}
unsigned os_drag_count()
{
    return kit().drag_count;
}
bool drag_active()
{
    return kit().os_drag || ImGui::GetDragDropPayload() != nullptr;
}
bool drop_zone(const char *id, const char *label, ImVec2 size)
{
    return drop_zone(id, label, size, false);
}
bool drop_zone(const char *id, const char *label, ImVec2 size, bool stack_icon)
{
    auto *window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return false;
    const auto &t = T();
    const auto &m = M();
    if (size.x <= 0)
        size.x = ImGui::GetContentRegionAvail().x;
    if (size.y <= 0)
        size.y = m.row_h * 2;
    const ImVec2 p = window->DC.CursorPos;
    const ImRect bb(p, {p.x + size.x, p.y + size.y});
    ImGui::ItemSize(bb);
    if (!ImGui::ItemAdd(bb, window->GetID(id)))
        return false;
    const bool dragging = drag_active();
    const bool over = dragging && ImGui::IsMouseHoveringRect(bb.Min, bb.Max, false);
    auto *d = window->DrawList;
    const ImU32 c = over ? t.accent : dragging ? mix(t.faint, t.accent, .5f) : t.faint;
    if (over)
        d->AddRectFilled(bb.Min, bb.Max, t.accent_soft, m.radius_m);
    dashed_rect(d, {bb.Min.x + .5f, bb.Min.y + .5f}, {bb.Max.x - .5f, bb.Max.y - .5f}, c, 6 * m.scale, 5 * m.scale,
                1.f);
    const float fs = ImGui::GetFontSize();
    // A label wider than the zone wraps under itself.
    const float beside = stack_icon ? 0.f : fs * .8f + m.space_s;
    const float room = std::max(1.f, bb.GetWidth() - 2 * m.space_s - beside);
    const auto lines = wrap_lines(label, room);
    ImVec2 ts{0, ImGui::GetTextLineHeight() * float(lines.size())};
    for (const auto &[from, to] : lines)
        ts.x = std::max(ts.x, ImGui::CalcTextSize(from, to).x);
    const auto say = [&](ImVec2 at) { text_fit_lines(d, at, room, int(lines.size()), over ? t.text : t.dim, label); };
    const float w = beside + ts.x;
    const ImVec2 o(bb.GetCenter().x - w * .5f, bb.GetCenter().y);
    if (stack_icon)
    {
        draw_icon(d, over ? Icon::Upload : Icon::Plus, {bb.GetCenter().x, o.y - fs}, fs, over ? t.accent : t.dim);
        say({std::floor(bb.GetCenter().x - ts.x * .5f), std::floor(o.y + m.space_xs)});
        return over;
    }
    draw_icon(d, over ? Icon::Upload : Icon::Plus, {o.x + fs * .4f, o.y}, fs * .8f, over ? t.accent : t.dim);
    say({std::floor(o.x + beside), std::floor(o.y - ts.y * .5f)});
    return over;
}
void packing_drop_overlay(const char *label)
{
    auto *window = ImGui::GetCurrentWindow();
    const auto &t = T();
    const auto &m = M();
    const auto r = window->Rect();
    auto *d = ImGui::GetForegroundDrawList(window->Viewport);
    d->AddRectFilled(r.Min, r.Max, with_alpha(t.bg, .85f), m.radius_l);
    d->AddRectFilled(r.Min, r.Max, with_alpha(t.accent, .12f), m.radius_l);
    dashed_rect(d, r.Min, r.Max, t.accent, 8 * m.scale, 6 * m.scale, 1.5f * m.scale);
    const auto size = text_size(semibold_font(), m.type_body, label);
    const auto c = r.GetCenter();
    const float x = c.x - (size.x + m.space_l + m.space_s) * .5f;
    draw_icon(d, Icon::Plus, {x + m.space_s, c.y}, m.space_l, t.accent);
    draw_text(d, semibold_font(), m.type_body, {x + m.space_l + m.space_s, c.y - size.y * .5f}, t.accent, label);
}
bool drop_overlay(const char *label)
{
    if (!drag_active())
        return false;
    auto *window = ImGui::GetCurrentWindow();
    const auto &t = T();
    const auto &m = M();
    const ImRect r = window->Rect();
    auto *d = ImGui::GetForegroundDrawList(window->Viewport);
    d->AddRectFilled(r.Min, r.Max, with_alpha(t.bg, .86f));
    const float in = m.gutter;
    const ImVec2 a(r.Min.x + in, r.Min.y + in), b(r.Max.x - in, r.Max.y - in);
    d->AddRectFilled(a, b, with_alpha(t.accent, .06f), m.radius_l);
    dashed_rect(d, a, b, t.accent, 8 * m.scale, 6 * m.scale, 1.5f * m.scale);
    const float big = 48 * m.scale;
    const ImVec2 c = r.GetCenter();
    draw_icon(d, Icon::Upload, {c.x, c.y - big * .6f}, big, t.accent);
    const float fs = m.type_display * .8f;
    const ImVec2 ts = text_size(semibold_font(), fs, label);
    draw_text(d, semibold_font(), fs, {c.x - ts.x * .5f, c.y + m.space_m}, t.text, label);
    return true;
}
int empty_state(const char *id, Icon ic, const char *title, const char *body, const char *const *buttons,
                int button_count, const char *drop_label)
{
    auto *window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return -1;
    const auto &t = T();
    const auto &m = M();
    ImGui::PushID(id);
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float col = std::min(avail.x, 560 * m.scale);
    const float fs = ImGui::GetFontSize();
    const float disc = 72 * m.scale, title_h = ic == Icon::RePackage ? m.type_body : m.type_display, body_wrap = col;
    const ImVec2 bs = ImGui::GetFont()->CalcTextSizeA(fs, FLT_MAX, body_wrap, body ? body : "");
    const float drop_h = drop_label ? 140 * m.scale : 0;
    const float total = disc + m.space_l + title_h + m.space_s + bs.y + m.space_xl +
                        (button_count > 0 ? m.button_h : 0) + (drop_label ? m.space_xl + drop_h : 0);
    const ImVec2 origin = window->DC.CursorPos;
    const float top = origin.y + std::max(0.f, (avail.y - total) * .42f);
    const float cx = origin.x + avail.x * .5f;
    auto *d = window->DrawList;
    int owner = 0;
    while (owner < kModuleCount && module_info(Module(owner)).icon != ic)
        ++owner;
    if (owner < kModuleCount)
        draw_module_icon(d, Module(owner), {cx, top + disc * .5f}, disc, t.accent);
    else
    {
        d->AddCircleFilled({cx, top + disc * .5f}, disc * .5f, t.raised);
        draw_icon(d, ic, {cx, top + disc * .5f}, disc * .45f, t.accent);
    }
    float y = top + disc + m.space_l;
    const ImVec2 tts = text_size(semibold_font(), title_h, title);
    draw_text(d, semibold_font(), title_h, {cx - tts.x * .5f, y}, t.text, title);
    y += title_h + m.space_s;
    if (body)
    {
        const char *s = body;
        const char *end = body + std::strlen(body);
        ImFont *f = ImGui::GetFont();
        while (s < end)
        {
            const char *e = f->CalcWordWrapPosition(fs, s, end, body_wrap);
            if (e == s)
                e = s + 1;
            const char *le = e;
            while (le > s && (le[-1] == ' ' || le[-1] == '\n'))
                --le;
            const ImVec2 ls = f->CalcTextSizeA(fs, FLT_MAX, 0, s, le);
            draw_text(d, f, fs, {cx - ls.x * .5f, y}, t.dim, s, le);
            y += ImGui::GetTextLineHeight();
            s = e;
            while (s < end && (*s == ' ' || *s == '\n'))
                ++s;
        }
    }
    y += m.space_xl;
    int clicked = -1;
    if (button_count > 0)
    {
        // Measure with the fonts button_impl draws with (primary semibold, others body) so the row centres exactly.
        float bw_total = 0;
        const int n = button_count;
        for (int i = 0; i < n; ++i)
            bw_total += text_size(i == 0 ? semibold_font() : body_font(), fs, buttons[i], label_end(buttons[i])).x +
                        m.space_l * 2 + (i ? m.space_s : 0);
        window->DC.CursorPos = {cx - bw_total * .5f, y};
        window->DC.IsSameLine = false;
        window->DC.CurrLineSize = {0, 0};
        for (int i = 0; i < n; ++i)
        {
            if (i)
                ImGui::SameLine(0, m.space_s);
            if (i == 0 ? primary_button(buttons[i]) : secondary_button(buttons[i]))
                clicked = i;
            RSR_TUT_TARGET_N("kit.empty_state.", tutorial_entry(id, buttons[i], i));
        }
        y += m.button_h + m.space_xl;
    }
    if (drop_label)
    {
        window->DC.CursorPos = {cx - col * .5f, y};
        window->DC.IsSameLine = false;
        window->DC.CurrLineSize = {0, 0};
        drop_zone("##drop", drop_label, {col, drop_h});
        y += drop_h;
    }
    RSR_TUT_TARGET_RECT_N("kit.empty_state.", id, ImVec2(cx - col * .5f, top), ImVec2(cx + col * .5f, y));
    window->DC.CursorPos = origin;
    window->DC.IsSameLine = false;
    window->DC.CurrLineSize = {0, 0};
    ImGui::Dummy({avail.x, std::max(y - origin.y, 1.f)});
    ImGui::PopID();
    return clicked;
}
}

// ---------------------------------------------------------------- headless self-test
#include "formats/texture_export_options.hpp"
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <vector>
namespace rsr::ui
{
namespace
{
struct AllocCounter
{
    static inline long long count = 0;
    static void *alloc(size_t n, void *)
    {
        ++count;
        return std::malloc(n);
    }
    static void release(void *p, void *) { std::free(p); }
};
void honor_textures(ImDrawData *data)
{
    if (!data || !data->Textures)
        return;
    for (ImTextureData *tex : *data->Textures)
    {
        if (tex->Status == ImTextureStatus_WantCreate || tex->Status == ImTextureStatus_WantUpdates)
        {
            tex->SetTexID(ImTextureID(1));
            tex->SetStatus(ImTextureStatus_OK);
        }
        else if (tex->Status == ImTextureStatus_WantDestroy && tex->UnusedFrames > 0)
        {
            tex->SetTexID(ImTextureID_Invalid);
            tex->SetStatus(ImTextureStatus_Destroyed);
        }
    }
}
// Minimal CPU rasteriser for ImDrawData (test only): barycentric fill, nearest texel, alpha blend.
std::vector<std::uint8_t> rasterise(ImDrawData *data, int width, int height, ImU32 clear)
{
    std::vector<float> rgb(size_t(width) * height * 3);
    for (size_t i = 0; i < size_t(width) * height; ++i)
    {
        rgb[i * 3] = float(clear & 255) / 255.f;
        rgb[i * 3 + 1] = float((clear >> 8) & 255) / 255.f;
        rgb[i * 3 + 2] = float((clear >> 16) & 255) / 255.f;
    }
    for (const ImDrawList *list : data->CmdLists)
    {
        for (const ImDrawCmd &cmd : list->CmdBuffer)
        {
            if (cmd.UserCallback)
                continue;
            ImTextureData *tex = cmd.TexRef._TexData;
            const int cx0 = std::max(0, int(cmd.ClipRect.x)), cy0 = std::max(0, int(cmd.ClipRect.y)),
                      cx1 = std::min(width, int(std::ceil(cmd.ClipRect.z))),
                      cy1 = std::min(height, int(std::ceil(cmd.ClipRect.w)));
            if (cx0 >= cx1 || cy0 >= cy1)
                continue;
            for (unsigned e = 0; e + 2 < cmd.ElemCount; e += 3)
            {
                const ImDrawVert *v[3];
                for (int k = 0; k < 3; ++k)
                    v[k] = &list->VtxBuffer[int(list->IdxBuffer[int(cmd.IdxOffset + e + k)] + cmd.VtxOffset)];
                const float area = (v[1]->pos.x - v[0]->pos.x) * (v[2]->pos.y - v[0]->pos.y) -
                                   (v[2]->pos.x - v[0]->pos.x) * (v[1]->pos.y - v[0]->pos.y);
                if (std::fabs(area) < 1e-8f)
                    continue;
                const int x0 = std::max(cx0, int(std::floor(std::min({v[0]->pos.x, v[1]->pos.x, v[2]->pos.x})))),
                          x1 = std::min(cx1, int(std::ceil(std::max({v[0]->pos.x, v[1]->pos.x, v[2]->pos.x}))));
                const int y0 = std::max(cy0, int(std::floor(std::min({v[0]->pos.y, v[1]->pos.y, v[2]->pos.y})))),
                          y1 = std::min(cy1, int(std::ceil(std::max({v[0]->pos.y, v[1]->pos.y, v[2]->pos.y}))));
                for (int y = y0; y < y1; ++y)
                    for (int x = x0; x < x1; ++x)
                    {
                        const float px = float(x) + .5f, py = float(y) + .5f;
                        const float w0 =
                            ((v[1]->pos.x - px) * (v[2]->pos.y - py) - (v[2]->pos.x - px) * (v[1]->pos.y - py)) / area;
                        const float w1 =
                            ((v[2]->pos.x - px) * (v[0]->pos.y - py) - (v[0]->pos.x - px) * (v[2]->pos.y - py)) / area;
                        const float w2 = 1.f - w0 - w1;
                        if (w0 < -1e-5f || w1 < -1e-5f || w2 < -1e-5f)
                            continue;
                        float col[4];
                        for (int k = 0; k < 4; ++k)
                        {
                            const int sh = k * 8;
                            col[k] = (w0 * float((v[0]->col >> sh) & 255) + w1 * float((v[1]->col >> sh) & 255) +
                                      w2 * float((v[2]->col >> sh) & 255)) /
                                     255.f;
                        }
                        if (tex && tex->Pixels)
                        {
                            const float u = w0 * v[0]->uv.x + w1 * v[1]->uv.x + w2 * v[2]->uv.x,
                                        vv = w0 * v[0]->uv.y + w1 * v[1]->uv.y + w2 * v[2]->uv.y;
                            const int tx = std::clamp(int(u * float(tex->Width)), 0, tex->Width - 1),
                                      ty = std::clamp(int(vv * float(tex->Height)), 0, tex->Height - 1);
                            const unsigned char *texel =
                                tex->Pixels + (size_t(ty) * tex->Width + tx) * tex->BytesPerPixel;
                            if (tex->Format == ImTextureFormat_Alpha8)
                                col[3] *= float(texel[0]) / 255.f;
                            else
                                for (int k = 0; k < 4; ++k)
                                    col[k] *= float(texel[k]) / 255.f;
                        }
                        float *dst = &rgb[(size_t(y) * width + x) * 3];
                        for (int k = 0; k < 3; ++k)
                            dst[k] = dst[k] * (1 - col[3]) + col[k] * col[3];
                    }
            }
        }
    }
    std::vector<std::uint8_t> out(size_t(width) * height * 4);
    for (size_t i = 0; i < size_t(width) * height; ++i)
    {
        for (int k = 0; k < 3; ++k)
            out[i * 4 + k] = std::uint8_t(std::clamp(rgb[i * 3 + k], 0.f, 1.f) * 255.f + .5f);
        out[i * 4 + 3] = 255;
    }
    return out;
}
void need(bool pass, const char *why)
{
    if (!pass)
        throw std::runtime_error(std::string("ui-kit self-test: ") + why);
}

struct Gallery
{
    int seg_target = 1, seg_mat = 0, seg_lod = 0, tab = 0;
    bool toggle_a = true, toggle_b = false;
    char filter[64] = "";
    Module picked = Module::RePort;
    int icons_drawn = 0;
};
void draw_gallery(Gallery &g, bool overlay_demo)
{
    const auto &m = met();
    const auto &t = tok();
    auto &io = ImGui::GetIO();
    ImGui::SetNextWindowPos({0, 0});
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    ImGui::Begin("ui kit gallery", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
    ImGui::PopStyleVar();
    auto *window = ImGui::GetCurrentWindow();
    const int ids = window->IDStack.Size;
    /* header row 1 and 2 */
    area_header_begin("hdr", Module::RePort, &g.picked);
    if (header_menu_begin("Add"))
    {
        ImGui::MenuItem("Files");
        header_menu_end();
    }
    if (header_menu_begin("Queue"))
    {
        header_menu_end();
    }
    if (header_menu_begin("Select"))
    {
        header_menu_end();
    }
    header_gap();
    static const char *const targets[] = {"Source", "Target"};
    segmented("target", &g.seg_target, targets, 2);
    header_gap();
    icon_toggle("bones", Icon::Graph, &g.toggle_a, "Bones", "bones_menu");
    icon_toggle("wire", Icon::Cube, &g.toggle_b, "Wireframe");
    HeaderTail tail;
    tail.log_label = "Log 3 lines";
    tail.primary_label = "Port 9 assets";
    area_header_end(tail);
    area_header_row2_begin("row2");
    search_field("##filter", g.filter, int(sizeof g.filter), "Filter", "F3", 260 * m.scale);
    chip("All 10", Tone::Accent);
    chip("2 missing", Tone::Warn, true);
    chip("Unsupported", Tone::Err, true);
    count_badge(22);
    area_header_row2_end();
    const float body_h = ImGui::GetContentRegionAvail().y - m.row_h;
    /* left queue */
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.panel);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.space_m, m.space_s});
    ImGui::BeginChild("queue", {420 * m.scale, body_h}, ImGuiChildFlags_AlwaysUseWindowPadding);
    section_title("Queue", 10, Icon::Plus, "Add files");
    ThumbRow r;
    r.title = "ptpov_r97.rmdl";
    r.subtitle = "Model";
    r.icon = Icon::Cube;
    r.status = "2 missing";
    r.status_tone = Tone::Warn;
    r.selected = true;
    thumb_row("r0", r);
    r = ThumbRow{};
    r.title = "muzzle_r97.pcf";
    r.subtitle = "Particle";
    r.icon = Icon::ReIgnite;
    r.icon_color = t.warn;
    r.status = "Unsupported";
    r.status_tone = Tone::Err;
    thumb_row("r1", r);
    section_title("Ready");
    r = ThumbRow{};
    r.title = "r97_col";
    r.subtitle = "Material";
    r.icon = Icon::Sphere;
    r.status_dot_only = true;
    thumb_row("r2", r);
    r = ThumbRow{};
    r.title = "r97_albedo";
    r.subtitle = "Texture";
    r.icon = Icon::Texture;
    r.status_dot_only = true;
    thumb_row("r3", r);
    r = ThumbRow{};
    r.title = "fire.rseq";
    r.subtitle = "Sequence";
    r.icon = Icon::Sequence;
    r.status_dot_only = true;
    thumb_row("r4", r);
    ImGui::Dummy({0, m.space_s});
    drop_zone("drop", "Drop files or folders to add", {0, m.row_h * 2});
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    /* centre: ribbon and empty state */
    ImGui::SameLine(0, 1);
    tool_ribbon_begin("ribbon", body_h);
    ribbon_tool("sel", Icon::Target, "Select", true, true);
    ribbon_tool("mv", Icon::Maximize, "Move", false);
    ribbon_gap();
    ribbon_tool("cam", Icon::Camera, "Snapshot", false);
    ribbon_tool("eye", Icon::Eye, "Visibility", false, true);
    tool_ribbon_end();
    ImGui::SameLine(0, 0);
    const float centre_w = ImGui::GetContentRegionAvail().x - 420 * m.scale;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.bg);
    ImGui::BeginChild("centre", {centre_w, body_h}, 0);
    static const char *const start[] = {"Open packages", "Port assets", "Open map"};
    empty_state(
        "empty", Icon::RePort, "Port assets between games",
        "Drop models, materials or whole folders. RePort finds dependencies and shows what is missing before you port.",
        start, 3, "Drop files here");
    /* icon sheet */
    {
        auto *d = ImGui::GetWindowDrawList();
        const ImVec2 o(ImGui::GetWindowPos().x + m.space_l, ImGui::GetWindowPos().y + m.space_l);
        const float s = 26 * m.scale;
        g.icons_drawn = 0;
        for (int i = 1; i < int(Icon::Count); ++i)
        {
            const int before = d->VtxBuffer.Size;
            const float x = o.x + float((i - 1) % 12) * (s + m.space_s),
                        y = o.y + float((i - 1) / 12) * (s + m.space_s);
            draw_icon(d, Icon(i), {x + s * .5f, y + s * .5f}, s * .8f, t.text);
            if (d->VtxBuffer.Size > before)
                ++g.icons_drawn;
        }
    }
    if (overlay_demo)
    {
        ImGui::SetCursorPos({ImGui::GetWindowWidth() - 320 * m.scale, ImGui::GetWindowHeight() - 200 * m.scale});
        ImGui::PushStyleColor(ImGuiCol_ChildBg, t.panel);
        ImGui::BeginChild("overlay_demo", {300 * m.scale, 180 * m.scale});
        drop_overlay("Drop to add");
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    /* right: properties column */
    ImGui::SameLine(0, 0);
    static const PropTab tabs[] = {{Icon::Cube, "Object"},
                                   {Icon::Sliders, "Port settings", 1, Tone::Warn},
                                   {Icon::Folder, "Output"},
                                   {Icon::Layers, "Materials"},
                                   {Icon::Clock, "History"}};
    properties_column_begin("props", tabs, 5, &g.tab, {0, body_h});
    push_font_semibold();
    ImGui::TextUnformatted("ptpov_r97.rmdl");
    pop_font();
    prop_label("Type");
    ImGui::TextUnformatted("First person model");
    prop_label("Status");
    chip("2 files missing", Tone::Warn, true);
    hint_box(
        "Two scope textures were not found. Locate them in the graph below, or point RePort at the folder that holds "
        "them.");
    section_title("Port settings");
    static const char *const mats[] = {"Compatible", "Strict"};
    prop_label("Materials");
    segmented("mats", &g.seg_mat, mats, 2);
    static const char *const lods[] = {"All", "Highest"};
    prop_label("LODs");
    segmented("lods", &g.seg_lod, lods, 2);
    if (more_options("more", 6))
    {
        prop_label("Physics");
        ImGui::TextUnformatted("Convert");
    }
    if (section_header("Materials", 3))
    {
        ThumbCard c;
        c.icon = Icon::Sphere;
        c.caption = "r97_col";
        c.selected = true;
        thumb_card("c0", c, {96 * m.scale, 112 * m.scale});
        ImGui::SameLine();
        c = ThumbCard{};
        c.icon = Icon::Sphere;
        c.caption = "r97_scope";
        thumb_card("c1", c, {96 * m.scale, 112 * m.scale});
        ImGui::SameLine();
        c = ThumbCard{};
        c.icon = Icon::Warning;
        c.caption = "holo";
        c.tone = Tone::Err;
        thumb_card("c2", c, {96 * m.scale, 112 * m.scale});
    }
    section_title("Stages");
    StageCard sc;
    sc.title = "Scan packages";
    sc.detail = "412 assets indexed";
    sc.state = StageState::Done;
    stage_card("s0", sc);
    sc = StageCard{};
    sc.title = "Resolve dependencies";
    sc.detail = "Porting 12 of 40";
    sc.state = StageState::Running;
    sc.progress = .3f;
    stage_card("s1", sc);
    sc = StageCard{};
    sc.title = "Write RPAK";
    sc.detail = "Two textures missing";
    sc.state = StageState::Failed;
    stage_card("s2", sc);
    primary_button("Port 9 assets", Icon::Play);
    ImGui::SameLine();
    secondary_button("Validate", Icon::Check);
    ImGui::SameLine();
    link_button("Show command line", Icon::Code);
    properties_column_end();
    /* status bar */
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.panel);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.space_m, (m.row_h - ImGui::GetTextLineHeight()) * .5f});
    ImGui::BeginChild("status", {0, m.row_h}, ImGuiChildFlags_AlwaysUseWindowPadding);
    status_hint("LMB", "Orbit");
    ImGui::SameLine(0, m.space_l);
    status_hint("Del", "Remove");
    ImGui::SameLine(0, m.space_l);
    status_hint("L", "Locate missing");
    ImGui::SameLine(0, m.space_xl);
    status_dot(Tone::Accent);
    ImGui::SameLine();
    ImGui::TextUnformatted("Porting 12 of 40");
    ImGui::SameLine();
    progress_bar(.3f, 160 * m.scale);
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    need(window->IDStack.Size == ids, "ID stack leaked");
    ImGui::End();
}
}
void test_honor_textures(ImDrawData *data)
{
    honor_textures(data);
}
bool test_write_png(ImDrawData *data, int width, int height, const char *png_path, ImU32 clear)
{
    if (!data || !png_path || !*png_path || width <= 0 || height <= 0)
        return false;
    const auto rgba = rasterise(data, width, height, clear ? clear : hex(0x0d0e10));
    const auto png = encode_texture_png(unsigned(width), unsigned(height), rgba);
    std::ofstream out(std::filesystem::path(png_path), std::ios::binary);
    out.write(reinterpret_cast<const char *>(png.data()), std::streamsize(png.size()));
    return bool(out);
}
struct TestPageEntry
{
    const char *name = nullptr;
    TestPage page = nullptr;
};
// Function-local static: safe to register from other translation units' static initialisers.
std::vector<TestPageEntry> &test_pages()
{
    static std::vector<TestPageEntry> pages;
    return pages;
}
void register_test_page(const char *name, TestPage page)
{
    if (!name)
        return;
    for (auto &entry : test_pages())
        if (!std::strcmp(entry.name, name))
        {
            entry.page = page;
            return;
        }
    test_pages().push_back({name, page});
}
void test_ui_kit(const char *png_path)
{
    ImGuiMemAllocFunc prev_alloc = nullptr;
    ImGuiMemFreeFunc prev_free = nullptr;
    void *prev_user = nullptr;
    ImGui::GetAllocatorFunctions(&prev_alloc, &prev_free, &prev_user);
    ImGui::SetAllocatorFunctions(AllocCounter::alloc, AllocCounter::release, nullptr);
    auto *previous = ImGui::GetCurrentContext();
    auto *context = ImGui::CreateContext();
    struct Cleanup
    {
        ImGuiContext *c;
        ImGuiContext *p;
        ImGuiMemAllocFunc a;
        ImGuiMemFreeFunc f;
        void *u;
        ~Cleanup()
        {
            ImGui::DestroyContext(c);
            ImGui::SetCurrentContext(p);
            ImGui::SetAllocatorFunctions(a, f, u);
            kit().font_context = nullptr;
            kit().os_drag = false;
        }
    } cleanup{context, previous, prev_alloc, prev_free, prev_user};
    ImGui::SetCurrentContext(context);
    auto &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.DisplaySize = {1920, 1080};
    io.DeltaTime = 1.f / 60;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    load_fonts();
    auto &style = ImGui::GetStyle();
    studio_palette(style.Colors);
    apply_style_metrics(style);
    need(style_metrics_applied(style), "metrics not applied");
    io.AddMousePosEvent(-10000, -10000);
    TestPage page = nullptr;
    int variant = 0;
    {
        if (const char *value = rsr::env_setting("RSR_UI_KIT_PAGE"))
        {
            for (const auto &entry : test_pages())
                if (!std::strcmp(entry.name, value))
                    page = entry.page;
            need(page != nullptr, "RSR_UI_KIT_PAGE names no registered page");
        }
        if (const char *value = rsr::env_setting("RSR_UI_KIT_VARIANT"))
            variant = std::atoi(value);
    }
    if (page)
    {
        for (int frame = 0; frame < 12; ++frame)
        {
            kit_begin_frame();
            ImGui::NewFrame();
            ImGui::SetNextWindowPos({0, 0});
            ImGui::SetNextWindowSize(io.DisplaySize);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
            ImGui::Begin("##test page", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
            ImGui::PopStyleVar();
            page(variant, frame);
            ImGui::End();
            ImGui::Render();
            honor_textures(ImGui::GetDrawData());
        }
        need(!kit().header_open && !kit().row2_open, "header left open");
        if (png_path && *png_path)
            need(test_write_png(ImGui::GetDrawData(), int(io.DisplaySize.x), int(io.DisplaySize.y), png_path),
                 "cannot write PNG");
        return;
    }
    Gallery g;
    long long steady = 0;
    for (int frame = 0; frame < 12; ++frame)
    {
        const bool last = frame == 11;
        set_os_drag_active(last);
        if (frame == 8)
            AllocCounter::count = 0;
        kit_begin_frame();
        ImGui::NewFrame();
        draw_gallery(g, last);
        ImGui::Render();
        honor_textures(ImGui::GetDrawData());
        if (frame == 10)
            steady = AllocCounter::count;
    }
    need(!kit().header_open && !kit().row2_open, "header left open");
    need(g.icons_drawn == int(Icon::Count) - 1, "an icon drew nothing");
    need(steady == 0, "widgets allocated in steady state");
    need(tok().accent == hex(0x4c8dff) && module_color(Module::ReEngineer) == hex(0x4c8dff) &&
             module_info(Module::ReEngineer).icon == Icon::ReEngineer &&
             module_info(Module::Settings).icon == Icon::Settings,
         "identity table");
    for (int i = 0; i < kModuleCount; ++i)
    {
        const char *n = module_info(Module(i)).name;
        need(n && *n && !std::strchr(n, '|'), "module name");
    }
    if (png_path && *png_path)
        need(test_write_png(ImGui::GetDrawData(), int(io.DisplaySize.x), int(io.DisplaySize.y), png_path),
             "cannot write PNG");
}
}

// ---------------------------------------------------------------- shared pane layout (rsr/ui_panes.hpp)
#include "engine/ui_panes.hpp"
#include "foundation/ui_tutorial.hpp"
#include <map>
#include <string>
namespace rsr::ui
{
namespace
{
struct Pane
{
    float saved = 0;                             // user's extent, 0 = automatic
    float extent = 0, fallback = 0;              // this frame's extent and the automatic one
    float least = 0, most = 0, drag_start = 0;
};
std::map<std::string, Pane, std::less<>> &pane_store()
{
    static std::map<std::string, Pane, std::less<>> store;
    return store;
}
Pane &pane_entry(const char *id)
{
    auto &store = pane_store();
    if (const auto found = store.find(id); found != store.end())
        return found->second;
    return store[id];
}
float pane_clamp(const Pane &pane, float v)
{
    return std::max(pane.least, std::min(v, pane.most));
}
bool pane_vertical_bar(PaneSide side)
{
    return side == PaneSide::Left || side == PaneSide::Right;
}
// Every drag bar goes through here: absolute drag from where it was grabbed, double-click back to automatic.
void pane_drag(Pane &pane, PaneSide side, bool hovered, bool active, bool activated)
{
    const bool vertical = pane_vertical_bar(side);
    if (hovered || active)
        ImGui::SetMouseCursor(vertical ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeNS);
    if (activated)
    {
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        {
            pane.saved = 0;
            pane.extent = pane_clamp(pane, pane.fallback);
            ImGui::MarkIniSettingsDirty();
        }
        pane.drag_start = pane.extent;
    }
    if (!active || !ImGui::IsMouseDragging(ImGuiMouseButton_Left, M().scale))
        return;
    const auto &io = ImGui::GetIO();
    const ImVec2 from = io.MouseClickedPos[ImGuiMouseButton_Left];
    const float moved = vertical ? io.MousePos.x - from.x : io.MousePos.y - from.y;
    const bool before = side == PaneSide::Left || side == PaneSide::Top;
    const float next = pane_clamp(pane, pane.drag_start + (before ? moved : -moved));
    if (next == pane.extent)
        return;
    pane.extent = pane.saved = next;
    ImGui::MarkIniSettingsDirty();
}
}
void pane_settings_register()
{
    if (ImGui::FindSettingsHandler("ReSourcePane"))
        return;
    ImGuiSettingsHandler h;
    h.TypeName = "ReSourcePane";
    h.TypeHash = ImHashStr(h.TypeName);
    h.ClearAllFn = [](ImGuiContext *, ImGuiSettingsHandler *) {
        for (auto &[id, pane] : pane_store())
            pane.saved = 0;
    };
    h.ReadOpenFn = [](ImGuiContext *, ImGuiSettingsHandler *, const char *name) -> void * {
        return &pane_store()[name];
    };
    h.ReadLineFn = [](ImGuiContext *, ImGuiSettingsHandler *, void *entry, const char *line) {
        float v = 0;
        if (sscanf_s(line, "Extent=%f", &v) == 1 && v > 0)
            static_cast<Pane *>(entry)->saved = v;
    };
    h.WriteAllFn = [](ImGuiContext *, ImGuiSettingsHandler *handler, ImGuiTextBuffer *out) {
        for (const auto &[id, pane] : pane_store())
            if (pane.saved > 0)
                out->appendf("[%s][%s]\nExtent=%.1f\n\n", handler->TypeName, id.c_str(), pane.saved);
    };
    ImGui::AddSettingsHandler(&h);
}
float pane_extent(const char *id, float fallback, float least, float most)
{
    auto &pane = pane_entry(id);
    pane.fallback = fallback;
    pane.least = least;
    pane.most = most;
    return pane.extent = pane_clamp(pane, pane.saved > 0 ? pane.saved : fallback);
}
bool pane_resized(const char *id)
{
    const auto &store = pane_store();
    const auto found = store.find(id);
    return found != store.end() && found->second.saved > 0;
}
float pane_splitter_size()
{
    return M().space_s;
}
float pane_bar(const char *id, PaneSide side, float length, float thickness)
{
    auto &pane = pane_entry(id);
    auto *window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return pane.extent;
    const auto &t = T();
    const bool vertical = pane_vertical_bar(side);
    length = std::max(1.f, length);
    thickness = std::max(1.f, thickness);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, vertical ? ImVec2{thickness, length} : ImVec2{length, thickness});
    const bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
    pane_drag(pane, side, hovered, active, ImGui::IsItemActivated());
    const float centre = std::floor((vertical ? at.x : at.y) + thickness * .5f);
    const auto point = [&](float along) {
        return vertical ? ImVec2{centre, at.y + along} : ImVec2{at.x + along, centre};
    };
    const float bold = 2 * M().scale, grip = std::min(M().space_l, length * .5f);
    window->DrawList->AddLine(point(0), point(length), active ? t.accent : hovered ? t.dim : t.line,
                              active || hovered ? bold : 1);
    window->DrawList->AddLine(point(length * .5f - grip), point(length * .5f + grip), active ? t.accent : t.dim, bold);
    RSR_TUT_TARGET_RECT_N("pane.", id, ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    return pane.extent;
}
float pane_splitter(const char *id, float extent, float least, float most, bool pane_above)
{
    auto &pane = pane_entry(id);
    pane.least = least;
    pane.most = most;
    pane.extent = extent;
    return pane_bar(id, pane_above ? PaneSide::Top : PaneSide::Bottom, ImGui::GetContentRegionAvail().x,
                    pane_splitter_size());
}
float pane_edge(const char *id, PaneSide side, ImVec2 at, ImVec2 size, float fallback, float least, float most,
                float gap)
{
    pane_extent(id, fallback, least, most);
    return pane_edge(id, side, at, size, gap);
}
float pane_edge(const char *id, PaneSide side, ImVec2 at, ImVec2 size, float gap)
{
    auto &pane = pane_entry(id);
    auto *window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return pane.extent;
    const bool vertical = pane_vertical_bar(side);
    const auto centre = [&] {
        switch (side)
        {
        case PaneSide::Left:
            return at.x + pane.extent + gap * .5f;
        case PaneSide::Right:
            return at.x + size.x - pane.extent - gap * .5f;
        case PaneSide::Top:
            return at.y + pane.extent + gap * .5f;
        default:
            return at.y + size.y - pane.extent - gap * .5f;
        }
    };
    const float half = std::max(gap, pane_splitter_size()) * .5f, c = centre();
    const ImRect bar = vertical ? ImRect({c - half, at.y}, {c + half, at.y + size.y})
                                : ImRect({at.x, c - half}, {at.x + size.x, c + half});
    const ImGuiID item = window->GetID(id);
    if (!ImGui::ItemAdd(bar, item, nullptr, ImGuiItemFlags_NoNav))
        return pane.extent;
    bool hovered = false, held = false;
    // FlattenChildren: the zone lies over the panes' child windows.
    ImGui::ButtonBehavior(bar, item, &hovered, &held, ImGuiButtonFlags_FlattenChildren);
    pane_drag(pane, side, hovered, held, held && ImGui::GetCurrentContext()->ActiveIdIsJustActivated);
    if (gap > 0)
    {
        const float line = std::floor(centre());
        window->DrawList->AddLine(vertical ? ImVec2{line, at.y} : ImVec2{at.x, line},
                                  vertical ? ImVec2{line, at.y + size.y} : ImVec2{at.x + size.x, line}, T().line);
    }
    if (hovered || held)
    {
        // Above the panes, which are drawn after this and cover the parent's draw list.
        const auto &t = T();
        const float line = std::floor(centre());
        auto *draw = ImGui::GetForegroundDrawList(window->Viewport);
        draw->PushClipRect(window->ClipRect.Min, window->ClipRect.Max);
        draw->AddLine(vertical ? ImVec2{line, at.y} : ImVec2{at.x, line},
                      vertical ? ImVec2{line, at.y + size.y} : ImVec2{at.x + size.x, line}, held ? t.accent : t.dim,
                      2 * M().scale);
        draw->PopClipRect();
    }
    RSR_TUT_TARGET_RECT_N("pane.", id, bar.Min, bar.Max);
    return pane.extent;
}
PaneSizes pane_fit(ImVec2 size, PaneSpec first, PaneSpec second, float rest_least, float gap, bool stacked)
{
    const float gaps = (first.id ? gap : 0) + (second.id ? gap : 0);
    const float room = std::max(1.f, (stacked ? size.y : size.x) - gaps);
    float a = first.id ? first.least : 0, b = second.id ? second.least : 0;
    if (const float wanted = a + b + rest_least; wanted > room)
    {
        const float share = room / wanted;
        a *= share;
        b *= share;
        rest_least *= share;
    }
    PaneSizes out;
    if (first.id)
        out.first = pane_extent(first.id, std::round(first.fallback), a, room - b - rest_least);
    if (second.id)
        out.second = pane_extent(second.id, std::round(second.fallback), b, room - out.first - rest_least);
    out.rest = std::max(1.f, room - out.first - out.second);
    return out;
}
PaneSizes pane_sides(ImVec2 at, ImVec2 size, PaneSpec first, PaneSpec second, float rest_least, float gap, bool stacked)
{
    pane_fit(size, first, second, rest_least, gap, stacked);
    if (first.id)
        pane_edge(first.id, stacked ? PaneSide::Top : PaneSide::Left, at, size, gap);
    // The first pane may just have moved, which changes what is left for the second.
    pane_fit(size, first, second, rest_least, gap, stacked);
    if (second.id)
        pane_edge(second.id, stacked ? PaneSide::Bottom : PaneSide::Right, at, size, gap);
    return pane_fit(size, first, second, rest_least, gap, stacked);
}
float pane_list_least()
{
    const auto &m = M();
    return 2 * m.pad + ImGui::GetStyle().ScrollbarSize + m.label_w + 2 * m.icon_button;
}
float pane_form_least()
{
    const auto &m = M();
    return 2 * m.pad + ImGui::GetStyle().ScrollbarSize + 2 * m.label_w;
}
float pane_props_least()
{
    return M().tab_strip_w + pane_form_least();
}
bool text_tabs(const char *id, const char *const *labels, const int *badges, int count, int *active,
               const char *const *problems)
{
    auto *window = ImGui::GetCurrentWindow();
    if (window->SkipItems || count <= 0)
        return false;
    const auto &t = T();
    const auto &m = M();
    ImGui::PushID(id);
    ImFont *font = body_font();
    const float fs = m.type_body, small = m.type_small, h = m.control_h + m.space_xs;
    const float left = window->DC.CursorPos.x, width = std::max(1.f, ImGui::GetContentRegionAvail().x);
    float x = left, y = window->DC.CursorPos.y;
    bool changed = false;
    for (int i = 0; i < count; ++i)
    {
        char badge[16]{};
        const bool has_badge = badges && badges[i] >= 0;
        if (has_badge)
            std::snprintf(badge, sizeof badge, "%d", badges[i]);
        const bool warns = has_badge && problems && problems[i];
        const float lw = text_size(font, fs, labels[i]).x, sign = warns ? small + m.space_xs : 0,
                    bw = has_badge ? text_size(font, small, badge).x + sign + m.space_xs : 0, w = lw + bw + 2 * m.space_m;
        if (x > left && x + w > left + width)
        {
            x = left;
            y += h;
        }
        const ImRect bb({x, y}, {x + w, y + h});
        bool hovered = false, held = false;
        const bool tab_hit = behave(bb, window->GetID(i), &hovered, &held);
        RSR_TUT_CONTROL_N("kit.text_tab.", tutorial_entry(id, labels ? labels[i] : nullptr, i));
        if (tab_hit && active && *active != i)
        {
            *active = i;
            changed = true;
        }
        const bool on = active && *active == i;
        auto *d = window->DrawList;
        if (hovered && !on)
            d->AddRectFilled(bb.Min, {bb.Max.x, bb.Max.y - 2 * m.scale}, t.hover, m.radius_s);
        const float ty = y + (h - fs) * .5f;
        d->AddText(font, fs, {x + m.space_m, ty}, on ? t.text : t.dim, labels[i]);
        if (warns)
        {
            draw_icon(d, Icon::Warning, {x + m.space_m + lw + m.space_xs + small * .5f, y + h * .5f}, small, t.warn);
            if (hovered)
                tooltip(problems[i]);
        }
        if (has_badge)
            d->AddText(font, small, {x + m.space_m + lw + m.space_xs + sign, ty + (fs - small) * .5f},
                       warns ? t.warn : on ? t.accent : t.faint, badge);
        if (on)
            d->AddRectFilled({bb.Min.x + m.space_xs, bb.Max.y - 2 * m.scale}, {bb.Max.x - m.space_xs, bb.Max.y},
                             t.accent, m.scale);
        x += w;
    }
    const float bottom = y + h;
    window->DrawList->AddLine({left, bottom}, {left + width, bottom}, t.line, 1);
    ImGui::SetCursorScreenPos({left, window->DC.CursorPos.y});
    ImGui::ItemSize(ImVec2(width, bottom - window->DC.CursorPos.y + 1));
    ImGui::PopID();
    return changed;
}
}

namespace rsr::ui
{
std::string elide_path(const std::string &path, float width)
{
    auto measure = [](const std::string &text) { return ImGui::CalcTextSize(text.c_str()).x; };
    auto boundary = [&](size_t i) { return (static_cast<unsigned char>(path[i]) & 0xC0) != 0x80; };
    const size_t root = path.find_first_of("/\\");
    std::string head = root == std::string::npos ? std::string() : path.substr(0, root + 1);
    head += "...";
    if (measure(head + path.substr(path.find_last_of("/\\") + 1)) > width)
        head = "...";
    // Longest tail that fits, starting at a folder boundary when the last name fits whole.
    size_t any = path.size(), folder = path.size();
    for (size_t i = path.size(); i-- > 0;)
    {
        if (!boundary(i))
            continue;
        if (measure(head + path.substr(i)) > width)
            break;
        any = i;
        if (path[i] == '/' || path[i] == '\\')
            folder = i;
    }
    return head + path.substr(folder < path.size() ? folder : any);
}

void missing_picture(ImDrawList *draw, ImVec2 a, ImVec2 b, const char *caption)
{
    const float w = b.x - a.x, h = b.y - a.y;
    if (w <= 0 || h <= 0)
        return;
    const auto &t = tok();
    ImFont *font = body_font();
    const float size = M().type_small, line = size + M().space_xs, pad = std::min(M().space_s, h / 8);
    const float text = caption && *caption ? font->CalcTextSizeA(size, FLT_MAX, 0, caption).x : 0.f;
    draw->AddRectFilled(a, b, t.panel, M().space_xs);
    /* the image takes the height the caption leaves, at least as much as the caption itself */
    const bool below = text > 0 && text <= w - 2 * pad && h - 2 * pad >= 2 * line;
    const float ih = std::min(h - 2 * pad - (below ? line : 0.f), (w - 2 * pad) * .75f), iw = ih * 4 / 3;
    if (ih <= 0)
        return;
    const float stroke = std::max(1.f, ih / 16), top = a.y + (h - ih - (below ? line : 0.f)) * .5f;
    const ImVec2 p{(a.x + b.x - iw) * .5f, top}, q{p.x + iw, p.y + ih};
    const auto at = [&](float x, float y) { return ImVec2{p.x + iw * x, p.y + ih * y}; };
    draw->PushClipRect(a, b, true);
    draw->AddRect(p, q, t.dim, 0, 0, stroke);
    draw->AddCircleFilled(at(.75f, .3f), ih / 10, t.dim);
    const ImVec2 hills[] = {at(.125f, .875f), at(.375f, .4f), at(.55f, .7f), at(.65f, .55f), at(.875f, .875f)};
    draw->AddConcavePolyFilled(hills, 5, t.dim);
    draw->AddLine(at(0, 1), at(1, 0), t.panel, stroke * 3);
    draw->AddLine(at(0, 1), at(1, 0), t.warn, stroke);
    if (below)
        draw->AddText(font, size, {(a.x + b.x - text) * .5f, q.y + M().space_xs * .5f}, t.text, caption);
    draw->PopClipRect();
}
bool path_input(const char *id, const char *hint, std::string *value, int flags)
{
    const ImVec2 padding = ImGui::GetStyle().FramePadding;
    const float room = ImGui::CalcItemWidth() - 2 * padding.x;
    const bool elide = ImGui::GetActiveID() != ImGui::GetID(id) && ImGui::CalcTextSize(value->c_str()).x > room;
    if (elide)
        ImGui::PushStyleColor(ImGuiCol_Text, 0u);
    const bool changed = ImGui::InputTextWithHint(id, hint, value, flags);
    if (elide)
    {
        ImGui::PopStyleColor();
        const ImVec2 min = ImGui::GetItemRectMin();
        ImGui::GetWindowDrawList()->AddText({min.x + padding.x, min.y + padding.y}, ImGui::GetColorU32(ImGuiCol_Text),
                                            elide_path(*value, room).c_str());
    }
    return changed;
}
} // namespace rsr::ui


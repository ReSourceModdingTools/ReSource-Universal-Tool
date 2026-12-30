/* The painted parts of ReDirect: the steel bench under the timeline, film strips, cast cards, the clapperboard the
   selection is written on, and its fields. Drawn with the shared plate layer (foundation/plate_ui.inl). Sizes are CSS
   pixels at UI scale 1. Included inside namespace skit. */
bool model_thumb(Ui &u, const std::string &name, unsigned px, ImTextureRef &texture, std::vector<std::string> &visible,
                 std::vector<std::string> &unresolved);
void model_sources_request(Ui &u, std::vector<std::string> unresolved);
void want_game_assets(const std::vector<std::string> &names);
bool game_assets_busy();
std::string actor_model_ref(const V &row, const V *pa, int frame);
const V *preview_actor(Ui &u, std::string_view id);
const V *package_actor(Ui &u, std::string_view id);
int frame_at(Ui &u, double t);
int find_row(Ui &u, const char *key, std::string_view id);
namespace bench
{
using namespace plate;
constexpr ImU32 kViolet = rgb(0x6c58dc), kSteelKey = rgb(0x2c3035), kFlagText = rgb(0x241a05);

/* A painted control: mouse, keyboard and gamepad focus like any button, with the focus frame drawn round it. */
inline bool hit(const char *id, ImVec2 a, ImVec2 b)
{
    ImGui::SetCursorScreenPos(a);
    return ImGui::InvisibleButton(id, {std::max(1.f, b.x - a.x), std::max(1.f, b.y - a.y)}, ImGuiButtonFlags_EnableNav);
}
/* Turns everything drawn since vertex `first` about c. */
inline void tilt(int first, ImVec2 c, float degrees)
{
    const float a = degrees * IM_PI / 180, cs = std::cos(a), sn = std::sin(a);
    for (int i = first; i < dl()->VtxBuffer.Size; ++i)
    {
        auto &p = dl()->VtxBuffer[i].pos;
        const float x = p.x - c.x, y = p.y - c.y;
        p = {c.x + x * cs - y * sn, c.y + x * sn + y * cs};
    }
}
inline Points clip_x(const Points &p, float edge, bool keepRight)
{
    Points out;
    auto in = [&](ImVec2 q) { return keepRight ? q.x >= edge : q.x <= edge; };
    for (size_t i = 0; i < p.size(); ++i)
    {
        const ImVec2 a = p[i], b = p[(i + 1) % p.size()];
        if (in(a))
            out.push_back(a);
        if (in(a) != in(b))
            out.push_back({edge, a.y + (b.y - a.y) * (edge - a.x) / (b.x - a.x)});
    }
    return out;
}
/* 1 stick of the clapperboard: ink and bone stripes in an ink frame. */
inline void stick(ImVec2 a, ImVec2 b, bool rising)
{
    fill(a, b, kInk);
    const ImVec2 mn = at(a, 3, 3), mx = at(b, -3, -3);
    const float band = 27 * std::sqrt(2.f) * sc(), h = mx.y - mn.y;
    for (float x = mn.x - h; x < mx.x; x += band * 2)
    {
        const float top = rising ? h : 0, low = rising ? 0 : h;
        fill(clip_x(clip_x({{x + top, mn.y}, {x + top + band, mn.y}, {x + low + band, mx.y}, {x + low, mx.y}}, mn.x, true),
                    mx.x, false),
             kBone);
    }
}
constexpr float kOpenDegrees = 6;
/* Height above the board: both sticks, and room for the open one. */
inline float sticks_height(float w)
{
    return 72 * sc() + std::sin(kOpenDegrees * IM_PI / 180) * std::max(0.f, w - 18 * sc());
}
/* The sticks at the top of a board w wide; the top one stands open unless shut. */
inline void sticks(ImVec2 p, float w, bool shut)
{
    const float y = p.y + sticks_height(w) - 72 * sc(), h = 36 * sc();
    stick({p.x, y + h}, {p.x + w, y + 2 * h}, true);
    const int first = dl()->VtxBuffer.Size;
    stick({p.x, y}, {p.x + w, y + h}, false);
    if (!shut)
        tilt(first, {p.x + 18 * sc(), y + 18 * sc()}, -kOpenDegrees);
    fill({p.x, y}, {p.x + 48 * sc(), y + 72 * sc()}, kSteelKey);
    for (float cy : {18.f, 54.f})
    {
        dl()->AddCircleFilled({p.x + 18 * sc(), y + cy * sc()}, 6 * sc(), rgb(0xbdb8aa));
        dl()->AddCircleFilled({p.x + 18 * sc(), y + cy * sc()}, 2 * sc(), kInk);
    }
}

// ---------------------------------------------------------------- clip looks, from the registry's groups
/* A clip group's colour and icon: the registry's "color" (rrggbb) and "icon" (icon name), else the module's. */
inline ImU32 group_color(const Ui &u, const std::string &group)
{
    const V *e = registry_entry(u, "groups", group);
    const auto hex = e ? text_of(member(*e, "color")) : std::string();
    unsigned v = 0;
    const auto r = std::from_chars(hex.data(), hex.data() + hex.size(), v, 16);
    return !hex.empty() && r.ec == std::errc{} && r.ptr == hex.data() + hex.size() ? rgb(v)
                                                                                   : ui::module_color(ui::Module::ReDirect);
}
inline ui::Icon group_icon(const Ui &u, const std::string &group)
{
    const V *e = registry_entry(u, "groups", group);
    return ui::icon_named(e ? text_of(member(*e, "icon")) : std::string());
}
/* Ink on light paint, white on dark. */
inline ImU32 text_on(ImU32 c)
{
    const ImVec4 v = ImGui::ColorConvertU32ToFloat4(c);
    return .2126f * v.x + .7152f * v.y + .0722f * v.z > .5f ? kFlagText : kWhite;
}

// ---------------------------------------------------------------- portraits
struct Portraits
{
    std::vector<std::string> visible, unresolved;
    bool pending = false;                  /* a portrait drawn this frame has no picture yet */
    bool capture = false, waiting = false; /* a capture waits for the pictures of the last frame */
};
inline Portraits &portraits()
{
    static Portraits p;
    return p;
}
/* Once a frame, after everything is drawn: asks for the models the portraits lacked. */
inline void portraits_flush(Ui &u)
{
    auto &p = portraits();
    if (!p.visible.empty())
        want_game_assets(p.visible);
    if (!p.unresolved.empty() || u.modelSourcesJob.valid())
        model_sources_request(u, std::move(p.unresolved));
    const bool capture = p.capture, waiting = p.pending;
    p = {};
    p.capture = capture;
    p.waiting = waiting;
}
/* A model of the game in its reference pose, cut out, in a square of `side`. False when it has no picture (yet); nothing
   waits for a model the game files do not hold. */
inline bool cutout(Ui &u, const std::string &model, float side, ImTextureRef &texture)
{
    const auto &s = state();
    const auto source = u.modelSources.find(model);
    if (source == u.modelSources.end())
    {
        portraits().unresolved.push_back(model);
        portraits().pending = true;
        return false;
    }
    if (source->second.empty())
        return false;
    const auto guid = std::strtoull(source->second.c_str(), nullptr, 10); /* the identity starts with it */
    MaterialPreviewRequest q;
    q.package_set = s.ruiPackages;
    q.transparent = true;
    if (q.package_set)
        for (const auto &p : *q.package_set)
            for (const auto &a : p.assets)
                if (!q.model_asset && a.guid == guid && a.type == "mdl_")
                {
                    q.model_package = &p;
                    q.model_asset = &a;
                }
    if (!q.model_asset)
    {
        portraits().visible.push_back(model); /* opens its package */
        portraits().pending = true;
        return false;
    }
    const auto th = material_preview_thumb(q, unsigned(std::max(1.f, side * ImGui::GetIO().DisplayFramebufferScale.x)));
    if (!th.ready)
    {
        portraits().visible.push_back(model); /* and those with its materials; more packages draw it again */
        portraits().pending |= !th.failed || game_assets_busy();
        return false;
    }
    texture = th.texture;
    return true;
}
/* A character standing on `foot`. */
inline void figure(Ui &u, const std::string &model, ImVec2 foot, float side)
{
    if (ImTextureRef texture{}; cutout(u, model, side, texture))
        dl()->AddImage(texture, {foot.x - side * .5f, foot.y - side}, {foot.x + side * .5f, foot.y});
}
/* The model an object shows now: its own, else the one the preview resolved for it. */
inline std::string portrait_model(Ui &u, const std::string &actor)
{
    const int i = find_row(u, "actors", actor);
    if (i < 0)
        return {};
    const V *pa = preview_actor(u, actor);
    auto ref = actor_model_ref((*rows(u, "actors"))[unsigned(i)], pa, frame_at(u, u.time));
    for (const V *from : {package_actor(u, actor), pa})
        if (const V *m = ref.empty() && from ? member(*from, "model") : nullptr)
            ref = text_of(member(*m, "model"));
    return ref;
}

/* A marker's name beside its line on the ruler. */
inline float flag_width(const std::string &label)
{
    return width(type(Face::Body, 15), label) + 14 * sc();
}
inline void flag(ImVec2 p, const std::string &label, bool chosen)
{
    const auto &t = ui::tok();
    const ImVec2 b{p.x + flag_width(label), p.y + 22 * sc()};
    fill(p, b, chosen ? t.accent : t.raised, 3 * sc());
    text(type(Face::Body, 15), {p.x + 7 * sc(), p.y}, 22 * sc(), chosen ? t.on_accent : t.text, label);
}

// ---------------------------------------------------------------- flat parts of the track timeline page
/* The page's colours: neutral surfaces and 1 accent for the selection and the main action. A light theme keeps its own
   surfaces. Used with ui::TokensScope, so shared controls and painted parts read the same values from ui::tok(). */
inline void page_tokens(ui::Tokens &t, bool light)
{
    if (light)
    {
        t.accent = ui::module_color(ui::Module::ReDirect);
        t.on_accent = kWhite;
        return;
    }
    t.bg = rgb(0x16181c);
    t.panel = rgb(0x1e2025);
    t.raised = rgb(0x30343b);
    t.hover = rgb(0x3a3f47);
    t.line = rgb(0x3a3d45);
    t.text = rgb(0xe2e4e8);
    t.dim = rgb(0xa1a8b4);
    t.accent = rgb(0x8579d9);
    t.accent_soft = rgb(0x3b3658);
    t.on_accent = kWhite;
}
/* The header lies 1 step below the raised controls on it. */
inline void header_tokens(ui::Tokens &t, bool light)
{
    page_tokens(t, light);
    if (light)
        return;
    t.raised = rgb(0x24272d);
    t.hover = rgb(0x30343b);
}
inline bool dark()
{
    return text_on(ui::tok().panel) == kWhite;
}
/* The side panel, 1 step above the timeline's panel. */
inline ImU32 aside()
{
    return dark() ? rgb(0x24272d) : ui::tok().panel;
}
/* Titles and the selected row. */
inline ImU32 strong()
{
    return dark() ? kWhite : ui::tok().text;
}
/* A plate on the 3D view. */
inline ImU32 plate_paint()
{
    return ui::with_alpha(ui::tok().panel, .85f);
}
/* Selectables, frames and check marks in the page's colours. */
struct PageStyle
{
    ui::TokensScope tokens{page_tokens};
    int colors = 0, vars = 0;
    PageStyle()
    {
        const auto &t = ui::tok();
        const std::pair<ImGuiCol, ImU32> paint[]{{ImGuiCol_FrameBg, t.panel},
                                                 {ImGuiCol_FrameBgHovered, t.raised},
                                                 {ImGuiCol_FrameBgActive, t.raised},
                                                 {ImGuiCol_Border, t.line},
                                                 {ImGuiCol_CheckMark, t.accent},
                                                 {ImGuiCol_Button, t.raised},
                                                 {ImGuiCol_ButtonHovered, t.hover},
                                                 {ImGuiCol_ButtonActive, t.line},
                                                 {ImGuiCol_Header, t.accent_soft},
                                                 {ImGuiCol_HeaderHovered, t.hover},
                                                 {ImGuiCol_HeaderActive, t.accent_soft},
                                                 {ImGuiCol_TextDisabled, t.dim}};
        for (const auto &[slot, c] : paint)
            ImGui::PushStyleColor(slot, c);
        colors = int(std::size(paint));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4 * sc());
        vars = 2;
    }
    ~PageStyle()
    {
        ImGui::PopStyleVar(vars);
        ImGui::PopStyleColor(colors);
    }
    PageStyle(const PageStyle &) = delete;
    PageStyle &operator=(const PageStyle &) = delete;
};
constexpr float kButtonH = 36;
inline float button_width(const std::string &label, ui::Icon icon = ui::Icon::None)
{
    return width(type(Face::Body, 18), label) + (icon == ui::Icon::None ? 28 : 28 + 26) * sc();
}
/* A flat button 36 high; w 0 takes the width of its words. */
inline bool button(const char *id, ui::Icon icon, const std::string &label, ImVec2 p, bool enabled = true, float w = 0)
{
    const auto &t = ui::tok();
    const float own = button_width(label, icon);
    const ImVec2 b{p.x + (w > 0 ? w : own), p.y + kButtonH * sc()};
    ImGui::BeginDisabled(!enabled);
    const bool pressed = hit(id, p, b);
    ImGui::EndDisabled();
    fill(p, b, enabled && ImGui::IsItemHovered() ? t.hover : t.raised, 4 * sc());
    const ImU32 c = ui::with_alpha(t.text, enabled ? 1.f : .4f);
    float x = p.x + (b.x - p.x - own) * .5f + 14 * sc();
    if (icon != ui::Icon::None)
    {
        ui::draw_icon(dl(), icon, {x + 9 * sc(), (p.y + b.y) * .5f}, 18 * sc(), c);
        x += 26 * sc();
    }
    text_within(type(Face::Body, 18), {x, p.y}, b.y - p.y, b.x - 6 * sc(), c, label);
    return pressed;
}
/* The main action: accent paint, an icon and words, or the icon alone. */
inline bool primary(const char *id, ui::Icon icon, const std::string &label, ImVec2 p, ImVec2 size, bool enabled = true)
{
    const auto &t = ui::tok();
    const ImVec2 b{p.x + size.x, p.y + size.y};
    ImGui::BeginDisabled(!enabled);
    const bool pressed = hit(id, p, b);
    ImGui::EndDisabled();
    const float alpha = !enabled ? .4f : ImGui::IsItemHovered() ? .88f : 1.f;
    fill(p, b, ui::with_alpha(t.accent, alpha), 4 * sc());
    const auto face = type(Face::Semi, 18);
    const float iconW = icon == ui::Icon::None ? 0 : 18 * sc(), gap = iconW > 0 && !label.empty() ? 8 * sc() : 0;
    const float room = std::max(0.f, size.x - 16 * sc()), words = std::min(width(face, label), room - iconW - gap);
    float x = p.x + (size.x - iconW - gap - words) * .5f;
    if (icon != ui::Icon::None)
        ui::draw_icon(dl(), icon, {x + iconW * .5f, (p.y + b.y) * .5f}, iconW, t.on_accent);
    x += iconW + gap;
    if (!label.empty())
        text_within(face, {x, p.y}, size.y, b.x - 6 * sc(), t.on_accent, label);
    return pressed;
}
/* A heading of the side panel, with a count or note at the right. */
inline void heading(const std::string &label, const std::string &note = {})
{
    const auto t = type(Face::Saira, 20);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float h = 34 * sc(), full = ImGui::GetContentRegionAvail().x;
    text(t, p, h, strong(), label);
    if (!note.empty())
    {
        const auto n = type(Face::Body, 16);
        text(n, {p.x + full - width(n, note), p.y}, h, ui::tok().dim, note);
    }
    ImGui::Dummy({full, h});
}
/* What the side panel shows: a name, and under it an icon with what it is. */
inline void title(const std::string &label, ui::Icon icon, const std::string &note)
{
    const float s = sc(), full = ImGui::GetContentRegionAvail().x;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    text_within(type(Face::Saira, 25), p, 30 * s, p.x + full, strong(), label);
    float x = p.x;
    if (icon != ui::Icon::None)
    {
        ui::draw_icon(dl(), icon, {x + 9 * s, p.y + 46 * s}, 18 * s, ui::tok().dim);
        x += 28 * s;
    }
    text_within(type(Face::Body, 17), {x, p.y + 34 * s}, 24 * s, p.x + full, ui::tok().dim, note);
    ImGui::Dummy({full, 66 * s});
}
/* A flat list row 42 high (46 with its gap): a name, a value at the right, accent when chosen. Not drawn when hidden. */
constexpr float kRowH = 42, kRowPitch = 46;
inline void row_paint(ImVec2 p, float w, const std::string &label, const std::string &right, bool on, bool over,
                      bool quiet = false, ui::Icon icon = ui::Icon::None)
{
    const auto &t = ui::tok();
    const float s = sc(), h = kRowH * s;
    fill(p, {p.x + w, p.y + h}, on ? t.accent : over ? t.raised : t.panel, 4 * s);
    const auto note = type(Face::Body, 16);
    const float rw = right.empty() ? 0 : width(note, right) + 12 * s;
    if (!right.empty())
        text(note, {p.x + w - rw, p.y}, h, on ? t.on_accent : t.dim, right);
    float x = p.x + 12 * s;
    const ImU32 ink = on ? t.on_accent : quiet ? t.dim : t.text;
    if (icon != ui::Icon::None)
    {
        ui::draw_icon(dl(), icon, {x + 9 * s, p.y + h * .5f}, 18 * s, ink);
        x += 28 * s;
    }
    text_within(type(on ? Face::Semi : Face::Body, 18), {x, p.y}, h, p.x + w - rw - 8 * s, ink, label);
}
/* A bar to drag and a box to type in, as wide as the next item. The bar covers barLo to barHi; a typed value may go as
   far as lo and hi. `step` rounds the value, 0 keeps it. */
inline bool slider(const char *id, double &v, double barLo, double barHi, double lo, double hi, double step,
                   const char *format, std::string_view tip)
{
    const auto &t = ui::tok();
    const float s = sc(), w = ImGui::CalcItemWidth(), h = ImGui::GetFrameHeight(), box = 92 * s, bar = w - box - 12 * s;
    const double was = v;
    auto rounded = [&](double x) { return std::clamp(step > 0 ? std::round(x / step) * step : x, lo, std::max(lo, hi)); };
    ImGui::PushID(id);
    ImGui::BeginGroup();
    if (bar > 40 * s)
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float half = 4 * s, y = p.y + h * .5f, x0 = p.x + half, x1 = p.x + bar - half;
        ImGui::BeginDisabled(!(barHi > barLo));
        ImGui::InvisibleButton("##bar", {bar, h});
        if (ImGui::IsItemActive())
            v = rounded(barLo + std::clamp(double((ImGui::GetIO().MousePos.x - x0) / (x1 - x0)), 0., 1.) * (barHi - barLo));
        ImGui::EndDisabled();
        tips::show(tip);
        const float x = x0 + (x1 - x0) * float(barHi > barLo ? std::clamp((v - barLo) / (barHi - barLo), 0., 1.) : 0.);
        fill({p.x, y - 3 * s}, {p.x + bar, y + 3 * s}, t.raised, 3 * s);
        fill({p.x, y - 3 * s}, {x, y + 3 * s}, t.accent, 3 * s);
        fill({x - half, y - 9 * s}, {x + half, y + 9 * s}, strong(), 3 * s);
        ImGui::SameLine(0, 12 * s);
    }
    ImGui::SetNextItemWidth(bar > 40 * s ? box : w);
    if (double typed = v; ImGui::InputDouble("##box", &typed, 0, 0, format))
        v = rounded(typed);
    tips::show(tip);
    ImGui::EndGroup();
    ImGui::PopID();
    return v != was;
}
/* An object's model in a small rounded square, else an icon. */
inline void thumb(Ui &u, const std::string &actor, ui::Icon icon, ImVec2 p, float side)
{
    const auto &t = ui::tok();
    const ImVec2 b{p.x + side, p.y + side};
    fill(p, b, t.raised, 5 * sc());
    const auto model = actor.empty() ? std::string() : portrait_model(u, actor);
    if (ImTextureRef texture{}; !model.empty() && cutout(u, model, side, texture))
        dl()->AddImageRounded(texture, p, b, {0, 0}, {1, 1}, kWhite, 5 * sc());
    else
        ui::draw_icon(dl(), icon, {(p.x + b.x) * .5f, (p.y + b.y) * .5f}, side * .5f, t.dim);
}

/* The steel under the timeline and the first page. */
inline void steel(ImVec2 a, ImVec2 b)
{
    gradient({a, {b.x, a.y}, b, {a.x, b.y}}, a, b, 165, {{0, 0x7b8286}, {.4f, 0x5f666b}, {1, 0x474d52}});
}
/* The reel's strip of perforations across a..b at y. */
inline void holes(ImVec2 a, float right, float y)
{
    for (float x = a.x + 12 * sc(); x < right; x += 48 * sc())
        fill({x, a.y + y * sc()}, {std::min(right, x + 24 * sc()), a.y + (y + 18) * sc()}, rgb(0x3a4044));
}
/* A name on the 3D view: a dark plate, accent when chosen. */
inline float view_label_width(const std::string &label)
{
    return width(type(Face::Body, 17), label) + 20 * sc();
}
inline void view_label(ImVec2 p, const std::string &label, bool chosen = false, float alpha = 1)
{
    const auto &t = ui::tok();
    const float h = 30 * sc();
    fill(p, {p.x + view_label_width(label), p.y + h}, chosen ? ui::with_alpha(t.accent, alpha) : plate_paint(), 4 * sc());
    text(type(Face::Body, 17), {p.x + 10 * sc(), p.y}, h, ui::with_alpha(chosen ? t.on_accent : t.text, alpha), label);
}
} // namespace bench

/* ReDeploy page drawing: the installed mods as containers in lanes under a crane beam, the selected mod's ticket, its
   waybill of files, conflicts and issues, and load cost and history. Included by redeploy_ui.inl inside
   namespace redeploy, after plate_ui.inl. Words, colours, columns and main sizes come from redeploy-ui.json; the
   offsets inside a painted part are pixels at UI scale 1. */
namespace yard
{
using plate::area;
using plate::at;
using plate::button;
using plate::button_width;
using plate::dl;
using plate::Face;
using plate::fill;
using plate::gradient;
using plate::Look;
using plate::plate_shape;
using plate::Points;
using plate::shadow;
using plate::slot_number;
using plate::stripes;
using plate::text;
using plate::text_within;
using plate::Type;
using plate::type;
using plate::width;
using plate::wrap;

// ---------------------------------------------------------------- parts
float hair()
{
    return std::max(1.f, std::floor(sc()));
}
/* 0xRRGGBB of a data file colour, for gradients. */
unsigned raw(ImU32 c)
{
    return ((c >> IM_COL32_R_SHIFT) & 255) << 16 | ((c >> IM_COL32_G_SHIFT) & 255) << 8 | ((c >> IM_COL32_B_SHIFT) & 255);
}
ImU32 shade(ImU32 c, float f)
{
    auto part = [&](int shift) { return int(float((c >> shift) & 255) * f + .5f); };
    return IM_COL32(part(IM_COL32_R_SHIFT), part(IM_COL32_G_SHIFT), part(IM_COL32_B_SHIFT), 255);
}
Points box(ImVec2 a, ImVec2 b)
{
    return {a, {b.x, a.y}, b, {a.x, b.y}};
}
void advance(ImVec2 p, float w, float h)
{
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy({std::max(0.f, w), std::max(0.f, h)});
}
/* One line that ends with an ellipsis when it is too long; the full text is its tooltip. */
void fit(const Type &t, ImVec2 p, float line, float maxX, ImU32 c, const std::string &s)
{
    text_within(t, p, line, maxX, c, s);
    if (width(t, s) > maxX - p.x && ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(p, {maxX, p.y + line}))
        ImGui::SetTooltip("%s", s.c_str());
}
/* Wrapped text in up to `most` lines (0: all), the last with an ellipsis when there is more. Returns its height. */
float flow(const Type &t, ImVec2 p, float line, float w, ImU32 c, const std::string &s, int most = 0, bool name = false)
{
    const auto lines = wrap(t, s, w, name);
    const int n = most > 0 ? std::min(most, int(lines.size())) : int(lines.size());
    for (int i = 0; i < n; ++i)
    {
        std::string one = lines[i];
        if (i == n - 1)
            for (int k = n; k < int(lines.size()); ++k)
                one += lines[k];
        text_within(t, {p.x, p.y + line * float(i)}, line, p.x + w + 1, c, one);
    }
    return line * float(n);
}
Look primary()
{
    return {col("primaryFill"), col("primaryHover"), col("primaryText"), true};
}
Look quiet()
{
    return {col("plainFill"), col("plainHover"), col("plainText"), false};
}
bool check(const char *id, const std::string &label, bool &v, ImVec2 p, float line, bool enabled = true)
{
    const auto t = type(Face::Body, 19);
    const float s = sc(), side = 20 * s;
    const bool hit = area(id, p, {p.x + side + 8 * s + width(t, label), p.y + line}, enabled);
    const float alpha = enabled ? 1.f : .4f;
    const ImVec2 a{p.x, std::round(p.y + (line - side) * .5f)}, b{a.x + side, a.y + side};
    if (v)
    {
        fill(a, b, ui::with_alpha(col("primaryFill"), alpha), 3 * s);
        const ImVec2 mark[] = {at(a, 4.5f, 10.5f), at(a, 8.5f, 14.5f), at(a, 15.5f, 6)};
        dl()->AddPolyline(mark, 3, ui::with_alpha(col("primaryText"), alpha), 0, 2.5f * s);
    }
    else
    {
        fill(a, b, ui::tok().bg, 3 * s);
        dl()->AddRect(a, b, ui::with_alpha(col("checkLine"), alpha), 3 * s, 0, hair());
    }
    text(t, {b.x + 8 * s, p.y}, line, ui::with_alpha(ui::tok().text, alpha), label);
    if (hit)
        v = !v;
    return hit;
}
/* Dark button with a coloured foot, for use on the yard floor. */
float yard_button_width(const std::string &label, bool strong, bool plus = false)
{
    return width(type(strong ? Face::Semi : Face::Body, 19), label) + (plus ? 54.f : 28.f) * sc();
}
bool yard_button(const char *id, const std::string &label, ImVec2 p, bool strong, bool enabled, bool plus = false, ImU32 foot = 0)
{
    const float s = sc(), h = 44 * s, w = yard_button_width(label, strong, plus), alpha = enabled ? 1.f : .4f;
    const bool hit = area(id, p, {p.x + w, p.y + h}, enabled);
    fill(p, {p.x + w, p.y + h}, ui::with_alpha(enabled && ImGui::IsItemHovered() ? col("yardButtonHover") : col("yardButton"), alpha));
    if (strong)
        fill({p.x, p.y + h - 4 * s}, {p.x + w, p.y + h}, ui::with_alpha(foot ? foot : col("primaryFill"), alpha));
    const float line = h - (strong ? 4 * s : 0);
    if (plus)
        ui::draw_icon(dl(), ui::Icon::Plus, {p.x + 24 * s, p.y + line * .5f}, 20 * s, ui::with_alpha(plate::kWhite, alpha));
    text(type(strong ? Face::Semi : Face::Body, 19), {p.x + (plus ? 40 : 14) * s, p.y}, line, ui::with_alpha(plate::kWhite, alpha), label);
    return hit;
}
/* Corner brackets of a floor bay. */
void brackets(ImVec2 a, ImVec2 b, ImU32 c, float longest)
{
    const float s = sc(), n = std::min({longest * s, (b.x - a.x) * .4f, (b.y - a.y) * .4f}), t = 6 * s;
    for (const bool right : {false, true})
        for (const bool low : {false, true})
        {
            const float x = right ? b.x - n : a.x, y = low ? b.y - t : a.y;
            fill({x, y}, {x + n, y + t}, c);
            fill({right ? b.x - t : a.x, low ? b.y - n : a.y}, {right ? b.x : a.x + t, low ? b.y : a.y + n}, c);
        }
}
void floor_fill(ImVec2 a, ImVec2 b)
{
    gradient(box(a, b), a, b, 170,
             {{0, raw(col("floorTop"))}, {.45f, raw(col("floorMiddle"))}, {1, raw(col("floorBottom"))}});
}
void lane_line(float x0, float x1, float y)
{
    fill({x0, y - 2 * sc()}, {x1, y}, ui::with_alpha(col("gold"), .67f));
    dl()->AddRectFilledMultiColor({x0, y}, {x1, y + 14 * sc()}, IM_COL32(0, 0, 0, 56), IM_COL32(0, 0, 0, 56), 0, 0);
}
/* Trolley at the beam (y), 2 cables and the spreader whose feet end at `foot`. */
void crane(float cx, float y, float foot, float w)
{
    const float s = sc(), bar = foot - 8 * s;
    const ImU32 dark = col("crane"), gold = col("gold");
    if (bar - 26 * s > y)
        for (const float x : {-5.f, 3.f})
            fill({cx + x * s, y}, {cx + (x + 2) * s, bar - 14 * s}, dark);
    dl()->AddQuadFilled({cx - 28 * s, y}, {cx + 28 * s, y}, {cx + 18 * s, y + 12 * s}, {cx - 18 * s, y + 12 * s}, dark);
    dl()->AddQuadFilled({cx - 16 * s, bar - 26 * s}, {cx + 16 * s, bar - 26 * s}, {cx + 32 * s, bar - 14 * s},
                        {cx - 32 * s, bar - 14 * s}, gold);
    fill({cx - w * .5f, bar - 14 * s}, {cx + w * .5f, bar}, dark);
    fill({cx - w * .5f, bar - 14 * s}, {cx + w * .5f, bar - 10 * s}, gold);
    for (const float x : {cx - w * .5f + 4 * s, cx + w * .5f - 20 * s})
        fill({x, bar}, {x + 16 * s, foot}, dark);
}
void beam_fill(ImVec2 a, ImVec2 b)
{
    gradient(box(a, b), a, b, 180, {{0, raw(col("beamTop"))}, {1, raw(col("beamBottom"))}});
    fill({a.x, b.y - 4 * sc()}, b, col("gold"));
}
void drop_shadow(float x0, float x1, float y)
{
    dl()->AddRectFilledMultiColor({x0, y}, {x1, y + 10 * sc()}, IM_COL32(0, 0, 0, 90), IM_COL32(0, 0, 0, 90), 0, 0);
}

// ---------------------------------------------------------------- container
/* Paint of a load state or of a look (data file loadStates.<state>.paint or looks.<look>.paint, else the shared paint). */
const V *own_paint(const std::string &state, const char *key)
{
    const V *e = entry("loadStates", state);
    if (!e)
        e = entry("looks", state);
    const V *p = e ? member(*e, "paint") : nullptr;
    return p ? member(*p, key) : nullptr;
}
ImU32 paint(const std::string &state, const char *key)
{
    const V *v = own_paint(state, key);
    return resolve(text_of(v ? v : pm("paint", key)));
}
struct Crate
{
    int number = 0;
    std::string state, title, sub, reason;
    Tag pill;
    std::string look; // paint other than the state's
    const std::string &painted() const
    {
        return look.empty() ? state : look;
    }
};
Crate crate_of(const Ui &u, const V &mod)
{
    Crate c;
    c.number = int(num(member(mod, "order"))) + 1;
    c.state = text_of(member(mod, "load_state"));
    c.title = mod_title(mod);
    c.pill = mod_tag(u, mod);
    if (action_of(c.state).empty())
        c.reason = fmt(txt("skippedReason"), {{"reason", text_of(member(mod, "skip_reason"))}});
    else
        c.sub = text_of(member(mod, "folder"));
    if (c.state == "enabled" && u.localContent.contains(text_of(member(mod, "folder"))))
        c.look = "localContent";
    return c;
}
constexpr float kSwitchW = 44, kSwitchH = 24;
ImVec2 switch_at(ImVec2 a, const Crate &c)
{
    return {std::round(a.x + 24 * sc() + width(type(Face::Stencil, 40), slot_number(c.number))), std::round(a.y + 22 * sc())};
}
/* Corrugated body with its rails and corner castings. */
void crate_body(ImVec2 a, ImVec2 b, const Crate &c)
{
    const float s = sc(), h = b.y - a.y;
    const ImU32 light = paint(c.painted(), "light"), dark = paint(c.painted(), "dark"), rail = paint(c.painted(), "rail");
    shadow(a, b, 0);
    fill(a, b, light);
    dl()->PushClipRect(a, b, true);
    for (float x = a.x; x < b.x; x += 16 * s)
    {
        fill({x, a.y}, {x + 2 * s, b.y}, dark);
        fill({x + 12 * s, a.y}, {x + 14 * s, b.y}, dark);
        fill({x + 14 * s, a.y}, {x + 16 * s, b.y}, shade(dark, .8f));
    }
    if (const V *stripe = own_paint(c.painted(), "stripe"))
        stripes(a, b, 12, 24, ui::with_alpha(resolve(text_of(stripe)), .4f), true);
    const float fade = a.y + h * .3f;
    dl()->AddRectFilledMultiColor(a, {b.x, fade}, IM_COL32(255, 255, 255, 51), IM_COL32(255, 255, 255, 51),
                                  IM_COL32(255, 255, 255, 0), IM_COL32(255, 255, 255, 0));
    dl()->AddRectFilledMultiColor({a.x, fade}, b, 0, 0, IM_COL32(0, 0, 0, 33), IM_COL32(0, 0, 0, 33));
    dl()->PopClipRect();
    fill(a, {b.x, a.y + 10 * s}, rail);
    fill({a.x, b.y - 10 * s}, b, rail);
    fill(a, {a.x + 6 * s, b.y}, rail);
    fill({b.x - 6 * s, a.y}, b, rail);
    for (const float x : {a.x, b.x - 20 * s})
        for (const float y : {a.y, b.y - 14 * s})
        {
            fill({x, y}, {x + 20 * s, y + 14 * s}, shade(rail, .65f));
            fill({x + 6 * s, y + 5 * s}, {x + 14 * s, y + 9 * s}, IM_COL32(0, 0, 0, 220));
        }
}
void draw_crate(ImVec2 a, float w, const Crate &c, bool locked)
{
    const float s = sc(), h = px("containerHeight");
    const ImVec2 b{a.x + w, a.y + h};
    const ImU32 ink = paint(c.painted(), "ink");
    crate_body(a, b, c);
    text(type(Face::Stencil, 40), at(a, 14, 14), 40 * s, ink, slot_number(c.number));
    float x = a.x + 24 * s + width(type(Face::Stencil, 40), slot_number(c.number));
    if (const auto action = action_of(c.state); !action.empty())
    {
        const bool on = action == text_of(pm("switchOnAction"));
        const ImVec2 p = switch_at(a, c);
        const float alpha = locked ? .4f : 1.f;
        fill(p, at(p, kSwitchW, kSwitchH), ui::with_alpha(paint(c.painted(), "switchBack"), alpha));
        fill(at(p, on ? 24.f : 4.f, 4), at(p, on ? 40.f : 20.f, 20), ui::with_alpha(paint(c.painted(), "switchKnob"), alpha));
        x = p.x + kSwitchW * s;
    }
    const auto semi = type(Face::Semi, 16);
    const float pillW = std::min(width(semi, c.pill.label) + 18 * s, b.x - 14 * s - x - 8 * s);
    const ImVec2 pill{b.x - 14 * s - pillW, a.y + 21 * s};
    fill(pill, {pill.x + pillW, pill.y + 26 * s}, tone_part(c.pill.tone, "pillFill"));
    text_within(semi, at(pill, 9, 0), 26 * s, pill.x + pillW - 4 * s, tone_part(c.pill.tone, "pillText"), c.pill.label);

    /* Name plate: the name in 1 or 2 lines, then the folder or the reason in what is left above the bottom rail. */
    const auto nameType = type(Face::Semi, 18), subType = type(Face::Mono, 16), whyType = type(Face::Body, 16);
    const float inner = w - 44 * s, least = 56 * s, most = h - 70 * s;
    const int nameLines = std::clamp(int(wrap(nameType, c.title, inner, true).size()), 1, 2);
    const float room = most - 8 * s - 23 * s * float(nameLines);
    int whyLines = 0;
    if (!c.reason.empty())
        whyLines = std::clamp(int(wrap(whyType, c.reason, inner, true).size()), 1, std::max(1, int(room / (20 * s) + .01f)));
    const float used = 8 * s + 23 * s * float(nameLines) + (whyLines ? 20 * s * float(whyLines) : 21 * s);
    const ImVec2 q = at(a, 12, 60), e{b.x - 12 * s, a.y + 60 * s + std::max(least, used)};
    fill({q.x, q.y + 2 * s}, {e.x, e.y + 2 * s}, IM_COL32(0, 0, 0, 70));
    gradient(box(q, e), q, e, 170, {{0, raw(paint(c.painted(), "plateTop"))}, {1, raw(paint(c.painted(), "plateBottom"))}});
    const float y = q.y + 4 * s;
    const float nameH = flow(nameType, {q.x + 10 * s, y}, 23 * s, inner, col("plateInk"), c.title, 2, true);
    if (whyLines)
        flow(whyType, {q.x + 10 * s, y + nameH}, 20 * s, inner, col("plateReason"), c.reason, whyLines, true);
    else
        text_within(subType, {q.x + 10 * s, y + nameH}, 21 * s, e.x - 8 * s, col("plateDim"), c.sub);
}

// ---------------------------------------------------------------- header
void header(Ui &u, State &s_)
{
    const float s = sc(), h = px("headerHeight"), gap = 12 * s, W = ImGui::GetContentRegionAvail().x;
    const auto &t = ui::tok();
    const Look plain{t.hover, ui::with_alpha(t.text, .22f), t.text, false};
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const auto body = type(Face::Body, 19), semi = type(Face::Semi, 19), fine = type(Face::Body, 16), mono = type(Face::Mono, 16);
    fill(o, {o.x + W, o.y + h}, t.raised);
    fill({o.x, o.y + h - hair()}, {o.x + W, o.y + h}, t.line);
    const float by = o.y + (h - 36 * s) * .5f;

    const auto install = txt("install"), rescan = txt("rescan"), verify = txt("verify"), browse = txt("browse");
    float right = o.x + W - 20 * s - button_width(install, true);
    if (button("##install-mod", install, {right, by}, primary(), u.hasScan && !u.installing))
        if (auto folder = pick(true); !folder.empty())
            queue_install(u, s_, folder);
    RSR_TUT_TARGET("redeploy.install");
    tip(txt("installTip").c_str());
    right -= gap + button_width(rescan, false);
    if (button("##rescan", rescan, {right, by}, plain, !u.scanJob.valid() && !busy(u)))
        start_scan(u, s_);
    RSR_TUT_CONTROL("redeploy.rescan");
    right -= gap + 28 * s + width(body, verify);
    bool changed = check("##verify", verify, u.verify, {right, o.y}, h);
    tip(txt("verifyTip").c_str());
    changed |= RSR_TUT_BOOL("redeploy.verify", &u.verify);
    if (changed)
        start_scan(u, s_);
    right -= gap;

    float x = o.x + 20 * s;
    text(semi, {x, o.y}, h, t.text, txt("title"));
    x += width(semi, txt("title")) + gap;
    fill({x, o.y + 16 * s}, {x + hair(), o.y + h - 16 * s}, t.line);
    x += gap;
    text(fine, {x, o.y}, h, t.dim, txt("gameFolder"));
    x += width(fine, txt("gameFolder")) + gap;
    /* Folder in use: the scan's game folder, else the override, else the Settings source. */
    const std::string full = u.hasScan ? text_of(member(u.scan, "game")) : game_arg(u, s_);
    const float browseW = button_width(browse, false);
    const float field = std::max(76 * s, std::min(px("gameFieldWidth"), right - x - gap - browseW));
    const ImVec2 a{x, o.y + (h - 38 * s) * .5f}, b{x + field, a.y + 38 * s};
    area("##game", a, b);
    RSR_TUT_TARGET("redeploy.game");
    if (!full.empty())
        tip(full.c_str());
    fill(a, b, t.bg, 5 * s);
    dl()->AddRect(a, b, t.line, 5 * s);
    ui::draw_icon(dl(), ui::Icon::Folder, {a.x + 22 * s, o.y + h * .5f}, 20 * s, t.dim);
    text_within(mono, {a.x + 42 * s, a.y}, 38 * s, b.x - 12 * s, t.dim, full.empty() ? txt("gameFolderUnset") : collapse_vars(full));
    if (button("##browse", browse, {b.x + gap, by}, plain, !busy(u)))
        browse_game(u, s_);
    RSR_TUT_TARGET("redeploy.browse");
    tip(txt("browseTip").c_str());
    advance(o, W, h);
}

// ---------------------------------------------------------------- deck
void filter_box(Ui &u, ImVec2 a, float w)
{
    const float s = sc(), h = 32 * s;
    const auto t = type(Face::Body, 18);
    fill(a, {a.x + w, a.y + h}, col("filterFill"), 4 * s);
    dl()->AddRect(a, {a.x + w, a.y + h}, col("filterLine"), 4 * s, 0, hair());
    ui::draw_icon(dl(), ui::Icon::Search, {a.x + 22 * s, a.y + h * .5f}, 18 * s, col("beamCount"));
    ImGui::SetCursorScreenPos({a.x + 42 * s, a.y});
    ImGui::PushStyleColor(ImGuiCol_FrameBg, 0);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, 0);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, 0);
    ImGui::PushStyleColor(ImGuiCol_Text, plate::kWhite);
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, col("beamText"));
    ImGui::PushFont(t.font, t.size);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {0, (h - ImGui::GetTextLineHeight()) * .5f});
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
    if (u.focusFilter)
    {
        ImGui::SetKeyboardFocusHere();
        u.focusFilter = false;
    }
    ImGui::SetNextItemWidth(w - 50 * s);
    ImGui::InputTextWithHint("##redeploy-filter", txt(u.bundled ? "bundledFilter" : "filterHint").c_str(), u.query, sizeof u.query);
    RSR_TUT_TEXT("redeploy.query", u.query, sizeof u.query);
    ImGui::PopStyleVar(2);
    ImGui::PopFont();
    ImGui::PopStyleColor(5);
}
void beam(Ui &u, float W)
{
    const float s = sc(), h = px("beamHeight"), pad = px("deckPadX");
    const ImVec2 o = ImGui::GetCursorScreenPos();
    beam_fill(o, {o.x + W, o.y + h});
    float x = o.x + pad;
    const auto on = type(Face::Semi, 19), off = type(Face::Body, 19);
    if (const V *f = pm("filters"); f && f->IsArray())
        for (int i = 0; i <= int(f->Size()); ++i) // the last tab holds the mods that come with RUT
        {
            const bool own = i == int(f->Size());
            const V *states = own ? nullptr : member((*f)[i], "states");
            int n = 0;
            if (const V *all = mods(u))
                for (const auto &mod : all->GetArray())
                    n += !count(states) || contains(states, text_of(member(mod, "load_state")));
            const bool picked = own ? u.bundled : !u.bundled && u.filter == i;
            const auto label = own ? txt("bundledTab") : text_of(member((*f)[i], "label"));
            const auto number = !own ? std::to_string(n) : u.hasBundles ? std::to_string(count(member(u.bundles, "mods"))) : std::string();
            const float labelW = width(picked ? on : off, label), w = labelW + 6 * s + width(off, number) + 28 * s;
            const float bottom = o.y + h - 4 * s;
            const bool hit = area(("##filter" + std::to_string(i)).c_str(), {x, o.y + 4 * s}, {x + w, bottom});
            const bool hover = ImGui::IsItemHovered();
            RSR_TUT_CONTROL_N("redeploy.filter.", label);
            if (hit)
            {
                u.bundled = own;
                if (!own)
                    u.filter = i;
                u.list.held.clear();
            }
            const float top = o.y + 4 * s, line = bottom - top;
            if (picked)
                fill(Points{{x + 12 * s, top}, {x + w, top}, {x + w, bottom}, {x, bottom}, {x, top + 12 * s}}, col("gold"));
            text(picked ? on : off, {x + 14 * s, top}, line, picked ? col("goldInk") : hover ? plate::kWhite : col("beamText"), label);
            text(off, {x + 20 * s + labelW, top}, line, picked ? col("goldCount") : col("beamCount"), number);
            x += w + 4 * s;
        }
    x += 16 * s;
    const float end = o.x + W - pad;
    const float field = std::clamp(end - x, 120 * s, 360 * s);
    filter_box(u, {x, o.y + 6 * s}, field);
    x += field + 24 * s;
    if (const V *tot = u.hasScan ? member(u.scan, "totals") : nullptr; tot && tot->IsObject())
    {
        auto n = [&](const char *k) { return number(num(member(*tot, k)), 0); };
        const auto line = fmt(txt("summary"), {{"mods", n("mods")},
                                               {"enabled", n("enabled")},
                                               {"disabled", n("disabled")},
                                               {"skipped", n("skipped")},
                                               {"conflicts", n("conflicts")}});
        const auto t = type(Face::Body, 16);
        if (const float left = std::max(x, end - width(t, line)); left < end)
            fit(t, {left, o.y}, h - 4 * s, end + 1, col("beamNote"), line);
    }
    advance(o, W, h);
}

/* Conflict cables from the selected container: down the gaps between columns and along the gaps between lanes, so no
   container is crossed. All outlines are drawn before the cores, so cables that share a run read as one. */
struct Link
{
    std::vector<ImVec2> path;
    std::string label;
    float labelX = 0;
};
std::vector<ImVec2> chamfered(const std::vector<ImVec2> &in)
{
    std::vector<ImVec2> p;
    for (const auto &q : in)
        if (p.empty() || std::abs(p.back().x - q.x) + std::abs(p.back().y - q.y) > .5f)
        {
            if (p.size() > 1 && ((p[p.size() - 2].x == p.back().x && p.back().x == q.x) ||
                                 (p[p.size() - 2].y == p.back().y && p.back().y == q.y)))
                p.pop_back();
            p.push_back(q);
        }
    std::vector<ImVec2> out;
    for (size_t i = 0; i < p.size(); ++i)
    {
        if (i == 0 || i + 1 == p.size())
        {
            out.push_back(p[i]);
            continue;
        }
        for (const ImVec2 n : {p[i - 1], p[i + 1]})
        {
            const float dx = n.x - p[i].x, dy = n.y - p[i].y, len = std::abs(dx) + std::abs(dy);
            const float cut = std::min(8 * sc(), len * .5f) / std::max(len, 1.f);
            out.push_back({p[i].x + dx * cut, p[i].y + dy * cut});
        }
    }
    return out;
}
void cables(const Ui &u, const std::vector<int> &shown, ImVec2 origin, int cols, float cw, float gap, float pitch)
{
    int from = -1;
    const V &all = *mods(u);
    for (int i = 0; i < int(shown.size()); ++i)
        if (text_of(member(all[shown[i]], "folder")) == u.selected)
            from = i;
    const auto list = involved(u, u.selected);
    if (from < 0 || list.empty())
        return;
    const float s = sc();
    auto top = [&](int i) { return ImVec2{origin.x + float(i % cols) * (cw + gap) + cw * .5f, origin.y + float(i / cols) * pitch}; };
    std::vector<Link> links;
    for (int i = 0; i < int(shown.size()); ++i)
    {
        if (i == from)
            continue;
        const auto folder = text_of(member(all[shown[i]], "folder"));
        std::vector<const V *> shared;
        for (const V *c : list)
            if (contains(member(*c, "mods"), folder))
                shared.push_back(c);
        if (shared.empty())
            continue;
        const bool one = std::all_of(shared.begin(), shared.end(), [&](const V *c) {
            return text_of(member(*c, "kind")) == text_of(member(*shared[0], "kind"));
        });
        const ImVec2 a = top(from), b = top(i);
        const float ya = a.y - 14 * s, yb = b.y - 14 * s, gx = b.x - cw * .5f - gap * .5f;
        Link link;
        const bool same = from / cols == i / cols;
        if (same)
            link.path = {a, {a.x, ya}, {b.x, yb}, b};
        else
            link.path = {a, {a.x, ya}, {gx, ya}, {gx, yb}, {b.x, yb}, b};
        link.label = one ? label_of("conflictKinds", text_of(member(*shared[0], "kind")))
                         : fmt(txt("conflictMany"), {{"n", std::to_string(shared.size())}});
        const float dir = (same ? a.x : gx) < b.x ? -1.f : 1.f;
        link.labelX = b.x + dir * (width(type(Face::Semi, 16), link.label) * .5f + 28 * s);
        links.push_back(std::move(link));
    }
    for (const bool core : {false, true})
    {
        const ImU32 c = core ? col("gold") : col("goldInk");
        for (const auto &k : links)
        {
            const auto p = chamfered(k.path);
            dl()->AddPolyline(p.data(), int(p.size()), c, 0, (core ? 4.f : 7.f) * s);
        }
        for (const auto &k : links)
            for (const ImVec2 p : {k.path.front(), k.path.back()})
            {
                const float grow = core ? 0 : 1.5f * s;
                fill({p.x - 7 * s - grow, p.y - 2 * s - grow}, {p.x + 7 * s + grow, p.y + 8 * s + grow}, c);
            }
    }
    const auto t = type(Face::Semi, 16);
    for (const auto &k : links)
    {
        const float half = width(t, k.label) * .5f + 10 * s, y = k.path.back().y - 25 * s;
        fill({k.labelX - half - 1.5f * s, y - 1.5f * s}, {k.labelX + half + 1.5f * s, y + 23.5f * s}, col("goldInk"));
        fill({k.labelX - half, y}, {k.labelX + half, y + 22 * s}, col("gold"));
        text(t, {k.labelX - half + 10 * s, y}, 22 * s, col("goldInk"), k.label);
    }
}

/* What the plan would put in the game, as containers. */
std::vector<Crate> plan_crates(const Ui &u)
{
    std::vector<Crate> out;
    int next = int(count(mods(u)));
    if (const V *m = u.install.hasPlan ? member(u.install.plan, "mods") : nullptr; m && m->IsArray())
        for (const auto &x : m->GetArray())
        {
            Crate c;
            c.sub = text_of(member(x, "folder"));
            c.title = mod_title(x);
            const V *old = find_mod(u, c.sub);
            c.number = old ? int(num(member(*old, "order"))) + 1 : ++next;
            c.state = text_of(pm(u.install.enable ? "installEnabledState" : "installDisabledState"));
            if (old && !u.install.enable)
                c.state = text_of(member(*old, "load_state"));
            c.pill = {txt(old ? "planUpdate" : "planNew"), old ? "warn" : "ok"};
            if (count(member(x, "problems")))
                c.pill = {txt("planBlocked"), "err"};
            out.push_back(std::move(c));
        }
    return out;
}
float offer_pair(ImVec2 a, ImVec2 b, float cw);
void offer_bay(Ui &u, State &s_, ImVec2 a, ImVec2 b, float cw);
void offer_ticket(Ui &u, State &s_, ImVec2 p, float w);
void offer_sheet(Ui &u);
std::string offer_text(const Ui &u, const char *key);
std::string plan_summary(const std::vector<Crate> &crates, const Ui &u)
{
    std::string line = crates.size() == 1 ? txt("planOne") : fmt(txt("planMany"), {{"n", std::to_string(crates.size())}});
    std::string updated;
    int n = 0;
    for (const auto &c : crates)
        if (find_mod(u, c.sub))
        {
            updated += (n++ ? ", " : "") + slot_number(c.number);
        }
    if (n)
        line += fmt(txt(n == 1 ? "planUpdatesOne" : "planUpdatesMany"), {{"list", updated}});
    return line;
}
void bay(Ui &u, State &s_, ImVec2 a, ImVec2 b, float cw)
{
    const float s = sc(), w = b.x - a.x;
    auto &in = u.install;
    brackets(a, b, col("gold"), 43);
    const auto crates = plan_crates(u);
    const bool ok = in.hasPlan && in.error.empty(), wide = w >= cw * 3;
    const float left = a.x + (wide ? 28 : 16) * s, sideW = wide ? (w - cw) * .5f - 48 * s : w - 32 * s;
    const auto title = type(Face::Saira, 26), body = type(Face::Body, 16);
    std::string head = txt("dropHere"), first = txt("installHint"), second;
    if (in.open)
    {
        head = txt(u.installing ? "installing" : in.job.valid() || in.again ? "planChecking" : ok ? "planReady" : "planStopped");
        first = fmt(txt("planFrom"), {{"source", in.source}});
        second = !in.error.empty() ? in.error : ok ? plan_summary(crates, u) : std::string();
        if (!in.queue.empty())
            second += (second.empty() ? "" : ". ") +
                      fmt(txt(in.queue.size() == 1 ? "planQueueOne" : "planQueueMany"), {{"n", std::to_string(in.queue.size())}});
    }
    const std::string note = u.running == Running::Yes ? txt("planGameRunning") : txt("planNote");
    auto buttons = [&](float x, float y) {
        const auto go = txt("installNow"), stop = txt("cancel");
        if (yard_button("##plan-go", go, {x, y}, true, ok && !u.installing && !locked(u) && !in.job.valid()))
            start_install(u, s_);
        RSR_TUT_TARGET("redeploy.install_now");
        if (yard_button("##plan-cancel", stop, {x + yard_button_width(go, true) + 12 * s, y}, false, !u.installing))
            cancel_install(u, s_);
    };
    const ImU32 white = plate::kWhite;
    if (wide)
    {
        float y = a.y + 32 * s;
        y += flow(title, {left, y}, 32 * s, sideW, white, head, 1);
        y += 6 * s;
        const int rows = std::max(1, int((b.y - 8 * s - y) / (22 * s)));
        if (in.open)
        {
            fit(body, {left, y}, 22 * s, left + sideW, white, first);
            y += 22 * s;
        }
        else
            y += flow(body, {left, y}, 22 * s, sideW, white, first, rows);
        if (!second.empty())
        {
            const ImVec2 p{left, y};
            const float used = flow(body, p, 22 * s, sideW, white, second, std::max(1, rows - 1));
            if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(p, {p.x + sideW, p.y + used}))
                ImGui::SetTooltip("%s", second.c_str());
        }
        const float cx = (a.x + b.x) * .5f;
        if (!crates.empty())
        {
            /* Further mods of the same source hang behind the first. */
            for (int i = std::min(int(crates.size()), 3) - 1; i > 0; --i)
                fill({cx - cw * .5f + float(i) * 6 * s, a.y - float(i) * 4 * s}, {cx + cw * .5f + float(i) * 6 * s, b.y - float(i) * 4 * s},
                     shade(paint(crates[i].state, "rail"), 1 - .2f * float(i)));
            draw_crate({cx - cw * .5f, a.y}, cw, crates[0], false);
        }
        if (in.open)
        {
            const float x = cx + cw * .5f + 48 * s;
            const float used = flow(body, {x, a.y + 26 * s}, 22 * s, sideW - 28 * s, white, note, 2);
            buttons(x, a.y + 26 * s + used + 6 * s);
        }
    }
    else
    {
        float y = a.y + 10 * s;
        y += flow(title, {left, y}, 32 * s, sideW, white, head, 1);
        fit(body, {left, y}, 22 * s, left + sideW, white, first);
        y += 22 * s;
        if (!second.empty())
            fit(body, {left, y}, 22 * s, left + sideW, white, second);
        if (in.open)
            buttons(left, b.y - 54 * s);
    }
}
/* The free bay: the install button and its hint, at the left when the bay is wide enough for the crane and the note. */
void slot(Ui &u, State &s_, ImVec2 a, ImVec2 b, float cw, bool wide)
{
    const float s = sc();
    brackets(a, b, col("gold"), wide ? 43.f : 28.f);
    const auto label = txt("install");
    const auto body = type(Face::Body, 16);
    const float w = yard_button_width(label, true, true), room = wide ? (b.x - a.x - cw) * .5f - 48 * s : b.x - a.x - 32 * s;
    const float x = a.x + (wide ? 28 * s : std::max(8 * s, (b.x - a.x - w) * .5f));
    if (yard_button("##slot-install", label, {x, a.y + 24 * s}, true, !u.installing, true))
        if (auto folder = pick(true); !folder.empty())
            queue_install(u, s_, folder);
    flow(body, {x, a.y + 78 * s}, 22 * s, std::min(room, b.x - 16 * s - x), plate::kWhite, txt("installHint"), 3);
}
/* Load order rule, unreadable folders and loose files. */
std::string deck_note(const Ui &u)
{
    std::string note = txt("listFoot");
    if (const V *un = member(u.scan, "unreadable"); un && un->IsArray())
        for (const auto &x : un->GetArray())
            note += " " + fmt(txt("unreadable"), {{"path", path_text(fs::u8path(text_of(member(x, "path"))).filename(), false)}});
    if (const size_t n = count(member(u.scan, "loose_files")))
        note += " " + fmt(txt("looseFiles"), {{"n", std::to_string(n)}});
    return note;
}
void lanes(Ui &u, State &s_, ImVec2 size)
{
    const float s = sc(), pad = px("deckPadX"), padTop = px("deckPadTop"), gap = px("containerGap"), h = px("containerHeight");
    const float pitch = h + px("laneGap");
    const int cols = std::max(1, int((size.x - pad * 2 + gap) / (px("containerWidth") + gap) + .001f));
    const float cw = std::max(1.f, std::floor((size.x - pad * 2 - gap * float(cols - 1)) / float(cols)));
    ImGui::BeginChild("##redeploy-lanes", size, 0, ImGuiWindowFlags_NoBackground);
    const bool focused = ImGui::IsWindowFocused();
    const ImVec2 view0 = ImGui::GetWindowPos();
    u.list.show(std::to_string(u.filter) + '\n' + u.query);
    std::vector<int> shown;
    std::vector<std::string> laneKeys;
    const V *all = mods(u);
    if (all)
        for (int i = 0; i < int(all->Size()); ++i)
        {
            auto folder = text_of(member((*all)[i], "folder"));
            if (!u.list.keep(folder, visible(u, (*all)[i]) && !in_offer(u, folder)))
                continue;
            if (shown.size() % size_t(cols) == 0)
                laneKeys.push_back(std::move(folder));
            shown.push_back(i);
        }
    const int n = int(shown.size());
    u.list.anchor(std::move(laneKeys), pitch, padTop, false);

    /* The slot after the last container; it opens into the bay for a plan, a dragged folder or a running game. */
    const bool offer = offering(u), dragged = ui::drag_active(), open = u.install.open || offer || dragged, running = !open && u.running == Running::Yes;
    const int full = std::min(cols, std::max(1, int(lay(offer ? "offerColumns" : "bayColumns"))));
    /* Without a plan the bay takes only what the last lane has free, and 1 place when the crane has no room there. */
    const int spare = std::min(full, cols - n % cols);
    const int span = open || running ? full : spare >= 3 ? spare : 1;
    int bayRow = n / cols, bayCol = n % cols;
    if (bayCol + span > cols)
        ++bayRow, bayCol = 0;
    const int lanesUsed = std::max(bayRow, (n - 1) / cols) + 1;

    const ImVec2 origin{view0.x + pad, view0.y - ImGui::GetScrollY() + padTop};
    auto cell_at = [&](int row, int column) { return ImVec2{origin.x + float(column) * (cw + gap), origin.y + float(row) * pitch}; };
    const int firstLane = std::max(0, int((ImGui::GetScrollY() - padTop) / pitch));
    const int lastLane = std::min(lanesUsed - 1, int((ImGui::GetScrollY() + size.y) / pitch));
    for (int r = firstLane; r <= lastLane; ++r)
        lane_line(view0.x, view0.x + size.x, cell_at(r, 0).y + h);

    bool clicked = false;
    for (int k = firstLane * cols; k < std::min(n, (lastLane + 1) * cols); ++k)
    {
        const V &mod = (*all)[shown[k]];
        const auto folder = text_of(member(mod, "folder"));
        const Crate c = crate_of(u, mod);
        const ImVec2 a = cell_at(k / cols, k % cols), b{a.x + cw, a.y + h};
        ImGui::PushID(folder.c_str());
        ImGui::SetNextItemAllowOverlap();
        if (area("##crate", a, b))
        {
            u.selected = folder;
            clicked = true;
        }
        RSR_TUT_CONTROL_N("redeploy.mod.", folder);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        {
            std::string about = c.title + "\n" + (c.reason.empty() ? c.sub : folder + "\n" + c.reason);
            if (auto desc = text_of(member(mod, "description")); !desc.empty())
                about += "\n" + desc;
            ImGui::SetTooltip("%s", about.c_str());
        }
        const bool hover = ImGui::IsItemHovered();
        draw_crate(a, cw, c, locked(u));
        if (folder == u.selected)
            dl()->AddRect(at(a, -2.5f, -2.5f), at(b, 2.5f, 2.5f), plate::kWhite, 0, 0, 3 * s);
        else if (hover)
            dl()->AddRect(at(a, -1.5f, -1.5f), at(b, 1.5f, 1.5f), ui::with_alpha(plate::kWhite, .5f), 0, 0, 1.5f * s);
        if (const auto action = action_of(c.state); !action.empty())
        {
            const ImVec2 p = switch_at(a, c);
            if (area("##switch", p, at(p, kSwitchW, kSwitchH), !locked(u)))
                toggle_mod(u, s_, mod);
            RSR_TUT_TARGET_N("redeploy.switch.", folder);
            tip(label_of("historyActions", action).c_str());
        }
        ImGui::PopID();
    }
    if (all && !open)
        cables(u, shown, origin, cols, cw, gap, pitch);

    const ImVec2 a = cell_at(bayRow, bayCol), b{a.x + cw * float(span) + gap * float(span - 1), a.y + h};
    float bottom = padTop + float(lanesUsed) * pitch - px("laneGap") + 16 * s;
    if (open)
    {
        RSR_TUT_TARGET_RECT("redeploy.bay", a, b);
        if (offer)
        {
            if (const float x = offer_pair(a, b, cw); x >= a.x)
                for (const float cx : {x + cw * .5f, x + cw * 1.5f + 32 * s})
                    crane(cx, view0.y, a.y, cw);
        }
        else if (span >= 3)
        {
            const bool hung = u.install.hasPlan && count(member(u.install.plan, "mods"));
            crane((a.x + b.x) * .5f, view0.y, hung ? a.y : a.y + 56 * s, cw);
        }
        if (offer)
            offer_bay(u, s_, a, b, cw);
        else
            bay(u, s_, a, b, cw);
    }
    else if (!running)
    {
        const bool wide = span >= 3;
        const float cx = (a.x + b.x) * .5f;
        /* An even bay has its middle between 2 containers, so the crane's cables pass the lanes above. */
        if (wide && (bayRow == 0 || span % 2 == 0))
            crane(cx, view0.y, a.y + 56 * s, cw);
        slot(u, s_, a, b, cw, wide);
        RSR_TUT_TARGET_RECT("redeploy.bay", a, b);
        /* The note stands beside the slot when the lane has room for it, else under the lanes. */
        const auto t = type(Face::Body, 16);
        const auto note = deck_note(u);
        const bool beside = wide || bayCol + 1 < cols;
        const ImVec2 p = wide ? ImVec2{cx + cw * .5f + 28 * s, a.y + 26 * s} : beside ? ImVec2{b.x + gap + 16 * s, a.y + 26 * s} : ImVec2{origin.x, a.y + h + 24 * s};
        const float w = wide ? b.x - 28 * s - p.x : beside ? view0.x + size.x - pad - p.x : size.x - pad * 2;
        const int most = beside ? std::max(1, int((h - 26 * s) / (22 * s))) : 0;
        const float used = flow(t, p, 22 * s, w, wide ? plate::kWhite : col("floorInk"), note, most);
        if (!beside)
            bottom += 24 * s + used;
        if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(p, {p.x + w, p.y + used}))
            ImGui::SetTooltip("%s\n%s", note.c_str(), text_of(member(u.scan, "order_basis")).c_str());
    }
    /* Running game: the caution plate stands in the bay, or at the bottom edge while the bay is scrolled away; the
       lanes can then be scrolled clear of it. */
    ImVec2 plateAt{};
    float plateW = 0, plateH = 0;
    if (running)
    {
        plateW = b.x - a.x;
        plateH = plate::caution(a, plateW, col("gold"), txt("runningTitle"), txt("runningBody"), false);
        bottom = std::max(bottom, padTop + float(bayRow) * pitch + plateH + 12 * s);
        plateAt = {a.x, std::min(a.y + (h - std::min(h, plateH)) * .5f, view0.y + size.y - plateH - 10 * s)};
    }
    advance({view0.x, view0.y - ImGui::GetScrollY()}, 1, bottom);

    /* Opening the bay scrolls to it and closing it returns to the place before. */
    if (open && !u.bayWas)
    {
        u.bayScroll = ImGui::GetScrollY();
        u.revealBay = true;
    }
    if (!open && u.bayWas)
        ImGui::SetScrollY(u.bayScroll);
    u.bayWas = open;
    auto reveal = [&](int row) {
        const float top = float(row) * pitch, low = padTop + top + h + 16 * s, now = ImGui::GetScrollY();
        if (top < now)
            ImGui::SetScrollY(top);
        else if (low > now + size.y)
            ImGui::SetScrollY(low - size.y);
    };
    if (u.revealBay)
    {
        u.revealBay = false;
        reveal(bayRow);
    }
    int now = -1;
    for (int k = 0; k < n; ++k)
        if (text_of(member((*all)[shown[k]], "folder")) == u.selected)
            now = k;
    /* Arrows move between the containers, Space switches the selected one. */
    if (focused && !ImGui::GetIO().WantTextInput && n)
    {
        int next = now;
        const std::pair<ImGuiKey, int> moves[] = {
            {ImGuiKey_LeftArrow, -1}, {ImGuiKey_RightArrow, 1}, {ImGuiKey_UpArrow, -cols}, {ImGuiKey_DownArrow, cols}};
        for (const auto &[key, step] : moves)
            if (ImGui::IsKeyPressed(key))
                next = now < 0 ? 0 : now + step >= 0 && now + step < n ? now + step : step == cols && now / cols < (n - 1) / cols ? n - 1 : now;
        if (next != now)
        {
            u.selected = text_of(member((*all)[shown[next]], "folder"));
            now = next;
        }
        if (now >= 0 && ImGui::IsKeyPressed(ImGuiKey_Space, false))
            toggle_mod(u, s_, (*all)[shown[now]]);
    }
    /* A mod selected from elsewhere (a conflict row, an install) is brought into view. */
    if (u.selected != u.shownSelected && now >= 0)
    {
        if (!clicked && !open)
            reveal(now / cols);
        u.shownSelected = u.selected;
    }
    ImGui::EndChild();
    if (running)
    {
        const ImVec2 after = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos({plateAt.x, std::max(plateAt.y, view0.y)});
        ImGui::BeginChild("##redeploy-running", {plateW, std::min(plateH, size.y)}, 0,
                          ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar);
        plate::caution(ImGui::GetWindowPos(), plateW, col("gold"), txt("runningTitle"), txt("runningBody"), true);
        ImGui::EndChild();
        ImGui::SetCursorScreenPos(after);
    }
}
void deck(Ui &u, State &s_, ImVec2 size)
{
    ImGui::BeginChild("##redeploy-deck", size, 0,
                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    RSR_TUT_TARGET_WINDOW("redeploy.list");
    const ImVec2 o = ImGui::GetWindowPos();
    const float top = px("beamHeight");
    floor_fill({o.x, o.y + top}, {o.x + size.x, o.y + size.y});
    drop_shadow(o.x, o.x + size.x, o.y + top);
    beam(u, size.x);
    ImGui::SetCursorScreenPos({o.x, o.y + top});
    lanes(u, s_, {size.x, std::max(1.f, size.y - top)});
    ImGui::EndChild();
}

// ---------------------------------------------------------------- ticket
/* Bone head, painted band with the container number (or a mark) and the name, gold tick rule. Returns its height. */
float ticket(ImVec2 a, float w, const std::string &left, const std::string &right, const Crate &c, const std::string &mark = {})
{
    const float s = sc(), head = 40 * s;
    const auto stencil = type(Face::Stencil, 64), name = type(Face::Semi, 21), saira = type(Face::Saira, 19);
    const auto number = mark.empty() ? slot_number(c.number) : mark;
    const bool numbered = c.number > 0 || !mark.empty();
    const float numberW = numbered ? width(stencil, number) + 14 * s : 0, nameW = std::max(1.f, w - 36 * s - numberW);
    const auto lines = wrap(name, c.title, nameW, true);
    const float band = std::max(92 * s, 26 * s * float(lines.size()) + 24 * s);
    const ImVec2 m{a.x, a.y + head}, b{a.x + w, m.y + band};
    shadow(a, b, 20 * s);
    plate::bone(plate_shape(a, {b.x, m.y}, 20 * s), a, {b.x, m.y});
    const float rightW = width(saira, right);
    text(saira, {b.x - 32 * s - rightW, a.y}, head, plate::kInk, right);
    text_within(saira, at(a, 16, 0), head, b.x - 40 * s - rightW, plate::kInk, left);
    fill(plate_shape(m, b, 0, 16 * s), col("gold"));
    const float low = b.y - 6 * s;
    for (const float t : {.74f, .76f})
        fill({a.x + w * t, low}, {a.x + w * (t + .01f), b.y}, paint(c.painted(), "bandTo"));
    gradient({m, {b.x, m.y}, {b.x, low}, {a.x + 10 * s, low}, {a.x, low - 10 * s}}, m, {b.x, low}, 100,
             {{0, raw(paint(c.painted(), "bandFrom"))}, {1, raw(paint(c.painted(), "bandTo"))}});
    const ImU32 ink = paint(c.painted(), "bandText");
    const float mid = low - m.y;
    if (numbered)
        text(stencil, {a.x + 18 * s, m.y + (mid - 64 * s) * .5f}, 64 * s, ink, number);
    const float textH = 26 * s * float(lines.size());
    flow(name, {a.x + 18 * s + numberW, m.y + (mid - textH) * .5f}, 26 * s, nameW, ink, c.title, 0, true);
    return head + band;
}
ImU32 field_color(const std::string &tone)
{
    return tone == "neutral" ? ui::tok().text : tone_part(tone, "text");
}
/* A label with its value, the value wrapped where it is too long (paths). Returns the height. */
float wide_field(ImVec2 p, float w, const std::string &label, const std::string &value, ImU32 c, bool mono)
{
    const float s = sc();
    const auto label16 = type(Face::Body, 16), t = type(mono ? Face::Mono : Face::Body, mono ? 16.f : 18.f);
    text(label16, p, 30 * s, col("small"), label);
    const float x = p.x + width(label16, label) + 16 * s;
    const float used = flow(t, {x, p.y + 4 * s}, 22 * s, std::max(40 * s, p.x + w - x), c, value, 0, true);
    return std::max(30 * s, used + 8 * s);
}
void mod_ticket(Ui &u, State &s_, const V &mod, ImVec2 p, float w)
{
    const float s = sc(), x0 = p.x;
    const Crate c = crate_of(u, mod);
    float y = p.y + ticket(p, w, txt("ticketMod"), label_of("loadStates", c.state), c) + 12 * s;
    if (!c.reason.empty())
        y += flow(type(Face::Body, 18), {x0, y}, 24 * s, w, col("reason"), c.reason, 0, true) + 6 * s;
    /* Fields in 2 columns; one that does not fit half the width takes a line of its own. */
    const auto label16 = type(Face::Body, 16), body = type(Face::Body, 18);
    const float gap = 20 * s, half = (w - gap) * .5f, line = 31 * s;
    bool second = false;
    if (const V *fields = pm("detailFields"); fields && fields->IsArray())
        for (const auto &f : fields->GetArray())
        {
            std::string tone = "neutral";
            bool mono = false;
            const auto value = field_value(u, mod, text_of(member(f, "value")), tone, mono);
            const auto label = text_of(member(f, "label"));
            const float need = width(label16, label) + 12 * s + width(type(mono ? Face::Mono : Face::Body, mono ? 16.f : 18.f), value);
            if (mono || need > half)
            {
                if (second)
                    y += line;
                second = false;
                y += wide_field({x0, y}, w, label, value, field_color(tone), mono);
                continue;
            }
            const float x = second ? x0 + half + gap : x0;
            text(label16, {x, y}, line, col("small"), label);
            text(body, {x + half - width(body, value), y}, line, field_color(tone), value);
            if (second)
                y += line;
            second = !second;
        }
    if (second)
        y += line;
    y += 10 * s;
    if (const auto action = action_of(c.state); !action.empty())
    {
        const auto label = label_of("historyActions", action);
        if (button("##toggle", label, {x0, y}, quiet(), !locked(u)))
            toggle_mod(u, s_, mod);
        RSR_TUT_TARGET("redeploy.toggle");
        const float x = x0 + button_width(label, false) + 12 * s;
        fit(label16, {x, y}, 36 * s, x0 + w, col("small"), txt("filesStay"));
        y += 36 * s;
    }
    if (u.needing.contains(text_of(member(mod, "folder"))))
    {
        y += 10 * s;
        const auto label = fmt(txt("contentTitle"), {{"source", tf2_label(u)}});
        const float x = x0 + button_width(label, false) + 12 * s;
        fit(label16, {x, y}, 36 * s, x0 + w, col("small"), txt("contentHint"));
        if (button("##content", label, {x0, y}, quiet(), !busy(u)))
            offer_from_mod(u, s_, mod);
        y += 36 * s;
    }
    advance(p, w, y - p.y + 16 * s);
}
void plan_ticket(Ui &u, State &s_, ImVec2 p, float w)
{
    auto &in = u.install;
    const float s = sc();
    const auto crates = plan_crates(u);
    Crate c;
    if (!crates.empty())
        c = crates[0];
    else
    {
        c.title = path_text(fs::u8path(in.source).filename(), false);
        c.state = text_of(pm("installDisabledState"));
    }
    const std::string right = !crates.empty() ? c.pill.label : std::string();
    float y = p.y + ticket(p, w, txt("ticketPlan"), right, c) + 12 * s;
    if (!in.error.empty())
        y += flow(type(Face::Body, 18), {p.x, y}, 24 * s, w, col("reason"), in.error, 0, true) + 6 * s;
    y += wide_field({p.x, y}, w, txt("planSource"), in.source, ui::tok().text, true);
    for (const auto &x : crates)
        y += wide_field({p.x, y}, w, txt("planTarget"), mod_path(u, x.sub), ui::tok().text, true);
    if (const V *files = in.hasPlan ? member(in.plan, "files") : nullptr)
        y += wide_field({p.x, y}, w, txt("planSize"), size_text(num(member(*files, "bytes"))), ui::tok().text, false);
    y += 6 * s;
    bool changed = check("##plan-replace", txt("planReplace"), in.replace, {p.x, y}, 32 * s, !u.installing);
    y += 36 * s;
    changed |= check("##plan-enable", txt("planEnable"), in.enable, {p.x, y}, 32 * s, !u.installing);
    y += 36 * s;
    if (changed)
        start_plan(u, s_);
    advance(p, w, y - p.y + 16 * s);
}
void ticket_pane(Ui &u, State &s_, ImVec2 size)
{
    ImGui::BeginChild("##redeploy-ticket", size, 0, ImGuiWindowFlags_NoBackground);
    RSR_TUT_TARGET_WINDOW("redeploy.about");
    const float s = sc();
    const ImVec2 p{ImGui::GetWindowPos().x + 20 * s, ImGui::GetCursorScreenPos().y + 16 * s};
    const float w = std::max(120 * s, size.x - 40 * s);
    if (offering(u))
        offer_ticket(u, s_, p, w);
    else if (u.install.open)
        plan_ticket(u, s_, p, w);
    else if (const V *mod = find_mod(u, u.selected))
        mod_ticket(u, s_, *mod, p, w);
    ImGui::EndChild();
}

// ---------------------------------------------------------------- waybill tables
struct Col
{
    std::string key, label;
    float weight = 1;
    bool right = false, fitted = false; // fitted: as wide as its widest value
    float room = 0;                     // that width
};
std::vector<Col> columns(const char *list)
{
    std::vector<Col> out;
    if (const V *a = pm(list); a && a->IsArray())
        for (const auto &x : a->GetArray())
            out.push_back({text_of(member(x, "key")), text_of(member(x, "label")), float(num(member(x, "weight"), 1)),
                           text_of(member(x, "align")) == "right", member(x, "fit") && member(x, "fit")->IsTrue()});
    return out;
}
ImU32 ink_of(const std::string &tone)
{
    return tone_part(tone, "ink");
}
bool table_begin(const char *id, const std::vector<Col> &cols)
{
    if (cols.empty())
        return false;
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, {px("cellPadX"), 0});
    ImGui::PushStyleColor(ImGuiCol_TableBorderLight, col("paperLine"));
    ImGui::PushStyleColor(ImGuiCol_TableBorderStrong, col("paperLine"));
    const bool open = ImGui::BeginTable(id, int(cols.size()),
                                        ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_Resizable |
                                            ImGuiTableFlags_PadOuterX | ImGuiTableFlags_SizingStretchProp |
                                            ImGuiTableFlags_NoSavedSettings | ImGuiTableFlags_NoBordersInBodyUntilResize);
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar();
    if (!open)
        return false;
    ImGui::TableSetupScrollFreeze(0, 1);
    const float h = px("headRowHeight");
    const auto t = type(Face::Semi, 16);
    for (const auto &c : cols)
        if (c.fitted)
            ImGui::TableSetupColumn(c.label.c_str(), ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize,
                                    std::ceil(std::max(c.room, width(t, c.label))) + 1);
        else
            ImGui::TableSetupColumn(c.label.c_str(), ImGuiTableColumnFlags_WidthStretch, c.weight);
    ImGui::TableNextRow(ImGuiTableRowFlags_Headers, h);
    ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, col("paperTop"));
    for (size_t i = 0; i < cols.size(); ++i)
    {
        ImGui::TableSetColumnIndex(int(i));
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float room = ImGui::GetContentRegionAvail().x;
        const float x = cols[i].right ? std::max(p.x, p.x + room - width(t, cols[i].label)) : p.x;
        fit(t, {x, p.y}, h, p.x + room + 1, col("paperHead"), cols[i].label);
        ImGui::Dummy({1, h});
    }
    return true;
}
void table_row(float h, ImU32 fillColor = 0)
{
    ImGui::TableNextRow(0, h);
    if (fillColor)
        ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, fillColor);
    else if (ImGui::TableGetHoveredRow() == ImGui::TableGetRowIndex())
        ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, col("paperHover"));
}
Type cell_type(bool mono, bool strong)
{
    return type(mono ? Face::Mono : strong ? Face::Semi : Face::Body, mono ? 16.f : 17.f);
}
void cell(const Col &c, const std::string &s, ImU32 color, float h, bool mono = false, bool strong = false)
{
    const auto t = cell_type(mono, strong);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float room = ImGui::GetContentRegionAvail().x, line = 24 * sc();
    const int fits = std::max(1, int(h / line));
    if (width(t, s) <= room || fits == 1)
        fit(t, {c.right ? std::max(p.x, p.x + room - width(t, s)) : p.x, p.y}, h, p.x + room + 1, color, s);
    else
    {
        const int n = std::min(fits, int(wrap(t, s, room, true).size()));
        flow(t, {p.x, p.y + (h - line * float(n)) * .5f}, line, room, color, s, n, true);
        if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(p, {p.x + room, p.y + h}))
            ImGui::SetTooltip("%s", s.c_str());
    }
    ImGui::Dummy({1, h});
}
void empty_line(const std::string &s)
{
    const ImVec2 p = ImGui::GetCursorScreenPos();
    text(type(Face::Body, 18), {p.x + px("cellPadX"), p.y}, 44 * sc(), ink_of("dim"), s);
}
void files_table(Ui &u, const V &mod, const std::vector<const V *> &conflicts)
{
    build_rows(u, mod);
    if (u.rows.empty())
        return empty_line(txt("noFiles"));
    const V &files = *member(mod, "files");
    struct Shown
    {
        std::string text, tone = "neutral";
        bool mono = false, strong = false;
    };
    auto shown = [&](const std::string &k, const V &f) {
        Shown v;
        if (k == "path")
            v.text = shown_path(text_of(member(f, "path"))), v.mono = true;
        else if (k == "scope")
            v.text = scope_label(text_of(member(f, "scope")));
        else if (k == "size")
            v.text = size_text(num(member(f, "bytes")));
        else if (k == "owner")
            std::tie(v.text, v.tone) = owner(mod, f, conflicts);
        else if (k == "hash")
        {
            const auto state = text_of(member(f, "state"));
            v.text = label_of("hashStates", state);
            v.tone = entry("hashStates", state) ? tone_of("hashStates", state) : std::string("dim");
            v.strong = v.tone == "warn" || v.tone == "err";
        }
        else
            v.text = field_value(u, f, k, v.tone, v.mono);
        return v;
    };
    auto cols = columns("fileColumns");
    if (u.fits.size() != cols.size() || u.fitScale != sc())
    {
        u.fits.assign(cols.size(), 0.f);
        u.fitScale = sc();
        for (size_t c = 0; c < cols.size(); ++c)
            if (cols[c].fitted)
                for (const auto &f : files.GetArray())
                {
                    const auto v = shown(cols[c].key, f);
                    u.fits[c] = std::max(u.fits[c], width(cell_type(v.mono, v.strong), v.text));
                }
    }
    for (size_t c = 0; c < cols.size(); ++c)
        cols[c].room = u.fits[c];
    if (!table_begin("##redeploy-files", cols))
        return;
    const float rh = px("rowHeight"), gh = px("groupRowHeight");
    for (const Row &row : u.rows)
    {
        const float h = row.group >= 0 ? gh : rh;
        if (row.group >= 0)
            table_row(h, col("paperGroup"));
        else
        {
            const V *hs = entry("hashStates", text_of(member(files[row.file], "state")));
            const V *hi = hs ? member(*hs, "highlight") : nullptr;
            table_row(h, hi && hi->IsBool() && hi->GetBool() ? col("paperMark") : 0);
        }
        ImGui::TableSetColumnIndex(0);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        if (!ImGui::IsRectVisible(p, {p.x + 1, p.y + h}))
            continue;
        if (row.group >= 0)
        {
            text(type(Face::Semi, 16), p, h, col("paperGroupText"), u.groups[row.group]);
            ImGui::Dummy({1, h});
            continue;
        }
        const V &f = files[row.file];
        for (size_t c = 0; c < cols.size(); ++c)
        {
            ImGui::TableSetColumnIndex(int(c));
            const ImVec2 q = ImGui::GetCursorScreenPos();
            const float room = ImGui::GetContentRegionAvail().x;
            const auto v = shown(cols[c].key, f);
            cell(cols[c], v.text, ink_of(v.tone), h, v.mono, v.strong);
            if (cols[c].key != "path")
                continue;
            if (const V *by = member(f, "declared_by"); by && by->IsString() && ImGui::IsWindowHovered() &&
                                                        width(cell_type(v.mono, v.strong), v.text) <= room &&
                                                        ImGui::IsMouseHoveringRect(q, {q.x + room, q.y + h}))
                ImGui::SetTooltip("%s", text_of(by).c_str());
        }
    }
    ImGui::EndTable();
}
/* A row is as tall as its mods, which stand 1 per line. */
void conflicts_table(Ui &u, const char *id, const std::vector<const V *> &list)
{
    if (list.empty())
        return empty_line(txt("noConflicts"));
    const auto cols = columns("conflictColumns");
    if (!table_begin(id, cols))
        return;
    const float line = 24 * sc(), least = px("allRowHeight");
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, 0); // the row fill shows the hover
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, 0);
    for (int r = 0; r < int(list.size()); ++r)
    {
        const V &c = *list[r];
        const V *names = member(c, "mods");
        const float rh = std::max(least, line * float(count(names)) + 10 * sc());
        table_row(rh);
        ImGui::TableSetColumnIndex(0);
        if (const ImVec2 q = ImGui::GetCursorScreenPos(); !ImGui::IsRectVisible(q, {q.x + 1, q.y + rh}))
        {
            ImGui::Dummy({1, rh});
            continue;
        }
        for (size_t i = 0; i < cols.size(); ++i)
        {
            ImGui::TableSetColumnIndex(int(i));
            if (i == 0)
            {
                /* The whole row selects the winning mod (or the first one when no mod wins). */
                ImGui::PushID(r);
                const auto p = ImGui::GetCursorPos();
                if (ImGui::Selectable("##pick", false,
                                      ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap |
                                          ImGuiSelectableFlags_NoAutoClosePopups,
                                      {0, rh}))
                {
                    if (const V *w = member(c, "winner"); w && w->IsString())
                        u.selected = text_of(w);
                    else if (const V *ms = member(c, "mods"); count(ms))
                        u.selected = text_of(&(*ms)[0]);
                }
                RSR_TUT_TARGET_N("redeploy.conflict.", text_of(member(c, "kind")));
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                    ImGui::SetTooltip("%s", text_of(member(c, "message")).c_str());
                ImGui::PopID();
                ImGui::SetCursorPos(p);
            }
            const auto &k = cols[i].key;
            const V *w = member(c, "winner");
            if (k == "kind")
                cell(cols[i], label_of("conflictKinds", text_of(member(c, "kind"))), ink_of(severity_tone(c)), rh, false, true);
            else if (k == "key")
                cell(cols[i], shown_path(text_of(member(c, "key"))), ink_of("neutral"), rh, true);
            else if (k == "winner")
                cell(cols[i], w && w->IsString() ? text_of(w) : txt("ownerUnverified"),
                     ink_of(w && w->IsString() ? "neutral" : "dim"), rh);
            else if (k == "keyWinner")
            {
                const ImVec2 q = ImGui::GetCursorScreenPos();
                const float end = q.x + ImGui::GetContentRegionAvail().x + 1, y = q.y + rh * .5f - line;
                const bool wins = w && w->IsString();
                fit(cell_type(true, false), {q.x, y}, line, end, ink_of("neutral"), shown_path(text_of(member(c, "key"))));
                fit(cell_type(false, false), {q.x, y + line}, line, end, ink_of(wins ? "neutral" : "dim"),
                    wins ? fmt(txt("conflictWinner"), {{"mod", text_of(w)}}) : txt("conflictNoWinner"));
                ImGui::Dummy({1, rh});
            }
            else if (k == "mods")
            {
                const ImVec2 q = ImGui::GetCursorScreenPos();
                const float end = q.x + ImGui::GetContentRegionAvail().x + 1;
                float y = q.y + (rh - line * float(count(names))) * .5f;
                if (names && names->IsArray())
                    for (const auto &one : names->GetArray())
                    {
                        fit(cell_type(false, false), {q.x, y}, line, end, ink_of("neutral"), text_of(&one));
                        y += line;
                    }
                ImGui::Dummy({1, rh});
            }
            else
                cell(cols[i], text_of(member(c, k.c_str())), ink_of("neutral"), rh);
        }
    }
    ImGui::PopStyleColor(2);
    ImGui::EndTable();
}
/* An issue without a path of its own names the file its kind is about (data file issueKinds.<kind>.path). */
void issues_table(const Ui &u, const std::vector<Issue> &list)
{
    if (list.empty())
        return empty_line(txt("noIssues"));
    const auto cols = columns("issueColumns");
    if (!table_begin("##redeploy-issues", cols))
        return;
    const float rh = px("noteRowHeight");
    ImGuiListClipper clip;
    clip.Begin(int(list.size()), rh);
    while (clip.Step())
        for (int r = clip.DisplayStart; r < clip.DisplayEnd; ++r)
        {
            table_row(rh);
            for (size_t i = 0; i < cols.size(); ++i)
            {
                ImGui::TableSetColumnIndex(int(i));
                const auto &k = cols[i].key;
                if (k == "kind")
                    cell(cols[i], label_of("issueKinds", list[r].kind), ink_of(tone_of("issueKinds", list[r].kind)), rh, false, true);
                else if (k == "path")
                {
                    const V *about = list[r].path.empty() ? entry("issueKinds", list[r].kind) : nullptr;
                    const auto path = about ? fmt(text_of(member(*about, "path")),
                                                  {{"folder", mod_path(u, u.selected)}, {"sep", text_of(pm("pathSeparator"))}})
                                            : shown_path(list[r].path);
                    cell(cols[i], path, ink_of("neutral"), rh, true);
                }
                else
                    cell(cols[i], list[r].message, ink_of("neutral"), rh);
            }
        }
    ImGui::EndTable();
}
/* Row of counted cards from a list of the data file. */
void tiles(const char *listName, const std::function<double(const std::string &)> &value)
{
    const V *cards = pm(listName);
    if (!cards || !cards->IsArray() || cards->Empty())
        return;
    const float s = sc();
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const float W = ImGui::GetContentRegionAvail().x - 16 * s, gap = 12 * s;
    const int each = std::clamp(int((W + gap) / (150 * s + gap)), 1, int(cards->Size()));
    const float w = (W - gap * float(each - 1)) / float(each), h = 98 * s;
    const int lanesOf = (int(cards->Size()) + each - 1) / each;
    for (int i = 0; i < int(cards->Size()); ++i)
    {
        const V &card = (*cards)[i];
        const double n = value(text_of(member(card, "key")));
        const ImVec2 a{o.x + 8 * s + float(i % each) * (w + gap), o.y + 16 * s + float(i / each) * (h + gap)};
        fill(a, {a.x + w, a.y + h}, IM_COL32(255, 255, 255, 130));
        fill(a, {a.x + w, a.y + 6 * s}, resolve(text_of(member(card, "color"))));
        text(type(Face::Saira, 30), at(a, 12, 12), 36 * s, plate::kInk, number(n, 0));
        flow(type(Face::Body, 16), at(a, 12, 50), 21 * s, w - 20 * s, plate::kInk, text_of(member(card, n == 1 ? "one" : "label")), 2);
    }
    advance(o, 1, 28 * s + float(lanesOf) * (h + gap) - gap);
}
/* Counts and the files the plan touches: what stops it first, then overwritten, removed and left out. */
void plan_sheet(Ui &u)
{
    const auto &in = u.install;
    if (!in.hasPlan)
        return empty_line(in.job.valid() || in.again ? txt("planChecking") : in.error);
    const V *files = member(in.plan, "files");
    const V *over = files ? member(*files, "overwrite") : nullptr, *gone = files ? member(*files, "remove") : nullptr;
    const V *left = member(in.plan, "metadata_skipped");
    tiles("planCards", [&](const std::string &key) {
        const V *v = files ? member(*files, key.c_str()) : nullptr;
        return v && v->IsArray() ? double(v->Size()) : num(v);
    });
    struct Line
    {
        std::string label, tone, path, note;
    };
    std::vector<Line> list;
    auto collision = [&](bool blocking) {
        if (const V *c = member(in.plan, "collisions"); c && c->IsArray())
            for (const auto &x : c->GetArray())
            {
                const V *stop = member(x, "blocking");
                if ((stop && stop->IsBool() && stop->GetBool()) != blocking)
                    continue;
                const auto kind = text_of(member(x, "kind")), path = text_of(member(x, "path"));
                if (blocking || !contains(over, path)) // an overwritten file already has its own line
                    list.push_back({label_of("collisionKinds", kind), blocking ? "err" : kind == "sound_files" ? "warn" : "dim", shown_path(path), text_of(member(x, "message"))});
            }
    };
    auto paths = [&](const V *a, const char *label, const char *tone) {
        if (a && a->IsArray())
            for (const auto &x : a->GetArray())
                list.push_back({txt(label), tone, shown_path(text_of(&x)), {}});
    };
    collision(true);
    paths(over, "planOverwrite", "warn");
    paths(gone, "planRemove", "err");
    collision(false);
    paths(left, "planLeftOut", "dim");
    const auto cols = columns("planColumns");
    if (list.empty() || !table_begin("##redeploy-plan", cols))
        return;
    const float rh = px("noteRowHeight");
    ImGuiListClipper clip;
    clip.Begin(int(list.size()), rh);
    while (clip.Step())
        for (int r = clip.DisplayStart; r < clip.DisplayEnd; ++r)
        {
            table_row(rh);
            for (size_t i = 0; i < cols.size(); ++i)
            {
                ImGui::TableSetColumnIndex(int(i));
                if (cols[i].key == "change")
                    cell(cols[i], list[r].label, ink_of(list[r].tone), rh, false, true);
                else if (cols[i].key == "path")
                    cell(cols[i], list[r].path, ink_of("neutral"), rh, true);
                else
                    cell(cols[i], list[r].note, ink_of("neutral"), rh);
            }
        }
    ImGui::EndTable();
}

// ---------------------------------------------------------------- waybill
void notices(Ui &u)
{
    if (u.profError.empty() && u.notice.empty())
        return;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {ui::met().space_s, ui::met().space_s});
    ImGui::SetCursorPos({ImGui::GetCursorPosX() + 12 * sc(), ImGui::GetCursorPosY() + 10 * sc()});
    ImGui::BeginGroup();
    if (!u.profError.empty())
        ui::hint_box(fmt(txt("profileMissing"), {{"error", u.profError}}).c_str(), ui::Tone::Err, ui::Icon::Error);
    if (!u.notice.empty())
    {
        ui::hint_box(u.notice.c_str(), ui::Tone::Warn, ui::Icon::Warning);
        if (ui::link_button((txt("dismiss") + "##redeploy-notice").c_str()))
            u.notice.clear();
    }
    ImGui::EndGroup();
    ImGui::PopStyleVar();
}
bool sheet_tab(const char *id, float &x, float y, const std::string &label, int n, bool on)
{
    const float s = sc(), h = 41 * s;
    const auto t = type(on ? Face::Semi : Face::Body, 18), plain = type(Face::Body, 18);
    const auto number = n >= 0 ? std::to_string(n) : std::string();
    const float w = 28 * s + width(t, label) + (n >= 0 ? 7 * s + width(plain, number) : 0);
    const bool hit = area(id, {x, y}, {x + w, y + h});
    if (on)
        fill({x, y + 5 * s}, {x + w, y + h}, plate::kInk);
    else if (ImGui::IsItemHovered())
        fill({x, y + 5 * s}, {x + w, y + h}, col("paperHover"));
    text(t, {x + 14 * s, y + 5 * s}, h - 5 * s, on ? plate::kWhite : col("paperHead"), label);
    if (n >= 0)
        text(plain, {x + 21 * s + width(t, label), y + 5 * s}, h - 5 * s, on ? col("paperCountOn") : col("paperHead"), number);
    x += w + 4 * s;
    return hit;
}
void waybill(Ui &u, ImVec2 size)
{
    ImGui::BeginChild("##redeploy-waybill", size, 0,
                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    notices(u);
    const float s = sc(), strip = 32 * s;
    const ImVec2 win = ImGui::GetWindowPos();
    const ImVec2 a{win.x, ImGui::GetCursorScreenPos().y + 12 * s}, b{win.x + size.x, win.y + size.y};
    if (b.y - a.y < 80 * s)
    {
        ImGui::EndChild();
        return;
    }
    gradient(box(a, b), a, b, 175, {{0, raw(col("paperTop"))}, {1, raw(col("paperBottom"))}});
    for (float y = a.y + 16 * s; y < b.y + 6 * s; y += 32 * s)
        dl()->AddCircleFilled({a.x + 16 * s, y}, 6 * s, col("lower"));
    for (float y = a.y; y < b.y; y += 7 * s)
        fill({a.x + strip, y}, {a.x + strip + hair(), y + 4 * s}, col("paperDash"));

    const float bar = a.y + 44 * s;
    float x = a.x + strip + 16 * s;
    const V *mod = u.install.open || offering(u) ? nullptr : find_mod(u, u.selected);
    const auto conflicts = mod ? involved(u, u.selected) : std::vector<const V *>();
    const auto problems = mod ? issues(*mod) : std::vector<Issue>();
    std::vector<const V *> every;
    if (const V *c = u.hasScan ? member(u.scan, "conflicts") : nullptr; c && c->IsArray())
        for (const auto &one : c->GetArray())
            every.push_back(&one);
    std::string key;
    const bool offer = offering(u);
    if (offer)
    {
        auto &tab = u.offer.tab;
        if (sheet_tab("##tab-offer", x, a.y, offer_text(u, "tab"), -1, tab == 0 || !u.install.open))
            tab = 0;
        if (u.install.open && sheet_tab("##tab-plan", x, a.y, txt("planTab"), -1, tab == 1))
            tab = 1;
    }
    else if (u.install.open)
        sheet_tab("##tab-plan", x, a.y, txt("planTab"), -1, true);
    else if (const V *tabs = pm("detailTabs"); tabs && tabs->IsArray())
        for (int i = 0; i < int(tabs->Size()); ++i)
        {
            const auto k = text_of(member((*tabs)[i], "key"));
            const int n = k == "files"       ? int(mod ? count(member(*mod, "files")) : 0)
                          : k == "conflicts" ? int(conflicts.size())
                          : k == "issues"    ? int(problems.size())
                          : k == "all"       ? int(every.size())
                                             : -1;
            if (sheet_tab(("##tab" + std::to_string(i)).c_str(), x, a.y, text_of(member((*tabs)[i], "label")), n, u.tab == i))
                u.tab = i;
            RSR_TUT_CONTROL_N("redeploy.tab.", k);
            if (u.tab == i)
                key = k;
        }
    fill({a.x + strip + hair(), bar - 3 * s}, {b.x, bar}, plate::kInk);
    const auto fine = type(Face::Body, 16);
    const bool offerList = offer && (u.offer.tab == 0 || !u.install.open);
    const auto hint = offerList ? offer_text(u, "tabHint") : u.install.open ? txt("planTabHint") : key == "files" ? txt("ownerHint") : key == "all" ? txt("conflictsHint") : std::string();
    if (const float hx = b.x - 16 * s - width(fine, hint); hx > x + 8 * s)
        text(fine, {hx, a.y}, 41 * s, col("paperHead"), hint);

    ImGui::SetCursorScreenPos({a.x + strip + 8 * s, bar});
    ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, 0);
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, col("paperGrab"));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered, col("paperGrabHover"));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive, col("paperGrabHover"));
    ImGui::PushStyleColor(ImGuiCol_Separator, col("paperLine"));
    ImGui::BeginChild("##redeploy-sheet", {std::max(1.f, b.x - a.x - strip - 8 * s), std::max(1.f, b.y - bar)}, 0,
                      ImGuiWindowFlags_NoBackground);
    if (key == "all")
        RSR_TUT_TARGET_WINDOW("redeploy.conflicts");
    else
        RSR_TUT_TARGET_WINDOW("redeploy.detail");
    if (offerList)
        offer_sheet(u);
    else if (u.install.open)
        plan_sheet(u);
    else if (key == "files" && mod)
        files_table(u, *mod, conflicts);
    else if (key == "conflicts")
        conflicts_table(u, "##redeploy-mod-conflicts", conflicts);
    else if (key == "issues")
        issues_table(u, problems);
    else if (key == "all")
        conflicts_table(u, "##redeploy-all-conflicts", every);
    ImGui::EndChild();
    ImGui::PopStyleColor(5);
    ImGui::EndChild();
}

// ---------------------------------------------------------------- load cost and history
struct Pen // draws down a column
{
    ImVec2 p;
    float w;
    void line(const Type &t, float h, ImU32 c, const std::string &s)
    {
        p.y += flow(t, p, h, w, c, s);
    }
    void rule(float before, float after)
    {
        p.y += before * sc();
        fill(p, {p.x + w, p.y + hair()}, col("rule"));
        p.y += hair() + after * sc();
    }
};
void load_cost(Ui &u, Pen pen)
{
    const float s = sc();
    const ImVec2 start = pen.p;
    const auto saira = type(Face::Saira, 30), fine = type(Face::Body, 16), body = type(Face::Body, 18), mono = type(Face::Mono, 16);
    const ImU32 ink = ui::tok().text, dim = col("small");
    const V *tot = u.hasScan ? member(u.scan, "totals") : nullptr;
    if (const V *res = tot ? member(*tot, "always_resident_bytes") : nullptr; res && res->IsObject() && res->MemberCount())
    {
        float valueW = 0;
        for (const auto &x : res->GetObj())
            valueW = std::max(valueW, width(saira, total_text(num(&x.value))));
        bool first = true;
        for (const auto &x : res->GetObj())
        {
            text(saira, pen.p, 40 * s, ink, total_text(num(&x.value)));
            const auto caption = fmt(txt(first ? "residentAll" : "residentPlatform"), {{"platform", x.name.GetString()}});
            const float left = valueW + 12 * s, room = std::max(60 * s, pen.w - left);
            const float h = 20 * s * float(wrap(fine, caption, room).size());
            flow(fine, {pen.p.x + left, pen.p.y + std::max(0.f, (40 * s - h) * .5f)}, 20 * s, room, dim, caption);
            pen.p.y += std::max(40 * s, h) + 8 * s;
            first = false;
        }
        pen.rule(4, 12);
    }
    /* A plan shows the cost of the installed mod it updates; what the new files cost is known after the install. */
    std::string folder = u.selected;
    if (u.install.open)
    {
        const V *planned = u.install.hasPlan ? member(u.install.plan, "mods") : nullptr;
        folder = count(planned) ? text_of(member((*planned)[0], "folder")) : std::string();
    }
    const V *mod = folder.empty() ? nullptr : find_mod(u, folder);
    const V *paks = mod ? member(*mod, "paks") : nullptr;
    if (mod && (!paks || !paks->IsObject() || paks->MemberCount() == 0))
        pen.line(body, 26 * s, dim, txt("noPaks"));
    if (paks && paks->IsObject())
        for (const auto &pl : paks->GetObj())
        {
            const V *res = member(pl.value, "residency");
            if (!res)
                continue;
            pen.line(body, 26 * s, ink, fmt(txt(u.install.open ? "installedModPlatform" : "thisModPlatform"), {{"platform", pl.name.GetString()}}));
            pen.p.y += 6 * s;
            struct Seg
            {
                std::string label;
                double bytes;
                ImU32 color;
            };
            std::vector<Seg> segs;
            if (const V *spec = pm("residency"); spec && spec->IsArray())
                for (const auto &sp : spec->GetArray())
                {
                    const auto key = text_of(member(sp, "key"));
                    const ImU32 c = resolve(text_of(member(sp, "color")));
                    const V *v = member(*res, key.c_str()), *per = member(sp, "perLevel");
                    if (per && per->IsBool() && per->GetBool() && v && v->IsObject())
                    {
                        const V *levels = member(pl.value, "levels");
                        for (const auto &lv : v->GetObj())
                            segs.push_back({fmt(text_of(member(sp, "label")),
                                                {{"level", lv.name.GetString()},
                                                 {"contexts", contexts_of(levels ? member(*levels, lv.name.GetString()) : nullptr)}}),
                                            num(&lv.value), c});
                    }
                    else
                        segs.push_back({text_of(member(sp, "label")), num(v), c});
                }
            /* The segments, then the unfilled remainder (data file meterRemainder), over a ruler of tenths. */
            const double rest = num(member(*res, text_of(pm("meterRemainder", "key")).c_str()));
            double sum = rest;
            for (const auto &sg : segs)
                sum += sg.bytes;
            const ImVec2 m = pen.p;
            const float mh = 26 * s;
            fill(m, {m.x + pen.w, m.y + mh}, col("meterFill"));
            float x = m.x;
            for (const auto &sg : segs)
            {
                const float w = sum > 0 ? float(sg.bytes / sum) * pen.w : 0;
                fill({x, m.y}, {x + w, m.y + mh}, sg.color);
                x += w;
            }
            for (int i = 0; i <= 10; ++i)
            {
                const float tx = std::min(m.x + pen.w * float(i) / 10, m.x + pen.w - hair());
                fill({tx, m.y + mh + 2 * s}, {tx + hair(), m.y + mh + (i % 5 ? 7 : 10) * s}, dim);
            }
            if (rest > 0 && ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect({x, m.y}, {m.x + pen.w, m.y + mh}))
                ImGui::SetTooltip("%s", fmt(txt("meterRemainderTip"),
                                            {{"label", text_of(pm("meterRemainder", "label"))}, {"size", size_text(rest)}})
                                            .c_str());
            pen.p.y += mh + 18 * s;
            for (const auto &sg : segs)
            {
                const auto value = size_text(sg.bytes);
                const float valueW = width(mono, value), room = std::max(60 * s, pen.w - 22 * s - valueW - 12 * s);
                const float used = std::max(24 * s, flow(fine, {pen.p.x + 22 * s, pen.p.y}, 24 * s, room, ink, sg.label));
                const float top = pen.p.y + used * .5f;
                fill({pen.p.x, top - 6 * s}, {pen.p.x + 12 * s, top + 6 * s}, sg.color);
                text(mono, {pen.p.x + pen.w - valueW, pen.p.y}, used, ink, value);
                pen.p.y += used + 2 * s;
            }
            double decompressed = 0;
            if (const V *r = member(pl.value, "rpaks"); r && r->IsArray())
                for (const auto &one : r->GetArray())
                    decompressed += num(member(one, "decompressed_bytes"));
            auto line = fmt(txt("diskLine"),
                            {{"disk", size_text(num(member(*res, "disk_bytes")))}, {"decompressed", size_text(decompressed)}});
            if (const size_t n = count(member(*res, "unknown_paks")))
                line += ". " + fmt(txt("unknownPaks"), {{"n", std::to_string(n)}});
            pen.p.y += 4 * s;
            pen.line(fine, 22 * s, dim, line);
            pen.p.y += 16 * s;
        }
    pen.line(fine, 22 * s, dim, txt("loadCostHint"));
    advance(start, 1, pen.p.y - start.y + 16 * s);
}
void heading(Pen &pen, const std::string &t);
/* With a title the backups folder stands beside it, else on a line of its own. */
void history(Ui &u, State &s_, Pen pen, const std::string &headline = {})
{
    const float s = sc();
    const ImVec2 start = pen.p;
    const auto body = type(Face::Body, 18), mono = type(Face::Mono, 16), fine = type(Face::Body, 16);
    const V *list = u.hasHist ? member(u.hist, "transactions") : nullptr;
    const ImVec2 head = pen.p;
    if (!headline.empty())
        heading(pen, headline);
    if (u.hasHist && u.hasScan)
    {
        /* Backups folder relative to the game folder. */
        const auto backups = fs::u8path(text_of(member(u.hist, "backups")));
        const auto rel = backups.lexically_relative(fs::u8path(text_of(member(u.scan, "game"))));
        const auto label = txt("backups"), folder = path_text(rel.empty() || *rel.begin() == ".." ? backups : rel, false);
        if (headline.empty())
        {
            text(fine, pen.p, 24 * s, col("small"), label);
            fit(mono, {pen.p.x + width(fine, label) + 10 * s, pen.p.y}, 24 * s, pen.p.x + pen.w, col("small"), folder);
            pen.p.y += 24 * s;
            pen.rule(4, 0);
        }
        else
        {
            const float end = head.x + pen.w, left = head.x + 36 * s + width(type(Face::Saira, 19), headline);
            fit(mono, {std::max(left, end - width(mono, folder)), head.y}, 28 * s, end + 1, col("small"), folder);
        }
    }
    if (!u.histError.empty())
        pen.line(body, 24 * s, col("reason"), u.histError);
    else if (!count(list))
        pen.line(body, 40 * s, col("small"), txt("noHistory"));
    else
        for (int i = 0; i < int(list->Size()); ++i)
        {
            const V &tx = (*list)[i];
            const V *rb = member(tx, "rolled_back_by"), *can = member(tx, "can_rollback");
            const bool rolledBack = rb && rb->IsString(), canRoll = can && can->IsBool() && can->GetBool();
            const auto state = rolledBack ? std::string("rolledBack") : text_of(member(tx, "state"));
            const auto title = fmt(txt("historyTitle"), {{"action", label_of("historyActions", text_of(member(tx, "action")))},
                                                         {"target", text_of(member(tx, "target"))}});
            const auto roll = txt("rollBack"), tag = canRoll ? std::string() : label_of("historyStates", state);
            const float rightW = canRoll ? button_width(roll, false) : tag.empty() ? 0 : width(fine, tag);
            const float room = std::max(60 * s, pen.w - rightW - (rightW > 0 ? 14 * s : 0));
            const int lines = std::clamp(int(wrap(body, title, room, true).size()), 1, 2);
            const float textH = 23 * s * float(lines) + 20 * s, h = std::max(textH + 20 * s, 56 * s);
            const ImVec2 p = pen.p;
            if (ImGui::IsRectVisible(p, {p.x + pen.w, p.y + h}))
            {
                ImGui::PushID(i);
                const float y = p.y + (h - textH) * .5f;
                const bool faded = !canRoll;
                flow(body, {p.x, y}, 23 * s, room, faded ? col("small") : ui::tok().text, title, 2, true);
                text_within(mono, {p.x, y + 23 * s * float(lines)}, 20 * s, p.x + room, col("small"), history_when(tx, rolledBack));
                if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(p, {p.x + room, p.y + h}))
                {
                    auto more = title + "\n" + history_when(tx, rolledBack);
                    if (auto err = text_of(member(tx, "error")); !err.empty())
                        more += "\n" + err;
                    ImGui::SetTooltip("%s", more.c_str());
                }
                if (canRoll)
                {
                    if (button("##rollback", roll, {p.x + pen.w - rightW, p.y + (h - 36 * s) * .5f}, quiet(), !locked(u)))
                        start_cmd(u, s_, {"redeploy", "rollback", "--transaction", text_of(member(tx, "id"))},
                                  fmt(txt("running"), {{"action", roll}, {"target", title}}));
                    RSR_TUT_TARGET("redeploy.rollback");
                }
                else if (!tag.empty())
                {
                    const auto tone = tone_of("historyStates", state);
                    text(fine, {p.x + pen.w - rightW, p.y}, h, tone == "neutral" ? col("small") : tone_part(tone, "text"), tag);
                }
                if (i + 1 < int(list->Size()))
                    fill({p.x, p.y + h - hair()}, {p.x + pen.w, p.y + h}, col("rule"));
                ImGui::PopID();
            }
            pen.p.y += h;
        }
    advance(start, 1, pen.p.y - start.y + 16 * s);
}
std::string label_of_tab(const char *list, const std::string &key)
{
    if (const V *a = pm(list); a && a->IsArray())
        for (const auto &x : a->GetArray())
            if (text_of(member(x, "key")) == key)
                return text_of(member(x, "label"));
    return key;
}
#include "redeploy_tf2_yard.inl"

/* Load cost or history (a key of sideTabs); the title is empty below the tabs. */
void side_column(Ui &u, State &s_, const std::string &key, const std::string &title, ImVec2 size)
{
    const float s = sc(), pad = 20 * s;
    ImGui::BeginChild(("##side-" + key).c_str(), size, 0, ImGuiWindowFlags_NoBackground);
    if (key == "history")
        RSR_TUT_TARGET_WINDOW("redeploy.history");
    else
        RSR_TUT_TARGET_WINDOW("redeploy.cost");
    const ImVec2 p = ImGui::GetCursorScreenPos();
    Pen pen{{p.x + pad, p.y + (title.empty() ? 14 : 18) * s}, std::max(80 * s, size.x - pad * 2)};
    if (key == "history")
        history(u, s_, pen, title);
    else if (key == "cost")
    {
        if (!title.empty())
            heading(pen, title);
        load_cost(u, pen);
    }
    ImGui::EndChild();
}
/* Width of the side pane with every tab as a column of its own (data file sideTabs.width). */
float side_columns_width()
{
    double sum = 0;
    if (const V *tabs = pm("sideTabs"); tabs && tabs->IsArray())
        for (const auto &x : tabs->GetArray())
            sum += num(member(x, "width"));
    return std::round(float(sum) * sc());
}
/* The parts stand side by side while each keeps the pane's least width, else they are tabs. */
void side_pane(Ui &u, State &s_, ImVec2 size)
{
    ImGui::BeginChild("##redeploy-side", size, 0,
                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const float s = sc(), h = 52 * s, pad = 20 * s;
    const ImVec2 o = ImGui::GetWindowPos();
    fill(o, {o.x + hair(), o.y + size.y}, col("rule"));
    if (const V *tabs = pm("sideTabs"); count(tabs) > 1 && size.x >= px("sideLeast") * float(count(tabs)) && side_columns_width() > 0)
    {
        float left = o.x;
        for (const auto &one : tabs->GetArray())
        {
            const float w = size.x * float(num(member(one, "width"))) * s / side_columns_width();
            if (left > o.x)
                fill({left, o.y}, {left + hair(), o.y + size.y}, col("rule"));
            ImGui::SetCursorScreenPos({left, o.y});
            side_column(u, s_, text_of(member(one, "key")), text_of(member(one, "label")), {std::max(1.f, w), size.y});
            left += w;
        }
        ImGui::EndChild();
        return;
    }
    const auto t = type(Face::Saira, 19);
    float x = o.x + pad;
    std::string key;
    if (const V *tabs = pm("sideTabs"); tabs && tabs->IsArray())
        for (int i = 0; i < int(tabs->Size()); ++i)
        {
            const auto k = text_of(member((*tabs)[i], "key")), label = text_of(member((*tabs)[i], "label"));
            const float w = width(t, label);
            if (area(("##side" + std::to_string(i)).c_str(), {x, o.y}, {x + w, o.y + h}))
                u.side = i;
            const bool hover = ImGui::IsItemHovered(), on = u.side == i;
            RSR_TUT_CONTROL_N("redeploy.side.", k);
            text(t, {x, o.y + 2 * s}, h - 2 * s, on || hover ? plate::kWhite : col("small"), label);
            if (on)
            {
                fill({x, o.y + h - 5 * s}, {x + w, o.y + h - 1 * s}, col("primaryFill"));
                key = k;
            }
            x += w + 28 * s;
        }
    fill({o.x + pad, o.y + h - hair()}, {o.x + size.x - pad, o.y + h}, col("rule"));
    ImGui::SetCursorScreenPos({o.x, o.y + h});
    side_column(u, s_, key, {}, {size.x, std::max(1.f, size.y - h)});
    ImGui::EndChild();
}

// ---------------------------------------------------------------- page
/* The bar. A block that runs along it stands for a build that was never measured. */
void bundled_bar(const BundledProgress &p, ImVec2 a, ImVec2 b, ImU32 track, ImU32 full)
{
    fill(a, b, track);
    const float w = b.x - a.x, block = w * .25f;
    const float x = p.part >= 0 ? a.x : a.x + (w - block) * (.5f - .5f * std::cos(float(ImGui::GetTime()) * 1.5f));
    fill({x, a.y}, {x + (p.part >= 0 ? w * p.part : block), b.y}, full);
}
void status_bar(Ui &u)
{
    const float s = sc(), h = px("statusHeight"), W = ImGui::GetContentRegionAvail().x;
    ImGui::BeginChild("##redeploy-status", {0, h}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
    RSR_TUT_TARGET_WINDOW("redeploy.status");
    const auto &t = ui::tok();
    const ImVec2 o = ImGui::GetWindowPos();
    const auto fine = type(Face::Body, 16);
    fill(o, {o.x + W, o.y + h}, t.raised);
    fill(o, {o.x + W, o.y + hair()}, t.line);
    if (!u.bundling.empty() && busy(u))
        bundled_bar(bundled_progress(u), o, {o.x + W, o.y + 3 * s}, t.line, t.accent);
    const bool working = u.scanJob.valid() || busy(u) || u.install.job.valid() || u.offer.task, failed = !u.scanError.empty();
    const bool game = u.running == Running::Yes;
    const auto progress = bundled_progress(u);
    const auto label = busy(u) ? u.cmdText + (u.bundling.empty() ? "" : ": " + bundled_time(progress) + (progress.line.empty() ? "" : ". " + progress.line))
                       : u.scanJob.valid() ? txt("scanning")
                       : u.install.job.valid() ? txt("planChecking")
                       : u.offer.task ? offer_text(u, "head")
                       : failed ? txt("failed")
                       : game   ? txt("runningTitle")
                                : txt("ready");
    dl()->AddCircleFilled({o.x + 23 * s, o.y + h * .5f}, 5 * s,
                          working ? t.accent : failed ? t.err : game ? col("gold") : col("okDot"));
    float right = o.x + W - 18 * s;
    if (u.capture)
    {
        const auto sample = txt("sampleData");
        right -= width(fine, sample);
        text(fine, {right, o.y}, h, t.dim, sample);
        right -= 18 * s;
    }
    float x = o.x + 38 * s;
    fit(fine, {x, o.y}, h, right, u.bundling.empty() ? t.dim : t.text, label);
    x += width(fine, label) + 12 * s;
    if (x + 40 * s < right)
    {
        fill({x, o.y + 8 * s}, {x + hair(), o.y + h - 8 * s}, t.line);
        fit(fine, {x + 12 * s, o.y}, h, right, t.dim, txt("footer"));
    }
    ImGui::EndChild();
}
/* The yard without containers: no mods, a folder that is not a game, a failed or a first scan. */
void empty_yard(Ui &u, State &s_)
{
    const float s = sc(), beamH = px("beamHeight"), pitch = px("containerHeight") + px("laneGap");
    const ImVec2 o = ImGui::GetWindowPos(), size = ImGui::GetWindowSize(), end{o.x + size.x, o.y + size.y};
    floor_fill({o.x, o.y + beamH}, end);
    beam_fill(o, {end.x, o.y + beamH});
    drop_shadow(o.x, end.x, o.y + beamH);
    for (float y = o.y + beamH + px("deckPadTop") + px("containerHeight"); y < end.y; y += pitch)
        lane_line(o.x, end.x, y);
    ImGui::SetCursorScreenPos({o.x, o.y + beamH});
    notices(u);

    const bool scanning = u.scanJob.valid(), none = u.hasScan;
    const std::string title = txt(scanning ? "scanning" : none ? "emptyTitle" : u.noFolder ? "notFoundTitle" : "failedTitle");
    std::string body;
    if (!scanning)
    {
        body = none ? fmt(txt("emptyNoMods"), {{"folder", collapse_vars(text_of(member(u.scan, "mods_folder")))}}) + " " + txt("emptyHint")
                    : u.scanError + (u.noFolder ? "\n" + txt("notFoundHint") : std::string());
    }
    const auto big = type(Face::Saira, 44), label16 = type(Face::Body, 19);
    const float w = std::min(px("emptyWidth"), size.x - 2 * px("deckPadX")), inner = w - 80 * s;
    std::vector<std::string> paragraphs;
    std::istringstream in(body);
    for (std::string one; std::getline(in, one);)
        paragraphs.push_back(one);
    float textH = 0;
    for (const auto &one : paragraphs)
        textH += 27 * s * float(wrap(label16, one, inner, true).size());
    const float titleH = 54 * s * float(wrap(big, title, inner).size());
    const float h = 34 * s + titleH + 8 * s + textH + (scanning ? 0 : 20 * s + 44 * s) + 34 * s;
    const bool game = u.running == Running::Yes;
    const float cautionH = game ? plate::caution({}, w, col("gold"), txt("runningTitle"), txt("runningBody"), false) + 20 * s : 0;
    const float x = std::round(o.x + (size.x - w) * .5f);
    const float y = std::round(std::max(o.y + beamH + 60 * s, o.y + beamH + (size.y - beamH - h - cautionH) * .5f));
    crane(x + w * .5f, o.y + beamH, y - 10 * s, px("containerWidth"));
    const ImVec2 a{x, y}, b{x + w, y + h};
    fill(a, b, col("emptyFill"));
    brackets(a, b, col("gold"), 56);
    float line = y + 34 * s;
    line += flow(big, {x + 40 * s, line}, 54 * s, inner, plate::kWhite, title) + 8 * s;
    for (const auto &one : paragraphs)
        line += flow(label16, {x + 40 * s, line}, 27 * s, inner, plate::kWhite, one, 0, true);
    if (!scanning)
    {
        line += 20 * s;
        float bx = x + 40 * s;
        const auto install = txt("install"), browse = txt("browse"), rescan = txt("rescan");
        if (none)
        {
            if (yard_button("##empty-install", install, {bx, line}, true, !u.installing, true))
                if (auto folder = pick(true); !folder.empty())
                    queue_install(u, s_, folder);
            bx += yard_button_width(install, true, true) + 12 * s;
            const auto own = txt("bundledOpen");
            if (yard_button("##empty-bundled", own, {bx, line}, true, true))
                u.bundled = true;
            bx += yard_button_width(own, true) + 12 * s;
        }
        if (yard_button("##empty-browse", browse, {bx, line}, !none, !busy(u)))
            browse_game(u, s_);
        bx += yard_button_width(browse, !none) + 12 * s;
        if (yard_button("##empty-rescan", rescan, {bx, line}, false, !busy(u)))
            start_scan(u, s_);
    }
    if (game)
        plate::caution({x, b.y + 20 * s}, w, col("gold"), txt("runningTitle"), txt("runningBody"), true);
    advance(o, 1, b.y + cautionH + 20 * s - o.y);
}
#include "redeploy_bundled_yard.inl"
void page(Ui &u, State &s_)
{
    if (px("containerWidth") < 1 || px("containerHeight") < 1)
        return notices(u); // the data file could not be read; the notice says why
    const ImVec2 size = ImGui::GetContentRegionAvail();
    const V *all = mods(u);
    if (all && u.bundled && !u.install.open && !offering(u) && !ui::drag_active())
        return bundled_page(u, s_, size);
    if (!all || (all->Empty() && !u.install.open && !offering(u) && !ui::drag_active()))
        return empty_yard(u, s_);
    const float edge = 4 * sc();
    const auto rows = ui::pane_sides(ImGui::GetCursorScreenPos(), size, {"redeploy.deck", px("deckHeight"), px("deckLeast")}, {},
                                     px("lowerLeast"), edge, true);
    const ImVec2 o = ImGui::GetCursorScreenPos();
    deck(u, s_, {size.x, rows.first});
    const float top = o.y + rows.first;
    fill({o.x, top}, {o.x + size.x, top + edge}, col("deckEdge"));
    fill({o.x, top + edge}, {o.x + size.x, o.y + size.y}, col("lower"));
    ImGui::SetCursorScreenPos({o.x, top + edge});
    const ImVec2 low{size.x, std::max(1.f, size.y - rows.first - edge)};
    /* Load cost and history get a column each when the sheet keeps its least width beside them. */
    const float both = side_columns_width();
    const bool spread = !offering(u) && both > 0 && low.x - px("ticketWidth") - both >= px("waybillLeast");
    const ui::PaneSpec sideSpec{spread ? "redeploy.side.columns" : "redeploy.side", spread ? both : px("sideWidth"), px("sideLeast")};
    const auto columns = ui::pane_sides(ImGui::GetCursorScreenPos(), low, {"redeploy.ticket", px("ticketWidth"), px("ticketLeast")},
                                        sideSpec, px("waybillLeast"), 0);
    ticket_pane(u, s_, {columns.first, low.y});
    ImGui::SetCursorScreenPos({o.x + columns.first, top + edge});
    /* The offer's steps stand between the list and the history when the list keeps its least width, else above the history. */
    const bool offer = offering(u);
    const float stepsW = offer && columns.rest - px("offerStepsWidth") >= px("waybillLeast") ? px("offerStepsWidth") : 0;
    waybill(u, {columns.rest - stepsW, low.y});
    if (stepsW > 0)
    {
        ImGui::SetCursorScreenPos({o.x + columns.first + columns.rest - stepsW, top + edge});
        offer_steps_pane(u, {stepsW, low.y});
    }
    ImGui::SetCursorScreenPos({o.x + columns.first + columns.rest, top + edge});
    const ImVec2 side{std::max(1.f, size.x - columns.first - columns.rest), low.y};
    if (offer)
        offer_side(u, s_, side, stepsW <= 0);
    else
        side_pane(u, s_, side);
}
} // namespace yard

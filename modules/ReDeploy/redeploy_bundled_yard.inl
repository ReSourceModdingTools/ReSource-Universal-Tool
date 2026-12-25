/* The deck of the mods that come with RUT: 1 lane group per category, 1 container per mod with its own button. */
bool flag(const V &row, const char *key)
{
    const V *v = member(row, key);
    return v && v->IsBool() && v->GetBool();
}
/* What the plate says under the name: what the mod does, or what keeps RUT from installing it. */
std::string bundled_body(const V &mod)
{
    const auto missing = join(member(mod, "missing"), ". ");
    return missing.empty() ? text_of(member(mod, "about")) : missing;
}
/* Container height that shows the whole text at this width. */
float bundled_height(const V &mod, float cw)
{
    const float s = sc(), inner = cw - 48 * s;
    const auto name = wrap(type(Face::Semi, 18), text_of(member(mod, "label")), inner, true);
    const auto body = wrap(type(Face::Body, 16), bundled_body(mod), inner);
    const float foot = !flag(mod, "installed") && count(member(mod, "also")) ? 24 * s : 0;
    return std::max(px("bundledHeight"), 106 * s + 23 * s * float(std::min<size_t>(2, name.size())) + 20 * s * float(body.size()) + foot);
}
void bundled_crate(Ui &u, State &s_, const V &mod, ImVec2 a, ImVec2 b)
{
    const float s = sc();
    const bool installed = flag(mod, "installed"), available = flag(mod, "available"), working = u.bundling == text_of(member(mod, "id"));
    Crate c;
    c.state = installed ? "enabled" : available ? "disabled" : "skipped";
    c.title = text_of(member(mod, "label"));
    const bool stopped = count(member(mod, "missing")) > 0;
    const auto also = join(member(mod, "also"), ", ");
    area("##crate", a, b);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("%s\n%s", c.title.c_str(), text_of(member(mod, "about")).c_str());
    crate_body(a, b, c);

    const auto name = type(Face::Semi, 18), body = type(Face::Body, 16);
    const ImVec2 q = at(a, 14, 20), e{b.x - 14 * s, b.y - 72 * s};
    fill({q.x, q.y + 2 * s}, {e.x, e.y + 2 * s}, IM_COL32(0, 0, 0, 70));
    gradient(box(q, e), q, e, 170, {{0, raw(paint(c.painted(), "plateTop"))}, {1, raw(paint(c.painted(), "plateBottom"))}});
    const float x = q.x + 10 * s, inner = e.x - q.x - 20 * s, foot = !installed && !also.empty() ? 22 * s : 0;
    float y = q.y + 6 * s;
    y += flow(name, {x, y}, 23 * s, inner, col("plateInk"), c.title, 2, true) + 2 * s;
    const int most = std::max(1, int((e.y - foot - 4 * s - y) / (20 * s)));
    flow(body, {x, y}, 20 * s, inner, col(stopped ? "plateReason" : "plateDim"), bundled_body(mod), most);
    if (foot > 0)
        fit(body, {x, e.y - foot - 2 * s}, 20 * s, e.x - 8 * s, col("plateInk"), fmt(txt("bundledAlso"), {{"mods", also}}));

    const float by = b.y - 62 * s;
    if (working)
    {
        const auto progress = bundled_progress(u);
        const ImU32 ink = paint(c.painted(), "ink");
        text_within(name, {a.x + 24 * s, by}, 28 * s, b.x - 24 * s, ink, bundled_time(progress));
        return bundled_bar(progress, {a.x + 24 * s, by + 32 * s}, {b.x - 24 * s, by + 42 * s}, IM_COL32(0, 0, 0, 110), ink);
    }
    if (installed)
        text(name, {a.x + 24 * s, by}, 44 * s, paint(c.painted(), "ink"), txt("bundledInstalled"));
    else if (flag(mod, "required"))
        text_within(body, {a.x + 24 * s, by}, 44 * s, b.x - 170 * s, paint(c.painted(), "ink"), txt("bundledRequired"));
    const V *source = installed ? nullptr : bundled_source_missing(mod);
    const auto sourceName = source ? text_of(member(*source, "label")) : std::string();
    const auto label = installed ? txt("bundledRemove") : source ? fmt(txt("bundledSource"), {{"source", sourceName}}) : txt("bundledInstall");
    if (installed && !flag(mod, "installed_by_rut"))
        return;
    const float w = yard_button_width(label, !installed, !installed && !source);
    const bool hit = yard_button("##act", label, {b.x - 14 * s - w, by}, !installed, !locked(u) && (installed || available), !installed && !source);
    RSR_TUT_TARGET_N("redeploy.bundled.", text_of(member(mod, "id")));
    if (source)
        tip(fmt(txt("bundledSourceTip"), {{"source", sourceName}}).c_str());
    if (!hit)
        return;
    if (source)
    {
        const auto folder = pick(true);
        if (folder.empty())
            return;
        u.tf2Root = folder;
        s_.values["redeploy/tf2"] = folder;
    }
    start_bundled(u, s_, mod, !installed);
}
bool bundled_shown(const Ui &u, const V &mod)
{
    const auto wanted = lower(u.query);
    return wanted.empty() || lower(text_of(member(mod, "label"))).find(wanted) != std::string::npos ||
           lower(text_of(member(mod, "about"))).find(wanted) != std::string::npos;
}
void bundled_page(Ui &u, State &s_, ImVec2 size)
{
    const float s = sc(), top = px("beamHeight"), pad = px("deckPadX"), gap = px("containerGap");
    const float head = px("bundledHead");
    const ImVec2 o = ImGui::GetCursorScreenPos();
    floor_fill({o.x, o.y + top}, {o.x + size.x, o.y + size.y});
    beam(u, size.x);
    ImGui::SetCursorScreenPos({o.x, o.y + top});
    ImGui::BeginChild("##redeploy-bundled", {size.x, std::max(1.f, size.y - top)}, 0, ImGuiWindowFlags_NoBackground);
    notices(u);
    const ImVec2 view0 = ImGui::GetWindowPos();
    const float left = view0.x + pad, room = ImGui::GetContentRegionAvail().x - pad * 2;
    float y = ImGui::GetCursorScreenPos().y + 16 * s;
    if (u.running == Running::Yes)
        y += plate::caution({left, y}, std::min(room, px("emptyWidth")), col("gold"), txt("runningTitle"), txt("runningBody"), true) + 16 * s;
    const int cols = std::max(1, int((room + gap) / (px("bundledWidth") + gap) + .001f));
    const float cw = std::max(1.f, std::floor((room - gap * float(cols - 1)) / float(cols)));
    const auto title = type(Face::Saira, 26), body = type(Face::Body, 19);
    const V *all = u.hasBundles ? member(u.bundles, "mods") : nullptr, *groups = u.hasBundles ? member(u.bundles, "categories") : nullptr;
    bool any = false;
    if (all && all->IsArray() && groups && groups->IsArray())
        for (const auto &group : groups->GetArray())
        {
            std::vector<const V *> shown;
            for (const auto &mod : all->GetArray())
                if (text_of(member(mod, "category")) == text_of(member(group, "id")) && bundled_shown(u, mod))
                    shown.push_back(&mod);
            if (shown.empty())
                continue;
            any = true;
            text(title, {left, y}, head, col("floorInk"), text_of(member(group, "label")));
            y += head;
            float h = 0;
            for (size_t k = 0; k < shown.size(); ++k)
            {
                if (k % size_t(cols) == 0)
                {
                    y += k ? h + px("laneGap") : 0;
                    h = 0;
                    for (size_t n = k; n < std::min(shown.size(), k + size_t(cols)); ++n)
                        h = std::max(h, std::round(bundled_height(*shown[n], cw)));
                    lane_line(view0.x, view0.x + size.x, y + h);
                }
                const ImVec2 a{left + float(k % size_t(cols)) * (cw + gap), y}, b{a.x + cw, a.y + h};
                if (b.y < view0.y || a.y > view0.y + size.y)
                    continue;
                ImGui::PushID(text_of(member(*shown[k], "id")).c_str());
                ImGui::SetNextItemAllowOverlap();
                bundled_crate(u, s_, *shown[k], a, b);
                ImGui::PopID();
            }
            y += h + px("laneGap");
        }
    if (!any)
        y += flow(body, {left, y}, 27 * s, room, col("floorInk"), u.hasBundles ? txt("bundledNone") : u.bundlesError.empty() ? txt("bundledLoading") : u.bundlesError);
    advance({view0.x, view0.y - ImGui::GetScrollY()}, 1, y - view0.y + ImGui::GetScrollY());
    ImGui::EndChild();
    drop_shadow(o.x, o.x + size.x, o.y + top);
}

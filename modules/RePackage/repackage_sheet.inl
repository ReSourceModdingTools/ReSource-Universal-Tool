/* RePackage right column: what has to be resolved, the plate of the selected asset or of the whole package, the
   package settings and the manifest JSON. Included by engine/universal_packing_ui.inl after repackage_case.inl. */
bool pk_text(const char *id, std::string &buf, Value &obj, const char *key, const char *hint = nullptr,
             float width = -FLT_MIN)
{
    if (ImGui::GetActiveID() != ImGui::GetID(id))
    {
        const char *cur = pk_str(obj, key);
        if (buf != cur)
            buf = cur;
    }
    ImGui::SetNextItemWidth(width);
    const bool changed = hint ? ImGui::InputTextWithHint(id, hint, &buf) : ImGui::InputText(id, &buf);
    if (changed)
        set(obj, key, buf);
    if (ImGui::IsItemDeactivatedAfterEdit())
        ++structRev;
    return changed;
}
void pk_path_row(const char *label, const char *id, std::string &buf, const char *key, const char *help, bool folder,
                 const char *hint = nullptr)
{
    const auto &t = pui::tok();
    const auto &m = pui::met();
    pui::prop_label(label);
    tip(help);
    ImGui::PushID(id);
    static ImGuiID editing = 0;
    static bool focus = false;
    const float fw = std::max(40.f, ImGui::GetContentRegionAvail().x - m.icon_button - m.space_xs);
    const ImGuiID wid = ImGui::GetID("##v");
    if (editing == wid)
    {
        if (focus)
        {
            ImGui::SetKeyboardFocusHere();
            focus = false;
        }
        pk_text("##v", buf, state, key, hint, fw);
        if (ImGui::IsItemDeactivated())
            editing = 0;
    }
    else
    {
        const char *v = pk_str(state, key);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float fh = ImGui::GetFrameHeight();
        if (ImGui::InvisibleButton("##show", {fw, fh}))
        {
            editing = wid;
            focus = true;
        }
        const bool hov = ImGui::IsItemHovered();
        auto *d = ImGui::GetWindowDrawList();
        d->AddRectFilled(p, {p.x + fw, p.y + fh}, ImGui::GetColorU32(hov ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg),
                         ImGui::GetStyle().FrameRounding);
        const auto pad = ImGui::GetStyle().FramePadding;
        char b[512];
        d->AddText({p.x + pad.x, p.y + pad.y}, *v ? t.text : t.faint,
                   *v ? pk_mid(v, fw - pad.x * 2, b, sizeof b) : (hint ? hint : ""));
        if (hov && *v)
            ImGui::SetTooltip("%s", v);
    }
    RSR_TUT_TARGET_N("repackage.package.path.", id);
    ImGui::SameLine(0, m.space_xs);
    if (pui::icon_button("browse", folder ? pui::Icon::Folder : pui::Icon::File,
                         folder ? "Choose a folder (nothing is moved or copied)" : "Choose a RePackage executable"))
    {
        auto p = pick(folder, false, false, folder ? nullptr : L"*.exe");
        if (!p.empty())
        {
            set(state, key, p[0]);
            ++structRev;
            run("validate");
        }
    }
    RSR_TUT_TARGET_N("repackage.package.browse.", id);
    ImGui::PopID();
}
/* One figure of a plate: a small label over its value, between ink lines. */
struct PcFact
{
    const char *label;
    std::string value, tip;
    ImU32 color = plate::kInk;
    bool wide = false, mono = false;
};
constexpr float kPcFact = 54;
void pc_fact(const PcFact &f, ImVec2 a, ImVec2 b)
{
    const float s = plate::sc();
    plate::fill(a, {b.x, a.y + 2 * s}, plate::rgb(0x1d1e20, 0xb0));
    plate::text_within(pc_type(plate::Face::Body, 16), {a.x, a.y + 6 * s}, 20 * s, b.x - 6 * s, plate::kInkDim, f.label);
    const auto value = f.mono ? pc_type(plate::Face::Mono, 16) : pc_type(plate::Face::Semi, 18);
    const bool cut = pc_path(value, {a.x, a.y + 26 * s}, 24 * s, b.x - 6 * s, f.color, f.value.c_str());
    if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(a, b))
    {
        if (!f.tip.empty())
            ImGui::SetTooltip("%s", f.tip.c_str());
        else if (cut)
            ImGui::SetTooltip("%s", f.value.c_str());
    }
}
/* Lays the figures out 2 to a row (wide ones alone) from y; returns the end. */
float pc_facts(const std::vector<PcFact> &facts, float x, float y, float w)
{
    const float s = plate::sc(), gap = 14 * s, half = (w - gap) * .5f, tall = kPcFact * s;
    bool right = false;
    for (const auto &f : facts)
    {
        if (f.wide && right)
        {
            y += tall;
            right = false;
        }
        const float left = right ? x + half + gap : x;
        pc_fact(f, {left, y}, {f.wide ? x + w : left + half, y + tall});
        if (f.wide || right)
            y += tall;
        right = !f.wide && !right;
    }
    return right ? y + tall : y;
}
/* Head of a plate: painted band with a slanted window for the picture. */
void pc_plate_head(ImVec2 a, ImVec2 b, const PkRow *row, const std::string &name, const std::string &what, float right)
{
    const float s = plate::sc(), window = 112 * s;
    plate::fill(a, b, kPcAccent);
    plate::fill({a, {a.x + window, a.y}, {a.x + window - 20 * s, b.y}, {a.x, b.y}}, plate::rgb(0x33383c));
    const ImVec2 mid{a.x + (window - 14 * s) * .5f, (a.y + b.y) * .5f};
    if (row)
        pk_draw_picture(*row, {mid.x - 34 * s, mid.y - 32 * s}, {mid.x + 34 * s, mid.y + 32 * s}, 44 * s);
    else
        pui::draw_module_icon(plate::dl(), pui::Module::RePackage, mid, 54 * s, plate::kWhite);
    const float x = a.x + window + 6 * s, end = right - 8 * s;
    const ImU32 ink = plate::rgb(0x241a05);
    if (pc_path(pc_type(plate::Face::Saira, 22), {x, a.y + 10 * s}, 30 * s, end, ink, name.c_str()) &&
        ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(a, b))
        ImGui::SetTooltip("%s", name.c_str());
    plate::text_within(pc_type(plate::Face::Body, 17), {x, a.y + 39 * s}, 22 * s, end, ink, what);
}
void pc_heading(const char *words)
{
    const float s = plate::sc();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    plate::text(pc_type(plate::Face::Saira, 20), p, 34 * s, plate::kWhite, words);
    ImGui::Dummy({ImGui::GetContentRegionAvail().x, 36 * s});
}

/* ---- what has to be resolved before a build, and what is worth a look */
float pk_card_height(PkCard &c, float w)
{
    const float s = plate::sc();
    if (c.width != w || c.scale != s)
    {
        c.width = w;
        c.scale = s;
        c.lines = plate::wrap(pc_type(plate::Face::Mono, 16), c.body, w - 28 * s, true);
        c.hintLines = plate::wrap(pc_type(plate::Face::Body, 17), c.hint, w - 28 * s);
    }
    return (40 + 10 + 22 * float(c.lines.size()) + 6 + 24 * float(c.hintLines.size()) + 8 + 36 + 14) * s;
}
void pk_draw_card(PkCard &c, float w, float h, int id)
{
    auto &u = pk();
    const float s = plate::sc();
    const ImVec2 a = ImGui::GetCursorScreenPos(), b{a.x + w, a.y + h};
    ImGui::PushID(id);
    const bool blocks = c.kind == PkCard::Blocks;
    const auto shape = plate::plate_shape(a, b, 14 * s);
    plate::bone(shape, a, b);
    plate::fill(plate::plate_shape(a, {b.x, a.y + 40 * s}, 14 * s), blocks ? kPcBad : kPcAccent);
    const ImU32 ink = blocks ? plate::kWhite : plate::rgb(0x241a05);
    pui::draw_icon(plate::dl(), pui::Icon::Warning, {a.x + 24 * s, a.y + 20 * s}, 20 * s, ink);
    pc_path(pc_type(plate::Face::Saira, 20), {a.x + 42 * s, a.y}, 40 * s, b.x - 18 * s, ink, c.title.c_str());
    float y = a.y + 50 * s;
    for (const auto &line : c.lines)
    {
        plate::text(pc_type(plate::Face::Mono, 16), {a.x + 14 * s, y}, 22 * s, plate::kInk, line);
        y += 22 * s;
    }
    y += 6 * s;
    for (const auto &line : c.hintLines)
    {
        plate::text(pc_type(plate::Face::Body, 17), {a.x + 14 * s, y}, 24 * s, plate::kInkDim, line);
        y += 24 * s;
    }
    y += 8 * s;
    float x = a.x + 14 * s;
    const bool idle = worker == nullptr;
    const auto action = [&](const char *label, bool enabled) {
        if (x + plate::button_width(label, false) > b.x - 6 * s)
            return false;
        const bool hit = plate::button(label, label, {x, y}, kPcInk, enabled);
        x += plate::button_width(label, false) + 8 * s;
        return hit;
    };
    const PkRow *row = c.row >= 0 && c.row < int(u.rows.size()) ? &u.rows[c.row] : nullptr;
    if (c.kind == PkCard::Link)
    {
        if (action("Find companions", idle))
            pk_discover();
        if (action("Add files", idle))
            pk_add();
    }
    else if (row)
    {
        if (selected != row->index && action("Show asset", true))
            selectRow(row->index, false, false);
        if (row->exists && action("Reveal source file", true))
            pk_reveal(row->source);
        if (action(row->exists ? "Validate" : "Rescan", idle))
        {
            pk_rescan();
            pk_validate();
        }
        if (!row->exists && action("Remove", idle))
        {
            selectRow(row->index, false, false);
            u.removeAfterList = true;
        }
    }
    else if (action("Validate", idle))
        pk_validate();
    ImGui::SetCursorScreenPos(a);
    ImGui::Dummy({w, h});
    ImGui::PopID();
}
/* Heading that folds its cards; the count is what is in it. */
bool pk_cards_heading(const char *id, const char *words, int count, ImU32 color, bool *open, const char *side = "")
{
    const float s = plate::sc(), w = ImGui::GetContentRegionAvail().x;
    const ImVec2 a = ImGui::GetCursorScreenPos(), b{a.x + w, a.y + 38 * s};
    if (plate::area(id, a, b) && open)
        *open = !*open;
    if (open)
        pui::draw_icon(plate::dl(), *open ? pui::Icon::ChevronDown : pui::Icon::ChevronRight,
                       {a.x + 7 * s, a.y + 19 * s}, 13 * s, plate::kWhite);
    const auto face = pc_type(plate::Face::Saira, 20), fine = pc_type(plate::Face::Body, 17);
    const std::string n = std::to_string(count);
    const float nx = b.x - plate::width(face, n), x = a.x + (open ? 20 * s : 0);
    plate::text_within(face, {x, a.y}, 38 * s, nx - 8 * s, plate::kWhite, words);
    plate::text(face, {nx, a.y}, 38 * s, color, n);
    const float sx = nx - 12 * s - plate::width(fine, side);
    if (*side && sx > x + plate::width(face, words) + 12 * s)
        plate::text(fine, {sx, a.y}, 38 * s, plate::kSideDim, side);
    ImGui::SetCursorScreenPos({a.x, b.y + 2 * s});
    return !open || *open;
}
void pk_problems()
{
    auto &u = pk();
    if (u.rows.empty() && !pk_action_failed())
        return; /* nothing to build yet, so nothing stands in its way */
    const float s = plate::sc(), w = ImGui::GetContentRegionAvail().x;
    const PkRow *active = pk_active();
    const auto relevant = [&](const PkCard &c) {
        return !active || c.row == active->index ||
               std::find(c.users.begin(), c.users.end(), active->index) != c.users.end();
    };
    const auto draw = [&](bool blocks) {
        const float lo = ImGui::GetWindowPos().y, hi = lo + ImGui::GetWindowSize().y;
        for (int i = 0; i < int(u.cards.size()); ++i)
        {
            auto &c = u.cards[i];
            if ((c.kind == PkCard::Blocks) != blocks || (!blocks && !relevant(c)))
                continue;
            const float h = pk_card_height(c, w);
            const ImVec2 p = ImGui::GetCursorScreenPos();
            if (p.y + h >= lo && p.y <= hi)
                pk_draw_card(c, w, h, i);
            else
                ImGui::Dummy({w, h});
            ImGui::SetCursorScreenPos({p.x, p.y + h + 10 * s});
        }
    };
    const int blocking = int(std::count_if(u.cards.begin(), u.cards.end(),
                                           [](const PkCard &c) { return c.kind == PkCard::Blocks; }));
    if (blocking)
    {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        if (pk_cards_heading("blocking", "Resolve before building", blocking, kPcBad, nullptr))
            draw(true);
        RSR_TUT_TARGET_RECT("repackage.issues", at, ImVec2(at.x + w, ImGui::GetCursorScreenPos().y));
    }
    const int checks = int(std::count_if(u.cards.begin(), u.cards.end(), [&](const PkCard &c) {
        return c.kind != PkCard::Blocks && relevant(c);
    }));
    if (checks && pk_cards_heading("checks", "Check", checks, kPcAccent, &u.checksOpen))
        draw(false);
    if (!active && !u.outside.empty() &&
        pk_cards_heading("outside", "Links outside this package", int(u.outside.size()), plate::kSideDim,
                         &u.outsideOpen, "Not blocking"))
    {
        const float pitch = 36 * s;
        const auto mono = pc_type(plate::Face::Mono, 16), fine = pc_type(plate::Face::Body, 16);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
        const ImVec2 o = ImGui::GetCursorScreenPos();
        ImGuiListClipper clip;
        clip.Begin(int(u.outside.size()), pitch);
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
            {
                const auto &g = u.outside[i];
                const ImVec2 a{o.x, o.y + pitch * float(i)}, b{a.x + w, a.y + 32 * s};
                plate::fill(a, b, plate::rgb(0x1d2024));
                plate::fill(a, {a.x + 6 * s, b.y}, g.color);
                const std::string n = std::to_string(g.users.size()) + (g.users.size() == 1 ? " asset" : " assets");
                const float nx = b.x - 10 * s - plate::width(fine, n);
                pc_path(mono, {a.x + 16 * s, a.y}, 32 * s, nx - 10 * s, plate::kSideText, g.path.c_str());
                plate::text(fine, {nx, a.y}, 32 * s, plate::kSideDim, n);
                if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(a, b))
                    ImGui::SetTooltip("%s\nThe game must have it loaded from another package.\nLinked by %s",
                                      g.path.c_str(), pk_users(g.users).c_str());
                ImGui::SetCursorScreenPos(a);
                ImGui::Dummy({w, pitch});
            }
        ImGui::PopStyleVar();
        ImGui::Dummy({0, 6 * s});
    }
}

/* ---- plates */
void pk_package_plate()
{
    auto &u = pk();
    const float s = plate::sc(), w = ImGui::GetContentRegionAvail().x;
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const std::string name = *pk_str(state, "name") ? pk_str(state, "name") : "Unnamed package";
    const std::string file = *pk_str(state, "name") ? name + ".rpak" : "Enter a package name";
    std::string stateText = worker ? "Working" : u.errors ? std::to_string(u.errors) + " to resolve" : "Ready";
    std::vector<PcFact> facts{{"Assets", std::to_string(u.rows.size()), {}},
                              {"Source size", u.size, "Size of the source files, not of the RPAK."},
                              {"Target", pk_target_name(pk_version()) + ", v" + std::to_string(pk_version()), {}},
                              {"Status", stateText, {}, worker ? plate::kInk : u.errors ? plate::rgb(0xa8321f) : plate::rgb(0x1f7a49)},
                              {"Will build", file, get(state, "outputDir"), plate::kInk, true, true}};
    const float h = (72 + 8 + 3 * kPcFact + 12) * s;
    const ImVec2 b{o.x + w, o.y + h};
    plate::bone(pc_cut(o, b, 0, 0, 16 * s, 0), o, b);
    pc_plate_head(o, {b.x, o.y + 72 * s}, nullptr, name, "The whole package", b.x);
    pc_facts(facts, o.x + 16 * s, o.y + 80 * s, w - 32 * s);
    ImGui::SetCursorScreenPos(o);
    ImGui::Dummy({w, h + 8 * s});
    if (u.typeCounts.empty())
        return;
    pc_heading("Types");
    const float gap = 6 * s, half = (w - gap) * .5f, pitch = 40 * s;
    const ImVec2 g = ImGui::GetCursorScreenPos();
    const auto label = pc_type(plate::Face::Semi, 17), number = pc_type(plate::Face::Saira, 19);
    for (int i = 0; i < int(u.typeCounts.size()); ++i)
    {
        const auto &tc = u.typeCounts[i];
        const ImVec2 a{g.x + (half + gap) * float(i % 2), g.y + pitch * float(i / 2)}, e{a.x + half, a.y + 34 * s};
        plate::fill(a, e, plate::rgb(0x1d2024));
        plate::fill(a, {a.x + 6 * s, e.y}, tc.color);
        const std::string n = std::to_string(tc.count);
        const float nx = e.x - 10 * s - plate::width(number, n);
        plate::text_within(label, {a.x + 16 * s, a.y}, 34 * s, nx - 6 * s, plate::kSideText,
                           tc.count == 1 ? tc.type->label : tc.type->plural);
        plate::text(number, {nx, a.y}, 34 * s, plate::kWhite, n);
    }
    ImGui::Dummy({w, pitch * std::ceil(float(u.typeCounts.size()) / 2) + 4 * s});
}
/* An editable value inside a bone plate: ink text, no frame until it is used. */
struct PcInkField
{
    PcInkField()
    {
        ImGui::PushStyleColor(ImGuiCol_FrameBg, plate::rgb(0x1d1e20, 0x18));
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, plate::rgb(0x1d1e20, 0x2c));
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, plate::rgb(0xffffff, 0xb0));
        ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, plate::rgb(0x1d1e20, 0x2c));
        ImGui::PushStyleColor(ImGuiCol_Text, plate::kInk);
    }
    ~PcInkField()
    {
        ImGui::PopStyleColor(6);
    }
};
void pk_asset_plate(const PkRow &r, Value &e)
{
    auto &u = pk();
    const float s = plate::sc(), w = ImGui::GetContentRegionAvail().x, tall = kPcFact * s;
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const bool inspected = e.HasMember("inspection") && e["inspection"].IsObject();
    const auto &info = inspected ? e["inspection"] : e;
    const auto known = [&](const char *key, const char *none) -> std::string {
        return !inspected ? "Checking" : *pk_str(info, key) ? pk_str(info, key) : none;
    };
    const float h = (72 + 8 + 4 * kPcFact + 16) * s, x = o.x + 16 * s, inner = w - 32 * s, gap = 14 * s,
                half = (inner - gap) * .5f;
    const ImVec2 b{o.x + w, o.y + h};
    plate::bone(pc_cut(o, b, 0, 0, 16 * s, 0), o, b);
    const ImVec2 ka{b.x - 46 * s, o.y + 18 * s}, kb{b.x - 10 * s, o.y + 54 * s};
    pc_plate_head(o, {b.x, o.y + 72 * s}, &r, r.name,
                  std::string(r.type->label) + (!r.exists                        ? ", source file missing"
                                                : r.tone == pui::Tone::Err       ? ", needs attention"
                                                : r.tone == pui::Tone::Warn      ? ", check it before packing"
                                                                                 : ", ready to pack"),
                  ka.x);
    if (plate::area("remove", ka, kb))
        u.removeAfterList = true;
    if (ImGui::IsItemHovered())
        plate::fill(ka, kb, IM_COL32(0, 0, 0, 40), 4 * s);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip(selectedRows.size() > 1 ? "Remove the %zu selected assets from the manifest (Del)"
                                                  : "Remove from the manifest (Del)",
                          selectedRows.size());
    pui::draw_icon(plate::dl(), pui::Icon::Trash, {(ka.x + kb.x) * .5f, (ka.y + kb.y) * .5f}, 22 * s,
                   plate::rgb(0x241a05));
    float y = o.y + 80 * s;
    const auto mono = pc_type(plate::Face::Mono, 16), semi = pc_type(plate::Face::Semi, 18);
    /* asset path: elided until it is edited, so both ends stay readable */
    {
        pc_fact({"Asset path", ""}, {x, y}, {x + inner, y + tall});
        static bool focusPath = false;
        static int editing = -1;
        PcInkField ink;
        ImGui::PushFont(mono.font, mono.size);
        const float line = ImGui::GetTextLineHeight();
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {4 * s, std::max(0.f, (26 * s - line) * .5f)});
        ImGui::SetCursorScreenPos({x - 4 * s, y + 25 * s});
        const char *path = pk_str(e, "_path");
        if (editing == selected)
        {
            if (focusPath)
                ImGui::SetKeyboardFocusHere();
            pk_text("##asset-path", u.fPath, e, "_path", nullptr, inner + 4 * s);
            if (!focusPath && ImGui::IsItemDeactivated())
                editing = -1;
            focusPath = false;
        }
        else
        {
            char shortened[512];
            const char *shown = pk_mid(path, inner - 4 * s, shortened, sizeof shortened);
            ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, {0, .5f});
            if (ImGui::Button((std::string(*path ? shown : "Outside the asset root") + "###asset-path-short").c_str(),
                              {inner + 4 * s, 26 * s}))
            {
                editing = selected;
                focusPath = true;
            }
            ImGui::PopStyleVar();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            {
                ImGui::PushStyleColor(ImGuiCol_Text, pui::tok().text);
                ImGui::SetTooltip("%s\nLogical path relative to Asset root. Source files retain their original "
                                  "extension. Click to edit.",
                                  path);
                ImGui::PopStyleColor();
            }
        }
        RSR_TUT_TARGET("repackage.asset_path");
        ImGui::PopStyleVar();
        ImGui::PopFont();
        y += tall;
    }
    pc_fact({"Source file", r.source, {}, r.exists ? plate::kInk : plate::rgb(0xa8321f), true, true}, {x, y},
            {x + inner - 36 * s, y + tall});
    plate::fill({x + inner - 36 * s, y}, {x + inner, y + 2 * s}, plate::rgb(0x1d1e20, 0xb0));
    {
        ImGui::SetCursorScreenPos({x + inner - 32 * s, y + (tall - pui::met().icon_button) * .5f + 2 * s});
        PcInkField ink;
        if (pui::icon_button("reveal", pui::Icon::Locate, "Reveal in Explorer") && !r.source.empty())
            pk_reveal(r.source);
    }
    y += tall;
    const ImVec2 versions{x, y};
    /* type */
    {
        pc_fact({"Type", ""}, {x, y}, {x + half, y + tall});
        char lab[128];
        ImGui::PushFont(semi.font, semi.size);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                            {4 * s, std::max(0.f, (26 * s - ImGui::GetTextLineHeight()) * .5f)});
        ImGui::SetCursorScreenPos({x - 4 * s, y + 25 * s});
        ImGui::SetNextItemWidth(half + 4 * s);
        bool open = false;
        {
            PcInkField ink;
            open = ImGui::BeginCombo("##asset-type", r.type->label);
        }
        if (open)
        {
            if (ImGui::IsWindowAppearing())
                RSR_TUT_EVENT("repackage.type_list_opened");
            for (const auto &option : pk_types)
            {
                std::snprintf(lab, sizeof lab, "%s %s", option.code, option.label);
                if (ImGui::Selectable(lab, r.type == &option) && r.type != &option)
                {
                    set(e, "_type", option.code);
                    e.RemoveMember("inspection");
                    ++structRev;
                }
            }
            ImGui::EndCombo();
        }
        RSR_TUT_CONTROL("repackage.asset_type");
        ImGui::PopStyleVar();
        ImGui::PopFont();
    }
    /* the type may have changed above; read the inspection again */
    const bool still = e.HasMember("inspection") && e["inspection"].IsObject();
    const auto note = [&](const char *key) -> std::string { return still ? pk_str(e["inspection"], key) : ""; };
    const auto value = [&](const char *key, const char *none) -> std::string {
        return still ? known(key, none) : "Checking";
    };
    pc_fact({"Output version", value("version_label", "Not stored"), note("version_note")}, {x + half + gap, y},
            {x + inner, y + tall});
    y += tall;
    pc_fact({"File format", value("file_format", "Unverified"),
             "Standalone format outside the RPAK, identified from supported file structure."},
            {x, y}, {x + half, y + tall});
    pc_fact({"File version", value("file_version_label", "Not stored"), note("file_version_note")},
            {x + half + gap, y}, {x + inner, y + tall});
    RSR_TUT_TARGET_RECT("repackage.asset_versions", versions, ImVec2(x + inner, y + tall));
    ImGui::SetCursorScreenPos(o);
    ImGui::Dummy({w, h + 6 * s});
}
/* Rows of assets this one is tied to; a click goes there. */
void pk_link_rows(const char *heading, const std::vector<int> &rows)
{
    auto &u = pk();
    if (rows.empty())
        return;
    const float s = plate::sc(), w = ImGui::GetContentRegionAvail().x, pitch = 40 * s;
    pc_heading(heading);
    ImGui::PushID(heading);
    const auto name = pc_type(plate::Face::Semi, 17), fine = pc_type(plate::Face::Body, 16);
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
    ImGuiListClipper clip;
    clip.Begin(int(rows.size()), pitch);
    int go = -1;
    while (clip.Step())
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
        {
            const auto &r = u.rows[rows[i]];
            const ImVec2 a{o.x, o.y + pitch * float(i)}, b{a.x + w, a.y + 36 * s};
            ImGui::PushID(i);
            if (plate::area("go", a, b))
                go = r.index;
            plate::fill(a, b, ImGui::IsItemHovered() ? plate::rgb(0x33383f) : plate::rgb(0x1d2024));
            plate::fill(a, {a.x + 6 * s, b.y}, r.color);
            const float tx = b.x - 10 * s - plate::width(fine, r.type->label);
            pc_path(name, {a.x + 16 * s, a.y}, 36 * s, tx - 8 * s, plate::kSideText, r.name.c_str());
            plate::text(fine, {tx, a.y}, 36 * s, plate::kSideDim, r.type->label);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("%s\nClick to select it.", r.path.c_str());
            ImGui::SetCursorScreenPos(a);
            ImGui::Dummy({w, pitch});
            ImGui::PopID();
        }
    ImGui::PopStyleVar();
    ImGui::PopID();
    if (go >= 0)
        selectRow(go, false, false);
}
void pk_properties()
{
    auto &u = pk();
    const auto &t = pui::tok();
    const auto &m = pui::met();
    pk_problems();
    if (state.HasMember("messages") && state["messages"].IsArray() && !state["messages"].Empty())
    {
        for (auto &e : state["messages"].GetArray())
            if (e.IsString())
                pui::hint_box(e.GetString(), pui::Tone::Neutral, pui::Icon::Info);
        ImGui::Dummy({0, m.space_s});
    }
    /* selected asset */
    if (selected >= 0 && state.HasMember("entries") && selected < int(state["entries"].Size()))
    {
        auto &e = state["entries"][selected];
        ImGui::PushID("selected");
        const ImVec2 assetAt = ImGui::GetCursorScreenPos();
        const PkRow *r = pk_active();
        if (selectedRows.size() > 1)
        {
            char note[64];
            std::snprintf(note, sizeof note, "%zu selected, showing the active asset", selectedRows.size());
            ImGui::TextDisabled("%s", note);
        }
        if (r)
            pk_asset_plate(*r, e);
        if (e.HasMember("inspection") && e["inspection"].IsObject())
        {
            const auto &info = e["inspection"];
            if (info.HasMember("verified") && info["verified"].IsBool() && !info["verified"].GetBool())
            {
                char text[512];
                std::snprintf(text, sizeof text, "Unverified: %s", pk_str(info, "error"));
                pui::hint_box(text, pui::Tone::Warn, pui::Icon::Warning);
            }
            const auto ext = lower(path_utf8(pk_str(e, "source")).extension().string());
            if (ext == ".rpak" || ext == ".starpak")
                pui::hint_box("Packed RPAK: export its assets in ReSearch first", pui::Tone::Neutral,
                              pui::Icon::Info);
        }
        RSR_TUT_TARGET_RECT("repackage.asset_details", assetAt,
                            ImVec2(assetAt.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y));
        if (r)
        {
            pk_link_rows("Used by", r->usedBy);
            pk_link_rows("Uses", r->uses);
        }
        int refs = 0;
        for (auto k : {"companions", "warnings"})
            if (e.HasMember(k) && e[k].IsArray())
                refs += int(e[k].Size());
        ImGui::Dummy({0, m.space_xs});
        pk_tutorial_section("Companions and references");
        if (pui::section_header("Companions and references", refs, refs > 0))
        {
            pui::push_font_mono();
            for (auto k : {"companions", "warnings"})
                if (e.HasMember(k) && e[k].IsArray())
                    for (auto &v : e[k].GetArray())
                        if (v.IsString())
                        {
                            if (!std::strcmp(k, "warnings"))
                                ImGui::PushStyleColor(ImGuiCol_Text, t.warn);
                            ImGui::TextWrapped("%s", v.GetString());
                            if (!std::strcmp(k, "warnings"))
                                ImGui::PopStyleColor();
                        }
            if (!refs)
                rsr::ui::hint("None found");
            pui::pop_font();
        }
        pk_tutorial_section("Links and extra fields");
        if (pui::section_header("Links and extra fields", -1, false))
        {
            pk_tutorial_section_open("Links and extra fields");
            ImGui::InputTextMultiline("##fields", &editFields, ImVec2(-1, 110 * m.scale),
                                      ImGuiInputTextFlags_AllowTabInput);
            tip("Edit RePackage fields such as $animrigs, $sequences or $materials. RSON discovery fills supported "
                "relationship fields automatically.");
            ImGui::BeginDisabled(worker != nullptr);
            if (pui::secondary_button("Apply fields", pui::Icon::Check))
            {
                Document d;
                d.Parse(editFields.c_str());
                if (d.HasParseError() || !d.IsObject())
                    status = "Extra fields must be a valid JSON object.";
                else
                {
                    if (!e.HasMember("fields"))
                        e.AddMember("fields", Value(kObjectType), state.GetAllocator());
                    e["fields"].CopyFrom(d, state.GetAllocator());
                    ++structRev;
                    run("validate");
                }
            }
            ImGui::EndDisabled();
        }
        ImGui::PopID();
        ImGui::Dummy({0, m.space_s});
    }
    else if (!u.rows.empty())
    {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        pk_package_plate();
        RSR_TUT_TARGET_RECT("repackage.panel.preview", at,
                            ImVec2(at.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y));
    }
    /* package */
    const ImVec2 packageAt = ImGui::GetCursorScreenPos();
    pc_heading("Package");
    pui::prop_label("Name");
    bool nameChanged = pk_text("##pk-name", u.fName, state, "name");
    if (RSR_TUT_STRING("repackage.package.name", &u.fName))
    {
        if (pk_tutorial().active)
        {
            set(state, "name", u.fName);
            ++structRev;
            nameChanged = true;
        }
        else
            u.fName = pk_str(state, "name"); /* a late restore must not touch the user's own package */
    }
    if (nameChanged)
    {
        const auto named = pk_stream_names(get(state, "name"));
        set(state, "streamFileMandatory", named.first);
        set(state, "streamFileOptional", named.second);
    }
    tip("Filename without extension. RePackage creates NAME.rpak and matching STARPAKs.");
    pk_path_row(
        "Asset root", "root", u.fRoot, "assetsDir",
        "The common folder containing assets. Manifest paths are relative to this folder, usually the "
        "exported_files folder from ReSource ReSearch.",
        true);
    pk_path_row("Output", "out", u.fOut, "outputDir",
                "RePackage writes the RPAK, STARPAK and optional STARPAK together in this folder.", true);
    if (*pk_str(state, "name"))
    {
        pui::prop_label("");
        pui::push_font_small();
        ImGui::PushStyleColor(ImGuiCol_Text, t.faint);
        const char *out = pk_str(state, "outputDir");
        char line[600], buf[600];
        std::snprintf(line, sizeof line, "%s%s%s.rpak", out, *out ? "\\" : "", pk_str(state, "name"));
        ImGui::TextUnformatted(pk_mid(line, ImGui::GetContentRegionAvail().x, buf, sizeof buf));
        ImGui::PopStyleColor();
        pui::pop_font();
        RSR_TUT_TARGET("repackage.package.output_file");
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s", line);
    }
    pui::prop_label("RePackage");
    if (pui::chip(u.packerFound ? "Ready" : "Missing", u.packerFound ? pui::Tone::Ok : pui::Tone::Err, true,
                  u.packerFound ? "RePackage is ready" : "Missing: choose RePackage.exe (Fix)") &&
        !u.packerFound)
    {
        auto p = pick(false, false, false, L"*.exe");
        if (!p.empty())
        {
            set(state, "repakExe", p[0]);
            ++structRev;
        }
    }
    RSR_TUT_TARGET("repackage.package.packer");
    if (!u.packerFound)
    {
        ImGui::SameLine(0, m.space_s);
        if (pui::link_button("Fix", pui::Icon::Locate))
        {
            auto p = pick(false, false, false, L"*.exe");
            if (!p.empty())
            {
                set(state, "repakExe", p[0]);
                ++structRev;
            }
        }
    }
    pk_path_row("Packer override", "exe", u.fExe, pk_exe_key(),
                "Use the bundled RePackage by default. Choose another RePackage executable to override it.", false,
                "Default RePackage");
    ImGui::Dummy({0, m.space_xs});
    RSR_TUT_TARGET_RECT("repackage.package", packageAt,
                        ImVec2(packageAt.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y));
    pk_tutorial_section("Streams");
    if (pui::section_header("Streams", -1, true))
    {
        pk_tutorial_section_open("Streams");
        pui::prop_label("Mandatory");
        pk_text("##mand", u.fMand, state, "streamFileMandatory");
        RSR_TUT_TARGET("repackage.streams.mandatory");
        tip("In-package STARPAK reference. RePackage writes the filename beside the RPAK in Destination.");
        pui::prop_label("Optional");
        pk_text("##opt", u.fOpt, state, "streamFileOptional");
        RSR_TUT_TARGET("repackage.streams.optional");
        tip("Optional high-resolution texture mip stream. Keep it beside the RPAK too.");
        const auto named = pk_stream_names(get(state, "name"));
        const bool own = get(state, "streamFileMandatory") != named.first || get(state, "streamFileOptional") != named.second;
        if (own && *pk_str(state, "name"))
        {
            pui::prop_label("");
            if (pui::link_button("Use the package name", pui::Icon::Refresh))
            {
                set(state, "streamFileMandatory", named.first);
                set(state, "streamFileOptional", named.second);
                ++structRev;
            }
            tip("Name both STARPAKs after the package again.");
        }
    }
    pk_tutorial_section("pk-appearance");
    const bool appearanceOpen = pui::more_options("pk-appearance", -1, "Appearance");
    RSR_TUT_CONTROL("repackage.appearance");
    if (appearanceOpen)
    {
        pk_tutorial_section_open("pk-appearance");
        pui::prop_label("Text size");
        ImGui::SetNextItemWidth(-(ImGui::CalcTextSize("Reset").x + m.space_xl * 2));
        bool changed = pk_font_picker();
        RSR_TUT_CONTROL("repackage.text_size");
        ImGui::SameLine(0, m.space_s);
        if (pui::secondary_button("Reset"))
        {
            textSize = 19;
            changed = true;
        }
        if (changed)
            saveAppearance();
    }
}
void pk_json_live(float height)
{
    auto &u = pk();
    auto &P = jsonSyntaxPreview;
    const auto &t = pui::tok();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, plate::rgb(0x1d1e20));
    ImGui::BeginChild("pk-json", {0, height}, ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_AlwaysVerticalScrollbar);
    pui::push_font_mono();
    // Cache visual rows separately so highlights and edits retain source line numbers.
    struct Row
    {
        int line;
        size_t begin, end;
    };
    static std::vector<Row> rows;
    const std::string most = std::to_string(P.lines.size());
    const float gutter = ImGui::CalcTextSize(most.c_str()).x + 14 * pui::met().scale;
    const float width = std::max(32.f, ImGui::GetContentRegionAvail().x - 4 - gutter);
    if (P.font != ImGui::GetFont() || P.fontSize != ImGui::GetFontSize() || P.width != width)
    {
        P.font = ImGui::GetFont();
        P.fontSize = ImGui::GetFontSize();
        P.width = width;
        rows.clear();
        for (int i = 0; i < int(P.lines.size()); ++i)
        {
            const auto &line = P.lines[i];
            const char *base = P.text.data() + line.begin;
            const char *b = base;
            const char *end = P.text.data() + line.end;
            do
            {
                const char *next = end;
                P.font->CalcTextSizeA(P.fontSize, width, 0, b, end, &next);
                if (next == b && b < end)
                {
                    ++next;
                    while (next < end && (*next & 0xc0) == 0x80)
                        ++next;
                }
                rows.push_back({i, size_t(b - base), size_t(next - base)});
                b = next;
            } while (b < end);
        }
    }
    const float step = ImGui::GetTextLineHeight() + pui::met().space_xs;
    if (u.scrollToHl && u.hlBegin >= 0)
    {
        const auto it = std::lower_bound(rows.begin(), rows.end(), u.hlBegin,
                                         [](const Row &row, int line) { return row.line < line; });
        const float y = float(it - rows.begin()) * step;
        if (y < ImGui::GetScrollY() || y + 4 * step > ImGui::GetScrollY() + height)
            ImGui::SetScrollY(std::max(0.f, y - height * .25f));
        u.scrollToHl = false;
    }
    auto *d = ImGui::GetWindowDrawList();
    const float x0 = ImGui::GetWindowPos().x, x1 = x0 + ImGui::GetWindowWidth();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, pui::met().space_xs});
    ImGuiListClipper clip;
    clip.Begin(int(rows.size()), step);
    while (clip.Step())
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
        {
            const auto &row = rows[i];
            const auto &line = P.lines[row.line];
            const auto pos = ImGui::GetCursorScreenPos();
            float x = pos.x + gutter;
            if (row.line >= u.hlBegin && row.line <= u.hlEnd)
            {
                d->AddRectFilled({x0, pos.y - 1}, {x1, pos.y + step - 1}, t.accent_soft);
                d->AddRectFilled({x0, pos.y - 1}, {x0 + 2, pos.y + step - 1}, t.accent);
            }
            if (!row.begin)
            {
                char number[16];
                std::snprintf(number, sizeof number, "%d", row.line + 1);
                d->AddText({x - 14 * pui::met().scale - ImGui::CalcTextSize(number).x, pos.y}, t.faint, number);
            }
            for (const auto &span : line.spans)
            {
                const size_t first = std::max<size_t>(span.begin, row.begin),
                             last = std::min<size_t>(span.end, row.end);
                if (first >= last)
                    continue;
                const char *b = P.text.data() + line.begin + first;
                const char *e = P.text.data() + line.begin + last;
                d->AddText({x, pos.y}, RsxTextSyntax::ScriptTokenColor(span.token), b, e);
                x += ImGui::CalcTextSize(b, e).x;
            }
            ImGui::Dummy({gutter + width, ImGui::GetTextLineHeight()});
        }
    ImGui::PopStyleVar();
    pui::pop_font();
    RSR_TUT_TARGET_WINDOW("repackage.json.live");
    ImGui::EndChild();
    ImGui::PopStyleColor();
}
void pk_json_edit(float height)
{
    auto &u = pk();
    const auto &m = pui::met();
    pui::push_font_mono();
    ImGui::InputTextMultiline(
        "##json-edit", &u.editText,
        {-1, std::max(60.f, height - m.button_h - m.space_s * 2 - (u.jsonError.empty() ? 0 : m.row_h * 2))},
        ImGuiInputTextFlags_AllowTabInput);
    RSR_TUT_TARGET("repackage.json.editor");
    pui::pop_font();
    ImGui::BeginDisabled(worker != nullptr);
    if (pui::primary_button("Apply JSON", pui::Icon::Check))
    {
        Document d;
        d.Parse(u.editText.c_str());
        if (d.HasParseError() || !d.IsObject() || !d.HasMember("files") || !d["files"].IsArray())
            u.jsonError = "Not a RePak manifest: it needs a JSON object with a files array.";
        else
        {
            u.jsonError.clear();
            const auto file = stateFile.parent_path() / "edited-manifest.json";
            write(file, u.editText);
            run("open", {}, path_text(file, false), true);
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine(0, m.space_m);
    if (pui::link_button("Revert", pui::Icon::Refresh))
    {
        u.editText = jsonSyntaxPreview.text;
        u.jsonError.clear();
        RSR_TUT_EVENT("repackage.json_reverted");
    }
    RSR_TUT_CONTROL("repackage.json.revert");
    if (!u.jsonError.empty())
    {
        ImGui::PushStyleColor(ImGuiCol_Text, pui::tok().err);
        ImGui::TextWrapped("%s", u.jsonError.c_str());
        ImGui::PopStyleColor();
    }
}
void pk_log(float height)
{
    auto &u = pk();
    const auto &t = pui::tok();
    const auto &m = pui::met();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    ImGui::GetWindowDrawList()->AddLine(p, {p.x + w, p.y}, t.line);
    ImGui::Dummy({0, m.space_xs});
    ImGui::PushID("log");
    const float rowY = ImGui::GetCursorPosY();
    if (ImGui::InvisibleButton("toggle", {std::max(1.f, std::min(w * .45f, 124 * m.scale)), m.control_h}))
        u.logOpen = !u.logOpen;
    RSR_TUT_CONTROL("repackage.log.toggle");
    {
        auto *d = ImGui::GetWindowDrawList();
        const ImVec2 a = ImGui::GetItemRectMin();
        const float fs = ImGui::GetFontSize();
        pui::draw_icon(d, u.logOpen ? pui::Icon::ChevronDown : pui::Icon::ChevronRight,
                       {a.x + fs * .4f, a.y + m.control_h * .5f}, fs * .7f, t.dim);
        d->AddText(pk_semibold(), m.type_title, {a.x + fs + m.space_xs, a.y + (m.control_h - m.type_title) * .5f},
                   t.dim, "Build log");
    }
    if (u.logLabel[0])
    {
        ImGui::SameLine(0, 0);
        const float x = ImGui::GetCursorPosX();
        const float room = ImGui::GetContentRegionAvail().x;
        pui::push_font_small();
        char shortLabel[160];
        auto label = pk_mid(u.logLabel, room - m.space_xl * 1.6f, shortLabel, sizeof shortLabel);
        const float cw = ImGui::CalcTextSize(label).x + m.space_xl * 1.4f;
        ImGui::SetCursorPos({x + std::max(0.f, room - cw), rowY + (m.control_h - m.chip_h) * .5f});
        if (pui::chip(label, u.logTone, true))
            u.logOpen = !u.logOpen;
        pui::pop_font();
        ImGui::SetCursorPosY(rowY + m.control_h);
    }
    if (u.logOpen && height > m.control_h * 2)
    {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, plate::rgb(0x1d1e20));
        ImGui::BeginChild("text", {0, height - m.control_h - m.space_s * 2}, ImGuiChildFlags_AlwaysUseWindowPadding,
                          ImGuiWindowFlags_HorizontalScrollbar);
        pui::push_font_mono();
        if (!status.empty())
        {
            ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
            ImGui::TextUnformatted(status.c_str());
            ImGui::PopStyleColor();
        }
        if (state.HasMember("messages") && state["messages"].IsArray())
            for (auto &e : state["messages"].GetArray())
                if (e.IsString())
                    ImGui::TextUnformatted(e.GetString());
        const char *log = pk_str(state, "buildLog");
        if (*log)
            ImGui::TextUnformatted(log);
        else
            ImGui::TextDisabled("No build yet");
        pui::pop_font();
        RSR_TUT_TARGET_WINDOW("repackage.log.text");
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }
    ImGui::PopID();
}
void pk_tabs()
{
    auto &u = pk();
    static const char *const labels[] = {"Properties", "Manifest JSON"};
    const float s = plate::sc(), w = ImGui::GetContentRegionAvail().x, half = w * .5f;
    const ImVec2 o = ImGui::GetCursorScreenPos();
    bool changed = false;
    plate::fill(o, {o.x + w, o.y + 48 * s}, plate::rgb(0x1d2024), 4 * s);
    for (int i = 0; i < 2; ++i)
    {
        const ImVec2 a{o.x + half * float(i), o.y}, b{a.x + half, a.y + 48 * s};
        const bool hit = plate::area(labels[i], a, b);
        RSR_TUT_CONTROL_N("kit.segment.", (std::string("pk-tab.") + labels[i]).c_str());
        if (hit && u.rightTab != i)
        {
            u.rightTab = i;
            changed = true;
        }
        const bool on = u.rightTab == i;
        if (on || ImGui::IsItemHovered())
            plate::fill(a, b, on ? plate::rgb(0x474c56) : plate::rgb(0x33373e), 4 * s);
        if (on)
            plate::fill({a.x, b.y - 3 * s}, b, kPcAccent);
        const auto face = pc_type(plate::Face::Semi, 18);
        plate::text_within(face, {std::max(a.x + 4 * s, (a.x + b.x - plate::width(face, labels[i])) * .5f), a.y}, 48 * s,
                           b.x - 4 * s, on ? plate::kWhite : plate::kSideDim, labels[i]);
    }
    if (RSR_TUT_LIVE_)
        pui::tutorial::detail::mark_group(RSR_TUT_FAMILY_("kit.segmented.", Int), "pk-tab", o,
                                          {o.x + w, o.y + 48 * s}, changed);
    (void)RSR_TUT_INT_N("kit.segmented.", "pk-tab", &u.rightTab);
    ImGui::SetCursorScreenPos({o.x, o.y + 48 * s});
    ImGui::Dummy({w, 8 * s});
}
void pk_right()
{
    auto &u = pk();
    const auto &m = pui::met();
    pk_tabs();
    pui::push_font_small();
    if (u.rightTab == 1)
    {
        static const char *const modes[] = {"Live", "Edit"};
        const int before = u.jsonMode;
        pui::segmented("pk-json-mode", &u.jsonMode, modes, 2);
        if (u.jsonMode == 1 && before == 0)
        {
            u.editText = jsonSyntaxPreview.text;
            u.jsonError.clear();
        }
        ImGui::SameLine(0, m.space_s);
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.f, ImGui::GetContentRegionAvail().x - m.icon_button));
        ImGui::BeginDisabled(worker != nullptr);
        if (pui::icon_button("save-as", pui::Icon::Download, "Save manifest as..."))
            pk_save();
        ImGui::EndDisabled();
    }
    ImGui::Dummy({0, m.space_xs});
    pui::pop_font();
    const float logH = u.rightTab == 1 ? (u.logOpen ? std::min(260 * m.scale, ImGui::GetContentRegionAvail().y * .45f)
                                                    : m.control_h + m.space_s * 2)
                                       : 0;
    const float bodyH = std::max(60.f, ImGui::GetContentRegionAvail().y - logH);
    if (u.rightTab == 0)
    {
        ImGui::BeginChild("pk-props", {0, bodyH});
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {m.space_s, m.space_xs});
        ImGui::BeginDisabled(worker != nullptr);
        pk_properties();
        ImGui::EndDisabled();
        ImGui::PopStyleVar();
        ImGui::EndChild();
    }
    else
    {
        if (u.hlFor != selected || u.hlRev != structRev)
            pk_highlight();
        if (u.jsonMode == 0)
            pk_json_live(bodyH - m.space_s);
        else
            pk_json_edit(bodyH - m.space_s);
        pk_log(logH);
    }
}

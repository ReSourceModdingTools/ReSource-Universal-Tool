/* RePackage left column and centre: the steel folder column, the case of cut-outs, the table inside the case, the
   start page and the last build. Included by engine/universal_packing_ui.inl, which owns the state and the actions.
   Sizes are in pixels at UI scale 1. */
inline plate::Type pc_type(plate::Face face, float px)
{
    return plate::type(face, px);
}
constexpr ImU32 kPcAccent = plate::kGold, kPcHover = plate::rgb(0xffd26b), kPcWell = plate::rgb(0x2c3035),
                kPcBad = plate::rgb(0xe5533d), kPcOk = plate::rgb(0x4fc383), kPcDark = plate::rgb(0x1d1e20),
                kPcBar = plate::rgb(0x1b1c20), kPcQuiet = plate::rgb(0x55585a);
constexpr plate::Look kPcGhost{kPcWell, plate::rgb(0x3a4046), plate::kWhite, false},
    kPcInk{kPcDark, plate::rgb(0x3a3d42), plate::kWhite, false},
    kPcStart{kPcAccent, kPcHover, plate::rgb(0x241a05), true};

ImU32 pc_tone(pui::Tone tone)
{
    return tone == pui::Tone::Err ? kPcBad : tone == pui::Tone::Warn ? plate::rgb(0xe0a018) : plate::kGreen;
}
void pc_down(ImVec2 a, ImVec2 b, ImU32 top, ImU32 bottom)
{
    plate::dl()->AddRectFilledMultiColor(a, b, top, top, bottom, bottom);
}
void pc_steel(ImVec2 a, ImVec2 b)
{
    plate::gradient({a, {b.x, a.y}, b, {a.x, b.y}}, a, b, 165, {{0, 0x7b8286}, {.4f, 0x5f666b}, {1, 0x474d52}});
}
plate::Points pc_cut(ImVec2 a, ImVec2 b, float topLeft, float topRight, float bottomRight, float bottomLeft)
{
    plate::Points p;
    auto corner = [&](float c, ImVec2 from, ImVec2 to) {
        p.push_back(from);
        if (c > 0)
            p.push_back(to);
    };
    corner(topLeft, {a.x, a.y + topLeft}, {a.x + topLeft, a.y});
    corner(topRight, {b.x - topRight, a.y}, {b.x, a.y + topRight});
    corner(bottomRight, {b.x, b.y - bottomRight}, {b.x - bottomRight, b.y});
    corner(bottomLeft, {a.x + bottomLeft, b.y}, {a.x, b.y - bottomLeft});
    return p;
}
/* Pin holes of the foam, only where they can be seen. */
void pc_foam_dots(ImVec2 a, ImVec2 b)
{
    auto *d = plate::dl();
    const ImVec2 lo = d->GetClipRectMin(), hi = d->GetClipRectMax();
    const float step = std::max(4.f, std::round(6 * plate::sc())), dot = std::max(1.f, std::round(plate::sc()));
    const auto first = [&](float from, float seen) { return from + std::ceil(std::max(0.f, seen - from) / step) * step; };
    const float x0 = first(a.x, lo.x), y0 = first(a.y, lo.y), x1 = std::min(b.x, hi.x) - dot,
                y1 = std::min(b.y, hi.y) - dot;
    const int columns = x1 >= x0 ? int((x1 - x0) / step) + 1 : 0;
    if (!columns)
        return;
    const ImU32 ink = plate::rgb(0x1d1e20, 0x14);
    for (float y = y0; y <= y1; y += step)
    {
        d->PrimReserve(columns * 6, columns * 4);
        for (int i = 0; i < columns; ++i)
            d->PrimRect({x0 + step * float(i), y}, {x0 + step * float(i) + dot, y + dot}, ink);
    }
}
/* A cut-out in the foam: floor, shadow under the top edge and a lip below. */
void pc_floor(ImVec2 a, ImVec2 b)
{
    const float s = plate::sc();
    plate::fill({a.x, a.y + 2 * s}, {b.x, b.y + 2 * s}, plate::kWhite, 4 * s);
    plate::fill(a, b, plate::rgb(0x3e454a), 4 * s);
    pc_down({a.x + s, a.y + 4 * s}, {b.x - s, b.y - 4 * s}, plate::rgb(0x33383c), plate::rgb(0x4a5156));
    pc_down(a, {b.x, a.y + 12 * s}, IM_COL32(0, 0, 0, 150), IM_COL32(0, 0, 0, 0));
    plate::dl()->AddRect(a, b, plate::rgb(0x23272a), 4 * s, 0, std::max(1.f, s));
}
void pc_ring(ImVec2 a, ImVec2 b, ImU32 c, bool picked)
{
    const float s = plate::sc();
    if (picked)
        plate::dl()->AddRect({a.x - 6 * s, a.y - 6 * s}, {b.x + 6 * s, b.y + 6 * s}, c, 8 * s, 0, 4 * s);
    plate::dl()->AddRect({a.x - 2 * s, a.y - 2 * s}, {b.x + 2 * s, b.y + 2 * s}, picked ? kPcDark : c, 5 * s, 0, 4 * s);
}
/* The type's picture for assets that have no image of their own. */
void pc_glyph(pui::Icon icon, ImVec2 centre, float size, ImU32 color)
{
    const float s = plate::sc();
    pui::draw_icon(plate::dl(), icon, {centre.x, centre.y + 3 * s}, size, IM_COL32(0, 0, 0, 110));
    pui::draw_icon(plate::dl(), icon, centre, size, color);
}
/* Case frame with its latches; returns the foam. */
std::pair<ImVec2, ImVec2> pc_case(ImVec2 a, ImVec2 b)
{
    const float s = plate::sc();
    plate::fill(pc_cut({a.x, a.y + 6 * s}, {b.x, b.y + 6 * s}, 16 * s, 16 * s, 16 * s, 16 * s), IM_COL32(0, 0, 0, 70));
    plate::fill(pc_cut(a, b, 16 * s, 16 * s, 16 * s, 16 * s), kPcDark);
    plate::gradient(pc_cut(a, {b.x, a.y + 24 * s}, 16 * s, 16 * s, 0, 0), a, {b.x, a.y + 24 * s}, 180,
                    {{0, 0x34373c}, {1, 0x1d1e20}});
    const float latch = 96 * s, inset = (b.x - a.x) * .125f;
    for (const float x : {a.x + inset, b.x - inset - latch})
        plate::fill({{x, b.y - 10 * s}, {x + latch, b.y - 10 * s}, {x + latch - 10 * s, b.y}, {x + 10 * s, b.y}},
                    kPcAccent);
    const ImVec2 fa{a.x + 14 * s, a.y + 14 * s}, fb{b.x - 14 * s, b.y - 14 * s};
    plate::bone({fa, {fb.x, fa.y}, fb, {fa.x, fb.y}}, fa, fb);
    pc_foam_dots(fa, fb);
    pc_down(fa, {fb.x, fa.y + 10 * s}, IM_COL32(0, 0, 0, 70), IM_COL32(0, 0, 0, 0));
    return {fa, fb};
}
void pc_dashed(ImVec2 a, ImVec2 b, ImU32 c)
{
    const float s = plate::sc(), on = 9 * s, period = 15 * s, t = 2 * s;
    for (float x = a.x; x < b.x; x += period)
        for (const float y : {a.y, b.y - t})
            plate::fill({x, y}, {std::min(b.x, x + on), y + t}, c);
    for (float y = a.y; y < b.y; y += period)
        for (const float x : {a.x, b.x - t})
            plate::fill({x, y}, {x + t, std::min(b.y, y + on)}, c);
}
const char *pk_leaf(const char *path)
{
    const char *leaf = path;
    for (const char *c = path; *c; ++c)
        if ((*c == '/' || *c == '\\') && c[1])
            leaf = c + 1;
    return leaf;
}
/* Path in the given face, middle elided to the room there is. Returns true when it was shortened. */
bool pc_path(const plate::Type &type, ImVec2 p, float line, float maxX, ImU32 c, const char *path)
{
    char buffer[512];
    ImGui::PushFont(type.font, type.size);
    const char *shown = pk_mid(path, maxX - p.x, buffer, sizeof buffer);
    ImGui::PopFont();
    plate::text(type, p, line, c, shown);
    return shown != path;
}

/* ---- left column */
bool pc_nav(const char *id, ImVec2 a, float w, const char *label, int count, bool picked, pui::Tone tone, bool folder)
{
    const float s = plate::sc();
    const ImVec2 b{a.x + w, a.y + 38 * s};
    const bool hit = plate::area(id, a, b);
    if (!ImGui::IsItemVisible())
        return hit;
    const auto shape = plate::plate_shape(a, b, 10 * s);
    if (picked)
        plate::fill(shape, kPcAccent);
    else
        plate::bone(shape, a, b);
    if (!picked && ImGui::IsItemHovered())
        plate::fill(shape, IM_COL32(255, 255, 255, 70));
    if (tone == pui::Tone::Err || tone == pui::Tone::Warn)
        plate::fill(a, {a.x + 8 * s, b.y}, pc_tone(tone));
    float x = a.x + 16 * s;
    if (folder)
    {
        pui::draw_icon(plate::dl(), pui::Icon::ChevronRight, {x + 5 * s, a.y + 19 * s}, 13 * s, plate::kInkDim);
        x += 18 * s;
    }
    const auto number = pc_type(plate::Face::Saira, 18);
    const std::string n = std::to_string(count);
    const float nx = b.x - 16 * s - plate::width(number, n);
    plate::text(number, {nx, a.y}, 38 * s, plate::kInk, n);
    if (pc_path(pc_type(plate::Face::Semi, 18), {x, a.y}, 38 * s, nx - 10 * s, plate::kInk, label) &&
        ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", label);
    return hit;
}
void pk_tree()
{
    auto &u = pk();
    const float s = plate::sc();
    const ImVec2 o = ImGui::GetWindowPos(), size = ImGui::GetWindowSize(), end{o.x + size.x, o.y + size.y};
    const bool idle = worker == nullptr;
    pc_steel(o, end);
    plate::fill({end.x - 3 * s, o.y}, end, plate::rgb(0x23272a));
    const float x = o.x + 16 * s, w = std::max(60 * s, size.x - 35 * s);
    float y = o.y + 6 * s;
    /* heading and Add files */
    {
        const float bw = plate::button_width("Add files", false);
        plate::text_within(pc_type(plate::Face::Saira, 20), {x, y}, 44 * s, x + w - bw - 8 * s, plate::kWhite,
                           "Asset root");
        if (plate::button("add-files", "Add files", {x + w - bw, y + 4 * s}, kPcGhost, idle))
            pk_add();
        RSR_TUT_TARGET_N("kit.button.", "Add files");
        RSR_TUT_CONTROL_N("kit.section.", "ASSET ROOT");
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("Add asset files or a RePak manifest. Nothing is copied.");
        y += 48 * s;
    }
    /* the asset root itself */
    {
        const char *path = pk_str(state, "assetsDir");
        const ImVec2 a{x, y}, b{x + w, y + 36 * s};
        if (plate::area("root-path", a, b, idle))
        {
            auto p = pick(true, false, false);
            if (!p.empty())
            {
                set(state, "assetsDir", p[0]);
                ++structRev;
                run("validate");
            }
        }
        plate::fill(a, b, ImGui::IsItemHovered() ? plate::rgb(0x3a4046) : kPcWell, 4 * s);
        pui::draw_icon(plate::dl(), pui::Icon::Folder, {x + 18 * s, y + 18 * s}, 17 * s, kPcAccent);
        pc_path(pc_type(plate::Face::Mono, 16), {x + 36 * s, y}, 36 * s, b.x - 8 * s,
                *path ? plate::kSideText : plate::kSideDim, *path ? path : "Choose the asset root");
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s\nClick to choose another asset root. Nothing is moved or copied.",
                              *path ? path : "No asset root");
        y += 42 * s;
    }
    ImGui::SetCursorScreenPos({x, y});
    pui::search_field("##pk-filter", u.filter, int(sizeof u.filter), "Filter", nullptr, w);
    y = ImGui::GetItemRectMax().y + 8 * s;

    const float bay = 104 * s, bayY = end.y - 16 * s - bay;
    ImGui::SetCursorScreenPos({x, y});
    ImGui::BeginChild("pk-tree-list", {w, std::max(60 * s, bayY - 12 * s - y)});
    {
        const float lw = ImGui::GetContentRegionAvail().x;
        ImVec2 p = ImGui::GetCursorScreenPos();
        if (pc_nav("##all", p, lw, "All assets", int(u.rows.size()), u.folder < 0, pui::Tone::Ok, false))
        {
            u.folder = -1;
            u.folderPath.clear();
        }
        RSR_TUT_CONTROL("repackage.folder_all");
        p.y += 42 * s;
        for (int i = 0; i < int(u.folders.size()); ++i)
        {
            auto &f = u.folders[i];
            if (!f.shown)
                continue;
            ImGui::PushID(i);
            if (pc_nav("##f", p, lw, f.path.c_str(), f.count, u.folder == i, f.tone, true))
            {
                u.folder = i;
                u.folderPath = f.path;
            }
            RSR_TUT_CONTROL_N("repackage.folder.", f.path.c_str());
            ImGui::PopID();
            p.y += 42 * s;
        }
        /* asset files under the root that the manifest does not list */
        p.y += 6 * s;
        const bool scanning = u.scan && !u.scan->done;
        if (plate::area("##missing", p, {p.x + lw, p.y + 36 * s}))
            u.missingOpen = !u.missingOpen;
        RSR_TUT_CONTROL("repackage.disk");
        if (ImGui::IsItemHovered())
            plate::fill(p, {p.x + lw, p.y + 36 * s}, IM_COL32(255, 255, 255, 24), 4 * s);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("Asset files under the asset root that are not in this manifest.");
        {
            const auto heading = pc_type(plate::Face::Saira, 18);
            const std::string n = std::to_string(u.missing.size());
            const float nx = p.x + lw - 4 * s - plate::width(heading, n);
            pui::draw_icon(plate::dl(), u.missingOpen ? pui::Icon::ChevronDown : pui::Icon::ChevronRight,
                           {p.x + 7 * s, p.y + 18 * s}, 13 * s, plate::kWhite);
            plate::text_within(heading, {p.x + 20 * s, p.y}, 36 * s, nx - 8 * s, plate::kWhite,
                               scanning ? "Scanning asset root" : "On disk, not in manifest");
            plate::text(heading, {nx, p.y}, 36 * s, plate::kWhite, n);
        }
        p.y += 40 * s;
        if (u.missingOpen)
        {
            float bx = p.x;
            if (!u.missing.empty())
            {
                const std::string all = "Add all " + std::to_string(u.missing.size());
                if (plate::button("add-all", all, p, kPcGhost, idle))
                    run("add", std::vector<std::string>(u.missing));
                bx += plate::button_width(all, false) + 8 * s;
            }
            if (plate::button("rescan", "Rescan", {bx, p.y}, kPcGhost, !scanning))
                pk_rescan();
            p.y += 42 * s;
            const auto name = pc_type(plate::Face::Body, 17);
            const float pitch = 48 * s;
            ImGui::SetCursorScreenPos(p);
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
            ImGuiListClipper clip;
            clip.Begin(int(u.missing.size()), pitch);
            int add = -1;
            while (clip.Step())
                for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
                {
                    const ImVec2 a{p.x, p.y + pitch * float(i)}, b{a.x + lw, a.y + 44 * s};
                    ImGui::PushID(i);
                    plate::fill(a, b, kPcWell, 4 * s);
                    const ImVec2 ka{b.x - 38 * s, a.y + 6 * s}, kb{b.x - 6 * s, a.y + 38 * s};
                    if (plate::area("add", ka, kb, idle))
                        add = i;
                    RSR_TUT_CONTROL_N("repackage.disk.add.", pk_leaf(u.missingLabel[i].c_str()));
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                        ImGui::SetTooltip("Add to manifest");
                    plate::fill(ka, kb, ImGui::IsItemHovered() ? kPcAccent : plate::rgb(0x474d52), 4 * s);
                    pui::draw_icon(plate::dl(), pui::Icon::Plus, {ka.x + 16 * s, ka.y + 16 * s}, 16 * s,
                                   ImGui::IsItemHovered() ? plate::rgb(0x241a05) : plate::kWhite);
                    pc_path(name, {a.x + 12 * s, a.y}, 44 * s, ka.x - 8 * s, plate::kSideText,
                            u.missingLabel[i].c_str());
                    if (ImGui::IsMouseHoveringRect(a, {ka.x, b.y}) && ImGui::IsWindowHovered())
                        ImGui::SetTooltip("%s", u.missing[i].c_str());
                    ImGui::SetCursorScreenPos({p.x, p.y + pitch * float(i)});
                    ImGui::Dummy({lw, pitch});
                    ImGui::PopID();
                }
            ImGui::PopStyleVar();
            if (add >= 0)
                run("add", std::vector<std::string>{u.missing[add]});
        }
        else
        {
            ImGui::SetCursorScreenPos(p);
            ImGui::Dummy({1, 1});
        }
    }
    ImGui::EndChild();
    /* loading bay */
    {
        const ImVec2 a{x, bayY}, b{x + w, bayY + bay};
        if (plate::area("bay", a, b, idle))
            pk_add();
        RSR_TUT_TARGET("repackage.drop");
        const bool hot = pui::drag_active() || ImGui::IsItemHovered();
        plate::fill(a, b, hot ? plate::rgb(0xffd26b, 60) : IM_COL32(0, 0, 0, 40));
        pc_dashed(a, b, hot ? kPcAccent : plate::rgb(0xe6e1d3, 0xa0));
        const ImU32 c = hot ? kPcHover : plate::rgb(0xe6e1d3);
        pui::draw_icon(plate::dl(), pui::Icon::Download, {(a.x + b.x) * .5f, a.y + 36 * s}, 30 * s, c);
        const auto label = pc_type(plate::Face::Semi, 18);
        const std::string words = "Drop files or folders";
        plate::text_within(label, {std::max(a.x + 6 * s, (a.x + b.x - plate::width(label, words)) * .5f), a.y + 62 * s},
                           24 * s, b.x - 6 * s, c, words);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal) && !pui::drag_active())
            ImGui::SetTooltip("Drop files, folders or a RePak manifest anywhere on RePackage. Nothing is copied.\n"
                              "Click to choose files.");
    }
}

/* ---- the case */
void pk_card_menu(const PkRow &r)
{
    if (pk_tutorial().active && !pk_tutorial().menu.empty() && pk_tutorial().menu == r.name)
    {
        ImGui::OpenPopup("ctx");
        pk_tutorial().menu.clear();
    }
    if (ImGui::BeginPopupContextItem("ctx"))
    {
        if (ImGui::IsWindowAppearing())
            RSR_TUT_EVENT("repackage.asset_menu_opened");
        if (!selectedRows.contains(rowId(r.index)))
            selectRow(r.index, false, false);
        if (ImGui::MenuItem("Reveal source file", nullptr, false, !r.source.empty()))
            pk_reveal(r.source);
        if (ImGui::MenuItem("Copy asset path", nullptr, false, !r.path.empty()))
            ImGui::SetClipboardText(r.path.c_str());
        ImGui::Separator();
        if (ImGui::MenuItem("Remove from manifest", "Del", false, !worker))
            pk().removeAfterList = true;
        RSR_TUT_TARGET_WINDOW("repackage.asset_menu");
        ImGui::EndPopup();
    }
}
/* Places every visible asset of the given type (all types when null) in a case w wide. The shelf of a type comes from
   pk_types: models lead, what belongs to them stands beside them while it fits, the rest fills rows of equal cells. */
void pk_case_layout(PkCase &c, float w, const PkType *only)
{
    auto &u = pk();
    const float s = plate::sc(), gap = 12 * s, head = 30 * s, words = 46 * s;
    c.width = w;
    c.scale = s;
    c.rev = u.visibleSerial;
    c.only = only;
    c.cells.clear();
    c.height = 0;
    struct Group
    {
        const PkType *type;
        ImU32 color;
        std::vector<int> rows, gaps;
        int count() const
        {
            return int(rows.size() + gaps.size());
        }
    };
    std::vector<Group> groups;
    auto group = [&](const PkType *type, ImU32 color) -> Group & {
        for (auto &g : groups)
            if (g.type == type)
                return g;
        return groups.emplace_back(Group{type, color, {}, {}});
    };
    for (const int i : u.visible)
        if (!only || u.rows[i].type == only)
            group(u.rows[i].type, u.rows[i].color).rows.push_back(i);
    for (const int i : u.visibleGaps)
        if (!only || u.gaps[i].type == only)
            group(u.gaps[i].type, u.gaps[i].color).gaps.push_back(i);
    std::stable_sort(groups.begin(), groups.end(),
                     [](const Group &a, const Group &b) { return pk_order(a.type) < pk_order(b.type); });

    const auto columns_in = [&](float room) { return std::max(1, int((room + gap) / (136 * s + gap))); };
    const auto picture = [&](const Group &g, float cell) {
        return g.type->shelf == PkShelf::Square ? cell : (g.type->shelf == PkShelf::Side ? 112 : 60) * s;
    };
    const auto place = [&](const Group &g, float x, float y, int columns, float cell, float tall, bool lead) {
        PkCell h{};
        h.kind = PkCell::Heading;
        h.type = g.type;
        h.color = g.color;
        h.count = g.count();
        h.at = {x, y};
        h.size = {cell * float(columns) + gap * float(columns - 1), 28 * s};
        c.cells.push_back(h);
        for (int k = 0; k < g.count(); ++k)
        {
            PkCell e{};
            const bool row = k < int(g.rows.size());
            e.kind = row ? PkCell::Asset : PkCell::Missing;
            e.index = row ? g.rows[k] : g.gaps[k - int(g.rows.size())];
            e.type = g.type;
            e.color = g.color;
            e.lead = lead;
            e.at = {x + (cell + gap) * float(k % columns), y + head + (tall + words + gap) * float(k / columns)};
            e.size = {cell, tall};
            c.cells.push_back(e);
        }
        return y + head + std::ceil(float(g.count()) / float(columns)) * (tall + words + gap) + 4 * s;
    };
    const int columns = columns_in(w);
    const float cell = std::floor((w - gap * float(columns - 1)) / float(columns));
    float y = 0;
    std::vector<char> done(groups.size(), 0);
    const auto stands_beside = [](const Group &g) {
        return g.type->shelf != PkShelf::Lead && g.type->shelf != PkShelf::Square;
    };
    const bool sides = std::any_of(groups.begin(), groups.end(), stands_beside);
    for (size_t i = 0; i < groups.size(); ++i)
    {
        if (groups[i].type->shelf != PkShelf::Lead)
            continue;
        done[i] = 1;
        const bool beside = !only && sides && w > 720 * s;
        const float sideW = 288 * s, space = 28 * s, room = beside ? w - sideW - space : w;
        const int n = groups[i].count(), across = n == 1 ? 1 : std::max(2, int((room + gap) / (300 * s + gap)));
        const float one = std::floor((room - gap * float(across - 1)) / float(across));
        const float bottom = place(groups[i], 0, y, across, one, (n == 1 ? 292 : 200) * s, true);
        float side = y;
        if (beside)
            for (size_t k = 0; k < groups.size(); ++k)
            {
                if (done[k] || !stands_beside(groups[k]))
                    continue;
                const float half = std::floor((sideW - gap) * .5f), tall = picture(groups[k], half);
                const float needs = head + std::ceil(float(groups[k].count()) / 2) * (tall + words + gap) + 4 * s;
                if (side + needs > bottom + 8 * s)
                    continue;
                side = place(groups[k], w - sideW, side, 2, half, tall, false);
                done[k] = 1;
            }
        y = std::max(bottom, side);
    }
    /* small groups of the same height share a row */
    int column = 0;
    float rowEnd = y, rowTall = 0;
    for (size_t i = 0; i < groups.size(); ++i)
    {
        if (done[i])
            continue;
        const int n = groups[i].count(), wide = std::min(n, columns);
        const float tall = picture(groups[i], cell);
        if (column && (column + wide > columns || n > columns || tall != rowTall))
        {
            y = rowEnd;
            column = 0;
        }
        rowEnd = std::max(rowEnd, place(groups[i], (cell + gap) * float(column), y, wide, cell, tall, false));
        rowTall = tall;
        column += wide;
        if (column >= columns)
        {
            y = rowEnd;
            column = 0;
        }
    }
    c.height = std::max(y, rowEnd);
}
/* The image that stands for a row: its own, or for an asset without one the first texture it links to. */
const PkRow *pk_picture(const PkRow &r)
{
    auto &u = pk();
    if (r.texture)
        return &r;
    if (r.type->shelf == PkShelf::Side)
        for (const auto &link : r.links)
            if (link.row >= 0 && link.row < int(u.rows.size()) && u.rows[link.row].texture)
                return &u.rows[link.row];
    return nullptr;
}
pui::ThumbResult pk_thumb(const PkRow &r, float edge)
{
    if (!r.keyed)
    {
        r.key = pui::thumb_key_file(path_utf8(r.source));
        r.keyed = true;
    }
    return pui::thumbnail(
        r.key,
        [&] {
            pui::ThumbSource source;
            source.file = path_utf8(r.source);
            return source;
        },
        edge > float(pui::thumb_side(pui::ThumbSize::Small)) ? pui::ThumbSize::Large : pui::ThumbSize::Small);
}
/* Picture of an asset inside a..b; returns the source size when it is known. */
std::pair<unsigned, unsigned> pk_draw_picture(const PkRow &r, ImVec2 a, ImVec2 b, float glyph)
{
    const ImVec2 mid{(a.x + b.x) * .5f, (a.y + b.y) * .5f};
    if (const auto *image = pk_picture(r))
    {
        const float edge = std::min(b.x - a.x, b.y - a.y);
        const auto t = pk_thumb(*image, edge);
        if (t.ready)
        {
            plate::dl()->AddImage(t.texture, {mid.x - edge * .5f, mid.y - edge * .5f},
                                  {mid.x + edge * .5f, mid.y + edge * .5f});
            return image == &r ? std::pair{t.width, t.height} : std::pair{0u, 0u};
        }
    }
    pc_glyph(r.type->icon, mid, glyph, r.color);
    return {0, 0};
}
void pk_case_cells(PkCase &c)
{
    auto &u = pk();
    const float s = plate::sc();
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const auto heading = pc_type(plate::Face::Saira, 19), name = pc_type(plate::Face::Semi, 16),
               fine = pc_type(plate::Face::Body, 16), body = pc_type(plate::Face::Body, 18);
    const float lo = ImGui::GetWindowPos().y, hi = lo + ImGui::GetWindowSize().y;
    const bool follow = u.caseShown != selected;
    u.caseShown = selected;
    for (const auto &e : c.cells)
    {
        const ImVec2 a{o.x + e.at.x, o.y + e.at.y}, b{a.x + e.size.x, a.y + e.size.y};
        const bool shown = b.y + 60 * s >= lo && a.y - 12 * s <= hi;
        if (e.kind == PkCell::Asset && follow && u.rows[e.index].index == selected &&
            (b.y + 46 * s > hi || a.y < lo))
            ImGui::SetScrollY(std::max(0.f, ImGui::GetScrollY() + a.y - lo - 40 * s));
        if (!shown)
            continue;
        if (e.kind == PkCell::Heading)
        {
            plate::fill({a.x, a.y + 5 * s}, {a.x + 8 * s, a.y + 23 * s}, e.color);
            const std::string count = std::to_string(e.count);
            const float cw = plate::width(heading, count), tw = plate::width(heading, e.type->plural);
            const float nx = std::min(a.x + 16 * s + tw + 8 * s, b.x - cw);
            plate::text_within(heading, {a.x + 16 * s, a.y}, 28 * s, nx - 4 * s, plate::kInk, e.type->plural);
            plate::text(heading, {nx, a.y}, 28 * s, kPcQuiet, count);
            continue;
        }
        const ImVec2 hitEnd{b.x, b.y + 46 * s};
        if (e.kind == PkCell::Missing)
        {
            const auto &g = u.gaps[e.index];
            ImGui::PushID(-1 - e.index);
            plate::area("gap", a, hitEnd);
            plate::fill({a.x, a.y + 2 * s}, {b.x, b.y + 2 * s}, plate::kWhite, 4 * s);
            plate::fill(a, b, plate::rgb(0x26292c), 4 * s);
            plate::stripes({a.x + s, a.y + s}, {b.x - s, b.y - s}, 10, 20, plate::rgb(0x303539), true);
            const auto face = pc_type(plate::Face::Saira, 17);
            const char *word = g.onDisk ? "Not added" : "Missing";
            plate::text(face, {(a.x + b.x - plate::width(face, word)) * .5f, a.y}, e.size.y, plate::rgb(0xffb3a5), word);
            plate::dl()->AddCircleFilled({a.x + 5 * s, b.y + 15 * s}, 5 * s, pc_tone(pui::Tone::Warn));
            plate::text_within(name, {a.x + 16 * s, b.y + 4 * s}, 22 * s, b.x, plate::kInk, g.name);
            plate::text(fine, {a.x, b.y + 25 * s}, 20 * s, plate::kInkDim,
                        std::to_string(g.users.size()) + (g.users.size() == 1 ? " link" : " links"));
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("%s\n%s", g.path.c_str(),
                                  g.onDisk ? "Linked and on disk, but not in this package. Find companions adds it."
                                           : "Linked, but not found under the asset root.");
            ImGui::PopID();
            continue;
        }
        auto &r = u.rows[e.index];
        ImGui::PushID(r.index);
        const bool clicked = plate::area("card", a, hitEnd);
        RSR_TUT_CONTROL_N("repackage.asset.", r.name.c_str());
        const bool hovered = ImGui::IsItemHovered(), focused = ImGui::IsItemFocused() && ImGui::GetIO().NavVisible;
        const bool chosen = selectedRows.contains(rowId(r.index)), bad = r.tone == pui::Tone::Err;
        if (chosen || bad)
            pc_ring(a, b, chosen ? kPcAccent : kPcBad, chosen);
        pc_floor(a, b);
        if (hovered || focused)
            plate::fill(a, b, IM_COL32(255, 255, 255, 22), 4 * s);
        const float inset = 8 * s;
        std::pair<unsigned, unsigned> pixels{};
        if (e.lead)
        {
            const float half = std::min(e.size.x * .5f, e.size.y * 1.1f);
            pk_draw_picture(r, {a.x + inset, a.y + inset}, {a.x + half - inset, b.y - inset}, e.size.y * .5f);
            float ty = a.y + e.size.y * .5f - 13 * s * float(r.facts.size());
            for (const auto &fact : r.facts)
            {
                plate::text_within(body, {a.x + half + 4 * s, ty}, 26 * s, b.x - inset, plate::rgb(0xe6e1d3), fact);
                ty += 26 * s;
            }
        }
        else
            pixels = pk_draw_picture(r, {a.x + inset, a.y + inset}, {b.x - inset, b.y - inset},
                                     std::min(e.size.y - 2 * inset, 56 * s));
        plate::dl()->AddCircleFilled({a.x + 5 * s, b.y + 15 * s}, 5 * s, pc_tone(r.tone));
        plate::text_within(name, {a.x + 16 * s, b.y + 4 * s}, 22 * s, b.x, plate::kInk, r.name);
        char line[96];
        if (!r.exists)
            std::snprintf(line, sizeof line, "Source file missing");
        else if (pixels.first)
            std::snprintf(line, sizeof line, "%u x %u, %s", pixels.first, pixels.second, r.sizeText);
        else
            std::snprintf(line, sizeof line, "%s", r.sizeText);
        plate::text_within(fine, {a.x, b.y + 25 * s}, 20 * s, b.x, bad ? plate::rgb(0xa8321f) : plate::kInkDim, line);
        if (clicked)
            selectRow(r.index, ImGui::GetIO().KeyCtrl, ImGui::GetIO().KeyShift);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        {
            char tl[96];
            pk_type_label(r, tl, sizeof tl);
            ImGui::SetTooltip("%s\n%s", r.path.empty() ? r.source.c_str() : r.path.c_str(), tl);
        }
        pk_card_menu(r);
        ImGui::PopID();
    }
    ImGui::SetCursorScreenPos(o);
    ImGui::Dummy({std::max(1.f, c.width), std::max(1.f, c.height)});
}
/* What a drop would do: one empty cut-out per dragged file, and where they go. */
void pk_drop_cells(float w, float h)
{
    auto &u = pk();
    const float s = plate::sc(), gap = 12 * s;
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const unsigned count = pui::os_drag_count();
    const std::string destination = u.folder >= 0            ? u.folderPath
                                    : *pk_str(state, "name") ? get(state, "name")
                                                             : std::string("the manifest");
    const std::string words =
        (count ? "Release to add " + std::to_string(count) + (count == 1 ? " file to " : " files to ")
               : std::string("Release to add files to ")) +
        destination;
    pc_path(pc_type(plate::Face::Saira, 34), o, 48 * s, o.x + w, plate::kInk, words.c_str());
    plate::text_within(pc_type(plate::Face::Body, 18), {o.x, o.y + 48 * s}, 28 * s, o.x + w, plate::kInkDim,
                       "Everything they link to in the asset root is added with them.");
    const int columns = std::max(1, int((w + gap) / (136 * s + gap)));
    const float cell = std::floor((w - gap * float(columns - 1)) / float(columns)), top = 92 * s;
    for (unsigned i = 0; i < std::max(1u, count); ++i)
    {
        const ImVec2 a{o.x + (cell + gap) * float(int(i) % columns), o.y + top + (cell + gap) * float(int(i) / columns)};
        if (a.y > o.y + h)
            break;
        const ImVec2 b{a.x + cell, a.y + cell};
        pc_floor(a, b);
        pc_ring(a, b, kPcAccent, true);
        pui::draw_icon(plate::dl(), pui::Icon::Download, {(a.x + b.x) * .5f, (a.y + b.y) * .5f}, 40 * s, kPcAccent);
    }
}
void pk_table(float width, float height)
{
    auto &u = pk();
    const float s = plate::sc();
    const auto head = pc_type(plate::Face::Saira, 17), body = pc_type(plate::Face::Semi, 16),
               mono = pc_type(plate::Face::Mono, 16);
    enum Column
    {
        State,
        Type,
        Format,
        FileVersion,
        OutputVersion,
        AssetPath,
        SourceFile,
        Columns
    };
    ImGui::PushStyleColor(ImGuiCol_TableHeaderBg, kPcDark);
    ImGui::PushStyleColor(ImGuiCol_TableRowBg, IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_TableRowBgAlt, plate::rgb(0x1d1e20, 0x12));
    ImGui::PushStyleColor(ImGuiCol_TableBorderLight, plate::rgb(0x1d1e20, 0x30));
    ImGui::PushStyleColor(ImGuiCol_TableBorderStrong, kPcDark);
    ImGui::PushStyleColor(ImGuiCol_Text, plate::kInk);
    ImGui::PushStyleColor(ImGuiCol_Header, kPcAccent);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, plate::rgb(0xf0bd4a, 0x70));
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, kPcAccent);
    ImGui::PushFont(body.font, body.size);
    const float line = ImGui::GetTextLineHeight();
    const float rowPad = std::max(2 * s, (36 * s - line) * .5f);
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, {8 * s, rowPad});
    if (ImGui::BeginTable("assets-case", Columns,
                          ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable |
                              ImGuiTableFlags_Reorderable | ImGuiTableFlags_Hideable | ImGuiTableFlags_ScrollY,
                          ImVec2(width, height)))
    {
        const auto fit = [&](const char *words, const char *title) {
            return std::max(ImGui::CalcTextSize(words).x, plate::width(head, title)) + 20 * s;
        };
        ImGui::TableSetupColumn("##state",
                                ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize |
                                    ImGuiTableColumnFlags_NoReorder | ImGuiTableColumnFlags_NoHide,
                                12 * s);
        ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, fit("Anim recording", "Type"));
        ImGui::TableSetupColumn("File format", ImGuiTableColumnFlags_WidthFixed, fit("Material JSON", "File format"));
        ImGui::TableSetupColumn("File version", ImGuiTableColumnFlags_WidthFixed, fit("", "File version"));
        ImGui::TableSetupColumn("Output version", ImGuiTableColumnFlags_WidthFixed, fit("", "Output version"));
        ImGui::TableSetupColumn("Asset path", ImGuiTableColumnFlags_WidthStretch, 3);
        ImGui::TableSetupColumn("Source file", ImGuiTableColumnFlags_WidthStretch, 2);
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::PushFont(head.font, head.size);
        ImGui::PushStyleColor(ImGuiCol_Text, plate::kWhite);
        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, {8 * s, std::max(2 * s, (52 * s - head.size) * .5f)});
        ImGui::TableHeadersRow();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
        ImGui::PopFont();
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Drag headers to reorder; right-click to show or hide. Drag dividers to resize; "
                              "double-click to fit. Layout is saved.");
        ImGuiListClipper clipper;
        clipper.Begin(int(u.visible.size()));
        while (clipper.Step())
            for (int k = clipper.DisplayStart; k < clipper.DisplayEnd; ++k)
            {
                auto &r = u.rows[u.visible[k]];
                const int i = r.index;
                const auto &e = state["entries"][i];
                ImGui::PushID(i);
                ImGui::TableNextRow();
                const bool chosen = selectedRows.contains(rowId(i));
                if (chosen)
                    ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, kPcAccent);
                const bool inspected = e.HasMember("inspection") && e["inspection"].IsObject();
                const char *cells[Columns] = {
                    "",
                    r.type->label,
                    inspected ? pk_str(e["inspection"], "file_format") : "Checking...",
                    inspected ? pk_str(e["inspection"], "file_version_label") : "Checking...",
                    inspected ? pk_str(e["inspection"], "version_label") : "Checking...",
                    pk_str(e, "_path"),
                    pk_str(e, "source")};
                bool selectionDrawn = false;
                for (int display = 0; display < Columns; ++display)
                {
                    const int col = ImGui::GetCurrentTable()->DisplayOrderToIndex[display];
                    if (!ImGui::TableSetColumnIndex(col))
                        continue;
                    const ImVec2 at = ImGui::GetCursorScreenPos();
                    if (!selectionDrawn)
                    {
                        if (ImGui::Selectable("##row", chosen,
                                              ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap))
                            selectRow(i, ImGui::GetIO().KeyCtrl, ImGui::GetIO().KeyShift);
                        RSR_TUT_CONTROL_N("repackage.asset.", r.name.c_str());
                        selectionDrawn = true;
                        pk_card_menu(r);
                        ImGui::SetCursorScreenPos(at);
                    }
                    if (col == State)
                    {
                        plate::dl()->AddCircleFilled({at.x + 5 * s, at.y + line * .5f}, 5 * s, pc_tone(r.tone));
                        continue;
                    }
                    if (col == Type)
                        plate::dl()->AddRectFilled({at.x, at.y}, {at.x + 5 * s, at.y + line}, r.color);
                    if (col == Type)
                        ImGui::SetCursorScreenPos({at.x + 12 * s, at.y});
                    if (col >= AssetPath)
                        ImGui::PushFont(mono.font, mono.size);
                    char shortCell[512];
                    const char *shown =
                        pk_mid(cells[col], ImGui::GetContentRegionAvail().x, shortCell, sizeof shortCell);
                    ImGui::TextUnformatted(shown);
                    if (col >= AssetPath)
                        ImGui::PopFont();
                    if (ImGui::IsItemHovered())
                    {
                        const char *note = col == FileVersion && inspected ? pk_str(e["inspection"], "file_version_note")
                                           : col == OutputVersion && inspected
                                               ? pk_str(e["inspection"], "version_note")
                                           : col == Format
                                               ? "Standalone format outside the RPAK, identified from supported file "
                                                 "structure."
                                               : "";
                        if (shown != cells[col] || col >= AssetPath)
                            note = cells[col];
                        if (*note)
                        {
                            ImGui::PushStyleColor(ImGuiCol_Text, pui::tok().text);
                            ImGui::SetTooltip("%s", note);
                            ImGui::PopStyleColor();
                        }
                    }
                }
                ImGui::PopID();
            }
        ImGui::EndTable();
    }
    ImGui::PopStyleVar();
    ImGui::PopFont();
    ImGui::PopStyleColor(9);
}
/* The case and what is in it: cut-outs or the table. `only` keeps it to the assets of one type. */
void pk_case_view(PkCase &c, ImVec2 a, ImVec2 b, const PkType *only)
{
    auto &u = pk();
    const float s = plate::sc();
    const auto [fa, fb] = pc_case(a, b);
    const bool drop = pui::drag_active(), table = u.view == 1 && !drop;
    const float pad = table ? 0 : 20 * s;
    ImGui::SetCursorScreenPos({fa.x + pad, fa.y + (table ? 0 : 6 * s)});
    const ImVec2 size{std::max(40.f, fb.x - fa.x - pad - (table ? 0 : 6 * s)),
                      std::max(40.f, fb.y - fa.y - (table ? 0 : 12 * s))};
    ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, plate::rgb(0x1d1e20, 0x70));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered, plate::rgb(0x1d1e20, 0xa0));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive, plate::rgb(0x1d1e20, 0xc0));
    ImGui::BeginChild("pk-list", size, ImGuiChildFlags_None, table ? ImGuiWindowFlags_NoScrollbar : 0);
    if (table)
        pk_table(size.x, size.y);
    else
    {
        /* room for the selection ring and for the scrollbar, so the layout does not depend on either */
        const float ring = 8 * s, w = std::max(60 * s, size.x - ring - ImGui::GetStyle().ScrollbarSize - 8 * s);
        ImGui::SetCursorScreenPos({ImGui::GetCursorScreenPos().x + ring, ImGui::GetCursorScreenPos().y + 6 * s});
        if (drop)
            pk_drop_cells(w, size.y);
        else if (u.visible.empty() && u.visibleGaps.empty())
        {
            const ImVec2 at = ImGui::GetCursorScreenPos();
            plate::text(pc_type(plate::Face::Saira, 24), at, 40 * s, plate::kInk, "Nothing matches the filter");
        }
        else
        {
            if (c.width != w || c.scale != s || c.rev != u.visibleSerial || c.only != only)
                pk_case_layout(c, w, only);
            pk_case_cells(c);
        }
    }
    RSR_TUT_TARGET_WINDOW("repackage.panel.list");
    ImGui::EndChild();
    ImGui::PopStyleColor(4);
}
const PkRow *pk_active()
{
    auto &u = pk();
    /* rows are built in manifest order, one per entry */
    return selected >= 0 && selected < int(u.rows.size()) ? &u.rows[selected] : nullptr;
}
void pk_preview(const PkRow &r, float height)
{
    auto &u = pk();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, plate::rgb(0x17191d));
    ImGui::BeginChild("pk-preview", {0, height}, ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (u.texFor != selected || u.texRev != structRev)
    {
        u.texFor = selected;
        u.texRev = structRev;
        u.texName = r.name;
        u.tex.key = pui::thumb_key_file(path_utf8(r.source));
        u.tex.source = pui::ThumbSource{};
        u.tex.source.file = path_utf8(r.source);
        u.tex.source.label = r.path;
        u.tex.name = u.texName.c_str();
    }
    pui::packing_texture_inspector(u.tex);
    RSR_TUT_TARGET_WINDOW("repackage.panel.preview");
    ImGui::EndChild();
    ImGui::PopStyleColor();
}

/* ---- start page */
#include "modules/RePackage/repackage_start.inl"

/* ---- last build: the files of the newest build, read from disk */
void pk_last_build(ImVec2 a, ImVec2 b)
{
    auto &u = pk();
    const auto &build = u.build;
    const float s = plate::sc();
    pc_steel(a, b);
    ImGui::SetCursorScreenPos({a.x + 14 * s, a.y + 16 * s});
    ImGui::BeginChild("pk-built", {b.x - a.x - 28 * s, b.y - a.y - 32 * s});
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x, h = ImGui::GetContentRegionAvail().y;
    /* lid */
    const float lidH = std::clamp(h * .34f, 210 * s, 330 * s);
    const ImVec2 la{o.x, o.y}, lb{o.x + w, o.y + lidH};
    plate::gradient(pc_cut(la, lb, 20 * s, 20 * s, 0, 0), la, lb, 165, {{0, 0x5a6065}, {.45f, 0x34383c}, {1, 0x24272a}});
    {
        const auto inner = pc_cut({la.x + 16 * s, la.y + 16 * s}, {lb.x - 16 * s, lb.y - 28 * s}, 14 * s, 14 * s, 0, 0);
        plate::dl()->AddPolyline(inner.data(), int(inner.size()), IM_COL32(255, 255, 255, 36), ImDrawFlags_Closed, 2 * s);
        plate::fill({la.x, lb.y - 12 * s}, lb, kPcDark);
        const float x = la.x + 44 * s, end = lb.x - 40 * s;
        float y = la.y + (lidH - 12 * s - 176 * s) * .5f;
        plate::text_within(pc_type(plate::Face::Stencil, 64), {x, y}, 76 * s, end, plate::rgb(0xf1ede1), build.name);
        y += 80 * s;
        const std::string what = std::to_string(build.assets) + (build.assets == 1 ? " asset, RPAK v" : " assets, RPAK v") +
                                 std::to_string(build.version) + " for " + pk_target_name(build.version);
        plate::text_within(pc_type(plate::Face::Saira, 24), {x, y}, 34 * s, end, plate::kWhite, what);
        y += 34 * s;
        const std::string wrote = std::to_string(build.files.size()) +
                                  (build.files.size() == 1 ? " file written, exit code " : " files written, exit code ") +
                                  std::to_string(build.exitCode);
        plate::text_within(pc_type(plate::Face::Body, 19), {x, y}, 28 * s, end, plate::rgb(0xc9ced4), wrote);
        y += 30 * s;
        pc_path(pc_type(plate::Face::Mono, 16), {x, y}, 26 * s, end, plate::rgb(0xc9ced4), build.folder.c_str());
    }
    /* tray with one card per file */
    const float gap = 12 * s, pad = 24 * s, inner = w - 2 * pad, cardH = 204 * s;
    const int n = std::max(1, int(build.files.size()));
    const int columns = std::clamp(int((inner + gap) / (250 * s + gap)), 1, n), lines = (n + columns - 1) / columns;
    const float cw = std::floor((inner - gap * float(columns - 1)) / float(columns));
    const ImVec2 ta{o.x, lb.y + 6 * s}, tb{o.x + w, ta.y + 44 * s + (cardH + gap) * float(lines) + 12 * s};
    plate::fill(pc_cut(ta, tb, 0, 0, 16 * s, 16 * s), kPcDark);
    for (const float x : {ta.x + w * .22f, ta.x + w * .78f - 72 * s})
    {
        const ImVec2 p{x, ta.y - 14 * s}, q{x + 72 * s, ta.y + 26 * s};
        plate::gradient({p, {q.x, p.y}, q, {p.x, q.y}}, p, q, 180, {{0, 0xffd26b}, {1, 0xb98722}});
        plate::fill({p.x + 10 * s, p.y + 18 * s}, {q.x - 10 * s, p.y + 21 * s}, IM_COL32(0, 0, 0, 80));
    }
    for (int i = 0; i < int(build.files.size()); ++i)
    {
        const auto &f = build.files[i];
        const ImVec2 p{ta.x + pad + (cw + gap) * float(i % columns), ta.y + 40 * s + (cardH + gap) * float(i / columns)},
            q{p.x + cw, p.y + cardH};
        ImGui::PushID(i);
        if (plate::area("file", p, q))
            pk_reveal(f.path);
        const bool hot = ImGui::IsItemHovered();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s\nClick to show it in Explorer.", f.path.c_str());
        plate::bone(plate::plate_shape(p, q, 14 * s, 14 * s), p, q);
        if (hot)
            plate::fill(plate::plate_shape(p, q, 14 * s, 14 * s), IM_COL32(255, 255, 255, 60));
        plate::fill({p, {q.x - 14 * s, p.y}, {q.x - 2 * s, p.y + 12 * s}, {p.x, p.y + 12 * s}}, kPcAccent);
        const float x = p.x + 18 * s, end = q.x - 12 * s;
        plate::text_within(pc_type(plate::Face::Saira, 24), {x, p.y + 24 * s}, 32 * s, end, plate::kInk, f.kind);
        plate::text_within(pc_type(plate::Face::Body, 17), {x, p.y + 56 * s}, 24 * s, end, plate::kInkDim, f.note);
        char size[32];
        pk_bytes(size, sizeof size, f.bytes);
        plate::text_within(pc_type(plate::Face::Stencil, 34), {x, p.y + 96 * s}, 44 * s, end, plate::kInk, size);
        pc_path(pc_type(plate::Face::Mono, 16), {x, p.y + 156 * s}, 24 * s, end, plate::kInk, f.name.c_str());
        ImGui::PopID();
    }
    /* the packer's own output */
    float y = tb.y + 16 * s;
    const auto log = pk_str(state, "buildLog");
    plate::text(pc_type(plate::Face::Saira, 22), {o.x, y}, 36 * s, plate::kWhite, "Build log");
    if (plate::button("copy-log", "Copy", {o.x + w - plate::button_width("Copy", false), y}, kPcInk, *log != 0))
        ImGui::SetClipboardText(log);
    y += 44 * s;
    const float logH = std::max(180 * s, o.y + h - y);
    ImGui::SetCursorScreenPos({o.x, y});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, plate::rgb(0x17191d));
    ImGui::BeginChild("built-log", {w, logH}, ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_HorizontalScrollbar);
    pui::push_font_mono();
    ImGui::TextUnformatted(*log ? log : "The packer wrote no output.");
    ImGui::Text("Exit code %d", build.exitCode);
    pui::pop_font();
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::EndChild();
}

/* ---- centre column */
void pk_centre()
{
    auto &u = pk();
    const float s = plate::sc();
    const bool empty = u.rows.empty();
    const ImVec2 o = ImGui::GetCursorScreenPos(), size = ImGui::GetContentRegionAvail(),
                 end{o.x + size.x, o.y + size.y};
    if (empty)
    {
        pk_start(o, end);
        return;
    }
    if (u.lastBuildOpen && (u.build.files.empty() || u.lastBuildAt != selected))
        u.lastBuildOpen = false;
    const bool built = u.lastBuildOpen;
    const PkRow *active = pk_active();
    const bool texture = active && active->texture && !built;
    /* bar */
    const float barH = 52 * s;
    {
        plate::fill(o, {end.x, o.y + barH}, kPcBar);
        const float cy = o.y + 8 * s;
        const std::string title = built ? "Last build" : u.folder >= 0 ? u.folderPath : "All assets";
        const float right = end.x - 14 * s - u.barRightW;
        const auto face = pc_type(plate::Face::Saira, 20);
        pc_path(face, {o.x + 16 * s, o.y}, barH, right - 12 * s, plate::kWhite, title.c_str());
        if (ImGui::IsMouseHoveringRect(o, {right - 12 * s, o.y + barH}) && ImGui::IsWindowHovered())
            ImGui::SetTooltip("%s\n%s", title.c_str(), u.gridCount);
        float x = right;
        const auto action = [&](const char *id, const char *label, const plate::Look &look, bool enabled) {
            const bool hit = plate::button(id, label, {x, cy}, look, enabled);
            x += plate::button_width(label, look.strong) + 8 * s;
            return hit;
        };
        if (built)
        {
            if (action("back", "Back to assets", kPcGhost, true))
                u.lastBuildOpen = false;
        }
        else
        {
            if (texture && action("back", "Back to the case", kPcGhost, true))
                pk_clear();
            if (action("companions", "Find companions", kPcGhost, worker == nullptr))
                pk_discover();
            RSR_TUT_CONTROL("repackage.find_companions");
            tip("Look for neighboring VG/PHY/uber files and RSON sidecars. Read model/rig relationships and explicit "
                "material references under the asset root. Missing references stay visible.");
            if (!u.build.files.empty() && action("last-build", "Last build", kPcGhost, true))
            {
                u.lastBuildOpen = true;
                u.lastBuildAt = selected;
            }
        }
        if (action("output", "Open output", kPcGhost, true))
            pk_open_output();
        RSR_TUT_TARGET("repackage.open_output");
        tip("Open the destination folder (selects the built RPAK when there is one).");
        if (!built)
        {
            static const char *const views[] = {"Case", "Table"};
            static const pui::Icon viewIcons[] = {pui::Icon::Grid, pui::Icon::List};
            ImGui::SetCursorScreenPos({x, o.y + (barH - pui::met().control_h) * .5f});
            pui::segmented("pk-view", &u.view, views, 2, viewIcons);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("Pictures in the case, or a table with file format, versions and paths");
            x = ImGui::GetItemRectMax().x;
        }
        else
            x -= 8 * s;
        u.barRightW = x - right;
        if (worker)
        {
            const float f = float(std::fmod(ImGui::GetTime() * .6, 1.0));
            plate::fill({o.x + size.x * std::max(0.f, f - .25f), o.y + barH - 3 * s}, {o.x + size.x * f, o.y + barH},
                        kPcAccent);
        }
    }
    const ImVec2 body{o.x, o.y + barH};
    if (built)
    {
        pk_last_build(body, end);
        return;
    }
    float top = body.y;
    if (texture)
    {
        const float total = end.y - body.y, bar = pui::pane_splitter_size();
        const float least = std::min(170 * s, total * .4f), most = std::max(least, total - 255 * s);
        const float list = pui::pane_extent("repackage.assets", std::min(318 * s, total * .4f), least, most);
        ImGui::SetCursorScreenPos(body);
        pk_preview(*active, std::max(40.f, total - list - bar));
        ImGui::SetCursorScreenPos({o.x, end.y - list - bar});
        pui::pane_bar("repackage.assets", pui::PaneSide::Bottom, size.x, bar);
        top = end.y - list;
    }
    pc_steel({o.x, top}, end);
    pk_case_view(texture ? u.caseStrip : u.caseMain, {o.x + 16 * s, top + 14 * s}, {end.x - 16 * s, end.y - 16 * s},
                 texture ? active->type : nullptr);
    if (u.removeAfterList)
    {
        u.removeAfterList = false;
        pk_remove();
        pk_rebuild();
        pk_rebuild_visible();
    }
}

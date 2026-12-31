// The lane and batch browser keeps source IDs independent of tree order.
struct LaneEntry
{
    String title, detail;
    Icon icon;
    int depth, source = -1;
    bool folder = false;
};
struct LaneCatalog
{
    std::vector<LaneEntry> sources, eventRows;
    String folder, count, eventCount, bankInfo, status, stockBank, stockInfo;
};
LaneCatalog laneExample;
void laneBrowser()
{
    using namespace ImGui;
    const bool console = studioConsole && tab != 4;
    const bool example = !laneExample.sources.empty();
    auto d = GetWindowDrawList();
    auto start = GetCursorScreenPos();
    const float width = GetContentRegionAvail().x;
    const ImU32 faint = IM_COL32(95, 91, 83, 255);
    const ImU32 raised = IM_COL32(27, 27, 31, 255);
    const auto root = GetWindowPos();
    const float full = width + GetStyle().WindowPadding.x * 2;
    d->AddRectFilled(root, {root.x + full, root.y + 2}, gold);
    float x = start.x + (console ? 6 : 4);
    const float room = width - (console ? 12 : 8);
    const char *titles[] = {"Audio", "Events", "Buses", console ? "Library" : "Banks"};
    // Equal tabs while the longest name fits in one; narrower than that, each is as wide as its name needs.
    float slot = std::floor(room / 4), longest = 0, names = 0;
    for (const char *title : titles)
    {
        longest = std::max(longest, CalcTextSize(title).x);
        names += CalcTextSize(title).x;
    }
    const bool equal = longest <= slot;
    d->AddRectFilled({x, start.y + 1}, {x + slot * 4, start.y + 25}, dark, 5);
    for (int j = 0; j < 4; ++j)
    {
        const Icon icons[] = {Icon::Wave, Icon::Play, Icon::Sliders, Icon::Project};
        auto title = titles[j];
        if (!equal)
            slot = std::max(1.f, CalcTextSize(title).x + (room - names) / 4);
        ImVec2 pos{x, start.y + 2};
        x += slot;
        SetCursorScreenPos(pos);
        if (InvisibleButton(title, {slot, 22}))
        {
            if (j == 3 && !console)
                drawer = Drawer::Banks;
            else
            {
                left = j;
                search.clear();
            }
        }
        if (!j || IsItemHovered())
            d->AddRectFilled(pos, GetItemRectMax(), !j ? gold : ui::tok().hover, 4);
        ImU32 color = !j ? dark : IsItemHovered() ? ink : muted;
        float textWidth = CalcTextSize(title).x;
        bool showIcon = slot >= textWidth + 18;
        if (showIcon)
            laneIcon(d, icons[j], {pos.x + (slot - textWidth) * .5f - 3, pos.y + 11}, color);
        labelAt({pos.x + (showIcon ? 16 : 0), pos.y}, slot - (showIcon ? 16 : 0), 22, title, color, .5f);
    }
    SetCursorScreenPos({start.x + (console ? 5 : 3), start.y + (console ? 38 : 34)});
    auto filter = GetCursorScreenPos();
    float filterWidth = full - 2 * (filter.x - root.x);
    d->AddRectFilled(filter, {filter.x + filterWidth, filter.y + 26}, IM_COL32(11, 11, 12, 255), 4);
    SetNextItemWidth(filterWidth - 28);
    PushStyleVar(ImGuiStyleVar_FramePadding, {23, 4});
    PushStyleColor(ImGuiCol_TextDisabled, ink);
    PushStyleColor(ImGuiCol_FrameBg, IM_COL32(11, 11, 12, 255));
    InputTextWithHint("##filter", console ? "Filter" : "Filter sources and events", &search);
    RSR_TUT_STRING("reaudition.sound.left.filter", &search);
    PopStyleColor(2);
    PopStyleVar();
    ui::draw_icon(d, Icon::Search, {filter.x + 12, filter.y + GetItemRectSize().y * .5f}, 12, muted);
    SetCursorScreenPos({start.x + width - 29, filter.y});
    bool showAdd = IsMouseHoveringRect(filter, {filter.x + width, filter.y + 28});
    auto add = GetCursorScreenPos();
    if (InvisibleButton("Add", {26, 26}))
        drawer = Drawer::Project;
    RSR_TUT_CONTROL("reaudition.sound.left.add");
    if (showAdd || IsItemFocused())
        ui::draw_icon(d, Icon::Plus, {add.x + 13, add.y + 13}, 14, IsItemHovered() ? gold : muted);
    SetItemTooltip("Add audio or open project. Right-click for Library and Banks.");
    if (BeginPopupContextItem("audio options"))
    {
        if (MenuItem("Library"))
        {
            left = 3;
            search.clear();
        }
        if (MenuItem("Banks"))
            drawer = Drawer::Banks;
        EndPopup();
    }
    SetCursorScreenPos({start.x, root.y + (console ? 78 : 72)});
    PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
    const float rowH = console ? 30.f : 26.f;
    auto row = [&](const LaneEntry &entry, bool current, bool open, bool event) {
        ImVec2 p{root.x + 1, GetCursorScreenPos().y};
        SetCursorScreenPos(p);
        bool pressed = InvisibleButton("row", {full, rowH});
        bool hover = IsItemHovered();
        bool leaf = !event && entry.source >= 0 && !entry.folder;
        float base = p.x + 10 + entry.depth * 16;
        float mid = p.y + rowH * .5f;
        bool check = leaf && GetIO().MousePos.x < base + 33;
        if (leaf && BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip))
        {
            SetDragDropPayload("RVSOUND", &entry.source, sizeof(entry.source));
            EndDragDropSource();
        }
        if (pressed && check)
        {
            auto &item = clips[entry.source];
            item.chosen = !item.chosen;
            pressed = false;
        }
        if (hover || current)
            d->AddRectFilled(p, {p.x + full, p.y + rowH}, current ? tint(gold, .15f) : ui::tok().hover);
        if (current)
            d->AddRectFilled(p, {p.x + 2, p.y + rowH}, gold);
        if (entry.folder)
            ui::draw_icon(d, open ? Icon::ChevronDown : Icon::ChevronRight, {base + 5, mid}, 10, faint);
        auto icon = entry.icon;
        if (hover && leaf)
        {
            icon = clips[entry.source].chosen ? Icon::Check : Icon::Plus;
            if (check)
                SetTooltip("Include in lanes and batch");
        }
        if (icon == Icon::Project && entry.depth == 0)
        {
            d->AddRect({base + 20, mid - 5}, {base + 31, mid + 4}, muted);
            d->AddLine({base + 20, mid - 2}, {base + 31, mid - 2}, muted);
        }
        else
            laneIcon(d, icon, {base + 25, mid}, current || (hover && check) ? gold : muted);
        float right = p.x + full - 10;
        ui::push_font_small();
        float badge = entry.detail.empty() ? 0 : CalcTextSize(entry.detail.c_str()).x + 2;
        labelAt({right - badge, p.y}, badge, rowH, entry.detail, faint, 1);
        ui::pop_font();
        float room = right - badge - base - 46;
        labelAt({base + 39, p.y}, room, rowH, entry.title, ink);
        float len = CalcTextSize(entry.title.c_str()).x;
        if (hover && !check && len > room)
            SetTooltip("%s", entry.title.c_str());
        if (current && entry.folder && len + 11 < room)
            d->AddCircleFilled({base + 48 + len, mid}, 3, gold);
        return pressed;
    };
    bool filtering = !search.empty();
    bool &bankOpen = sourceGroups.try_emplace("##bank", true).first->second;
    if (!filtering)
    {
        PushID("work unit");
        if (row({"Default Work Unit", "", Icon::Project, 0, -1, true}, false, sourcesOpen, false))
            sourcesOpen = !sourcesOpen;
        PopID();
        if (sourcesOpen)
        {
            PushID("bank");
            if (row({example        ? laneExample.folder
                     : bank.empty() ? "Audio sources"
                                    : bank,
                     example ? laneExample.count : std::to_string(clips.size()), Icon::Folder, 1, -1, true},
                    false, bankOpen, false))
                bankOpen = !bankOpen;
            PopID();
        }
    }
    String stem = clips.empty() ? String{} : takeStem(clips[clip].name);
    std::vector<LaneEntry> list;
    if (example && !filtering)
    {
        for (auto &entry : laneExample.sources)
            if (sourcesOpen && (entry.depth == 1 ||
                                (bankOpen && (entry.depth < 3 || sourceGroups.try_emplace(stem, true).first->second))))
                list.push_back(entry);
    }
    else if (filtering || (sourcesOpen && bankOpen))
    {
        std::map<String, std::vector<int>> groups;
        if (!filtering)
            for (int i = 0; i < int(clips.size()); ++i)
                if (auto key = takeStem(clips[i].name); !key.empty())
                    groups[key].push_back(i);
        auto append = [&](int i, int depth) {
            auto &it = clips[i];
            float seconds = it.end - it.start;
            if (auto found = native.overviews.find(it.asset); found != native.overviews.end())
                seconds = found->second.seconds;
            list.push_back({it.name, seconds > 0 ? number(seconds, "%.2f s") : "", Icon::Wave, depth, i});
        };
        for (int i = 0; i < int(clips.size()); ++i)
        {
            auto &name = clips[i].name;
            if (filtering)
            {
                if (matches(name, search))
                    append(i, 0);
                continue;
            }
            auto key = takeStem(name);
            auto group = groups.find(key);
            if (group == groups.end() || group->second.size() == 1)
            {
                append(i, 2);
                continue;
            }
            auto &members = group->second;
            if (members.front() != i)
                continue;
            list.push_back({key,
                            mode == 'w'   ? "Switch"
                            : mode == 'e' ? "Sequence"
                                          : "Random",
                            Icon::Sequence, 2, -1, true});
            if (sourceGroups.try_emplace(key, stem == key).first->second)
            {
                std::sort(members.begin(), members.end(), [&](int a, int b) { return clips[a].name < clips[b].name; });
                for (int id : members)
                    append(id, 3);
            }
        }
    }
    ImGuiListClipper rows;
    rows.Begin(int(list.size()), rowH);
    while (rows.Step())
        for (int j = rows.DisplayStart; j < rows.DisplayEnd; ++j)
        {
            auto &entry = list[j];
            bool active = entry.folder ? entry.title == stem : entry.source == clip && entry.depth != 3;
            bool open = entry.folder && sourceGroups.try_emplace(entry.title, active).first->second;
            PushID(j);
            if (row(entry, active, open, false))
            {
                if (entry.folder)
                    sourceGroups[entry.title] = !open;
                else if (entry.source >= 0)
                {
                    clip = entry.source;
                    eventPreview = false;
                    if (native.decode)
                        selectBankAudio(preview);
                    clips[clip].chosen = true;
                    tab = 1;
                    mix = false;
                }
            }
            PopID();
        }
    auto heading = [&](const char *name, const String &count) {
        ImVec2 p{root.x + 16, GetCursorScreenPos().y};
        Dummy({1, 34});
        ui::push_font_semibold();
        labelAt(p, width - 56, 34, name, muted);
        ui::pop_font();
        if (!count.empty())
        {
            float size = CalcTextSize(count.c_str()).x + 16;
            float right = root.x + full - 16;
            d->AddRectFilled({right - size, p.y + 7}, {right, p.y + 27}, raised, 10);
            labelAt({right - size, p.y}, size, 34, count, muted, .5f);
        }
    };
    String count = example ? laneExample.eventCount : std::to_string(events.size());
    bool &showEvents = sourceGroups.try_emplace("##events", true).first->second;
    PushID("events");
    if (console)
    {
        if (row({"Events", count, Icon::Folder, 0, -1, true}, false, showEvents, true))
            showEvents = !showEvents;
    }
    else
        heading("EVENTS", count);
    if (!console || showEvents || filtering)
    {
        int shown = 0;
        for (int i = 0; i < int(example ? laneExample.eventRows.size() : events.size()); ++i)
        {
            if (filtering && !matches(example ? laneExample.eventRows[i].title : events[i], search))
                continue;
            if (!filtering && ++shown > (console ? 3 : 6))
                break;
            LaneEntry item = example ? laneExample.eventRows[i] : LaneEntry{events[i], "", Icon::Play, 1, i};
            if (!example && actions.contains(i))
            {
                auto n = actions.at(i).size();
                item.detail = std::to_string(n) + (n == 1 ? " action" : " actions");
            }
            PushID(i);
            if (row(item, eventPreview && selected == item.source, false, true) && item.source >= 0 &&
                item.source < int(events.size()))
            {
                selected = item.source;
                chooseEvent();
                actionIndex = 0;
                if (eventsDecoded() && !missingEvent)
                    selectBankAudio(preview);
                tab = 0;
                mix = false;
            }
            PopID();
        }
    }
    PopID();
    if (!filtering && !console)
    {
        heading("BANKS", "");
        auto bankRow = [&](const String &title, const String &summary, const String &status, bool readOnly) {
            ImVec2 p{root.x + 1, GetCursorScreenPos().y};
            SetCursorScreenPos(p);
            if (InvisibleButton(title.c_str(), {full, 48}))
                drawer = Drawer::Banks;
            if (IsItemHovered())
                d->AddRectFilled(p, GetItemRectMax(), ui::tok().hover);
            laneIcon(d, Icon::Project, {p.x + 19, p.y + 24}, readOnly ? muted : gold);
            ui::push_font_small();
            float size = status.empty() ? 0 : CalcTextSize(status.c_str()).x + 16;
            float right = p.x + full - 12;
            d->AddRectFilled({right - size, p.y + 14}, {right, p.y + 34}, raised, 10);
            labelAt({right - size, p.y}, size, 48, status, readOnly ? muted : green, .5f);
            labelAt({p.x + 37, p.y + 24}, full - size - 45, 18, summary, muted);
            if (IsItemHovered())
                SetTooltip("%s", summary.c_str());
            ui::pop_font();
            labelAt({p.x + 37, p.y + 5}, full - size - 52, 20, title, ink);
        };
        if (!bank.empty())
            bankRow(bank,
                    example ? laneExample.bankInfo
                            : std::to_string(events.size()) + " events " + std::to_string(clips.size()) + " sources",
                    stock ? "Read only" : laneExample.status, stock);
        if (!laneExample.stockBank.empty())
            bankRow(laneExample.stockBank, laneExample.stockInfo, "Read only", true);
        bankRows();
    }
    PopStyleVar();
}

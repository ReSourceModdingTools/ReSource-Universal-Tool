// The Cheat Sheet window: a list of pages, and the tables of the page picked there. The contents come from
// map_cheat_sheet.hpp; this only draws them. Included inside map_editor_panels.cpp.
void open_cheat_sheet(State &s, std::string page)
{
    s.show_cheat_sheet = s.cheat_turn = true;
    if (!page.empty())
        s.cheat_page = std::move(page);
}
namespace cheat_sheet_ui
{
namespace sheet = rsr::map::cheat_sheet;
// The pages read from the installed game, read again when another game is chosen.
struct Reference
{
    std::filesystem::path game;
    std::future<std::vector<sheet::Page>> job;
    std::vector<sheet::Page> pages;
    std::string error;
    bool asked{};
    // Thousands of rows: what holds the text looked for is worked out once for each text.
    std::string find;
    std::map<const sheet::Page *, bool> found;
    std::map<const sheet::Table *, std::vector<const sheet::Row *>> rows;
};
Reference &reference()
{
    static Reference r;
    return r;
}
void update(Reference &r, bool opened)
{
    if (r.job.valid() && r.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        try
        {
            r.pages = r.job.get();
            r.found.clear();
            r.rows.clear();
            r.error.clear();
        }
        catch (const std::exception &e)
        {
            r.error = e.what();
        }
    if (!opened || r.job.valid())
        return;
    auto game = environment_game_folder();
    if (r.asked && r.game == game && r.error.empty())
        return;
    r.asked = true;
    r.game = game;
    r.job = std::async(std::launch::async, [game = std::move(game)] { return sheet::reference_pages(game); });
}
void look_for(Reference &r, const std::string &find)
{
    if (r.find == find)
        return;
    r.find = find;
    r.found.clear();
    r.rows.clear();
}
bool found(Reference &r, const sheet::Page &page)
{
    if (r.pages.empty() || &page < r.pages.data() || &page >= r.pages.data() + r.pages.size())
        return sheet::matching(page, r.find) > 0;
    const auto [it, fresh] = r.found.try_emplace(&page);
    if (fresh)
        it->second = sheet::matching(page, r.find) > 0;
    return it->second;
}
std::vector<const sheet::Row *> matching_rows(const sheet::Table &t, std::string_view find)
{
    std::vector<const sheet::Row *> rows;
    for (const auto &row : t.rows)
        if (sheet::matches(row, find))
            rows.push_back(&row);
    return rows;
}
void table(const sheet::Table &t, const std::vector<const sheet::Row *> &rows, std::string_view find)
{
    if (rows.empty() && !find.empty())
        return;
    if (!t.title.empty())
        ImGui::SeparatorText(t.title.c_str());
    if (rows.empty())
    {
        ImGui::TextWrapped("%s", t.missing.c_str());
        return;
    }
    if (t.columns.empty() || !ImGui::BeginTable(t.id.c_str(), int(t.columns.size()),
                                                ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable |
                                                    ImGuiTableFlags_BordersInnerV))
        return;
    for (const auto &column : t.columns)
        ImGui::TableSetupColumn(column.c_str());
    ImGui::TableHeadersRow();
    ImGuiListClipper clipper;
    clipper.Begin(int(rows.size()));
    while (clipper.Step())
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
        {
            ImGui::TableNextRow();
            for (const auto &cell : rows[std::size_t(i)]->cells)
            {
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(cell.c_str());
                // A cell too long for its column shows the rest when pointed at.
                if (ImGui::CalcTextSize(cell.c_str()).x > ImGui::GetContentRegionAvail().x)
                    ImGui::SetItemTooltip("%s", cell.c_str());
            }
        }
    ImGui::EndTable();
}
void page_list(State &s, Reference &r, const std::vector<const sheet::Page *> &pages)
{
    std::string_view topic;
    for (const auto *page : pages)
    {
        if (page->topic != topic)
            ImGui::SeparatorText((topic = page->topic).data());
        ImGui::PushID(page->id.c_str());
        // Pages without the text looked for stay in place, only dimmed.
        const bool dim = !r.find.empty() && !found(r, *page);
        if (dim)
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        if (ImGui::Selectable(page->title.c_str(), s.cheat_page == page->id))
            s.cheat_page = page->id;
        if (dim)
            ImGui::PopStyleColor();
        if (s.cheat_turn && s.cheat_page == page->id)
            ImGui::SetScrollHereY();
        ImGui::PopID();
    }
}
} // namespace cheat_sheet_ui
void draw_cheat_sheet(State &s)
{
    if (!s.show_cheat_sheet)
        return;
    if (s.cheat_turn)
    {
        ImGui::SetNextWindowCollapsed(false);
        ImGui::SetNextWindowFocus();
    }
    ImGui::SetNextWindowSize({studio_px(900), studio_px(650)}, ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Cheat Sheet", &s.show_cheat_sheet))
    {
        namespace sheet = rsr::map::cheat_sheet;
        auto &reference = cheat_sheet_ui::reference();
        cheat_sheet_ui::update(reference, s.cheat_turn || ImGui::IsWindowAppearing());
        // The shortcut pages always show the keys bound now.
        const auto shortcuts = sheet::shortcut_pages();
        std::vector<const sheet::Page *> pages;
        for (const auto *list : {&shortcuts, &std::as_const(reference.pages)})
            for (const auto &page : *list)
                pages.push_back(&page);
        if (s.cheat_page.empty() && !pages.empty())
            s.cheat_page = pages.front()->id;
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##find", "Find", &s.cheat_find);
        cheat_sheet_ui::look_for(reference, s.cheat_find);
        if (ImGui::BeginChild("pages", {studio_px(220), 0}, ImGuiChildFlags_ResizeX))
        {
            cheat_sheet_ui::page_list(s, reference, pages);
            if (reference.job.valid())
                ImGui::TextDisabled("Reading the game...");
            else if (!reference.error.empty())
                ImGui::TextWrapped("The game's files could not be read: %s", reference.error.c_str());
        }
        ImGui::EndChild();
        ImGui::SameLine();
        // Every page keeps its own scroll position.
        if (ImGui::BeginChild(("page-" + s.cheat_page).c_str()))
        {
            const auto page = std::find_if(pages.begin(), pages.end(),
                                           [&](const auto *p) { return p->id == s.cheat_page; });
            if (page != pages.end())
            {
                if (!s.cheat_find.empty() && !cheat_sheet_ui::found(reference, **page))
                    ImGui::TextDisabled("Not on this page");
                const bool bound_now = *page < shortcuts.data() + shortcuts.size() && *page >= shortcuts.data();
                for (const auto &t : (*page)->tables)
                {
                    if (bound_now)
                    {
                        cheat_sheet_ui::table(t, cheat_sheet_ui::matching_rows(t, s.cheat_find), s.cheat_find);
                        continue;
                    }
                    const auto [rows, fresh] = reference.rows.try_emplace(&t);
                    if (fresh)
                        rows->second = cheat_sheet_ui::matching_rows(t, s.cheat_find);
                    cheat_sheet_ui::table(t, rows->second, s.cheat_find);
                }
            }
        }
        ImGui::EndChild();
        s.cheat_turn = false;
    }
    ImGui::End();
}

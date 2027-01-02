#include "map_script_outliner.hpp"
#include "formats/map_compile_panel.hpp"
#include "formats/map_script_links.hpp"
#include "foundation/map_vpk_source.hpp"
#include "foundation/map_parallel.hpp"
#include "map_editor_internal.hpp"
#include <chrono>
#include <future>

namespace rsr::map_editor_detail::script_outliner
{
namespace links = rsr::map::script_links;
namespace
{
enum class Page
{
    None,
    Scripts,
    Sheets
};
struct Row
{
    enum Kind : unsigned char
    {
        Script,
        Section,
        Link,
        Note,
        Place,
        Object
    } kind;
    int script = -1, link = -1, item = -1; // script -1: connections between entities
    std::size_t count = 0;
};
struct Result
{
    std::shared_ptr<const links::Report> report;
    std::string error;
};
struct Runtime
{
    Page page = Page::None;
    const State *owner = nullptr;
    rsr::map::Task<Result> job;
    std::uint64_t job_revision = 0, revision = 0, generation = 0;
    std::string job_map, map, error;
    std::filesystem::path job_folder, folder;
    std::shared_ptr<const links::Report> report;
    bool stale_rows = true;

    char query[256]{};
    std::string row_query;
    bool problems = false;
    std::set<std::string> open; // script and section rows, by name
    std::string current;        // the link whose details show
    std::vector<Row> rows;

    int sheet = 0;
    bool duplicates = false, by_count = false, descending = false;
    std::vector<int> sheet_rows;
};
Runtime &runtime()
{
    static Runtime r;
    static const bool capture = [] { // --ui-capture ReBuild: RUT_CAPTURE_OUTLINER=scripts or sheets opens that page
        const auto wanted = rsr::env_setting_text("RUT_CAPTURE_OUTLINER");
        r.page = wanted == "scripts" ? Page::Scripts : wanted == "sheets" ? Page::Sheets : Page::None;
        return true;
    }();
    (void)capture;
    return r;
}
// Reads the scripts on a worker when the page is visible and something it depends on changed. A frame only compares.
void update(State &s)
{
    auto &r = runtime();
    if (r.owner != &s || r.generation != s.editor.load_generation())
    {
        r.owner = &s;
        r.generation = s.editor.load_generation();
        r.report = nullptr;
        r.revision = 0;
        r.current.clear();
        r.stale_rows = true;
    }
    if (r.job.valid() && r.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        auto done = r.job.get();
        r.error = std::move(done.error);
        r.report = std::move(done.report);
        r.revision = r.job_revision;
        r.map = r.job_map;
        r.folder = r.job_folder;
        r.stale_rows = true;
    }
    if (r.job.valid() || (r.report && ImGui::IsMouseDown(ImGuiMouseButton_Left)))
        return;
    const auto folder = rsr::map::watched_game_folder();
    const auto map = map_build_default_name(s.path);
    const auto revision = s.editor.revision();
    if ((r.report || !r.error.empty()) && r.map == map && r.folder == folder)
    {
        if (r.revision == revision)
            return;
        if (r.report && !links::changed_since(s.editor, r.revision))
        {
            r.revision = revision;
            return;
        }
    }
    r.job_revision = revision;
    r.job_map = map;
    r.job_folder = folder;
    r.job = rsr::map::map_async([document = s.editor.reader_snapshot(), map, folder]() -> Result {
        try
        {
            const auto game = links::game_index(folder);
            return {std::make_shared<const links::Report>(links::analyze(*document, map, game.get())), {}};
        }
        catch (const std::exception &e)
        {
            return {nullptr, e.what()};
        }
    });
}

void pick(State &s, const std::vector<ObjectId> &ids)
{
    // The report can be older than the last edit.
    std::vector<ObjectId> alive;
    std::unordered_set<ObjectId> seen;
    for (const auto id : ids)
        if (find_entity(s, id) && seen.insert(id).second)
            alive.push_back(id);
    if (alive.empty())
        return;
    const int page = s.authoring_page;
    activate_authoring(s, AuthoringMode::None);
    s.authoring_page = page;
    s.move_tool = true;
    s.trigger_preview = false;
    std::string error;
    if (!s.editor.select_many(alive, error))
    {
        s.status = error;
        return;
    }
    selection_changed(s);
    if (s.auto_focus)
        focus(s);
}
void go(State &s, const links::Place &p)
{
    entity_scripts_ui::open_script_at(s, p.document, p.file, p.script, p.first, p.last - p.first);
    focus_panel(s, MapPanel::Properties);
}
std::string count_text(std::size_t n, const char *one, const char *many)
{
    return std::to_string(n) + " " + (n == 1 ? one : many);
}
ImU32 state_color(links::State state)
{
    const auto &t = ui::tok();
    return state == links::State::Problem ? t.err : state == links::State::Found ? t.text : t.dim;
}
// One row of a list: background, left text with dim text after it, dim text on the right. True on a click.
struct RowLook
{
    float indent = 0;
    int arrow = -1; // 0 closed, 1 open
    bool bold = false, selected = false;
    ImU32 color = 0, right_color = 0;
};
bool list_row(const char *text, const char *detail, const char *right, const RowLook &look)
{
    const auto &t = ui::tok();
    const auto &m = ui::met();
    const float h = ImGui::GetFontSize() + m.space_s, w = std::max(1.f, ImGui::GetContentRegionAvail().x);
    const auto p = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton("row", {w, h});
    if (look.selected || ImGui::IsItemHovered())
        ImGui::GetWindowDrawList()->AddRectFilled(p, {p.x + w, p.y + h}, look.selected ? t.accent_soft : t.hover,
                                                  m.radius_s);
    float x = p.x + m.space_s + look.indent;
    if (look.arrow >= 0)
        studio_icon(look.arrow ? SI::Down : SI::Up, {x + m.space_s, p.y + h / 2}, m.space_l, t.dim);
    x += m.space_l;
    float end = p.x + w - m.space_s;
    if (right && *right)
    {
        const float rw = ImGui::CalcTextSize(right).x + 1;
        studio_text({end - rw, p.y}, rw, h, right, look.right_color ? look.right_color : t.dim);
        end -= rw + m.space_m;
    }
    if (look.bold)
        ui::push_font_semibold();
    const float tw = ImGui::CalcTextSize(text).x + 1;
    studio_text({x, p.y}, std::max(1.f, end - x), h, text, look.color ? look.color : t.text);
    if (look.bold)
        ui::pop_font();
    x += tw + m.space_s;
    if (detail && *detail && x + m.space_xl < end)
        studio_text({x, p.y}, end - x, h, detail, t.dim);
    return clicked;
}

const std::vector<links::Link> &links_of(const links::Report &r, int script)
{
    return script < 0 ? r.map : r.scripts[std::size_t(script)].links;
}
std::string script_key(const links::Report &r, int script)
{
    return script < 0 ? std::string("\nentities") : r.scripts[std::size_t(script)].name;
}
std::string link_key(const links::Report &r, int script, const links::Link &l)
{
    auto key = script_key(r, script) + "\n" + std::to_string(int(l.section)) + l.name + "\n" + l.action + "\n" + l.via +
               "\n" + l.note;
    if (script < 0 && !l.entities.empty())
        key += std::to_string(l.entities.front());
    return key;
}
std::string link_detail(const links::Link &l, int script)
{
    return script < 0 && !l.via.empty() ? l.action + " to " + l.via : l.action;
}
void build_rows(Runtime &r)
{
    r.stale_rows = false;
    r.row_query = r.query;
    r.rows.clear();
    const auto &report = *r.report;
    const bool filtering = r.problems || r.query[0];
    const auto script_rows = [&](int script) {
        const auto &all = links_of(report, script);
        const auto name = script < 0 ? std::string("Between entities") : report.scripts[std::size_t(script)].name;
        const bool named = r.query[0] && contains_text(name, r.query);
        std::vector<int> shown;
        for (int i = 0; i < int(all.size()); ++i)
        {
            const auto &l = all[std::size_t(i)];
            if (r.problems && l.state != links::State::Problem)
                continue;
            if (r.query[0] && !named && !contains_text(l.name, r.query) && !contains_text(l.via, r.query) &&
                !contains_text(l.action, r.query))
                continue;
            shown.push_back(i);
        }
        if (shown.empty() && ((filtering && !named) || r.problems || script < 0))
            return;
        r.rows.push_back({Row::Script, script, -1, -1, shown.size()});
        const auto key = script_key(report, script);
        if (!filtering && !r.open.contains(key))
            return;
        for (std::size_t at = 0; at < shown.size();)
        {
            const auto section = all[std::size_t(shown[at])].section;
            auto end = at;
            while (end < shown.size() && all[std::size_t(shown[end])].section == section)
                ++end;
            r.rows.push_back({Row::Section, script, -1, int(section), end - at});
            if (filtering || r.open.contains(key + "\n" + std::to_string(int(section))))
                for (auto i = at; i < end; ++i)
                {
                    const auto &l = all[std::size_t(shown[i])];
                    r.rows.push_back({Row::Link, script, shown[i], -1, 0});
                    const bool details = link_key(report, script, l) == r.current;
                    if (!l.note.empty() && (details || l.state == links::State::Problem))
                        r.rows.push_back({Row::Note, script, shown[i], -1, 0});
                    if (!details)
                        continue;
                    for (int n = 0; n < int(l.at.size() + l.others.size()); ++n)
                        r.rows.push_back({Row::Place, script, shown[i], n, 0});
                    for (int n = 0; n < int(l.entities.size()); ++n)
                        r.rows.push_back({Row::Object, script, shown[i], n, 0});
                }
            at = end;
        }
    };
    for (int i = 0; i < int(report.scripts.size()); ++i)
        script_rows(i);
    script_rows(-1);
}
void toggle(Runtime &r, const std::string &key)
{
    if (!r.open.erase(key))
        r.open.insert(key);
    r.stale_rows = true;
}
void draw_script_row(State &s, Runtime &r, const Row &row)
{
    const auto &report = *r.report;
    const auto &m = ui::met();
    const auto &t = ui::tok();
    const auto key = script_key(report, row.script);
    const bool filtering = r.problems || r.query[0];
    if (row.kind == Row::Script)
    {
        const auto *script = row.script < 0 ? nullptr : &report.scripts[std::size_t(row.script)];
        const auto problems = script ? script->problems : report.map_problems;
        const auto right = problems ? count_text(problems, "problem", "problems") : std::to_string(row.count);
        RowLook look{.arrow = filtering || r.open.contains(key), .bold = true, .right_color = problems ? t.err : 0};
        if (list_row(script ? script->name.c_str() : "Between entities",
                     script ? script->document < 0 ? "Game script" : script->realm.c_str() : "", right.c_str(), look))
            toggle(r, key);
        if (script)
        {
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s\n%s", script->name.c_str(),
                                  script->references_only ? "Loads on every map. Shows what it does with this map's entities."
                                                          : "Double-click to open the script");
            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                go(s, {script->document, script->file, script->name, 0, 0, 1});
        }
        return;
    }
    if (row.kind == Row::Section)
    {
        const auto section_key = key + "\n" + std::to_string(row.item);
        if (list_row(links::section_title(links::Section(row.item)), "", std::to_string(row.count).c_str(),
                     {.indent = m.space_l, .arrow = filtering || r.open.contains(section_key)}))
            toggle(r, section_key);
        return;
    }
    const auto &l = links_of(report, row.script)[std::size_t(row.link)];
    if (row.kind == Row::Link)
    {
        std::string right;
        if (!l.at.empty())
            right = "line " + std::to_string(l.at.front().line) +
                    (l.at.size() > 1 ? " +" + std::to_string(l.at.size() - 1) : "");
        else if (l.entities.size() > 1 && row.script >= 0)
            right = count_text(l.entities.size(), "entity", "entities");
        const auto link = link_key(report, row.script, l);
        const auto detail = link_detail(l, row.script);
        if (list_row(l.name.c_str(), detail.c_str(), right.c_str(),
                     {.indent = 2 * m.space_l, .selected = link == r.current, .color = state_color(l.state)}))
        {
            r.current = link;
            r.stale_rows = true;
            if (!l.entities.empty())
                pick(s, row.script < 0 ? std::vector<ObjectId>{l.entities.front()} : l.entities);
            else if (!l.at.empty())
                go(s, l.at.front());
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s\n%s%s%s", l.name.c_str(), detail.c_str(), l.note.empty() ? "" : "\n", l.note.c_str());
        return;
    }
    const float indent = 3 * m.space_l;
    if (row.kind == Row::Note)
    {
        list_row(l.note.c_str(), "", "", {.indent = indent, .color = l.state == links::State::Problem ? t.err : t.dim});
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", l.note.c_str());
    }
    else if (row.kind == Row::Place)
    {
        const auto n = std::size_t(row.item);
        const auto &p = n < l.at.size() ? l.at[n] : l.others[n - l.at.size()];
        if (list_row(p.script.c_str(), "", ("line " + std::to_string(p.line)).c_str(), {.indent = indent}))
            go(s, p);
    }
    else
    {
        const auto id = l.entities[std::size_t(row.item)];
        const auto *e = find_entity(s, id);
        auto name = e ? e->property("targetname") : std::string();
        if (e && name.empty())
            name = e->property("script_name");
        if (list_row(e ? e->property("classname").c_str() : "Deleted entity", name.c_str(), std::to_string(id).c_str(),
                     {.indent = indent, .selected = e && std::ranges::find(s.editor.selection(), id) !=
                                                             s.editor.selection().end()}))
            pick(s, {id});
    }
}
template <class F> void clipped(std::size_t count, F row)
{
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
    ImGuiListClipper clipper;
    clipper.Begin(int(count), ImGui::GetFontSize() + ui::met().space_s);
    while (clipper.Step())
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
        {
            ImGui::PushID(i);
            row(std::size_t(i));
            ImGui::PopID();
        }
    ImGui::PopStyleVar();
}
void scripts_page(State &s, Runtime &r)
{
    const auto &m = ui::met();
    ui::search_field("##script-links-filter", r.query, sizeof(r.query), "Filter scripts and names");
    if (!r.report)
        return;
    auto problems = r.report->map_problems;
    for (const auto &script : r.report->scripts)
        problems += script.problems;
    if (studio_button("problems", (problems ? "Problems " + std::to_string(problems) : std::string("Problems")).c_str(),
                      SI::None, SS::Chip, r.problems, 0, "Show only names that lead nowhere", m.chip_h))
    {
        r.problems = !r.problems;
        r.stale_rows = true;
    }
    if (!r.report->game_scripts)
        ImGui::TextWrapped("%s", ("Names from the game's scripts are not checked. " +
                                  rsr::map::game_folder_missing_text()).c_str());
    if (s.scene_open > 0)
        for (int i = -1; i < int(r.report->scripts.size()); ++i)
        {
            const auto key = script_key(*r.report, i);
            r.open.insert(key);
            for (int section = 0; section < int(links::Section::Count); ++section)
                r.open.insert(key + "\n" + std::to_string(section));
        }
    else if (s.scene_open < 0)
        r.open.clear();
    if (s.scene_open || r.row_query != r.query)
        r.stale_rows = true;
    s.scene_open = 0;
    if (r.stale_rows)
        build_rows(r);
    if (ImGui::BeginChild("script-links"))
    {
        if (r.rows.empty())
            ImGui::TextDisabled("%s", r.problems ? "No problems found" : r.query[0] ? "No matches" : "This map has no scripts");
        // A click can change the rows; they are rebuilt next frame, so the list stays whole while it draws.
        clipped(r.rows.size(), [&](std::size_t i) { draw_script_row(s, r, r.rows[i]); });
    }
    ImGui::EndChild();
}
void sheets_page(State &s, Runtime &r)
{
    const auto &m = ui::met();
    ui::search_field("##sheet-filter", r.query, sizeof(r.query), "Filter names");
    constexpr const char *names[] = {"Classnames", "Targetnames", "Script names", "Game classes"};
    constexpr const char *tips[] = {"Classes of the entities in this map", "Targetnames in this map",
                                    "Script names in this map", "Every class the game offers"};
    for (int i = 0; i < 4; ++i)
    {
        if (i)
            studio_next(studio_width(names[i]), 4);
        if (studio_button(names[i], names[i], SI::None, SS::Chip, r.sheet == i, 0, tips[i], m.chip_h))
        {
            r.sheet = i;
            r.stale_rows = true;
        }
    }
    if (!r.report)
        return;
    const auto &report = *r.report;
    const auto &sheet = r.sheet == 0   ? report.classnames
                        : r.sheet == 1 ? report.targetnames
                        : r.sheet == 2 ? report.script_names
                                       : report.game_classes;
    const bool can_repeat = r.sheet == 1 || r.sheet == 2;
    const auto sort_button = [&](const char *id, const char *label, bool count) {
        const bool active = r.by_count == count;
        if (studio_button(id, label, active ? (r.descending ? SI::Down : SI::Up) : SI::None, SS::Flat, false, 0,
                          active ? "Reverse the order" : "Sort by this column", m.chip_h))
        {
            r.descending = active ? !r.descending : count;
            r.by_count = count;
            r.stale_rows = true;
        }
    };
    sort_button("sort-name", "Name", false);
    studio_next(studio_width("Count", SI::Down), 4);
    sort_button("sort-count", "Count", true);
    if (can_repeat)
    {
        studio_next(studio_width("Duplicates"), 4);
        if (studio_button("duplicates", "Duplicates", SI::None, SS::Chip, r.duplicates, 0,
                          "Show only names that several entities have", m.chip_h))
        {
            r.duplicates = !r.duplicates;
            r.stale_rows = true;
        }
    }
    if (r.stale_rows || r.row_query != r.query)
    {
        r.stale_rows = false;
        r.row_query = r.query;
        r.sheet_rows.clear();
        for (int i = 0; i < int(sheet.size()); ++i)
        {
            const auto &row = sheet[std::size_t(i)];
            if ((can_repeat && r.duplicates && row.entities.size() < 2) ||
                (r.query[0] && !contains_text(row.name, r.query) && !contains_text(row.detail, r.query)))
                continue;
            r.sheet_rows.push_back(i);
        }
        if (r.by_count)
            std::ranges::stable_sort(r.sheet_rows, [&](int a, int b) {
                const auto x = sheet[std::size_t(a)].entities.size(), y = sheet[std::size_t(b)].entities.size();
                return r.descending ? x > y : x < y;
            });
        else if (r.descending)
            std::ranges::reverse(r.sheet_rows);
    }
    if (ImGui::BeginChild("sheet-rows"))
    {
        if (r.sheet_rows.empty())
            ImGui::TextDisabled("%s", r.query[0] || (can_repeat && r.duplicates) ? "No matches" : "None in this map");
        clipped(r.sheet_rows.size(), [&](std::size_t i) {
            const auto &row = sheet[std::size_t(r.sheet_rows[i])];
            const bool repeated = can_repeat && row.entities.size() > 1;
            if (list_row(row.name.c_str(), row.detail.c_str(), std::to_string(row.entities.size()).c_str(),
                         {.color = row.entities.empty() ? ui::tok().dim : 0,
                          .right_color = repeated ? ui::tok().warn : 0}))
            {
                if (row.entities.empty())
                    s.status = "No " + row.name + " is placed in the map.";
                else
                    pick(s, row.entities);
            }
            if (ImGui::IsItemHovered() && !row.detail.empty())
                ImGui::SetTooltip("%s\n%s", row.name.c_str(), row.detail.c_str());
            if (ImGui::BeginPopupContextItem("name"))
            {
                if (studio_button("copy", "Copy name"))
                {
                    ImGui::SetClipboardText(row.name.c_str());
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
            }
        });
    }
    ImGui::EndChild();
}
} // namespace

bool shown()
{
    return runtime().page != Page::None;
}
void close()
{
    runtime().page = Page::None;
}
void tabs(State &, bool outliner)
{
    auto &r = runtime();
    if (outliner && studio_button("outline", "Outliner", SI::None, SS::Tab, !shown()))
        close();
    const auto tab = [&](const char *id, const char *label, Page page, const char *tip) {
        studio_next(studio_width(label));
        if (studio_button(id, label, SI::None, SS::Tab, r.page == page, 0, tip) && r.page != page)
        {
            r.page = page;
            r.query[0] = 0;
            r.stale_rows = true;
        }
    };
    tab("scripts", "Scripts", Page::Scripts, "What the map's scripts are connected to");
    tab("sheets", "Sheets", Page::Sheets, "Lists of classnames, targetnames and script names");
}
bool draw(State &s)
{
    auto &r = runtime();
    if (r.page == Page::None)
        return false;
    ImGui::PushID("script-outliner");
    update(s);
    if (!r.error.empty())
        ImGui::TextWrapped("%s", r.error.c_str());
    if (r.page == Page::Scripts)
        scripts_page(s, r);
    else
        sheets_page(s, r);
    if (!r.report && r.job.valid())
        ImGui::TextDisabled("Reading the scripts...");
    ImGui::PopID();
    return true;
}
}

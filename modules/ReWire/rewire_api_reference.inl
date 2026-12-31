// Script API page and the editor's completion, signature line and hover text. Included inside sqre_ui after
// rewire_file_checks.inl.
namespace refs
{
struct ApiPage
{
    char filter[256]{};
    int side = 0;
    std::string key;
    int keySide = -1;
    std::shared_ptr<const api::Catalog> of;
    std::vector<std::size_t> hits;
    std::size_t selected = SIZE_MAX;
};
ApiPage &api_page()
{
    static ApiPage p;
    return p;
}
constexpr unsigned kSideOf[] = {api::side_all, api::side_server, api::side_client, api::side_ui};

ImU32 api_color(const api::Entry &e)
{
    const auto &t = ui::tok();
    return e.kind == "constant" ? t.accent : e.kind == "class" ? t.ok : t.text;
}
std::string where_text(const api::Entry &e)
{
    const auto sides = api::side_text(e.sides);
    return e.owner.empty() ? sides : sides.empty() ? e.owner : e.owner + "  " + sides;
}
class WorkspaceAssist final : public rsr::CodeAssist
{
  public:
    std::string language;
    std::shared_ptr<const api::Catalog> scripts;
    std::shared_ptr<const con::Catalog> console;
    con::Options options;

    std::vector<rsr::CodeAssistItem> complete(std::string_view text, std::size_t cursor, std::size_t &first) override
    {
        std::vector<rsr::CodeAssistItem> out;
        if (!cursor)
            return out;
        const auto add = [&](std::string_view name, std::size_t id, ImU32 color) {
            if (out.empty() || out.back().label != name) // 1 row per name; the other sides show in the hover text
                out.push_back({std::string(name), std::string(name), id, color});
        };
        if (language == "squirrel")
        {
            const auto w = api::word_at(text, cursor - 1);
            if (!w || w->defined)
                return out;
            first = w->first;
            for (const auto i : scripts->starting(text.substr(first, cursor - first), w->member))
                add(scripts->entries[i].name, i, api_color(scripts->entries[i]));
        }
        else if (language == "cfg")
        {
            const auto *name = name_at(text, cursor);
            if (!name || cursor <= name->first)
                return out;
            first = name->first;
            const auto prefix = lower_ascii(std::string(text.substr(first, cursor - first)));
            for (std::size_t i = 0; i < console->rows.size(); ++i)
                if (!console->rows[i].hidden && lower_ascii(console->rows[i].name).starts_with(prefix))
                    add(console->rows[i].name, i, ui::tok().text);
        }
        if (out.size() == 1 && out.front().label == text.substr(first, cursor - first))
            out.clear(); // already written in full
        return out;
    }
    std::string detail(const rsr::CodeAssistItem &item) override
    {
        if (language == "cfg")
        {
            const auto &r = console->rows[item.id];
            return r.command ? "command" : con::state(r, options).value.value_or(std::string());
        }
        const auto &e = scripts->entries[item.id];
        return e.owner.empty() ? api::signature(e).text : e.owner + "  " + api::signature(e).text;
    }
    std::string signature(std::string_view text, std::size_t cursor, std::size_t &first, std::size_t &last) override
    {
        if (language != "squirrel")
            return {};
        const auto call = api::call_at(text, cursor);
        if (!call)
            return {};
        const auto *e = pick_entry(text.substr(call->function.first, call->function.last - call->function.first),
                                   call->function.member);
        if (!e)
            return {};
        auto s = api::signature(*e);
        if (!s.params.empty() && (call->argument < s.params.size() || e->variadic))
            std::tie(first, last) = s.params[std::min(call->argument, s.params.size() - 1)];
        return s.text;
    }
    std::string hover(std::string_view text, std::size_t offset) override
    {
        std::string out;
        const auto line = [&](const std::string &s) {
            if (!s.empty())
                out += (out.empty() ? "" : "\n") + s;
        };
        if (language == "cfg")
        {
            if (const auto *name = name_at(text, offset))
                for (const auto i : console->named(text.substr(name->first, name->last - name->first)))
                {
                    const auto &r = console->rows[i];
                    line(row_text(r));
                    line(r.help);
                }
            return out;
        }
        if (language != "squirrel")
            return out;
        const auto w = api::word_at(text, offset);
        if (!w)
            return out;
        for (const auto i : scripts->named(text.substr(w->first, w->last - w->first)))
        {
            const auto &e = scripts->entries[i];
            if ((e.kind == "method") != w->member)
                continue;
            line(api::signature(e).text);
            line(where_text(e));
            line(e.help);
            line(api::stub_text(e));
        }
        return out;
    }
    std::string row_text(const con::Row &r) const
    {
        const auto s = con::state(r, options);
        auto out = r.name;
        if (s.value)
            out += "  default " + (s.value->empty() ? "\"\"" : *s.value);
        for (const auto &f : s.flags)
            out += "  " + f;
        return out;
    }

  private:
    std::vector<con::Command> commands_;
    std::string commandsOf_;
    const con::Argument *name_at(std::string_view text, std::size_t offset)
    {
        if (commandsOf_ != text)
        {
            commandsOf_ = text;
            commands_ = con::commands(text);
        }
        for (const auto &c : commands_)
            if (const auto &n = c.arguments.front(); offset >= n.first && offset <= n.last)
                return &n;
        return nullptr;
    }
    const api::Entry *pick_entry(std::string_view name, bool member) const
    {
        const api::Entry *best = nullptr;
        for (const auto i : scripts->named(name))
            if (const auto &e = scripts->entries[i]; (e.kind == "method") == member && e.kind != "constant")
                if (!best || (best->types_only && !e.types_only)) // prefer the row that names its parameters
                    best = &e;
        return best;
    }
};
rsr::CodeAssist *assist_for(const Open &d)
{
    static WorkspaceAssist a;
    const auto &s = store();
    a.language = language_of(d.doc.path);
    if (a.language != "squirrel" && a.language != "cfg")
        return nullptr;
    a.scripts = s.index.scripts;
    a.console = s.index.console;
    a.options = s.options;
    return &a;
}
void find_in_scripts(Ui &u, const std::string &name)
{
    u.wsQuery = name;
    u.wsOptions = {};
    u.wsOptions.match_case = u.wsOptions.whole_word = true;
    u.searchStale = true;
    u.searchDue = 0;
    u.side = 1;
}
void api_detail(Ui &u, const api::Entry &e)
{
    ui::push_font_mono();
    ImGui::TextWrapped("%s", api::signature(e).text.c_str());
    ui::pop_font();
    if (const auto where = where_text(e); !where.empty())
        ImGui::TextDisabled("%s", where.c_str());
    if (!e.parent.empty())
        ImGui::TextDisabled("Based on %s", e.parent.c_str());
    if (!e.value.empty())
        ImGui::TextWrapped("Value %s", e.value.c_str());
    if (!e.help.empty())
        ImGui::TextWrapped("%s", e.help.c_str());
    if (e.types_only && !e.params.empty())
        ImGui::TextWrapped("The game names only the types of these parameters");
    if (const auto stub = api::stub_text(e); !stub.empty())
        ui::hint_box(stub.c_str(), Tone::Warn, ui::Icon::Warning);
    ImGui::TextDisabled("%s", e.origin == "game"     ? "Built into the game"
                              : e.origin == "sdk"    ? "Added by the SDK"
                              : e.origin == "plugin" ? "Added by a plugin"
                                                     : "Script function");
    auto *d = active(u);
    const bool can = d && inside(u, d->doc.path) && language_of(d->doc.path) == "squirrel";
    if (e.kind != "class")
    {
        ImGui::BeginDisabled(!can);
        if (ui::link_button(e.kind == "constant" ? "Insert##api" : "Insert call##api"))
        {
            const auto a = d->editor.selection_first, b = d->editor.selection_last;
            edit_text(*d, b > a ? a : d->editor.cursor, b > a ? b : d->editor.cursor, api::call_text(e));
        }
        ImGui::EndDisabled();
        if (!can)
            ui::item_tooltip("Open a script of this folder first");
        ImGui::SameLine();
    }
    if (ui::link_button("Find in scripts##api"))
        find_in_scripts(u, e.name);
    if (e.line && !e.path.empty())
    {
        ImGui::SameLine();
        if (ui::link_button("Go to definition##api"))
            if (auto *o = open_file(u, e.path))
                jump(*o, offset_of(o->doc.text, int(e.line), 1), 0, true);
    }
}
void api_pane(Ui &u)
{
    auto &p = api_page();
    const auto catalog = store().index.scripts;
    ui::search_field("##api-filter", p.filter, int(sizeof p.filter), "Find a function, method or constant", nullptr,
                     ImGui::GetContentRegionAvail().x);
    static const char *const sides[] = {"All", "SERVER", "CLIENT", "UI"};
    ImGui::SetNextItemWidth(-1);
    ui::segmented("##api-side", &p.side, sides, 4);
    if (p.of != catalog || p.key != p.filter || p.keySide != p.side)
    {
        if (p.of != catalog)
            p.selected = SIZE_MAX;
        p.of = catalog;
        p.key = p.filter;
        p.keySide = p.side;
        p.hits = catalog->search(p.key, kSideOf[p.side]);
    }
    if (store().indexing.valid() && catalog->entries.empty())
        ImGui::TextDisabled("Reading the names");
    else if (!catalog->game)
        missing_table("script_api_build.py", api::game_table_folder(),
                      "the functions of the SDK, the plugins and the scripts of this folder.");
    problems_of(catalog->problems);
    if (p.hits.empty() && !catalog->entries.empty())
        ImGui::TextWrapped("%s", p.side ? "Nothing matches. Choose All above to look in every VM."
                                        : "Nothing matches. Type part of a name, for example the word after a dot.");
    else
        ImGui::TextDisabled("%zu %s", p.hits.size(), p.hits.size() == 1 ? "name" : "names");
    const auto avail = ImGui::GetContentRegionAvail().y;
    ImGui::BeginChild("##api-list", {0, std::floor(avail * .6f)}); // fixed share, so a selection moves no rows
    ImGuiListClipper clip;
    clip.Begin(int(p.hits.size()));
    while (clip.Step())
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
        {
            const auto n = p.hits[std::size_t(i)];
            const auto &e = catalog->entries[n];
            ImGui::PushID(int(n));
            ImGui::PushStyleColor(ImGuiCol_Text, api_color(e));
            if (ImGui::Selectable(e.name.c_str(), p.selected == n))
                p.selected = n;
            ImGui::PopStyleColor();
            const auto where = where_text(e);
            const float x = ImGui::GetWindowContentRegionMax().x - ImGui::CalcTextSize(where.c_str()).x;
            ImGui::SameLine();
            if (x > ImGui::GetCursorPosX()) // the name wins when both do not fit; the detail below shows it
            {
                ImGui::SetCursorPosX(x);
                ImGui::TextDisabled("%s", where.c_str());
            }
            else
                ImGui::NewLine();
            ImGui::PopID();
        }
    ImGui::EndChild();
    ImGui::Separator();
    ImGui::BeginChild("##api-detail", {0, 0});
    if (p.selected < catalog->entries.size())
        api_detail(u, catalog->entries[p.selected]);
    else
        ImGui::TextDisabled("Click a name to see its parameters and what it does");
    ImGui::EndChild();
}
} // namespace refs

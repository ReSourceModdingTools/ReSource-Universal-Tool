// ConVars and commands beside the editor, which edits the cfg text itself. Included inside sqre_ui after
// rewire_file_checks.inl.
namespace refs
{
struct ConsolePage
{
    char filter[256]{};
    con::Filter want, have;
    std::shared_ptr<const con::Catalog> of;
    std::vector<std::size_t> hits;
    std::vector<std::string> flags;
    std::size_t selected = SIZE_MAX;
    // the cfg line under the cursor follows into the list, once per move
    fs::path cfg;
    std::size_t cursor = SIZE_MAX;
    std::string value;
    // commands of the active cfg, parsed again only when its text changes
    std::string parsedText;
    std::vector<con::Command> parsed;
};
ConsolePage &console_page()
{
    static ConsolePage p;
    return p;
}
std::string joined(const std::vector<std::string> &list)
{
    std::string out;
    for (const auto &s : list)
        out += (out.empty() ? "" : ", ") + s;
    return out;
}
std::string bounds_text(const con::State &s)
{
    return s.min && s.max ? *s.min + " to " + *s.max : s.min ? *s.min + " or more" : s.max ? *s.max + " or less" : "";
}
// The command of the active cfg that holds the cursor, or the last one with the name.
const con::Command *command_for(ConsolePage &p, const Open &d, const std::string &name)
{
    if (p.parsedText != d.doc.text)
    {
        p.parsedText = d.doc.text;
        p.parsed = con::commands(p.parsedText);
    }
    const con::Command *found = nullptr;
    for (const auto &c : p.parsed)
    {
        const auto &n = c.arguments.front();
        const bool here = d.editor.cursor >= c.first && d.editor.cursor <= c.last;
        if (name.empty() ? here : lower_ascii(p.parsedText.substr(n.first, n.last - n.first)) == lower_ascii(name))
        {
            found = &c;
            if (here)
                break;
        }
    }
    return found;
}
void console_detail(Ui &u, ConsolePage &p, const con::Row &r, Open *cfg)
{
    const auto &options = store().options;
    const auto now = con::state(r, options), game = con::state(r, {false, false});
    ui::push_font_semibold();
    ImGui::TextWrapped("%s", r.name.c_str());
    ui::pop_font();
    if (!r.help.empty())
        ImGui::TextWrapped("%s", r.help.c_str());
    if (!r.command)
    {
        ui::prop_label("Default");
        ImGui::TextWrapped("%s", now.value ? now.value->empty() ? "empty" : now.value->c_str() : r.value_note.c_str());
        if (const auto b = bounds_text(now); !b.empty())
        {
            ui::prop_label("Accepts");
            ImGui::TextUnformatted(b.c_str());
        }
    }
    if (!now.flags.empty())
    {
        ui::prop_label("Flags");
        ImGui::TextWrapped("%s", joined(now.flags).c_str());
    }
    if (const auto reads = con::reader_text(r); !reads.empty())
        ImGui::TextDisabled("%s", reads.c_str());
    if (now.has("DEVELOPMENTONLY"))
        ImGui::TextWrapped("%s", r.command ? "A cfg can run it only when the game starts with -devsdk"
                                           : "A cfg can set it only when the game starts with -devsdk. A script "
                                             "always can");
    else if (now.has("HIDDEN"))
        ImGui::TextWrapped("A cfg cannot %s it", r.command ? "run" : "set");
    if (now.has("CHEAT"))
        ImGui::TextWrapped("Works only while sv_cheats is 1");
    if (r.origin == "mod")
        ImGui::TextDisabled("Declared in %s", shown(u, r.path).c_str());
    else if (r.origin == "sdk")
        ImGui::TextDisabled("Added by the SDK");
    else if (r.changed && options.sdk)
    {
        std::vector<std::string> what;
        if (now.flags != game.flags)
            what.push_back("flags were " + (game.flags.empty() ? std::string("none") : joined(game.flags)));
        if (now.value != game.value)
            what.push_back("default was " + game.value.value_or("not set"));
        if (now.min != game.min || now.max != game.max)
            what.push_back("accepted values were " +
                           (bounds_text(game).empty() ? std::string("none") : bounds_text(game)));
        what.insert(what.end(), r.notes.begin(), r.notes.end());
        if (!what.empty())
            ImGui::TextWrapped("Changed by the SDK: %s", joined(what).c_str());
    }
    if (cfg)
    {
        const auto *c = command_for(p, *cfg, r.name);
        if (c && !r.command)
        {
            const bool has = c->arguments.size() > 1;
            const auto text = has ? p.parsedText.substr(c->arguments[1].first, c->arguments[1].last - c->arguments[1].first)
                                  : std::string();
            ui::prop_label(("Line " + std::to_string(c->line + 1)).c_str());
            ImGui::SetNextItemWidth(-1);
            if (ImGui::GetActiveID() != ImGui::GetID("##cfg-value"))
                p.value = text;
            // Written as typed, so leaving the field by a click anywhere loses nothing.
            if (ImGui::InputText("##cfg-value", &p.value))
            {
                if (const auto e = con::set_value(cfg->doc.text, *c, p.value))
                {
                    cfg->doc.text.replace(e->first, e->last - e->first, e->text);
                    cfg->editor.reload = true;
                }
                else
                    u.notice = "A cfg value cannot hold a quote or a line break";
            }
        }
        if (ui::link_button(c ? "Add another line##con" : "Add to file##con"))
        {
            const auto e = con::add_line(cfg->doc.text, cfg->editor.cursor, r, options);
            edit_text(*cfg, e.first, e.last, e.text);
        }
        ImGui::SameLine();
    }
    if (ui::link_button("Find in scripts##con"))
        find_in_scripts(u, r.name);
}
void new_cfg(Ui &u)
{
    const auto chosen = pick(false, true);
    if (chosen.empty())
        return;
    auto path = path_utf8(chosen);
    if (!path.has_extension())
        path += L".cfg";
    std::error_code ec;
    if (fs::exists(path, ec)) // the dialog asked about the name typed; an existing file is opened, never emptied
    {
        open_file(u, path);
        return;
    }
    {
        std::ofstream file(path, std::ios::binary);
        if (!file)
        {
            u.notice = "Cannot write " + path_text(path, false) + ". Choose a folder you can write to";
            return;
        }
    }
    open_file(u, path);
    if (inside(u, path))
        start_scan(u);
    else
        u.notice = "The new file is outside the open folder. Open its folder to edit it";
}
void save_copy(Ui &u, const Open &d)
{
    const auto chosen = pick(false, true);
    if (chosen.empty())
        return;
    try
    {
        auto copy = d.doc; // keeps encoding and line endings
        copy.path = path_utf8(chosen);
        if (copy.path.lexically_normal() == d.doc.path.lexically_normal())
        {
            u.notice = "Use Save for the open file";
            return;
        }
        sq::save(copy);
        if (inside(u, copy.path))
            start_scan(u);
    }
    catch (const std::exception &e)
    {
        u.notice = e.what();
    }
}
void console_pane(Ui &u)
{
    auto &p = console_page();
    auto &options = store().options;
    const auto catalog = store().index.console;
    auto *d = active(u);
    const bool cfg = d && language_of(d->doc.path) == "cfg";
    ui::search_field("##con-filter", p.filter, int(sizeof p.filter), "Find a ConVar or command", nullptr,
                     ImGui::GetContentRegionAvail().x);
    static const char *const kinds_[] = {"All", "ConVars", "Commands"};
    ImGui::SetNextItemWidth(-1);
    ui::segmented("##con-kind", &p.want.kind, kinds_, 3);
    if (p.of != catalog)
        p.flags = catalog->flags();
    const float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * .5f;
    ImGui::SetNextItemWidth(half);
    if (ImGui::BeginCombo("##con-flag", p.want.flag.empty() ? "Any flag" : p.want.flag.c_str()))
    {
        if (ImGui::Selectable("Any flag", p.want.flag.empty()))
            p.want.flag.clear();
        for (const auto &f : p.flags)
            if (ImGui::Selectable(f.c_str(), p.want.flag == f))
                p.want.flag = f;
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(half);
    static constexpr std::pair<const char *, unsigned> readers[] = {{"Used anywhere", 0},
                                                                    {"Used by the engine", con::reader_engine},
                                                                    {"Used by the client", con::reader_client},
                                                                    {"Used by the server", con::reader_server}};
    const auto *reader = std::ranges::find(readers, p.want.readers, &std::pair<const char *, unsigned>::second);
    if (ImGui::BeginCombo("##con-reader", reader->first))
    {
        for (const auto &r : readers)
            if (ImGui::Selectable(r.first, r.second == p.want.readers))
                p.want.readers = r.second;
        ImGui::EndCombo();
    }
    ImGui::Checkbox("Changed by the SDK", &p.want.changed);
    tip("Show only names whose flags, default or accepted values the SDK changes");
    ImGui::SameLine();
    ImGui::Checkbox("Started with -devsdk", &options.devsdk);
    tip("Show what a cfg can do when the game starts with -devsdk");
    if (ui::link_button("New cfg##con"))
        new_cfg(u);
    tip("Make an empty cfg file and open it. A click on a name below then adds it to the file");
    if (cfg)
    {
        ImGui::SameLine();
        if (ui::link_button("Save a copy##con"))
            save_copy(u, *d);
    }
    d = active(u); // New cfg opens a file
    const bool edit = d && language_of(d->doc.path) == "cfg" && inside(u, d->doc.path);
    p.want.text = p.filter;
    p.want.options = options;
    if (p.of != catalog || !(p.want == p.have))
    {
        if (p.of != catalog)
            p.selected = SIZE_MAX;
        p.hits = catalog->search(p.want);
        p.have = p.want;
        p.of = catalog;
        p.cursor = SIZE_MAX;
    }
    if (edit && (p.cfg != d->doc.path || p.cursor != d->editor.cursor))
    {
        p.cfg = d->doc.path;
        p.cursor = d->editor.cursor;
        if (const auto *c = command_for(p, *d, {}))
        {
            const auto &n = c->arguments.front();
            if (const auto rows = catalog->named(p.parsedText.substr(n.first, n.last - n.first)); !rows.empty())
                p.selected = rows.front();
        }
    }
    if (store().indexing.valid() && catalog->rows.empty())
        ImGui::TextDisabled("Reading the names");
    else if (!catalog->game)
        missing_table("convar_catalog_build.py", con::game_table_folder(),
                      "the ConVars and commands of the SDK and of the mods in this folder.");
    problems_of(catalog->problems);
    if (p.hits.empty() && !catalog->rows.empty())
        ImGui::TextWrapped("Nothing matches. Clear the text or the choices above to see more.");
    else
        ImGui::TextDisabled("%zu %s", p.hits.size(), p.hits.size() == 1 ? "name" : "names");
    const auto avail = ImGui::GetContentRegionAvail().y;
    ImGui::BeginChild("##con-list", {0, std::floor(avail * .5f)});
    ImGuiListClipper clip;
    clip.Begin(int(p.hits.size()));
    while (clip.Step())
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
        {
            const auto n = p.hits[std::size_t(i)];
            const auto &r = catalog->rows[n];
            ImGui::PushID(int(n));
            if (ImGui::Selectable(r.name.c_str(), p.selected == n))
                p.selected = n;
            const auto value = r.command ? std::string("command") : con::state(r, options).value.value_or(std::string());
            const float x = ImGui::GetWindowContentRegionMax().x - ImGui::CalcTextSize(value.c_str()).x;
            ImGui::SameLine();
            if (x > ImGui::GetCursorPosX())
            {
                ImGui::SetCursorPosX(x);
                ImGui::TextDisabled("%s", value.c_str());
            }
            else
                ImGui::NewLine();
            ImGui::PopID();
        }
    ImGui::EndChild();
    ImGui::Separator();
    ImGui::BeginChild("##con-detail", {0, 0});
    if (p.selected < catalog->rows.size())
        console_detail(u, p, catalog->rows[p.selected], edit ? d : nullptr);
    else
        ImGui::TextDisabled("%s", edit ? "Click a name to see what it does and add it to the file"
                                         : "Click a name to see what it does");
    ImGui::EndChild();
}
} // namespace refs

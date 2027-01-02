// File kinds, the reference tables and the notes of the active file. Included inside sqre_ui. Everything that reads
// files or walks a whole script runs on a worker; the page only draws finished results.
namespace refs
{
namespace api = rsr::script_api;
namespace con = rsr::console;
namespace kinds = rsr::textkind;
constexpr std::size_t kNoKind = SIZE_MAX;
constexpr int kScripts = -2, kAllFiles = -1; // choices of the kind list; 0 and up are kinds of the profile

struct Index
{
    std::shared_ptr<const api::Catalog> scripts = std::make_shared<api::Catalog>();
    std::shared_ptr<const con::Catalog> console = std::make_shared<con::Catalog>();
    std::shared_ptr<const std::vector<api::ScriptCondition>> conditions =
        std::make_shared<std::vector<api::ScriptCondition>>();
    std::vector<fs::path> files; // the list the kinds below belong to
    std::vector<std::size_t> kinds, counts;
};
struct Note
{
    std::size_t first = 0, last = 0, line = 0; // zero based line
    bool warning = false;
    std::string message;
};
struct Checked
{
    fs::path path;
    std::string text;
    con::Options options;
    std::shared_ptr<const api::Catalog> scripts; // a new index checks again
    std::vector<Note> notes;
};
struct Store
{
    Index index;
    rsr::map::Task<Index> indexing;
    bool stale = false;
    fs::path game, indexed; // the chosen game folder, and the one the index was made for
    int shown = kScripts;
    con::Options options;
    std::map<fs::path, std::size_t> open; // kind of each file asked for
    Checked checked;
    rsr::map::Task<Checked> checking;
};
Store &store()
{
    static Store s;
    return s;
}
const kinds::Kind *kind_of(const fs::path &path)
{
    const auto &p = kinds::profile();
    if (!p)
        return nullptr;
    auto &known = store().open;
    auto it = known.find(path);
    if (it == known.end())
        it = known.emplace(path, kinds::classify(p, path)).first;
    return &p.kinds[it->second];
}
std::string language_of(const fs::path &path)
{
    const auto *k = kind_of(path);
    return k ? kinds::profile().languages[k->language].id : std::string();
}
void start_index(Ui &u)
{
    auto &s = store();
    if (s.indexing.valid())
    {
        s.stale = true;
        return;
    }
    s.stale = false;
    s.indexed = s.game;
    s.indexing = rsr::map::map_async([folder = u.workspace, files = u.files, game = s.game] {
        Index out;
        const auto &profile = kinds::profile();
        out.counts.assign(profile.kinds.size(), 0);
        if (profile)
            for (const auto &f : files)
            {
                out.kinds.push_back(kinds::classify(profile, f));
                ++out.counts[out.kinds.back()];
            }
        out.files = files;
        const auto all = sq::scan(folder, true); // plugin and mod tables count whatever the list shows
        out.scripts = std::make_shared<api::Catalog>(api::build(all, game));
        out.console = std::make_shared<con::Catalog>(con::build(all, game));
        auto conditions = std::make_shared<std::vector<api::ScriptCondition>>();
        for (const auto &f : all)
            if (_wcsicmp(f.filename().c_str(), L"scripts.rson") == 0)
                try
                {
                    auto list = api::script_conditions(sq::load(f).text);
                    std::ranges::move(list, std::back_inserter(*conditions));
                }
                catch (const std::exception &)
                {
                    // An unreadable list decides nothing; opening the file shows the reason.
                }
        out.conditions = std::move(conditions);
        return out;
    });
}
// The kind of a listed file, or kNoKind while the worker still reads.
std::size_t listed_kind(const Ui &u, std::size_t i)
{
    const auto &index = store().index;
    return i < index.kinds.size() && i < u.files.size() && index.files[i] == u.files[i] ? index.kinds[i] : kNoKind;
}
bool listed(const Ui &u, std::size_t i)
{
    const int want = store().shown;
    return want < 0 || listed_kind(u, i) == std::size_t(want);
}
bool binary(const Ui &u, std::size_t i)
{
    const auto k = listed_kind(u, i);
    return k != kNoKind && kinds::profile().kinds[k].binary;
}
// True when the choice changed; the caller then scans again.
bool kind_picker(Ui &u)
{
    auto &s = store();
    const auto &profile = kinds::profile();
    if (s.shown < 0 || !profile)
        s.shown = u.allFiles ? kAllFiles : kScripts; // tutorials set allFiles
    const auto name = [&](int i) {
        return i == kScripts ? std::string("Scripts") : i == kAllFiles ? std::string("All files") : profile.kinds[i].label;
    };
    bool changed = false;
    if (ImGui::BeginCombo("##sqre-kind", name(s.shown).c_str()))
    {
        const auto item = [&](int i, const std::string &label) {
            if (ImGui::Selectable(label.c_str(), s.shown == i) && s.shown != i)
            {
                s.shown = i;
                changed = true;
            }
        };
        item(kScripts, "Scripts");
        item(kAllFiles, "All files");
        for (int i = 0; i < int(profile.kinds.size()); ++i)
        {
            // Counts are known once the whole folder was listed.
            const bool counted = u.allFiles && std::size_t(i) < s.index.counts.size();
            if (counted && !s.index.counts[i] && s.shown != i)
                continue;
            item(i, name(i) + (counted ? "  " + std::to_string(s.index.counts[i]) : "") + "##" + profile.kinds[i].id);
        }
        ImGui::EndCombo();
    }
    if (!profile)
        tip(profile.error.c_str());
    if (changed)
        u.allFiles = s.shown != kScripts;
    return changed;
}
// The VMs that load a script, from the script lists of the folder. 0 when none lists it.
unsigned listed_sides(const std::vector<api::ScriptCondition> &conditions, const fs::path &path)
{
    static constexpr std::pair<const char *, unsigned> realms[] = {
        {"SERVER", api::side_server}, {"CLIENT", api::side_client}, {"UI", api::side_ui}};
    const auto full = "/" + lower_ascii(path_text(path));
    unsigned sides = 0;
    for (const auto &c : conditions)
        if (full.ends_with("/" + c.script))
            for (const auto &[realm, bit] : realms)
                if (sq::realm_condition(c.condition, realm) != 0)
                    sides |= bit;
    return sides;
}
std::vector<Note> check(const fs::path &path, const std::string &text, const kinds::Kind &kind, const Index &index,
                        const con::Options &options)
{
    std::vector<Note> notes;
    const auto &language = kinds::profile().languages[kind.language];
    if (language.structured)
        if (const auto p = kinds::check_structure(language, text))
            notes.push_back({p->offset, p->offset, p->line ? p->line - 1 : 0, true, p->message});
    if (language.id == "squirrel")
        for (auto &h : api::side_hints(text, sq::realm_rows(text).state, listed_sides(*index.conditions, path),
                                       *index.scripts))
            notes.push_back({h.first, h.last, h.line, true, std::move(h.message)});
    if (language.id == "cfg")
        for (auto &h : con::hints(text, *index.console, options))
            notes.push_back({h.first, h.last, h.line, h.severity == con::Severity::Warning, std::move(h.message)});
    return notes;
}
void poll_checks(Ui &u, const fs::path &game)
{
    auto &s = store();
    s.game = game;
    if (s.game != s.indexed && !u.files.empty() && !s.indexing.valid())
        start_index(u); // another game has other functions and ConVars
    if (skit::ready(s.indexing))
    {
        try
        {
            s.index = s.indexing.get();
            s.open.clear();
            build_tree(u);
        }
        catch (const std::exception &e)
        {
            u.notice = e.what();
        }
        if (s.stale)
            start_index(u);
    }
    if (skit::ready(s.checking))
        try
        {
            s.checked = s.checking.get();
        }
        catch (const std::exception &e)
        {
            u.notice = e.what();
        }
    const auto *d = active(u);
    if (!d || s.checking.valid())
        return;
    const auto *kind = kind_of(d->doc.path);
    if (!kind || kind->binary)
        return;
    const auto &c = s.checked;
    if (c.path == d->doc.path && c.options == s.options && c.scripts == s.index.scripts && c.text == d->doc.text)
        return;
    s.checking = rsr::map::map_async([path = d->doc.path, text = d->doc.text, kind = *kind,
                                                 index = Index{s.index.scripts, s.index.console, s.index.conditions, {}, {}, {}},
                                                 options = s.options] {
        Checked out{path, text, options, index.scripts, {}};
        out.notes = check(path, text, kind, index, options);
        return out;
    });
}
// Notes of the active file. Offsets are valid only for the checked text, so an edited file keeps the last list by
// line until its own check is ready.
const std::vector<Note> *notes(const Open &d)
{
    const auto &c = store().checked;
    return c.path == d.doc.path && !c.notes.empty() ? &c.notes : nullptr;
}
void mark_notes(Open &d)
{
    if (const auto *list = notes(d))
        for (const auto &n : *list)
            d.editor.line_marks.push_back({n.line, n.warning ? ImGui::GetColorU32(ui::tok().accent)
                                                             : ImGui::GetColorU32(ui::tok().dim)});
}
void note_rows(Ui &u)
{
    auto *d = active(u);
    const auto *list = d ? notes(*d) : nullptr;
    if (!list)
        return;
    const bool current = store().checked.text == d->doc.text;
    ImGui::PushID("notes");
    ImGuiListClipper clip;
    clip.Begin(int(list->size()));
    while (clip.Step())
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
        {
            const auto &n = (*list)[std::size_t(i)];
            ImGui::PushID(i);
            ImGui::PushStyleColor(ImGuiCol_Text, n.warning ? ui::tok().accent : ui::tok().dim);
            const bool hit = ImGui::Selectable(("Line " + std::to_string(n.line + 1) + "  " + n.message).c_str());
            ImGui::PopStyleColor();
            if (hit)
                jump(*d, current ? n.first : offset_of(d->doc.text, int(n.line) + 1, 1), current ? n.last - n.first : 0,
                     true);
            ImGui::PopID();
        }
    ImGui::PopID();
}
// Above the editor for files another module edits with its own page; the text stays editable here.
void owner_bar(State &s, const Open &d)
{
    const auto *k = kind_of(d.doc.path);
    if (!k || k->editor.empty())
        return;
    const int module = shell_module_by_brand(k->editor);
    if (module < 0) // edited on this page
        return;
    ImGui::SetCursorPosX(12 * sc());
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", k->label.c_str());
    ImGui::SameLine();
    const auto label = std::string("Open ") + ui::module_info(ui::Module(module)).name;
    if (ui::link_button(label.c_str()))
        switch_module(s, ui::Module(module));
}
void edit_text(Open &d, std::size_t first, std::size_t last, const std::string &text)
{
    first = std::min(first, d.doc.text.size());
    last = std::clamp(last, first, d.doc.text.size());
    d.doc.text.replace(first, last - first, text);
    d.editor.reload = true;
    jump(d, first + text.size(), 0, true);
}
// A missing game table is normal in a fresh install: it is made from the user's own reference, not shipped.
// `script` makes the table; `shown` names what the list still holds without it.
void missing_table(const char *script, const fs::path &folder, const char *shown)
{
    const auto text = std::string("Names built into the game are not in this list yet. It shows ") + shown;
    ui::hint_box(text.c_str(), Tone::Neutral, ui::Icon::Info);
    tip((std::string("To add them, run ") + script + " on the engine reference and save the table in\n" +
         path_text(folder, false))
            .c_str());
}
void problems_of(const std::vector<std::string> &problems)
{
    for (const auto &p : problems)
        ui::hint_box(p.c_str(), Tone::Warn, ui::Icon::Warning);
}
} // namespace refs

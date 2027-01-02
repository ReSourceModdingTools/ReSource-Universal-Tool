// rewire: VScript workspace editor with find and replace, checked by the game's own VMs.
namespace sqre_ui
{
namespace sq = rsr::rewire;
using ui::Tone;

struct Open
{
    sq::Document doc;
    rsr::CodeEditor editor;
    std::vector<sq::Match> matches;
    std::string matchText, matchQuery;
    sq::FindOptions matchOptions;
    bool conflict = false, external = false, closing = false;
};
struct Node
{
    std::map<std::string, Node> dirs;
    std::vector<std::size_t> files;
};
struct Replaced
{
    fs::path path;
    std::string before, after;
};
struct ReplaceRun
{
    std::vector<Replaced> changed;
    std::vector<std::string> errors;
    std::size_t matches = 0;
};
struct Row
{
    std::size_t index;
    bool header;
};
struct Ui
{
    fs::path workspace;
    bool restored = false, allFiles = false;
    std::vector<fs::path> files;
    Node tree;
    rsr::map::Task<std::vector<fs::path>> scanJob;
    bool rescan = false;
    std::vector<std::unique_ptr<Open>> docs;
    int active = -1, select = -1;
    int side = 0;
    char filter[256]{};
    // Filter hits are cached per filter text and file list, not rebuilt every frame.
    std::string filterKey;
    std::vector<std::size_t> filterHits;
    bool filterValid = false;
    // find in file
    bool finding = false, replacing = false, focusFind = false, focusSearch = false;
    std::string query, replacement;
    sq::FindOptions options;
    int current = -1;
    // find in workspace
    std::string wsQuery, wsReplacement;
    sq::FindOptions wsOptions;
    std::vector<sq::FileMatch> results;
    std::vector<Row> rows;
    std::size_t resultFiles = 0;
    rsr::map::Task<std::vector<sq::FileMatch>> searchJob;
    std::shared_ptr<std::atomic_bool> searchCancel;
    std::shared_ptr<std::atomic_size_t> searched;
    double searchDue = 0;
    bool searchStale = false;
    std::vector<Replaced> undo;
    // compile
    unsigned contexts = sq::context_server | sq::context_client | sq::context_ui;
    rsr::map::Task<sq::CompileResult> compileJob;
    fs::path reveal; // one-shot: the file tree opens the folders on this file's path and scrolls its row into view
    std::atomic_bool compileCancel{false};
    std::mutex progressLock;
    std::string progress;
    sq::CompileResult result;
    bool compiled = false;
    std::string notice;
    double checked = 0;
    ~Ui()
    {
        compileCancel = true;
        if (searchCancel)
            *searchCancel = true;
    }
};
Ui &view()
{
    static Ui u;
    return u;
}
float sc()
{
    return ui::met().scale;
}
std::string shown(const Ui &u, const fs::path &p)
{
    if (!u.workspace.empty())
    {
        const auto r = p.lexically_relative(u.workspace);
        if (!r.empty() && *r.begin() != "..")
            return path_text(r);
    }
    return path_text(p, false);
}
bool inside(const Ui &u, const fs::path &p)
{
    if (u.workspace.empty())
        return false;
    const auto r = p.lexically_relative(u.workspace);
    return !r.empty() && *r.begin() != "..";
}
Open *active(Ui &u)
{
    return u.active >= 0 && u.active < int(u.docs.size()) ? u.docs[u.active].get() : nullptr;
}
int find_open(const Ui &u, const fs::path &p)
{
    for (std::size_t i = 0; i < u.docs.size(); ++i)
        if (u.docs[i]->doc.path == p)
            return int(i);
    return -1;
}

namespace refs // rewire_file_checks.inl
{
void start_index(Ui &u);
void poll_checks(Ui &u, const fs::path &game);
bool listed(const Ui &u, std::size_t i);
bool binary(const Ui &u, std::size_t i);
}

// ---------------------------------------------------------------- workspace and documents
void start_scan(Ui &u)
{
    if (u.workspace.empty())
        return;
    if (u.scanJob.valid())
    {
        u.rescan = true;
        return;
    }
    u.scanJob =
        rsr::map::map_async([folder = u.workspace, all = u.allFiles] { return sq::scan(folder, all); });
}
void set_workspace(Ui &u, State &s, const fs::path &folder)
{
    u.workspace = folder;
    s.values["squirrel_re/workspace"] = path_text(folder, false);
    u.files.clear();
    u.tree = {};
    u.results.clear();
    u.rows.clear();
    u.undo.clear();
    u.compiled = false;
    u.result = {};
    u.searchStale = true;
    start_scan(u);
}
void pick_workspace(Ui &u, State &s)
{
    if (auto f = pick(true); !f.empty())
    {
        set_workspace(u, s, path_utf8(f));
        settings(s);
    }
}
// The mods folder of the game named in Settings; empty when there is none. Looked at once a second at most.
fs::path installed_mods(const State &s)
{
    static fs::path found;
    static double next = 0;
    if (const double now = ImGui::GetTime(); now >= next)
    {
        next = now + 1;
        found.clear();
        std::error_code ec;
        if (const auto game = skit::game_root(s); !game.empty())
            if (const auto mods = path_utf8(game) / "mods"; fs::is_directory(mods, ec))
                found = mods;
    }
    return found;
}
void build_tree(Ui &u)
{
    u.tree = {};
    u.filterValid = false;
    for (std::size_t i = 0; i < u.files.size(); ++i)
    {
        if (!refs::listed(u, i))
            continue;
        const auto r = u.files[i].lexically_relative(u.workspace);
        Node *n = &u.tree;
        for (auto it = r.begin(); it != r.end(); ++it)
        {
            auto next = it;
            if (++next == r.end())
                break;
            n = &n->dirs[path_text(*it)];
        }
        n->files.push_back(i);
    }
}
Open *open_file(Ui &u, const fs::path &p)
{
    if (const int i = find_open(u, p); i >= 0)
    {
        u.active = u.select = i;
        return u.docs[i].get();
    }
    try
    {
        auto d = std::make_unique<Open>();
        d->doc = sq::load(p);
        u.docs.push_back(std::move(d));
        u.active = u.select = int(u.docs.size()) - 1;
        u.current = -1;
        return u.docs.back().get();
    }
    catch (const std::exception &e)
    {
        u.notice = e.what();
        return nullptr;
    }
}
void jump(Open &d, std::size_t offset, std::size_t length, bool focus)
{
    d.editor.goto_offset = std::min(offset, d.doc.text.size());
    d.editor.goto_length = length;
    d.editor.focus = focus;
}
std::size_t offset_of(const std::string &text, int line, int column)
{
    std::size_t at = 0;
    for (int l = 1; l < line; ++l)
    {
        const auto n = text.find('\n', at);
        if (n == std::string::npos)
            return text.size();
        at = n + 1;
    }
    const auto end = std::min(text.find('\n', at), text.size());
    return std::min(at + std::size_t(std::max(0, column - 1)), end);
}
// True while a tutorial runs and this is one of its practice scripts; a tutorial edits no other file.
bool tutorial_file(const Open &d)
{
    return rsr::ui::tutorial::g_live && rsr::ui::tutorial::in_workspace(d.doc.path);
}
// Files stay open when another folder becomes the workspace, so an unsaved one can lie outside it.
bool unsaved(const Open &d)
{
    return d.doc.dirty() && (!rsr::ui::tutorial::g_live || tutorial_file(d));
}
bool changed_on_disk(const sq::Document &d)
{
    std::error_code ec;
    const auto t = fs::last_write_time(d.path, ec);
    return !ec && t != d.written;
}
bool save_doc(Ui &u, Open &d, bool overwrite = false)
{
    if (!overwrite && changed_on_disk(d.doc))
    {
        d.conflict = true;
        return false;
    }
    try
    {
        sq::save(d.doc);
        d.conflict = d.external = false;
        u.searchStale = true;
        refs::start_index(u); // functions, script lists and mod ConVars may have changed
        RSR_TUT_EVENT("rewire.saved");
        return true;
    }
    catch (const std::exception &e)
    {
        u.notice = e.what();
        return false;
    }
}
bool save_all(Ui &u)
{
    bool ok = true;
    for (auto &d : u.docs)
        if (unsaved(*d))
            ok = save_doc(u, *d) && ok;
    if (ok)
        RSR_TUT_EVENT("rewire.saved_all");
    return ok;
}
void reload(Ui &u, Open &d)
{
    try
    {
        d.doc = sq::load(d.doc.path);
        d.editor.reload = true;
        d.conflict = d.external = false;
        u.searchStale = true;
    }
    catch (const std::exception &e)
    {
        u.notice = e.what();
    }
}
void close_doc(Ui &u, int i)
{
    u.docs.erase(u.docs.begin() + i);
    if (u.active > i || u.active >= int(u.docs.size()))
        --u.active;
    u.select = u.active;
    u.current = -1;
}
// Brings the next file still waiting on an unsaved-changes answer to the front.
void show_pending(Ui &u)
{
    for (int i = 0; i < int(u.docs.size()); ++i)
        if (u.docs[i]->closing)
        {
            u.active = u.select = i;
            u.current = -1;
            return;
        }
}
// Clean files close at once; edited ones stay open and ask one after another.
// `keep` takes focus when the active file is among those closed.
void request_close(Ui &u, const std::vector<int> &indices, const Open *keep = nullptr)
{
    const bool refocus = keep && std::find(indices.begin(), indices.end(), u.active) != indices.end();
    for (int i = int(u.docs.size()) - 1; i >= 0; --i)
        if (std::find(indices.begin(), indices.end(), i) != indices.end())
        {
            if (u.docs[i]->doc.dirty())
                u.docs[i]->closing = true;
            else
                close_doc(u, i);
        }
    if (refocus)
        for (int i = 0; i < int(u.docs.size()); ++i)
            if (u.docs[i].get() == keep)
                u.active = u.select = i;
    show_pending(u);
}
// Files changed by another program: clean buffers follow the disk, edited ones ask.
void watch_disk(Ui &u)
{
    const double now = ImGui::GetTime();
    if (now - u.checked < 1)
        return;
    u.checked = now;
    for (auto &d : u.docs)
        if (changed_on_disk(d->doc))
        {
            if (d->doc.dirty())
                d->external = true;
            else
                reload(u, *d);
        }
}

// ---------------------------------------------------------------- find in file
void refresh_matches(Ui &u, Open &d)
{
    const std::string q = u.finding ? u.query : std::string();
    if (d.matchQuery == q && d.matchOptions == u.options && d.matchText == d.doc.text)
        return;
    d.matchQuery = q;
    d.matchOptions = u.options;
    d.matchText = d.doc.text;
    d.matches = q.empty() ? std::vector<sq::Match>() : sq::find_all(d.doc.text, q, u.options);
}
void step(Ui &u, Open &d, int by)
{
    refresh_matches(u, d);
    const int n = int(d.matches.size());
    if (!n)
    {
        u.current = -1;
        return;
    }
    const auto at = d.editor.selection_first;
    const bool onCurrent = u.current >= 0 && u.current < n && d.matches[u.current].begin == at;
    if (onCurrent)
        u.current = (u.current + by + n) % n;
    else
    {
        const auto it = std::lower_bound(d.matches.begin(), d.matches.end(), at,
                                         [](const sq::Match &m, std::size_t x) { return m.begin < x; });
        const int i = int(it - d.matches.begin());
        u.current = by > 0 ? i % n : (i - 1 + n) % n;
    }
    const auto &m = d.matches[u.current];
    jump(d, m.begin, m.end - m.begin, true);
}
void replace_current(Ui &u, Open &d)
{
    refresh_matches(u, d);
    if (u.current < 0 || u.current >= int(d.matches.size()))
    {
        step(u, d, 1);
        return;
    }
    const auto m = d.matches[u.current];
    d.doc.text = sq::replace_matches(d.doc.text, {m}, u.replacement);
    d.editor.reload = true;
    d.editor.selection_first = m.begin + u.replacement.size();
    RSR_TUT_EVENT("rewire.match_replaced");
    u.current = -1;
    step(u, d, 1);
}
void replace_in_file(Ui &u, Open &d)
{
    refresh_matches(u, d);
    if (d.matches.empty())
        return;
    d.doc.text = sq::replace_matches(d.doc.text, d.matches, u.replacement);
    d.editor.reload = true;
    u.current = -1;
}

// ---------------------------------------------------------------- find in workspace
void stop_search(Ui &u)
{
    if (u.searchCancel)
        *u.searchCancel = true;
}
void start_search(Ui &u)
{
    if (u.searchJob.valid())
        return;
    u.searchStale = false;
    if (u.wsQuery.empty() || u.files.empty())
    {
        u.results.clear();
        u.rows.clear();
        u.resultFiles = 0;
        return;
    }
    std::map<fs::path, std::string> buffers;
    for (const auto &d : u.docs)
        buffers[d->doc.path] = d->doc.text;
    u.searchCancel = std::make_shared<std::atomic_bool>(false);
    u.searched = std::make_shared<std::atomic_size_t>(0);
    u.searchJob = rsr::map::map_async([files = u.files, buffers = std::move(buffers), q = u.wsQuery,
                                                  o = u.wsOptions, cancel = u.searchCancel, done = u.searched] {
        return sq::search_files(files, buffers, q, o, cancel.get(), done.get());
    });
}
void take_results(Ui &u)
{
    auto r = u.searchJob.get();
    if (*u.searchCancel)
        return;
    u.results = std::move(r);
    u.rows.clear();
    u.resultFiles = 0;
    for (std::size_t i = 0; i < u.results.size(); ++i)
    {
        if (!i || u.results[i].path != u.results[i - 1].path)
        {
            u.rows.push_back({i, true});
            ++u.resultFiles;
        }
        u.rows.push_back({i, false});
    }
}
// Open files change in their buffers and stay unsaved; closed files are rewritten on disk. Both can be undone.
void replace_in_workspace(Ui &u)
{
    std::vector<fs::path> paths;
    for (const auto &r : u.results)
        if (paths.empty() || paths.back() != r.path)
            paths.push_back(r.path);
    ReplaceRun run;
    for (const auto &p : paths)
    {
        try
        {
            const int i = find_open(u, p);
            sq::Document loaded;
            if (i < 0)
                loaded = sq::load(p);
            auto &doc = i < 0 ? loaded : u.docs[i]->doc;
            const auto found = sq::find_all(doc.text, u.wsQuery, u.wsOptions);
            if (found.empty())
                continue;
            Replaced change{p, doc.text, sq::replace_matches(doc.text, found, u.wsReplacement)};
            doc.text = change.after;
            if (i < 0)
                sq::save(doc);
            else
                u.docs[i]->editor.reload = true;
            run.matches += found.size();
            run.changed.push_back(std::move(change));
        }
        catch (const std::exception &e)
        {
            run.errors.push_back(e.what());
        }
    }
    u.notice =
        "Replaced " + std::to_string(run.matches) + (run.matches == 1 ? " match in " : " matches in ") +
        std::to_string(run.changed.size()) + (run.changed.size() == 1 ? " file" : " files");
    for (const auto &e : run.errors)
        u.notice += "\n" + e;
    if (!run.changed.empty())
        RSR_TUT_EVENT("rewire.folder_replaced");
    u.undo = std::move(run.changed);
    u.searchStale = true;
}
void undo_replace(Ui &u)
{
    std::size_t restored = 0, skipped = 0;
    for (const auto &c : u.undo)
    {
        try
        {
            const int i = find_open(u, c.path);
            sq::Document loaded;
            if (i < 0)
                loaded = sq::load(c.path);
            auto &doc = i < 0 ? loaded : u.docs[i]->doc;
            if (doc.text != c.after)
            {
                ++skipped;
                continue;
            }
            doc.text = c.before;
            if (i < 0)
                sq::save(doc);
            else
                u.docs[i]->editor.reload = true;
            ++restored;
        }
        catch (const std::exception &)
        {
            ++skipped;
        }
    }
    u.notice = "Restored " + std::to_string(restored) + (restored == 1 ? " file" : " files");
    if (skipped)
        u.notice += ". Left as they are, because they were edited since or cannot be written: " +
                    std::to_string(skipped);
    u.undo.clear();
    u.searchStale = true;
    RSR_TUT_EVENT("rewire.replace_undone");
}

// ---------------------------------------------------------------- compile
void start_compile(Ui &u, State &s)
{
    if (u.compileJob.valid() || u.workspace.empty() || !u.contexts)
        return;
    auto game = skit::game_root(s);
    if (game.empty())
    {
        game = pick(true);
        if (game.empty())
            return;
        rsr::universal_save_game_install(game);
        game = skit::game_root(s);
    }
    u.notice.clear();
    if (!save_all(u))
    {
        // save_all already said which file and why, or that another program changed it.
        u.notice = u.notice.empty() ? "Not compiled: a file was changed by another program. Answer the question above "
                                      "the editor, then compile again"
                                    : "Not compiled, because a file could not be saved. " + u.notice;
        return;
    }
    u.compileCancel = false;
    u.compiled = false;
    u.result = {};
    for (auto &d : u.docs)
        d->editor.line_marks.clear();
    {
        std::lock_guard lock(u.progressLock);
        u.progress = "Starting";
    }
    sq::CompileRequest request{path_utf8(game), u.workspace, u.contexts};
    u.compileJob = rsr::map::map_async([&u, request] {
        rsr::job_log::Job log("rewire", "check the scripts of " + path_text(request.workspace, false), &u.compileCancel);
        auto result = sq::compile(request, u.compileCancel, [&u](const std::string &text) {
            rsr::job_log::beat();
            std::lock_guard lock(u.progressLock);
            u.progress = text;
        });
        for (const auto &d : result.diagnostics)
            rsr::job_log::warn(path_text(d.path, false) + ":" + std::to_string(d.line) + ": " + d.message);
        if (!result.failure.empty())
            log.fail(result.failure);
        return result;
    });
}
void goto_diagnostic(Ui &u, const sq::Diagnostic &d)
{
    if (d.path.empty())
        return;
    if (auto *o = open_file(u, d.path.is_absolute() ? d.path : u.workspace / d.path))
    {
        const auto at = offset_of(o->doc.text, d.line, d.column);
        jump(*o, at, 0, true);
    }
}
void mark_lines(Ui &u, Open &d)
{
    for (const auto &g : u.result.diagnostics)
    {
        if (g.line < 1 || g.path.empty())
            continue;
        if ((g.path.is_absolute() ? g.path : u.workspace / g.path).lexically_normal() == d.doc.path.lexically_normal())
            d.editor.line_marks.push_back({std::size_t(g.line - 1), ImGui::GetColorU32(ui::tok().err)});
    }
}

void poll(Ui &u, State &s)
{
    if (!u.restored)
    {
        u.restored = true;
        if (auto it = s.values.find("squirrel_re/workspace"); it != s.values.end() && !it->second.empty())
        {
            std::error_code ec;
            const auto p = path_utf8(it->second);
            if (fs::is_directory(p, ec))
                set_workspace(u, s, p);
            else
                u.notice = "The folder you used last is not there any more: " + path_text(p, false) +
                           ". Open another folder";
        }
    }
    if (skit::ready(u.scanJob))
    {
        try
        {
            u.files = u.scanJob.get();
            build_tree(u);
            refs::start_index(u);
            u.searchStale = true;
        }
        catch (const std::exception &e)
        {
            u.notice = e.what();
        }
        if (u.rescan)
        {
            u.rescan = false;
            start_scan(u);
        }
    }
    if (skit::ready(u.searchJob))
        try
        {
            take_results(u);
        }
        catch (const std::exception &e)
        {
            u.notice = e.what();
        }
    if (skit::ready(u.compileJob))
    {
        try
        {
            u.result = u.compileJob.get();
        }
        catch (const std::exception &e)
        {
            u.result = {};
            u.result.failure = e.what();
        }
        u.compiled = true;
    }
    refs::poll_checks(u, path_utf8(skit::game_root(s)));
    watch_disk(u);
}

// ---------------------------------------------------------------- drawing
void strip(float h)
{
    const auto &t = ui::tok();
    auto *draw = ImGui::GetWindowDrawList();
    const auto p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    draw->AddRectFilled(p, {p.x + w, p.y + h}, ImGui::GetColorU32(t.panel));
    draw->AddLine({p.x, p.y + h - 1}, {p.x + w, p.y + h - 1}, ImGui::GetColorU32(t.line));
}
void bar_begin(const char *id, float h)
{
    strip(h);
    ImGui::BeginChild(id, {0, h}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
    ImGui::SetCursorPos({12 * sc(), (h - ImGui::GetFrameHeight()) * .5f});
}
bool toggle(const char *label, bool on, const char *help)
{
    const auto &t = ui::tok();
    if (on)
    {
        ImGui::PushStyleColor(ImGuiCol_Button, t.accent);
        ImGui::PushStyleColor(ImGuiCol_Text, t.on_accent);
    }
    const bool hit = ImGui::Button(label);
    if (on)
        ImGui::PopStyleColor(2);
    if (help)
        tip(help);
    return hit;
}
void toned(ImU32 color, const std::string &text)
{
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopStyleColor();
}
bool find_options(sq::FindOptions &o, bool folder)
{
    bool changed = false;
    if (toggle("Aa", o.match_case, "Match case"))
    {
        o.match_case = !o.match_case;
        changed = true;
    }
    changed |= folder ? RSR_TUT_BOOL("rewire.search.case", &o.match_case)
                      : RSR_TUT_BOOL("rewire.find.case", &o.match_case);
    ImGui::SameLine();
    if (toggle("Word", o.whole_word, "Whole word"))
    {
        o.whole_word = !o.whole_word;
        changed = true;
    }
    changed |= folder ? RSR_TUT_BOOL("rewire.search.word", &o.whole_word)
                      : RSR_TUT_BOOL("rewire.find.word", &o.whole_word);
    ImGui::SameLine();
    if (toggle("Exact", !o.close, "Exact matches only"))
    {
        o.close = false;
        changed = true;
    }
    folder ? RSR_TUT_CONTROL("rewire.search.exact") : RSR_TUT_CONTROL("rewire.find.exact");
    ImGui::SameLine(0, 0);
    if (toggle("Similar", o.close, "Also find text that is nearly the same"))
    {
        o.close = true;
        changed = true;
    }
    changed |= folder ? RSR_TUT_BOOL("rewire.search.close", &o.close)
                      : RSR_TUT_BOOL("rewire.find.close", &o.close);
    if (o.close)
    {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(90 * sc());
        const int before = o.differences;
        if (ImGui::InputInt("##differences", &o.differences))
        {
            o.differences = std::max(1, o.differences);
            changed |= before != o.differences;
        }
        changed |= folder ? RSR_TUT_INT("rewire.search.differences", &o.differences)
                          : RSR_TUT_INT("rewire.find.differences", &o.differences);
        tip("Characters that may differ (added, removed or changed)");
    }
    return changed;
}

void module_bar(Ui &u, State &s)
{
    const float h = std::round(48 * sc());
    bar_begin("##sqre-bar", h);
    if (const bool hit = ImGui::Button("Open folder"); (RSR_TUT_TARGET("rewire.open_folder"), hit))
        pick_workspace(u, s);
    if (!u.workspace.empty())
    {
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ui::push_font_semibold();
        ImGui::TextUnformatted(
            path_text(u.workspace.filename().empty() ? u.workspace : u.workspace.filename()).c_str());
        RSR_TUT_TARGET("rewire.folder_name");
        ui::pop_font();
        tip(path_text(u.workspace, false).c_str());
        ImGui::SameLine(0, 24 * sc());
        auto *d = active(u);
        ImGui::BeginDisabled(!d || !unsaved(*d));
        if (const bool hit = ImGui::Button("Save"); (RSR_TUT_TARGET("rewire.save"), hit))
            save_doc(u, *d);
        ImGui::EndDisabled();
        ui::item_tooltip(!d              ? "Open a file first"
                         : !unsaved(*d) ? "This file has no unsaved changes"
                                        : "Write this file (Ctrl+S)");
        ImGui::SameLine();
        ImGui::BeginDisabled(std::none_of(u.docs.begin(), u.docs.end(),
                                          [](const auto &o) { return unsaved(*o); }));
        if (const bool hit = ImGui::Button("Save all"); (RSR_TUT_TARGET("rewire.save_all"), hit))
            save_all(u);
        ImGui::EndDisabled();
        ui::item_tooltip("Write every open file that has unsaved changes (Ctrl+Shift+S)");
    }
    const bool busy = u.compileJob.valid();
    const auto &style = ImGui::GetStyle();
    auto width = [&](const char *label) {
        return ImGui::CalcTextSize(label).x + style.FramePadding.x * 2;
    };
    const float right = width("SERVER") + width("CLIENT") + width("UI") + width(busy ? "Cancel" : "Compile") +
                        style.ItemSpacing.x + 24 * sc() + 12 * sc();
    ImGui::SameLine();
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), ImGui::GetWindowWidth() - right));
    ImGui::BeginDisabled(busy);
    const std::pair<const char *, unsigned> vms[] = {
        {"SERVER", sq::context_server}, {"CLIENT", sq::context_client}, {"UI", sq::context_ui}};
    for (int i = 0; i < 3; ++i)
    {
        if (i)
            ImGui::SameLine(0, 0);
        if (toggle(vms[i].first, (u.contexts & vms[i].second) != 0, nullptr))
            u.contexts ^= vms[i].second;
        ui::item_tooltip(vms[i].second == sq::context_server   ? "Compile the scripts that run the rules of the match"
                         : vms[i].second == sq::context_client ? "Compile the scripts that run on each player's PC"
                                                               : "Compile the scripts that run the menus");
        RSR_TUT_CONTROL_N("rewire.vm.", vms[i].first);
    }
    ImGui::EndDisabled();
    ImGui::SameLine(0, 24 * sc());
    if (busy)
    {
        if (ImGui::Button("Cancel"))
            u.compileCancel = true;
    }
    else
    {
        ImGui::BeginDisabled(u.workspace.empty() || !u.contexts);
        if (ui::primary_button("Compile"))
            start_compile(u, s);
        ImGui::EndDisabled();
        ui::item_tooltip(u.workspace.empty() ? "Open a folder with scripts first"
                         : !u.contexts      ? "Turn on SERVER, CLIENT or UI first"
                         : skit::game_root(s).empty()
                             ? "Compile uses the game. Its folder is not known yet, so RUT asks for it: pick the "
                               "folder that holds the game's program (F7)"
                             : "Saves the open files, then compiles them with the game's own VMs (F7)");
    }
    ImGui::EndChild();
}

void file_row(Ui &u, std::size_t i, const std::string &label)
{
    const auto &p = u.files[i];
    const int open = find_open(u, p);
    const bool dirty = open >= 0 && u.docs[open]->doc.dirty();
    const bool binary = refs::binary(u, i);
    ImGui::PushID(int(i));
    ImGui::BeginDisabled(binary);
    if (ImGui::Selectable((label + (dirty ? " *" : "")).c_str(), open >= 0 && open == u.active))
        open_file(u, p);
    ImGui::EndDisabled();
    RSR_TUT_CONTROL_N("rewire.files.file.", path_text(p.filename()));
    ImGui::PopID();
}
void tree(Ui &u, const Node &n, std::size_t depth = 0, bool onPath = true)
{
    std::vector<std::string> want; // folder names of u.reveal below the workspace, built like the tree
    if (!u.reveal.empty())
        for (const auto &part : u.reveal.lexically_relative(u.workspace))
            want.push_back(path_text(part));
    for (const auto &[name, child] : n.dirs)
    {
        const bool next = onPath && depth + 1 < want.size() && want[depth] == name;
        if (next)
            ImGui::SetNextItemOpen(true);
        if (ImGui::TreeNodeEx(name.c_str(), ImGuiTreeNodeFlags_SpanAvailWidth))
        {
            tree(u, child, depth + 1, next);
            ImGui::TreePop();
        }
    }
    for (const auto i : n.files)
    {
        file_row(u, i, path_text(u.files[i].filename()));
        if (onPath && !want.empty() && u.files[i] == u.reveal)
            ImGui::SetScrollHereY(.25f);
    }
    if (depth == 0)
        u.reveal.clear();
}
std::string lower_ascii(std::string s)
{
    for (auto &c : s)
        if (c >= 'A' && c <= 'Z')
            c = char(c + 32);
    return s;
}
#include "rewire_file_checks.inl"
#include "rewire_api_reference.inl"
#include "convar_browser.inl"
void files_pane(Ui &u)
{
    ui::search_field("##sqre-filter", u.filter, int(sizeof u.filter), "Filter files", nullptr,
                     ImGui::GetContentRegionAvail().x);
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .6f);
    bool scope = refs::kind_picker(u);
    if (RSR_TUT_BOOL("rewire.files.all", &u.allFiles))
    {
        refs::store().shown = u.allFiles ? refs::kAllFiles : refs::kScripts;
        scope = true;
    }
    if (scope)
    {
        build_tree(u);
        start_scan(u);
    }
    ImGui::SameLine();
    if (const bool hit = ui::link_button("Refresh##sqre"); (RSR_TUT_CONTROL("rewire.files.refresh"), hit))
        start_scan(u);
    ImGui::BeginChild("##sqre-files", {0, 0});
    RSR_TUT_TARGET_WINDOW("rewire.files.list");
    if (u.scanJob.valid() && u.files.empty())
        ImGui::TextDisabled("Reading the folder");
    else if (u.files.empty())
        ImGui::TextWrapped("%s", u.allFiles ? "This folder is empty. Use Open folder to choose another one."
                                            : "This folder has no scripts. Choose All files above to see everything in "
                                              "it, or use Open folder to choose another one.");
    else if (u.filter[0])
    {
        const auto want = lower_ascii(u.filter);
        if (!u.filterValid || u.filterKey != want)
        {
            u.filterHits.clear();
            for (std::size_t i = 0; i < u.files.size(); ++i)
                if (refs::listed(u, i) && lower_ascii(shown(u, u.files[i])).find(want) != std::string::npos)
                    u.filterHits.push_back(i);
            u.filterKey = want;
            u.filterValid = true;
        }
        const auto &hits = u.filterHits;
        if (hits.empty())
            ImGui::TextWrapped("%s", u.allFiles ? "No file matches this name."
                                                : "No script matches this name. Choose All files above to look at the "
                                                  "other files too.");
        ImGuiListClipper clip;
        clip.Begin(int(hits.size()));
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
                file_row(u, hits[i], shown(u, u.files[hits[i]]));
    }
    else
        tree(u, u.tree);
    ImGui::EndChild();
}
void search_pane(Ui &u)
{
    bool changed = false;
    if (u.focusSearch)
    {
        ImGui::SetKeyboardFocusHere();
        u.focusSearch = false;
    }
    ImGui::SetNextItemWidth(-1);
    changed |= ImGui::InputTextWithHint("##ws-find", "Find in folder", &u.wsQuery);
    changed |= RSR_TUT_STRING("rewire.search.text", &u.wsQuery);
    changed |= find_options(u.wsOptions, true);
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##ws-replace", "Replace with", &u.wsReplacement);
    RSR_TUT_STRING("rewire.search.replace_with", &u.wsReplacement);
    const bool searching = u.searchJob.valid();
    if (changed)
    {
        stop_search(u);
        u.searchDue = ImGui::GetTime() + .25;
        u.searchStale = true;
    }
    if (u.searchStale && ImGui::GetTime() >= u.searchDue)
        start_search(u);
    ImGui::BeginDisabled(searching || u.searchStale || u.results.empty());
    if (const bool hit = ImGui::Button("Replace all"); (RSR_TUT_TARGET("rewire.search.replace_all"), hit))
        replace_in_workspace(u);
    ImGui::EndDisabled();
    ui::item_tooltip(u.wsQuery.empty()                     ? "Type what to find first"
                     : searching || u.searchStale          ? "Wait for the search to finish"
                     : u.results.empty()                   ? "Nothing was found, so there is nothing to replace"
                                         : "Files that are not open are written to disk at once. Open files change "
                                           "in the editor and wait for Save. Undo replace brings all of them back.");
    if (!u.undo.empty())
    {
        ImGui::SameLine();
        if (const bool hit = ImGui::Button("Undo replace"); (RSR_TUT_TARGET("rewire.search.undo"), hit))
            undo_replace(u);
        ui::item_tooltip("Puts the old text back in every file of the last Replace all");
    }
    if (searching)
        ImGui::TextDisabled("Searching %zu of %zu files", u.searched->load(), u.files.size());
    else if (!u.wsQuery.empty())
        ImGui::TextDisabled("%zu %s in %zu %s", u.results.size(), u.results.size() == 1 ? "match" : "matches",
                            u.resultFiles, u.resultFiles == 1 ? "file" : "files");
    else
        ImGui::TextWrapped("%s", u.allFiles ? "Searches every file of the folder."
                                            : "Searches every script of the folder. Choose All files on the Files page "
                                              "to search the other files too.");
    ImGui::BeginChild("##ws-results", {0, 0}, 0, ImGuiWindowFlags_HorizontalScrollbar);
    RSR_TUT_TARGET_WINDOW("rewire.search.results");
    ImGuiListClipper clip;
    clip.Begin(int(u.rows.size()));
    while (clip.Step())
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
        {
            const auto row = u.rows[i];
            const auto &r = u.results[row.index];
            ImGui::PushID(i);
            if (row.header)
            {
                ui::push_font_semibold();
                if (ImGui::Selectable(shown(u, r.path).c_str()))
                    open_file(u, r.path);
                ui::pop_font();
            }
            else
            {
                const auto first = std::min(r.preview.find_first_not_of(" \t"), r.preview_begin);
                const auto label = std::to_string(r.line) + "  " + r.preview.substr(first);
                if (ImGui::Selectable(label.c_str()))
                    if (auto *d = open_file(u, r.path))
                    {
                        jump(*d, r.match.begin, r.match.end - r.match.begin, true);
                        RSR_TUT_EVENT("rewire.result_opened");
                    }
            }
            ImGui::PopID();
        }
    ImGui::EndChild();
}

void find_bar(Ui &u, Open &d)
{
    const auto &t = ui::tok();
    const bool edit = inside(u, d.doc.path);
    ImGui::SetCursorPosX(12 * sc());
    if (u.focusFind)
    {
        ImGui::SetKeyboardFocusHere();
        u.focusFind = false;
    }
    ImGui::SetNextItemWidth(260 * sc());
    bool edited = ImGui::InputTextWithHint("##find", "Find", &u.query);
    edited |= RSR_TUT_STRING("rewire.find.text", &u.query);
    if (edited)
        u.current = -1;
    if (ImGui::IsItemDeactivated() && ImGui::IsKeyPressed(ImGuiKey_Enter, false))
    {
        step(u, d, ImGui::GetIO().KeyShift ? -1 : 1);
        u.focusFind = true;
    }
    ImGui::SameLine();
    if (find_options(u.options, false))
        u.current = -1;
    refresh_matches(u, d);
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    if (u.query.empty())
        ImGui::TextDisabled("Type to find");
    else if (d.matches.empty())
        toned(t.err, "No matches");
    else if (u.current >= 0 && u.current < int(d.matches.size()))
        ImGui::Text("%d of %zu", u.current + 1, d.matches.size());
    else
        ImGui::Text("%zu matches", d.matches.size());
    ImGui::SameLine();
    if (const bool hit = ImGui::Button("Previous"); (RSR_TUT_CONTROL("rewire.find.previous"), hit))
        step(u, d, -1);
    ImGui::SameLine();
    if (const bool hit = ImGui::Button("Next"); (RSR_TUT_CONTROL("rewire.find.next"), hit))
        step(u, d, 1);
    ImGui::SameLine();
    if (const bool hit = ImGui::Button("Close##find"); (RSR_TUT_CONTROL("rewire.find.hide"), hit))
        u.finding = false;
    if (u.replacing)
    {
        ImGui::SetCursorPosX(12 * sc());
        ImGui::SetNextItemWidth(260 * sc());
        ImGui::InputTextWithHint("##replace", "Replace with", &u.replacement);
        RSR_TUT_STRING("rewire.find.replace_with", &u.replacement);
        ImGui::BeginDisabled(!edit || d.matches.empty());
        ImGui::SameLine();
        if (const bool hit = ImGui::Button("Replace");
            ((tutorial_file(d) ? RSR_TUT_CONTROL("rewire.find.replace") : (void)0), hit))
            replace_current(u, d);
        ImGui::SameLine();
        if (const bool hit = ImGui::Button("Replace all##file");
            ((tutorial_file(d) ? RSR_TUT_CONTROL("rewire.find.replace_all") : (void)0), hit))
            replace_in_file(u, d);
        ImGui::EndDisabled();
    }
}
void banner(Ui &u, Open &d, int index, bool &closed)
{
    const auto &t = ui::tok();
    if (d.closing)
    {
        ImGui::SetCursorPosX(12 * sc());
        ImGui::AlignTextToFramePadding();
        toned(t.accent, "This file has unsaved changes");
        ImGui::SameLine();
        if (const bool hit = ImGui::Button("Save and close"); (RSR_TUT_TARGET("rewire.closing.save"), hit && save_doc(u, d, false)))
        {
            RSR_TUT_EVENT("rewire.close_answered");
            close_doc(u, index);
            show_pending(u);
            closed = true;
            return;
        }
        ImGui::SameLine();
        if (const bool hit = ImGui::Button("Discard"); (RSR_TUT_TARGET("rewire.closing.discard"), hit))
        {
            RSR_TUT_EVENT("rewire.close_answered");
            close_doc(u, index);
            show_pending(u);
            closed = true;
            return;
        }
        ImGui::SameLine();
        if (const bool hit = ImGui::Button("Keep open"); (RSR_TUT_TARGET("rewire.closing.keep"), hit))
        {
            d.closing = false;
            RSR_TUT_EVENT("rewire.close_answered");
            show_pending(u);
        }
    }
    if (d.conflict || d.external)
    {
        ImGui::SetCursorPosX(12 * sc());
        ImGui::AlignTextToFramePadding();
        toned(t.err, "Changed on disk by another program");
        ImGui::SameLine();
        if (const bool hit = ImGui::Button("Keep mine and save"); (RSR_TUT_TARGET("rewire.disk.keep"), hit))
        {
            save_doc(u, d, true);
            RSR_TUT_EVENT("rewire.disk_answered");
        }
        ImGui::SameLine();
        if (const bool hit = ImGui::Button("Load from disk"); (RSR_TUT_TARGET("rewire.disk.load"), hit))
        {
            reload(u, d);
            RSR_TUT_EVENT("rewire.disk_answered");
        }
    }
}
void editor_pane(Ui &u, State &s, float h)
{
    const auto &t = ui::tok();
    if (u.docs.empty())
    {
        ImGui::Dummy({0, h * .4f});
        const char *text = "Click a file on the left to open it";
        ImGui::SetCursorPosX(std::max(0.f, (ImGui::GetWindowWidth() - ImGui::CalcTextSize(text).x) * .5f));
        ImGui::TextDisabled("%s", text);
        return;
    }
    enum class Close
    {
        None,
        This,
        Others,
        Left,
        Right
    };
    Close action = Close::None;
    int target = -1;
    // Position of each file's tab on screen; tabs can be dragged into another order.
    std::vector<int> order(u.docs.size(), -1);
    const int select = u.select;
    u.select = -1;
    RSR_TUT_TARGET_RECT("rewire.tabs", ImGui::GetCursorScreenPos(),
                        ImVec2(ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x,
                               ImGui::GetCursorScreenPos().y + ImGui::GetFrameHeight()));
    if (ImGui::BeginTabBar("##sqre-tabs", ImGuiTabBarFlags_Reorderable | ImGuiTabBarFlags_FittingPolicyScroll |
                                              ImGuiTabBarFlags_TabListPopupButton))
    {
        for (int i = 0; i < int(u.docs.size()); ++i)
        {
            auto &d = *u.docs[i];
            const auto full = path_text(d.doc.path, false);
            bool open = true;
            const auto label = path_text(d.doc.path.filename()) + "###" + full;
            ImGuiTabItemFlags flags = (d.doc.dirty() ? ImGuiTabItemFlags_UnsavedDocument : 0) |
                                      (select == i ? ImGuiTabItemFlags_SetSelected : 0);
            if (ImGui::BeginTabItem(label.c_str(), &open, flags))
            {
                if (select < 0 && u.active != i)
                {
                    u.active = i;
                    u.current = -1;
                }
                ImGui::EndTabItem();
            }
            RSR_TUT_CONTROL_N("rewire.tab.", path_text(d.doc.path.filename()));
            auto *bar = ImGui::GetCurrentTabBar();
            if (auto *tab = ImGui::TabBarFindTabByID(bar, ImGui::GetItemID()))
                order[i] = ImGui::TabBarGetTabOrder(bar, tab);
            tip(full.c_str());
            if (!open)
                action = Close::This, target = i;
            if (ImGui::BeginPopupContextItem())
            {
                RSR_TUT_STATE("rewire.tab_menu_open", true);
                const auto item = [&](const char *name, Close kind, bool enabled) {
                    if (ImGui::MenuItem(name, nullptr, false, enabled))
                        action = kind, target = i;
                };
                item("Close this tab", Close::This, true);
                item("Close other tabs", Close::Others, bar->Tabs.Size > 1);
                item("Close all tabs to left", Close::Left, order[i] > 0);
                item("Close all tabs to right", Close::Right, order[i] >= 0 && order[i] + 1 < bar->Tabs.Size);
                ImGui::EndPopup();
            }
        }
        ImGui::EndTabBar();
    }
    if (action != Close::None)
    {
        std::vector<int> indices;
        for (int i = 0; i < int(u.docs.size()); ++i)
            if (action == Close::This     ? i == target
                : action == Close::Others ? i != target
                : action == Close::Left   ? order[i] < order[target]
                                          : order[i] > order[target])
                indices.push_back(i);
        request_close(u, indices, action == Close::This ? nullptr : u.docs[target].get());
    }
    auto *d = active(u);
    if (!d)
        return;
    bool closed = false;
    banner(u, *d, u.active, closed);
    if (closed)
        return;
    if (u.finding)
        find_bar(u, *d);
    const bool edit = inside(u, d->doc.path);
    if (!edit)
    {
        ImGui::SetCursorPosX(12 * sc());
        ImGui::TextDisabled("Read only: this file is not in the open folder. Use Open folder to open its folder");
    }
    refs::owner_bar(s, *d);
    auto &e = d->editor;
    refresh_matches(u, *d);
    e.marks.clear();
    for (std::size_t i = 0; i < d->matches.size(); ++i)
    {
        const bool cur = int(i) == u.current;
        auto fill = ImGui::ColorConvertU32ToFloat4(t.accent);
        fill.w = cur ? .55f : .25f;
        e.marks.push_back({d->matches[i].begin, d->matches[i].end, ImGui::GetColorU32(fill)});
    }
    e.line_marks.clear();
    refs::mark_notes(*d);
    mark_lines(u, *d); // last, so a compile error keeps its colour
    e.assist = refs::assist_for(*d);
    e.syntax = refs::language_of(d->doc.path) == "keyvalues" ? TextSyntax::keyvalues : TextSyntax::script;
    ImGui::PushID(path_text(d->doc.path, false).c_str());
    RSR_TUT_TARGET_RECT("rewire.editor", ImGui::GetCursorScreenPos(),
                        ImVec2(ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x,
                               ImGui::GetCursorScreenPos().y + ImGui::GetContentRegionAvail().y));
    ui::push_font_mono();
    rsr::code_editor(e, ImGui::GetFont(), d->doc.text, edit);
    ui::pop_font();
    ImGui::PopID();
}
void problems_pane(Ui &u)
{
    const auto &t = ui::tok();
    const float h = std::round(36 * sc());
    RSR_TUT_TARGET_WINDOW("rewire.problems");
    bar_begin("##problems-head", h);
    ui::push_font_semibold();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Problems");
    ui::pop_font();
    if (u.compileJob.valid())
    {
        std::string text;
        {
            std::lock_guard lock(u.progressLock);
            text = u.progress;
        }
        ImGui::SameLine(0, 16 * sc());
        toned(t.accent, text);
    }
    else
        for (const auto &c : u.result.contexts)
        {
            ImGui::SameLine(0, 16 * sc());
            toned(!c.ran     ? t.dim
                  : c.passed ? t.ok
                             : t.err,
                  c.vm + (!c.ran     ? " not checked"
                          : c.passed ? " passed"
                                     : " failed"));
            if (!c.note.empty())
                tip(c.note.c_str());
        }
    ImGui::EndChild();
    ImGui::BeginChild("##problems", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_HorizontalScrollbar);
    refs::note_rows(u);
    if (!u.result.failure.empty())
        toned(t.err, u.result.failure);
    for (const auto &c : u.result.contexts)
        if (!c.ran && !c.note.empty())
            toned(t.dim, c.vm + ": " + c.note);
    if (!u.compiled && !u.compileJob.valid())
        ImGui::TextDisabled("Compile checks every script of this folder with the game. Errors are listed here");
    else if (u.compiled && u.result.failure.empty() && u.result.diagnostics.empty() && !u.result.contexts.empty() &&
             std::all_of(u.result.contexts.begin(), u.result.contexts.end(),
                         [](const auto &c) { return c.ran && c.passed; }))
        toned(t.ok, "No errors: the game accepted the scripts it loaded");
    int i = 0;
    for (const auto &d : u.result.diagnostics)
    {
        ImGui::PushID(i++);
        std::string where = d.path.empty() ? std::string() : shown(u, d.path);
        if (d.line)
            where += " line " + std::to_string(d.line);
        if (d.column)
            where += " column " + std::to_string(d.column);
        ImGui::PushStyleColor(ImGuiCol_Text, t.err);
        const bool hit = ImGui::Selectable((d.vm + "  " + d.message).c_str());
        ImGui::PopStyleColor();
        if (!d.path.empty())
            tip("Click to open the script at this place");
        if (hit)
            goto_diagnostic(u, d);
        ImGui::Indent();
        ImGui::TextDisabled("%s", where.c_str());
        if (!d.source.empty())
        {
            ui::push_font_mono();
            ImGui::TextUnformatted(d.source.c_str());
            ui::pop_font();
        }
        ImGui::Unindent();
        ImGui::PopID();
    }
    ImGui::EndChild();
}
void keys(Ui &u, State &s)
{
    if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))
        return;
    auto *d = active(u);
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_S) && d && (unsaved(*d) || inside(u, d->doc.path)))
        save_doc(u, *d);
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_S))
        save_all(u);
    const bool replace = ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_H);
    if ((replace || ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_F)) && d)
    {
        rsr::keys::claim_chord(ImGuiMod_Ctrl | ImGuiKey_F);
        u.finding = u.focusFind = true;
        u.replacing = replace;
        u.current = -1;
        const auto a = d->editor.selection_first, b = std::min(d->editor.selection_last, d->doc.text.size());
        if (b > a && d->doc.text.find('\n', a) >= b)
            u.query = d->doc.text.substr(a, b - a);
    }
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_F))
    {
        u.side = 1;
        u.focusSearch = true;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_F3, false) && d && !u.query.empty())
    {
        rsr::keys::claim_chord(ImGuiKey_F3);
        u.finding = true;
        step(u, *d, ImGui::GetIO().KeyShift ? -1 : 1);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_F7, false))
        start_compile(u, s);
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_W) && d)
    {
        if (d->doc.dirty())
            d->closing = true;
        else
            close_doc(u, u.active);
    }
}
// ---------------------------------------------------------------- tutorials (research/tutorials/API.md)
// Everything a tutorial may change here, put back when it ends.
struct TutorialHold
{
    fs::path workspace, active;
    std::optional<std::string> remembered; // the folder stored for the next start
    std::string filter, query, replacement, wsQuery, wsReplacement;
    sq::FindOptions options, wsOptions;
    unsigned contexts = 0;
    int side = 0;
    bool finding = false, replacing = false, allFiles = false;
    std::vector<Replaced> undo;
    sq::CompileResult result;
    bool compiled = false;
};
std::optional<std::string> remembered_folder(const State &s)
{
    const auto it = s.values.find("squirrel_re/workspace");
    return it == s.values.end() ? std::nullopt : std::optional<std::string>(it->second);
}
void remember_folder(State &s, const std::optional<std::string> &folder)
{
    if (folder)
        s.values["squirrel_re/workspace"] = *folder;
    else
        s.values.erase("squirrel_re/workspace");
}
void close_tutorial_files(Ui &u)
{
    for (int i = int(u.docs.size()) - 1; i >= 0; --i)
        if (rsr::ui::tutorial::in_workspace(u.docs[i]->doc.path))
            close_doc(u, i);
}
void tutorial_hold(Ui &u, State &s)
{
    auto *d = active(u);
    TutorialHold hold{u.workspace, d ? d->doc.path : fs::path(),
                      remembered_folder(s), u.filter, u.query, u.replacement, u.wsQuery,
                      u.wsReplacement, u.options, u.wsOptions, u.contexts, u.side, u.finding, u.replacing, u.allFiles,
                      u.undo, u.result, u.compiled};
    rsr::ui::tutorial::on_exit([&u, &s, hold = std::move(hold)] {
        close_tutorial_files(u);
        if (!rsr::ui::tutorial::in_workspace(u.workspace))
            return; // the user opened a folder of their own meanwhile
        const bool scope = hold.allFiles != u.allFiles;
        u.allFiles = hold.allFiles;
        if (hold.workspace == u.workspace)
        {
            if (scope)
                start_scan(u);
        }
        else
        {
            set_workspace(u, s, hold.workspace);
            remember_folder(s, hold.remembered);
            u.undo = hold.undo;
            u.result = hold.result;
            u.compiled = hold.compiled;
            settings(s);
        }
        std::snprintf(u.filter, sizeof u.filter, "%s", hold.filter.c_str());
        u.query = hold.query;
        u.replacement = hold.replacement;
        u.wsQuery = hold.wsQuery;
        u.wsReplacement = hold.wsReplacement;
        u.options = hold.options;
        u.wsOptions = hold.wsOptions;
        u.contexts = hold.contexts;
        u.side = hold.side;
        u.finding = hold.finding;
        u.replacing = hold.replacing;
        u.searchStale = true;
        if (const int i = find_open(u, hold.active); i >= 0)
            u.active = u.select = i;
    });
}
fs::path tutorial_path(const char *relative)
{
    return rsr::ui::tutorial::example(relative).make_preferred();
}
// The practice folder becomes the workspace for this tutorial only: the remembered folder stays the user's.
void open_tutorial_folder(Ui &u, State &s)
{
    const auto folder = tutorial_path("rewire");
    std::error_code ec;
    if (!fs::is_directory(folder, ec))
        return;
    close_tutorial_files(u);
    const auto remembered = remembered_folder(s);
    set_workspace(u, s, folder);
    remember_folder(s, remembered);
    u.side = 0;
    u.filter[0] = 0;
    u.finding = u.replacing = false;
}
void type_tutorial_line(Open &d, const std::string &line)
{
    if (!d.doc.text.empty() && d.doc.text.back() != '\n')
        d.doc.text += '\n';
    const auto at = d.doc.text.size();
    d.doc.text += line + "\n";
    d.editor.reload = true;
    jump(d, at, line.size(), true);
}
// Requests act on the practice folder and its files only.
void tutorial_requests(Ui &u, State &s)
{
    const auto practice = [&u]() -> Open * {
        auto *d = active(u);
        return d && tutorial_file(*d) ? d : nullptr;
    };
    const auto folder = [&u, &s] {
        if (!rsr::ui::tutorial::in_workspace(u.workspace))
            open_tutorial_folder(u, s);
    };
    if (RSR_TUT_DO("rewire.prepare"))
        tutorial_hold(u, s);
    if (RSR_TUT_DO("rewire.open_example"))
    {
        tutorial_hold(u, s);
        open_tutorial_folder(u, s);
    }
    if (const char *arg = RSR_TUT_REQUEST("rewire.show_file"))
    {
        tutorial_hold(u, s);
        folder();
        u.side = 0;
        u.filter[0] = 0;
        u.reveal = tutorial_path(arg);
    }
    if (const char *arg = RSR_TUT_REQUEST("rewire.open_file"))
    {
        tutorial_hold(u, s);
        folder();
        u.side = 0;
        u.filter[0] = 0;
        u.reveal = tutorial_path(arg);
        open_file(u, u.reveal);
    }
    if (const char *arg = RSR_TUT_REQUEST("rewire.show_side"))
    {
        tutorial_hold(u, s);
        u.side = std::string_view(arg) == "search" ? 1 : 0;
    }
    if (RSR_TUT_DO("rewire.clear_filter"))
    {
        tutorial_hold(u, s);
        u.side = 0;
        u.filter[0] = 0;
    }
    if (const char *arg = RSR_TUT_REQUEST("rewire.show_find"))
    {
        tutorial_hold(u, s);
        u.finding = true;
        u.replacing = std::string_view(arg) == "replace";
        if (std::string_view(arg) == "close")
            u.options.close = true;
    }
    if (const char *arg = RSR_TUT_REQUEST("rewire.type_line"))
        if (auto *d = practice())
            type_tutorial_line(*d, arg);
    if (RSR_TUT_DO("rewire.open_first_result"))
        if (!u.results.empty() && rsr::ui::tutorial::in_workspace(u.results.front().path))
        {
            const auto &r = u.results.front();
            if (auto *d = open_file(u, r.path))
            {
                jump(*d, r.match.begin, r.match.end - r.match.begin, true);
                RSR_TUT_EVENT("rewire.result_opened");
            }
        }
    if (RSR_TUT_DO("rewire.close_tab"))
        if (auto *d = practice(); d && d->doc.dirty())
            d->closing = true;
    // Plays the other program: adds a line to the practice file on disk while the editor holds different text.
    if (const char *arg = RSR_TUT_REQUEST("rewire.change_on_disk"))
        if (auto *d = practice())
        {
            const std::string line = arg;
            if (!d->doc.dirty())
                type_tutorial_line(*d, line);
            std::ofstream(d->doc.path, std::ios::binary | std::ios::app) << line << '\n';
        }
}
// True while the keyboard is still writing into a text field, so a step does not move on in the middle of a word.
bool tutorial_typing()
{
    const auto &g = *ImGui::GetCurrentContext();
    return g.ActiveId && g.ActiveId == g.InputTextState.ID && g.InputTextState.CursorAnim < .9f;
}
// The user's scripts with unsaved changes; a tutorial leaves the open folder alone while there are any.
bool user_unsaved(const Ui &u)
{
    return std::any_of(u.docs.begin(), u.docs.end(), [](const auto &o) {
        return o->doc.dirty() && !rsr::ui::tutorial::in_workspace(o->doc.path);
    });
}
void tutorial_states(Ui &u)
{
    auto *d = active(u);
    const bool practice = d && tutorial_file(*d);
    RSR_TUT_STATE("rewire.unsaved", user_unsaved(u));
    RSR_TUT_STATE("rewire.example_open", rsr::ui::tutorial::in_workspace(u.workspace) && !u.files.empty() &&
                                             rsr::ui::tutorial::in_workspace(u.files.front()));
    RSR_TUT_STATE("rewire.example_active", practice);
    RSR_TUT_STATE("rewire.example_dirty", practice && d->doc.dirty() && !tutorial_typing());
    RSR_TUT_STATE("rewire.asking_to_close", practice && d->closing);
    RSR_TUT_STATE("rewire.asking_about_disk", practice && (d->external || d->conflict));
    RSR_TUT_STATE("rewire.all_files", u.allFiles);
    RSR_TUT_STATE("rewire.side_files", u.side == 0);
    RSR_TUT_STATE("rewire.side_search", u.side == 1);
    RSR_TUT_STATE("rewire.find_open", d && u.finding);
    RSR_TUT_STATE("rewire.replace_open", d && u.finding && u.replacing);
    RSR_TUT_STATE("rewire.find_case_on", u.options.match_case);
    RSR_TUT_STATE("rewire.find_word_on", u.options.whole_word);
    RSR_TUT_STATE("rewire.find_close_on", u.options.close);
    RSR_TUT_STATE("rewire.find_differences_set", u.options.close && u.options.differences > 1);
    RSR_TUT_STATE("rewire.search_has_results",
                  !u.results.empty() && !u.searchStale && !u.searchJob.valid() && !tutorial_typing());
}

void draw(State &s)
{
    auto &u = view();
    poll(u, s); // first, so the remembered folder is open before a tutorial notes what to put back
    if (rsr::ui::tutorial::g_live)
    {
        // A request stays queued until the user's own unsaved scripts and running check are dealt with.
        if (rsr::ui::tutorial::in_workspace(u.workspace) || (!user_unsaved(u) && !u.compileJob.valid()))
            tutorial_requests(u, s);
        tutorial_states(u);
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {8 * sc(), 6 * sc()});
    ImGui::BeginChild("sqre-page", {0, 0}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    keys(u, s);
    module_bar(u, s);
    // Drawn in the editor column (or above the empty state), so appearing or dismissing moves no list rows.
    const auto notice = [&u] {
        if (u.notice.empty())
            return;
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {8 * sc(), 6 * sc()});
        ui::hint_box(u.notice.c_str(), Tone::Warn, ui::Icon::Warning);
        if (const bool hit = ui::link_button("Dismiss##sqre-notice");
            (RSR_TUT_CONTROL("rewire.notice.dismiss"), hit))
            u.notice.clear();
        ImGui::PopStyleVar();
    };
    const auto avail = ImGui::GetContentRegionAvail();
    if (u.workspace.empty())
    {
        notice();
        // The mods of the game whose folder RUT already knows are 1 click away.
        const auto mods = installed_mods(s);
        static const char *const buttons[] = {"Open folder", "Open installed mods"};
        const int chosen = ui::empty_state(
            "sqre-empty", ui::Icon::ReWire, "ReWire",
            "Open the folder of a mod to edit and search its scripts. Compile then checks them with the game's own "
            "SERVER, CLIENT and UI VMs.",
            buttons, mods.empty() ? 1 : 2);
        if (chosen == 0)
            pick_workspace(u, s);
        else if (chosen == 1)
        {
            set_workspace(u, s, mods);
            settings(s);
        }
    }
    else
    {
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
        const float grip = ui::met().space_xs;
        const auto columns = ui::pane_sides(ImGui::GetCursorScreenPos(), avail,
                                            {"rewire.side", 300 * sc(), ui::pane_list_least()}, {},
                                            ui::pane_form_least(), grip);
        ImGui::BeginChild("##sqre-side", {columns.first, avail.y}, 0, ImGuiWindowFlags_NoScrollbar);
        ImGui::PopStyleVar();
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {8 * sc(), 8 * sc()});
        ImGui::BeginChild("##sqre-side-body", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding,
                          ImGuiWindowFlags_NoScrollbar);
        static const char *const sides[] = {"Files", "Search", "API", "ConVars"};
        ImGui::SetNextItemWidth(-1);
        ui::segmented("##sqre-pane", &u.side, sides, 4);
        if (u.side == 0)
            files_pane(u);
        else if (u.side == 1)
            search_pane(u);
        else if (u.side == 2)
            refs::api_pane(u);
        else
            refs::console_pane(u);
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::EndChild();
        ImGui::SameLine(0, grip);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
        ImGui::BeginChild("##sqre-main", {0, avail.y}, 0, ImGuiWindowFlags_NoScrollbar);
        notice();
        const float least = 3 * ui::met().row_h;
        const auto rows = ui::pane_sides(ImGui::GetCursorScreenPos(), ImGui::GetContentRegionAvail(), {},
                                         {"rewire.problems", 190 * sc(), least}, least, grip, true);
        const float top = rows.rest;
        ImGui::BeginChild("##sqre-editor", {0, top}, 0, ImGuiWindowFlags_NoScrollbar);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {8 * sc(), 4 * sc()});
        editor_pane(u, s, top);
        ImGui::PopStyleVar();
        ImGui::EndChild();
        ImGui::Dummy({0, grip});
        ImGui::BeginChild("##sqre-problems", {0, 0}, 0, ImGuiWindowFlags_NoScrollbar);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {8 * sc(), 4 * sc()});
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {12 * sc(), 8 * sc()});
        problems_pane(u);
        ImGui::PopStyleVar(2);
        ImGui::EndChild();
        ImGui::EndChild();
        ImGui::PopStyleVar();
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
}
bool loading()
{
    auto &u = view();
    return refs::store().indexing.valid() || refs::store().checking.valid() || u.scanJob.valid() || u.searchJob.valid() || u.compileJob.valid();
}
// Asked on window close: unsaved script buffers are never dropped silently.
bool confirm_close(HWND owner)
{
    auto &u = view();
    std::size_t dirty = 0;
    for (const auto &d : u.docs)
        dirty += d->doc.dirty() && !rsr::ui::tutorial::in_workspace(d->doc.path);
    if (!dirty)
        return true;
    const auto text = std::to_wstring(dirty) + (dirty == 1 ? L" script file has unsaved changes. Save it?"
                                                        : L" script files have unsaved changes. Save them?");
    const int answer = rsr::dialogs::ask_unsaved(owner, text.c_str(), L"ReWire");
    if (answer == IDNO || (answer == IDYES && save_all(u)))
        return true;
    state().page = ReWirePage;
    state().workspace = true;
    return false;
}
// --ui-capture only: the folder named by RUT_CAPTURE_OPEN (first entry of a ';' list) or RUT_SQUIRREL_CAPTURE_INPUT
// becomes the workspace. A script file opens its folder with that file selected. RUT_CAPTURE_SELECT opens the first
// script whose shown path contains it (the Filter files match, case-insensitive); otherwise the first script opens.
// The opened script is revealed in the file tree.
void capture_open(State &s)
{
    auto &u = view();
    const auto env = [](const wchar_t *name) {
        std::array<wchar_t, 32768> b{};
        const auto n = rsr::env_setting_w(name, b.data(), DWORD(b.size()));
        return n && n < b.size() ? std::wstring(b.data(), n) : std::wstring();
    };
    auto input = env(L"RUT_CAPTURE_OPEN");
    input = input.substr(0, input.find(L';'));
    if (input.empty())
        input = env(L"RUT_SQUIRREL_CAPTURE_INPUT");
    if (input.empty())
        return;
    fs::path folder(input), file;
    std::error_code ec;
    if (fs::is_regular_file(folder, ec))
    {
        file = folder;
        folder = folder.parent_path();
    }
    u.restored = true;
    set_workspace(u, s, folder);
    u.scanJob.wait();
    poll(u, s);
    if (!file.empty())
    {
        open_file(u, u.reveal = file);
        return;
    }
    const auto want = lower_ascii(path_text(fs::path(env(L"RUT_CAPTURE_SELECT")), false));
    if (!want.empty())
        for (const auto &p : u.files)
            if (lower_ascii(shown(u, p)).find(want) != std::string::npos)
            {
                open_file(u, u.reveal = p);
                return;
            }
    if (!u.files.empty())
        open_file(u, u.reveal = u.files.front());
}
// RUT_CAPTURE_RUN=compile then runs the toolbar's Compile on the workspace (configured game root only, no picker);
// the capture waits for it (loading) so Problems shows the real result.
void capture_sample(State &s)
{
    capture_open(s);
    if (lower_ascii(rsr::env_setting_text("RUT_CAPTURE_RUN")) == "compile" && !skit::game_root(s).empty())
        start_compile(view(), s);
}
} // namespace sqre_ui

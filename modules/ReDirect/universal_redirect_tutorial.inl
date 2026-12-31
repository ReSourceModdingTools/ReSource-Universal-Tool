/* ReDirect: what the interactive tutorials (app/tutorials/tut_redirect.cpp) observe and ask for.
   tutorial_frame() runs once per frame before the page is drawn. With no tutorial running it only tests one bool.
   Every change made here goes to the practice scene inside the tutorial workspace, through the module's own
   functions, and is an ordinary undo step. Nothing here saves, exports, installs or replaces unsaved work.
   Included inside namespace skit after universal_redirect_gizmo.inl. */
namespace tut
{
namespace eng = ::rsr::ui::tutorial;
bool in_practice(const Ui &u)
{
    return u.open && !u.path.empty() && eng::in_workspace(path_utf8(u.path));
}
bool own_unsaved(const Ui &u)
{
    return u.open && u.dirty && !in_practice(u);
}
struct Seen
{
    bool valid = false, playing = false, snap = false;
    std::uint64_t loaded = 0;
    std::size_t undo = 0, redo = 0;
    unsigned nodes = 0, zones = 0, tracks = 0, markers = 0, clips = 0, muted = 0;
    double time = 0, px = 0, scroll = 0, start = 0, length = 0, at = 0;
    std::string clipboard, name, place, params, keys;
    Sel sel;
};
unsigned row_count(Ui &u, const char *key)
{
    auto *r = rows(u, key);
    return r ? r->Size() : 0;
}
std::string field(const V *row, const char *key)
{
    const V *v = row ? member(*row, key) : nullptr;
    return v ? dump(*v) : std::string();
}
Seen look(Ui &u)
{
    Seen s;
    s.valid = true;
    s.loaded = std::uint64_t(u.loadedRev);
    s.playing = u.playing;
    s.snap = u.snap;
    s.undo = u.undo.size();
    s.redo = u.redo.size();
    s.nodes = row_count(u, "skit_nodes");
    s.zones = row_count(u, "triggers");
    s.tracks = row_count(u, "tracks");
    s.markers = row_count(u, "markers");
    for (unsigned i = 0; i < s.tracks; ++i)
    {
        const V *muted = member((*rows(u, "tracks"))[i], "muted");
        s.muted += muted && muted->IsTrue();
        if (auto *c = clips(u, int(i)))
            s.clips += c->Size();
    }
    s.time = u.time;
    s.px = u.pxPerSec;
    s.scroll = u.scroll;
    s.clipboard = edit_state().clipboard;
    s.sel = u.sel;
    const V *row = u.sel.kind == Kind::Project ? nullptr : selected(u);
    s.name = field(row, "id") + field(row, "label");
    s.place = field(row, "origin") + field(row, "angles");
    s.params = field(row, "params");
    s.keys = field(row, "keyvalues");
    if (row)
    {
        s.start = num(member(*row, "start"));
        s.length = num(member(*row, "length"));
        s.at = num(member(*row, "time"));
    }
    return s;
}
/* What happened since the last frame; reported when the hand is off the control, so a drag or a typed value
   finishes before the tutorial moves on. */
struct Happened
{
    bool time = false, node = false, zone = false, track = false, marker = false, clip = false, clipGone = false;
    bool copied = false, undone = false, named = false, placed = false, slid = false, trimmed = false, set = false;
    bool key = false, muted = false, markerMoved = false, zoomed = false, snap = false;
};
struct Watch
{
    Seen last;
    Happened now;
};
Watch &watch()
{
    static Watch w;
    return w;
}
void observe(Ui &u)
{
    auto &w = watch();
    auto &h = w.now;
    const Seen s = look(u);
    const Seen &p = w.last;
    const auto &io = ImGui::GetIO();
    if (p.valid && p.loaded == s.loaded)
    {
        h.time |= s.time != p.time && !s.playing && !p.playing;
        h.snap |= s.snap != p.snap;
        h.zoomed |= (s.px != p.px || s.scroll != p.scroll) && (io.KeyCtrl || io.KeyShift);
        h.copied |= s.clipboard != p.clipboard;
        if (s.redo > p.redo)
            h.undone = true;
        else
        {
            h.node |= s.nodes > p.nodes;
            h.zone |= s.zones > p.zones;
            h.track |= s.tracks > p.tracks;
            h.marker |= s.markers > p.markers;
            h.clip |= s.clips > p.clips;
            h.clipGone |= s.clips < p.clips;
            h.muted |= s.muted != p.muted && s.tracks == p.tracks;
            if (s.sel == p.sel && s.sel.kind != Kind::Project && s.clips == p.clips && s.tracks == p.tracks)
            {
                h.named |= s.name != p.name;
                h.placed |= s.place != p.place;
                h.trimmed |= s.length != p.length;
                h.slid |= s.start != p.start && s.length == p.length;
                h.set |= s.params != p.params;
                h.key |= s.keys.size() > p.keys.size() && s.keys != "{}";
                h.markerMoved |= s.at != p.at;
            }
        }
    }
    else
        h = {};
    w.last = s;
    if (ImGui::IsAnyMouseDown() || ImGui::IsAnyItemActive())
        return;
    const Happened done = std::exchange(h, Happened{});
    if (done.time)
        RSR_TUT_EVENT("redirect.did.playhead");
    if (done.node)
        RSR_TUT_EVENT("redirect.did.position_added");
    if (done.zone)
        RSR_TUT_EVENT("redirect.did.zone_added");
    if (done.track)
        RSR_TUT_EVENT("redirect.did.track_added");
    if (done.marker)
        RSR_TUT_EVENT("redirect.did.marker_added");
    if (done.clip)
        RSR_TUT_EVENT("redirect.did.clip_added");
    if (done.clipGone)
        RSR_TUT_EVENT("redirect.did.clip_deleted");
    if (done.copied)
        RSR_TUT_EVENT("redirect.did.copied");
    if (done.undone)
        RSR_TUT_EVENT("redirect.did.undone");
    if (done.named)
        RSR_TUT_EVENT("redirect.did.renamed");
    if (done.placed)
        RSR_TUT_EVENT("redirect.did.moved");
    if (done.slid)
        RSR_TUT_EVENT("redirect.did.clip_moved");
    if (done.trimmed)
        RSR_TUT_EVENT("redirect.did.clip_trimmed");
    if (done.set)
        RSR_TUT_EVENT("redirect.did.setting_changed");
    if (done.key)
        RSR_TUT_EVENT("redirect.did.property_added");
    if (done.muted)
        RSR_TUT_EVENT("redirect.did.track_muted");
    if (done.markerMoved)
        RSR_TUT_EVENT("redirect.did.marker_moved");
    if (done.zoomed)
        RSR_TUT_EVENT("redirect.did.zoomed");
    if (done.snap)
        RSR_TUT_EVENT("redirect.did.snap_changed");
}

// ---------------------------------------------------------------- the practice scene
/* The scene that was open (never one with unsaved changes) comes back, with its undo steps, when the tutorial ends. */
void load_practice(Ui &u, const char *file)
{
    if (own_unsaved(u) || u.leaveAsk || u.exportQueued)
        return;
    struct Kept
    {
        bool open = false;
        J doc;
        std::string path, clipboard;
        std::vector<std::string> undo, redo;
        double time = 0;
    };
    auto kept = std::make_shared<Kept>();
    kept->clipboard = edit_state().clipboard;
    if (u.open && !in_practice(u))
    {
        kept->open = true;
        kept->doc.CopyFrom(u.doc, kept->doc.GetAllocator());
        kept->path = u.path;
        kept->undo = u.undo;
        kept->redo = u.redo;
        kept->time = u.time;
    }
    eng::on_exit([kept] {
        auto &v = view();
        edit_state().clipboard = kept->clipboard;
        /* Only the practice scene is put away; a scene the user opened or saved elsewhere meanwhile stays. */
        if (!in_practice(v))
            return;
        if (!kept->open)
        {
            v.open = v.dirty = false; /* the page starts an empty scene */
            return;
        }
        J doc;
        doc.CopyFrom(kept->doc, doc.GetAllocator());
        set_doc(v, std::move(doc), kept->path, false);
        v.undo = kept->undo;
        v.redo = kept->redo;
        v.time = kept->time;
        rebase(v);
    });
    add_state().armed = {};
    open_file(u, path_text(eng::example(file), false));
}

// ---------------------------------------------------------------- view and selection
int first_track(Ui &u, bool ofObject)
{
    for (int i = 0; i < int(row_count(u, "tracks")); ++i)
        if (track_actor(u, i).empty() != ofObject)
            return i;
    return -1;
}
void choose(Ui &u, Sel s)
{
    if (item_of(u, s))
        set_selection(u, {s});
}
/* Selecting something and choosing a tab in the same frame must not end on Properties. */
void to_tab(Ui &u, int tab)
{
    u.shownSel = u.sel;
    u.tab = tab;
}
void show(Ui &u, std::string_view what)
{
    eng::on_exit([tab = u.tab, category = add_state().category, mode = sequence_gizmo_state().mode] {
        auto &v = view();
        add_state().category = category;
        add_state().armed = {};
        sequence_gizmo_state().mode = mode;
        to_tab(v, tab);
    });
    const std::pair<std::string_view, int> categories[] = {
        {"add.characters", 0}, {"add.props", 1}, {"add.positions", 2}, {"add.zones", 3}};
    for (auto &[name, k] : categories)
        if (what == name)
        {
            if (add_state().category != k)
                add_state().query[0] = 0;
            add_state().category = k;
            to_tab(u, PaneAdd);
        }
    if (what == "add")
        to_tab(u, PaneAdd);
    else if (what == "properties")
        to_tab(u, PaneProperties);
    else if (what == "problems")
        to_tab(u, PaneProblems);
    else if (what == "export")
        to_tab(u, PaneExport);
    else if (what == "object")
    {
        if (u.sel.kind != Kind::Actor)
            choose(u, {Kind::Actor, 0, -1});
        to_tab(u, PaneProperties);
    }
    else if (what == "object_track")
    {
        if ((u.sel.kind != Kind::Track && u.sel.kind != Kind::Clip) || track_actor(u, u.sel.a).empty())
            choose(u, {Kind::Track, first_track(u, true), -1});
        to_tab(u, PaneProperties);
    }
    else if (what == "scene_track")
    {
        if ((u.sel.kind != Kind::Track && u.sel.kind != Kind::Clip) || !track_actor(u, u.sel.a).empty())
            choose(u, {Kind::Track, first_track(u, false), -1});
        to_tab(u, PaneProperties);
    }
    else if (what == "marker_clip")
    {
        for (int t = 0; t < int(row_count(u, "tracks")); ++t)
            if (auto *c = clips(u, t))
                for (unsigned i = 0; i < c->Size(); ++i)
                    if (auto *type = clip_type(u, text_of(member((*c)[i], "type"))))
                        for (auto &p : type->params)
                            if (p.spec && text_of(member(*p.spec, "type")) == "marker_ref")
                                return choose(u, {Kind::Clip, t, int(i)});
    }
}

// ---------------------------------------------------------------- "Do it for me" on the practice scene
/* The longest free time on a track that another clip follows. */
bool free_gap(Ui &u, int track, double &from, double &to)
{
    auto *c = clips(u, track);
    if (!c)
        return false;
    std::vector<double> starts{0.};
    for (auto &row : c->GetArray())
        starts.push_back(num(member(row, "start")) + num(member(row, "length")));
    double best = 0;
    for (const double t : starts)
    {
        double lo, hi;
        if (gap_at(u, track, t, lo, hi) && std::isfinite(hi) && hi - t > best)
        {
            best = hi - t;
            from = t;
            to = hi;
        }
    }
    return best > 0;
}
void to_free_time(Ui &u)
{
    double from, to;
    if (free_gap(u, u.sel.a, from, to))
    {
        u.playing = false;
        u.time = from;
    }
}
/* A quarter of its length leaves room for the copies the next steps make. */
void shorten(Ui &u)
{
    V *clip = u.sel.kind == Kind::Clip ? selected(u) : nullptr;
    if (!clip)
        return;
    const double frame = 1 / fps(u), length = num(member(*clip, "length"));
    const double next = std::max(frame, std::round(length / 4 * fps(u)) / fps(u));
    if (next >= length)
        return;
    set_member(*clip, "length", V(next), u.doc.GetAllocator());
    touched(u);
}
void playhead_after_clip(Ui &u)
{
    if (const V *clip = u.sel.kind == Kind::Clip ? selected(u) : nullptr)
    {
        u.playing = false;
        u.time = num(member(*clip, "start")) + num(member(*clip, "length"));
    }
}
void add_type(Ui &u, std::string_view name)
{
    if (u.sel.kind != Kind::Track && u.sel.kind != Kind::Clip)
        return;
    const auto *type = clip_type(u, name);
    double lo, hi;
    if (!type || !compatible(u, *type, u.sel.a, nullptr))
        return;
    if (!gap_at(u, u.sel.a, u.time, lo, hi) || !std::isfinite(hi))
        to_free_time(u);
    if (gap_at(u, u.sel.a, u.time, lo, hi) && std::isfinite(hi))
        add_clip(u, u.sel.a, *type, u.time);
}
/* Halfway between the first object and the first position. */
void middle(Ui &u, double at[3])
{
    double a[3]{}, b[3]{};
    if (auto *r = rows(u, "actors"); r && r->Size())
        read3(member((*r)[0], "origin"), a);
    if (auto *r = rows(u, "skit_nodes"); r && r->Size())
        read3(member((*r)[0], "origin"), b);
    for (int k = 0; k < 3; ++k)
        at[k] = (a[k] + b[k]) / 2;
}
void arm_first(Ui &u)
{
    auto &a = add_state();
    if (a.category == 2)
        a.armed = {AddPick::Source::Position, "", kind_label(u, Kind::Node)};
    else if (a.category == 3)
        for (auto &c : u.classes)
            if (category_menu(u, c.category) == "zones")
            {
                a.armed = {AddPick::Source::Zone, c.classname, class_label(u, c.classname)};
                break;
            }
}
void rename(Ui &u, const char *name)
{
    if (V *row = u.sel.kind == Kind::Project ? nullptr : selected(u))
    {
        set_text(u, *row, "label", name);
        touched(u);
    }
}
void act(Ui &u, std::string_view what)
{
    if (!in_practice(u) || !u.registry)
        return;
    auto &a = u.doc.GetAllocator();
    V *row = u.sel.kind == Kind::Project ? nullptr : selected(u);
    if (what == "playhead_middle")
    {
        u.playing = false;
        u.time = u.time == duration(u) / 2 ? duration(u) / 4 : duration(u) / 2;
    }
    else if (what == "play" || what == "pause")
    {
        if (u.playing != (what == "play"))
            toggle_play(u);
    }
    else if (what == "arm")
        arm_first(u);
    else if (what == "place")
    {
        auto &add = add_state();
        if (add.armed.label.empty())
            arm_first(u);
        const auto pick = std::exchange(add.armed, {});
        double at[3];
        middle(u, at);
        if (pick.source != AddPick::Source::None)
            add_place(u, pick, at);
    }
    else if (what == "move_object" && row)
    {
        double at[3];
        middle(u, at);
        set_member(*row, "origin", vec3(at, a), a);
        touched(u);
    }
    else if (what == "rename_object")
        rename(u, "Moving crate");
    else if (what == "rename_marker")
        rename(u, "Door opens");
    else if (what == "undo")
        history_step(u, true);
    else if (what == "add_scene_track")
        add_track(u, "");
    else if (what == "free_time")
        to_free_time(u);
    else if (what == "add_move")
        add_type(u, "move");
    else if (what == "add_hide")
        add_type(u, "hide");
    else if (what == "add_camera_cut")
        add_type(u, "camera_cut");
    else if (what == "add_camera_move" || what == "add_camera_return")
    {
        shorten(u);
        playhead_after_clip(u);
        add_type(u, what == "add_camera_move" ? "camera_move" : "camera_release");
    }
    else if (what == "set_destination" && u.sel.kind == Kind::Clip && row)
    {
        double at[3];
        middle(u, at);
        if (const V *params = member(*row, "params"); params && member(*params, "target"))
        {
            set_member((*row)["params"], "target", vec3(at, a), a);
            touched(u);
        }
    }
    else if (what == "trim_clip")
        shorten(u);
    else if (what == "move_clip" && u.sel.kind == Kind::Clip && row)
    {
        const double start = num(member(*row, "start")), length = num(member(*row, "length"));
        const double next = std::round((start + length / 2) * fps(u)) / fps(u);
        double lo, hi;
        if (gap_at(u, u.sel.a, start, lo, hi, u.sel.b) && next + length <= hi)
        {
            set_member(*row, "start", V(next), a);
            touched(u);
        }
    }
    else if (what == "duplicate")
        duplicate_clip(u);
    else if (what == "copy")
        copy_selection(u);
    else if (what == "paste")
    {
        playhead_after_clip(u);
        paste(u);
    }
    else if (what == "delete" && u.sel.kind == Kind::Clip)
        delete_selected(u);
    else if (what == "leave_out_track")
    {
        if (V *track = item_of(u, {Kind::Track, std::max(0, first_track(u, true)), -1}))
        {
            const V *muted = member(*track, "muted");
            set_member(*track, "muted", V(!(muted && muted->IsTrue())), a);
            touched(u);
        }
    }
    else if (what == "zoom")
    {
        u.pxPerSec *= rsr::runtime_setting("sequenceTimelineWheelZoom", 1.15);
        watch().now.zoomed = true;
    }
    else if (what == "switch_snap")
    {
        eng::on_exit([snap = u.snap] { view().snap = snap; });
        u.snap = !u.snap;
    }
    else if (what == "add_marker")
        add_marker(u);
    else if (what == "move_marker" && u.sel.kind == Kind::Marker && row)
    {
        const double t = num(member(*row, "time"));
        set_member(*row, "time", V(std::round((t + duration(u)) / 2 * fps(u)) / fps(u)), a);
        touched(u);
    }
    else if (what == "add_property" && u.sel.kind == Kind::Actor && row)
    {
        if (!member(*row, "keyvalues"))
            set_member(*row, "keyvalues", V(rapidjson::kObjectType), a);
        (*row)["keyvalues"].AddMember(V(unique_id(u, "example_key").c_str(), a), V("1", a), a);
        touched(u);
    }
}

// ---------------------------------------------------------------- once per frame
void frame(Ui &u)
{
    if (!eng::g_live)
    {
        watch() = {};
        return;
    }
    if (const char *file = RSR_TUT_REQUEST("redirect.load_example"))
        load_practice(u, file);
    if (const char *what = RSR_TUT_REQUEST("redirect.show"))
        if (u.open)
            show(u, what);
    if (const char *what = RSR_TUT_REQUEST("redirect.do"))
        act(u, what);
    if (RSR_TUT_DO("redirect.practice_output") && in_practice(u))
    {
        /* Save as mod writes beside the practice scene while the tutorial runs. */
        eng::on_exit([dir = u.exportDir, tab = u.tab] {
            view().exportDir = dir;
            to_tab(view(), tab);
        });
        const auto out = eng::workspace() / "redirect" / "out";
        std::error_code ec;
        std::filesystem::create_directories(out, ec);
        if (!ec)
        {
            u.exportDir = path_text(out, false);
            to_tab(u, PaneExport);
        }
    }
    const auto kind = u.sel.kind;
    const auto mode = sequence_gizmo_state().mode;
    const int category = add_state().category;
    RSR_TUT_STATE("redirect.unsaved", own_unsaved(u));
    RSR_TUT_STATE("redirect.practice_open", u.registry && in_practice(u));
    RSR_TUT_STATE("redirect.playing", u.playing);
    RSR_TUT_STATE("redirect.paused", u.open && !u.playing);
    RSR_TUT_STATE("redirect.object_selected", u.open && kind == Kind::Actor);
    RSR_TUT_STATE("redirect.object_track_selected",
                  u.open && (kind == Kind::Track || kind == Kind::Clip) && !track_actor(u, u.sel.a).empty());
    RSR_TUT_STATE("redirect.scene_track_selected",
                  u.open && (kind == Kind::Track || kind == Kind::Clip) && track_actor(u, u.sel.a).empty());
    RSR_TUT_STATE("redirect.clip_selected", u.open && kind == Kind::Clip);
    RSR_TUT_STATE("redirect.scene_selected", u.open && kind == Kind::Project && u.tab == PaneProperties);
    RSR_TUT_STATE("redirect.tab_add", u.open && u.tab == PaneAdd);
    RSR_TUT_STATE("redirect.tab_properties", u.open && u.tab == PaneProperties);
    RSR_TUT_STATE("redirect.tab_problems", u.open && u.tab == PaneProblems);
    RSR_TUT_STATE("redirect.tab_export", u.open && u.tab == PaneExport);
    RSR_TUT_STATE("redirect.add_characters", u.tab == PaneAdd && category == 0);
    RSR_TUT_STATE("redirect.add_props", u.tab == PaneAdd && category == 1);
    RSR_TUT_STATE("redirect.add_positions", u.tab == PaneAdd && category == 2);
    RSR_TUT_STATE("redirect.add_zones", u.tab == PaneAdd && category == 3);
    RSR_TUT_STATE("redirect.armed", !add_state().armed.label.empty());
    RSR_TUT_STATE("redirect.tool_select", mode == gz::MapGizmoMode::Select);
    RSR_TUT_STATE("redirect.tool_move", mode == gz::MapGizmoMode::Move);
    RSR_TUT_STATE("redirect.tool_turn", mode == gz::MapGizmoMode::Rotate);
    RSR_TUT_STATE("redirect.saved", in_practice(u) && !u.dirty);
    RSR_TUT_STATE("redirect.mod_saved", in_practice(u) && u.hasExport && !u.exportInstall);
    if (u.open)
        observe(u);
}
} // namespace tut

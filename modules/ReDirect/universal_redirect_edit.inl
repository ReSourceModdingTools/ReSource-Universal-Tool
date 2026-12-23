/* ReDirect editing: multi-selection, copy and paste, delete (Delete removes, X asks first) and the
   undo history. Included inside namespace skit of universal_redirect_ui.inl, before timeline().

   History: every change to the project becomes 1 undo step, whatever made it (inspector fields, menus, timeline
   drags, viewport gizmo drags, keys, other modules' code). A change is recorded when the gesture that made it ends:
   no mouse button held and no widget active, or a different widget became active. A drag is 1 step, a text field
   edit session is 1 step. Steps that code already pushed itself (before(), a drag's own push, restore()) are
   recognised by the history stacks changing and are not recorded twice. There is no step limit. */

struct EditState
{
    std::vector<Sel> extra; /* selected items besides u.sel, oldest first */
    Sel primary;            /* u.sel as this file last saw it; a selection set elsewhere drops the extras */
    std::string clipboard;  /* copied items as JSON; kept for the session, so it pastes into any open project */
    /* history */
    std::string base; /* the project as of the last recorded step */
    unsigned long long baseRev = 0, loadedRev = 0;
    std::size_t nUndo = 0, nRedo = 0;
    ImGuiID owner = 0; /* widget active when the unrecorded change began */
    bool pending = false, recorded = false;
    bool ready = false;
    bool askDelete = false;
};
EditState &edit_state()
{
    static EditState e;
    return e;
}

// ---------------------------------------------------------------- selection
V *item_of(Ui &u, const Sel &s)
{
    if (s.kind == Kind::Project)
        return nullptr;
    if (s.kind == Kind::Clip)
    {
        auto *c = clips(u, s.a);
        return c && s.b >= 0 && s.b < int(c->Size()) ? &(*c)[unsigned(s.b)] : nullptr;
    }
    auto *r = rows(u, kind_key(s.kind));
    return r && s.a >= 0 && s.a < int(r->Size()) ? &(*r)[unsigned(s.a)] : nullptr;
}
/* Keeps the extras valid and drops them when u.sel was set by anything other than pick(). */
void sync_selection(Ui &u)
{
    auto &e = edit_state();
    if (!(u.sel == e.primary))
    {
        e.extra.clear();
        e.primary = u.sel;
    }
    std::erase_if(e.extra, [&](const Sel &s) { return s == u.sel || !item_of(u, s); });
}
/* Every selected item, the active one last. */
std::vector<Sel> selection(Ui &u)
{
    sync_selection(u);
    std::vector<Sel> out = edit_state().extra;
    if (item_of(u, u.sel))
        out.push_back(u.sel);
    return out;
}
bool is_selected(Ui &u, const Sel &s)
{
    if (u.sel == s)
        return true;
    const auto &x = edit_state().extra;
    return u.sel == edit_state().primary && std::find(x.begin(), x.end(), s) != x.end();
}
/* A click on an item. Shift or Ctrl adds it to the selection, or takes it out when it is already in;
   a plain click selects only it. */
void pick(Ui &u, const Sel &s)
{
    sync_selection(u);
    auto &e = edit_state();
    const auto &io = ImGui::GetIO();
    if ((io.KeyShift || io.KeyCtrl) && item_of(u, u.sel))
    {
        if (u.sel == s)
        {
            u.sel = e.extra.empty() ? Sel{} : e.extra.back();
            if (!e.extra.empty())
                e.extra.pop_back();
        }
        else if (auto it = std::find(e.extra.begin(), e.extra.end(), s); it != e.extra.end())
            e.extra.erase(it);
        else
        {
            e.extra.push_back(u.sel);
            u.sel = s;
        }
    }
    else
    {
        e.extra.clear();
        u.sel = s;
    }
    e.primary = u.sel;
}
void set_selection(Ui &u, std::vector<Sel> list)
{
    auto &e = edit_state();
    e.extra.clear();
    u.sel = list.empty() ? Sel{} : list.back();
    if (!list.empty())
        list.pop_back();
    e.extra = std::move(list);
    e.primary = u.sel;
}

// ---------------------------------------------------------------- history
void rebase(Ui &u)
{
    auto &e = edit_state();
    e.base = dump(u.doc);
    e.baseRev = u.rev;
    e.loadedRev = u.loadedRev;
    e.nUndo = u.undo.size();
    e.nRedo = u.redo.size();
    e.pending = e.recorded = false;
    e.ready = true;
}
void commit(Ui &u)
{
    auto &e = edit_state();
    auto now = dump(u.doc);
    if (!e.recorded && now != e.base)
    {
        u.undo.push_back(std::move(e.base));
        u.redo.clear();
    }
    e.base = std::move(now);
    e.baseRev = u.rev;
    e.nUndo = u.undo.size();
    e.nRedo = u.redo.size();
    e.pending = e.recorded = false;
}
/* End of every frame of the module. */
void history_sync(Ui &u)
{
    auto &e = edit_state();
    if (!u.open)
    {
        e.ready = false;
        return;
    }
    if (!e.ready || e.loadedRev != u.loadedRev)
        return rebase(u);
    if (u.undo.size() != e.nUndo || u.redo.size() != e.nRedo)
    {
        /* Code pushed or restored a step itself: this change is already in the history. */
        if (u.rev != e.baseRev)
            e.recorded = true;
        e.nUndo = u.undo.size();
        e.nRedo = u.redo.size();
    }
    if (u.rev == e.baseRev)
        return;
    const ImGuiID active = ImGui::GetActiveID();
    if (!e.pending)
    {
        e.pending = true;
        e.owner = active;
    }
    bool held = false;
    for (int b = 0; b < ImGuiMouseButton_COUNT; ++b)
        held = held || ImGui::IsMouseDown(b);
    if ((active || held) && active == e.owner)
        return; /* the gesture goes on */
    commit(u);
}
/* Undo (back) or redo. */
void history_step(Ui &u, bool back)
{
    auto &e = edit_state();
    if (e.ready && u.rev != e.baseRev)
        commit(u);
    auto &from = back ? u.undo : u.redo;
    auto &to = back ? u.redo : u.undo;
    if (from.empty())
        return;
    restore(u, from, to);
    sync_selection(u);
    e.extra.clear();
    rebase(u);
}
/* Records history for the frame on every exit path of draw(). */
struct EditFrame
{
    Ui &u;
    explicit EditFrame(Ui &v) : u(v) { sync_selection(u); }
    ~EditFrame() { history_sync(u); }
    EditFrame(const EditFrame &) = delete;
    EditFrame &operator=(const EditFrame &) = delete;
};

// ---------------------------------------------------------------- copy and paste
/* Clip param kinds that name another item of the project (format contract of the worker: actor_ref and
   entity_name name an actor, node or trigger, marker_ref names a marker). */
bool reference_kind(std::string_view k)
{
    return k == "actor_ref" || k == "entity_name" || k == "marker_ref";
}
/* "soldier_3" -> "soldier", so copies are numbered from the name, not from the copy's source number. */
std::string id_stem(const std::string &id)
{
    auto end = id.size();
    while (end > 0 && std::isdigit((unsigned char)id[end - 1]))
        --end;
    if (end < id.size() && end > 1 && id[end - 1] == '_')
        return id.substr(0, end - 1);
    return id;
}
void remap_refs(Ui &u, V &clip, const std::map<std::string, std::string> &ids, J::AllocatorType &a)
{
    auto *type = clip_type(u, text_of(member(clip, "type")));
    if (!type || !clip.HasMember("params") || !clip["params"].IsObject())
        return;
    auto &params = clip["params"];
    for (auto &p : type->params)
    {
        if (!p.spec || !reference_kind(text_of(member(*p.spec, "type"))))
            continue;
        const char *k = p.name.c_str();
        if (!params.HasMember(k) || !params[k].IsString())
            continue;
        if (auto it = ids.find(params[k].GetString()); it != ids.end())
            params[k].SetString(it->second.c_str(), a);
    }
}
void copy_selection(Ui &u)
{
    const auto list = selection(u);
    if (list.empty())
    {
        u.notice = "Select something to copy first.";
        return;
    }
    J out(rapidjson::kObjectType);
    auto &a = out.GetAllocator();
    auto put = [&](const char *key, const V &v) { array_member(out, key, a).PushBack(V(v, a), a); };
    std::set<std::string> actors;
    std::set<int> tracks;
    for (auto &s : list)
        if (s.kind == Kind::Actor)
            actors.insert(text_of(member(*item_of(u, s), "id")));
    for (auto &s : list)
    {
        auto *v = item_of(u, s);
        if (s.kind == Kind::Clip)
            continue;
        if (s.kind == Kind::Track)
        {
            if (!actors.contains(track_actor(u, s.a)) && tracks.insert(s.a).second)
                put("tracks", *v);
            continue;
        }
        put(kind_key(s.kind), *v);
    }
    /* An actor comes with its tracks. */
    if (auto *t = rows(u, "tracks"))
        for (unsigned i = 0; i < t->Size(); ++i)
            if (!tracks.contains(int(i)) && actors.contains(track_actor(u, int(i))))
            {
                tracks.insert(int(i));
                put("tracks", (*t)[i]);
            }
    for (auto &s : list)
        if (s.kind == Kind::Clip && !tracks.contains(s.a))
        {
            V row(rapidjson::kObjectType);
            row.AddMember("track", V(text_of(member((*rows(u, "tracks"))[unsigned(s.a)], "id")).c_str(), a), a);
            row.AddMember("clip", V(*item_of(u, s), a), a);
            array_member(out, "clips", a).PushBack(row, a);
        }
    edit_state().clipboard = dump(out);
}
/* Pastes the copied items as new items with new ids. Places, nodes and triggers keep their layout and move
   aside from what is already there by the view's spacing; loose clips and markers start at the playhead. */
void paste(Ui &u)
{
    auto &e = edit_state();
    J c;
    if (e.clipboard.empty() || c.Parse(e.clipboard.c_str()).HasParseError() || !c.IsObject())
    {
        u.notice = "Nothing copied yet.";
        return;
    }
    sync_selection(u);
    const Sel was = u.sel;
    bool stepped = false;
    auto step = [&] {
        if (!stepped)
            before(u);
        stepped = true;
    };
    auto &a = u.doc.GetAllocator();
    std::map<std::string, std::string> ids;
    std::vector<Sel> made;
    int noActor = 0, noRoom = 0, noFit = 0;

    // Entities: shift the copies that are not carried by a parent until none lands on an existing one.
    const Kind placed[]{Kind::Actor, Kind::Node, Kind::Trigger};
    std::set<std::string> copiedIds;
    for (Kind k : placed)
        if (auto *list = member(c, kind_key(k)); is_array(list))
            for (auto &r : list->GetArray())
                copiedIds.insert(text_of(member(r, "id")));
    auto carried = [&](const V &r) {
        const auto p = text_of(member(r, "parent"));
        return !p.empty() && (copiedIds.contains(p) || find_row(u, "actors", p) >= 0);
    };
    double shift = 0;
    auto taken = [&] {
        for (Kind k : placed)
            if (auto *list = member(c, kind_key(k)); is_array(list))
                for (auto &r : list->GetArray())
                {
                    double o[3]{};
                    if (carried(r) || !read3(member(r, "origin"), o))
                        continue;
                    for (Kind m : placed)
                        if (auto *all = rows(u, kind_key(m)))
                            for (auto &x : all->GetArray())
                            {
                                double p[3]{};
                                if (read3(member(x, "origin"), p) &&
                                    std::hypot(p[0] - o[0] - shift, p[1] - o[1]) < u.spacing * .5)
                                    return true;
                            }
                }
        return false;
    };
    while (u.spacing > 0 && taken())
        shift += u.spacing;
    for (Kind k : placed)
        if (auto *list = member(c, kind_key(k)); is_array(list))
            for (auto &src : list->GetArray())
            {
                step();
                V r(src, a);
                const auto old = text_of(member(src, "id"));
                const auto id = unique_id(u, id_stem(old.empty() ? std::string(kind_key(k)) : old));
                set_member(r, "id", V(id.c_str(), a), a);
                ids[old] = id;
                double o[3]{};
                if (!carried(src) && read3(member(src, "origin"), o))
                {
                    o[0] += shift;
                    set_member(r, "origin", vec3(o, a), a);
                }
                auto &dest = array_member(u.doc, kind_key(k), a);
                dest.PushBack(r, a);
                made.push_back({k, int(dest.Size()) - 1, -1});
            }
    /* Parents: a copied parent becomes its copy; a parent this project lacks is dropped. */
    for (auto &s : made)
    {
        auto &r = *item_of(u, s);
        const auto p = text_of(member(r, "parent"));
        if (p.empty())
            continue;
        if (auto it = ids.find(p); it != ids.end())
            r["parent"].SetString(it->second.c_str(), a);
        else if (find_row(u, "actors", p) < 0)
        {
            r.RemoveMember("parent");
            r.RemoveMember("attachment");
        }
    }

    // Loose clips and markers keep their spacing in time, the earliest at the playhead.
    double first = std::numeric_limits<double>::infinity();
    if (auto *m = member(c, "markers"); is_array(m))
        for (auto &r : m->GetArray())
            first = std::min(first, num(member(r, "time")));
    if (auto *l = member(c, "clips"); is_array(l))
        for (auto &r : l->GetArray())
            if (auto *clip = member(r, "clip"))
                first = std::min(first, num(member(*clip, "start")));
    const double offset = std::isfinite(first) ? u.time - first : 0;
    if (auto *m = member(c, "markers"); is_array(m))
        for (auto &src : m->GetArray())
        {
            step();
            V r(src, a);
            const auto old = text_of(member(src, "id"));
            const auto id = unique_id(u, id_stem(old.empty() ? std::string("marker") : old));
            set_member(r, "id", V(id.c_str(), a), a);
            set_member(r, "time", V(std::max(0., num(member(src, "time")) + offset)), a);
            ids[old] = id;
            auto &dest = array_member(u.doc, "markers", a);
            dest.PushBack(r, a);
            made.push_back({Kind::Marker, int(dest.Size()) - 1, -1});
        }

    /* Appends 1 clip to a track with a new id and its references pointed at the copies. */
    auto add = [&](int track, const V &src, double start) {
        step();
        V r(src, a);
        const auto old = text_of(member(src, "id"));
        const auto type = text_of(member(src, "type"));
        set_member(r, "id", V(unique_id(u, id_stem(old.empty() ? type : old)).c_str(), a), a);
        set_member(r, "start", V(start), a);
        remap_refs(u, r, ids, a);
        auto &list = array_member((*rows(u, "tracks"))[unsigned(track)], "clips", a);
        list.PushBack(r, a);
        return Sel{Kind::Clip, track, int(list.Size()) - 1};
    };
    // Whole tracks: a new track for the same actor (or its copy), clips at their own times.
    if (auto *t = member(c, "tracks"); is_array(t))
        for (auto &src : t->GetArray())
        {
            auto actor = text_of(member(src, "actor"));
            if (auto it = ids.find(actor); it != ids.end())
                actor = it->second;
            if (!actor.empty() && find_row(u, "actors", actor) < 0)
            {
                ++noActor;
                continue;
            }
            step();
            V r(src, a);
            const auto old = text_of(member(src, "id"));
            set_member(r, "id", V(unique_id(u, id_stem(old.empty() ? "track" : old), true).c_str(), a), a);
            set_member(r, "actor", actor.empty() ? V(rapidjson::kNullType) : V(actor.c_str(), a), a);
            set_member(r, "clips", V(rapidjson::kArrayType), a);
            auto &dest = array_member(u.doc, "tracks", a);
            dest.PushBack(r, a);
            const int ti = int(dest.Size()) - 1;
            if (auto *list = member(src, "clips"); is_array(list))
                for (auto &clip : list->GetArray())
                    add(ti, clip, num(member(clip, "start")));
            if (actor.empty() || !ids.contains(text_of(member(src, "actor"))))
                made.push_back({Kind::Track, ti, -1});
        }
    // Loose clips: into the selected track when all came from 1 track, else back into their own track.
    if (auto *l = member(c, "clips"); is_array(l))
    {
        std::set<std::string> from;
        for (auto &r : l->GetArray())
            from.insert(text_of(member(r, "track")));
        const int chosen = (was.kind == Kind::Track || was.kind == Kind::Clip) && item_of(u, was) ? was.a : -1;
        for (auto &r : l->GetArray())
        {
            auto *clip = member(r, "clip");
            if (!clip || !clip->IsObject())
                continue;
            int track = chosen >= 0 && from.size() == 1 ? chosen : find_row(u, "tracks", text_of(member(r, "track")));
            if (track < 0)
                track = chosen;
            if (track < 0)
            {
                ++noFit;
                continue;
            }
            if (auto *type = clip_type(u, text_of(member(*clip, "type"))); type && !compatible(u, *type, track, nullptr))
            {
                ++noFit;
                continue;
            }
            const double at = std::max(0., num(member(*clip, "start")) + offset), len = num(member(*clip, "length"));
            double lo, hi;
            if (!gap_at(u, track, at, lo, hi) || hi - at < len)
            {
                ++noRoom;
                continue;
            }
            made.push_back(add(track, *clip, at));
        }
    }
    if (stepped)
    {
        set_selection(u, made);
        touched(u);
    }
    std::string why;
    auto say = [&](int n, const char *what) {
        if (n)
            why += (why.empty() ? "" : " ") + std::to_string(n) + what;
    };
    say(noRoom, noRoom == 1 ? " clip was not pasted: no free room on its track at the playhead."
                            : " clips were not pasted: no free room on their track at the playhead.");
    say(noFit, noFit == 1 ? " clip was not pasted: it does not fit the selected track."
                          : " clips were not pasted: they do not fit the selected track.");
    say(noActor, noActor == 1 ? " track was not pasted: the character or object it belongs to is not in this scene."
                              : " tracks were not pasted: the characters or objects they belong to are not in this scene.");
    if (!why.empty())
        u.notice = why;
}

// ---------------------------------------------------------------- delete
/* Deletes every selected item in 1 undo step. An actor takes its tracks with it; entities it carried stay
   where they were authored. */
void delete_selected(Ui &u)
{
    const auto list = selection(u);
    if (list.empty())
        return;
    std::map<int, std::set<int, std::greater<>>> clipRows;
    std::set<int, std::greater<>> trackRows;
    std::map<Kind, std::set<int, std::greater<>>> entityRows;
    std::set<std::string> goneActors;
    for (auto &s : list)
    {
        if (s.kind == Kind::Clip)
            clipRows[s.a].insert(s.b);
        else if (s.kind == Kind::Track)
            trackRows.insert(s.a);
        else
        {
            entityRows[s.kind].insert(s.a);
            if (s.kind == Kind::Actor)
                goneActors.insert(text_of(member(*item_of(u, s), "id")));
        }
    }
    if (auto *t = rows(u, "tracks"))
        for (unsigned i = 0; i < t->Size(); ++i)
            if (goneActors.contains(track_actor(u, int(i))))
                trackRows.insert(int(i));
    before(u);
    for (auto &[track, rowsOf] : clipRows)
        if (!trackRows.contains(track))
            if (auto *c = clips(u, track))
                for (int j : rowsOf)
                    c->Erase(c->Begin() + j);
    if (auto *t = rows(u, "tracks"))
        for (int i : trackRows)
            t->Erase(t->Begin() + i);
    for (auto &[kind, rowsOf] : entityRows)
        if (auto *r = rows(u, kind_key(kind)))
            for (int i : rowsOf)
                r->Erase(r->Begin() + i);
    for (Kind k : {Kind::Actor, Kind::Node, Kind::Trigger})
        if (auto *all = rows(u, kind_key(k)))
            for (auto &row : all->GetArray())
                if (goneActors.contains(text_of(member(row, "parent"))))
                {
                    row.RemoveMember("parent");
                    row.RemoveMember("attachment");
                }
    set_selection(u, {});
    touched(u);
}
/* X: a small prompt at the mouse, as in Blender. Called every frame inside the module's page. */
void delete_prompt(Ui &u)
{
    auto &e = edit_state();
    const char *id = "##sequence-delete-prompt";
    if (e.askDelete)
    {
        e.askDelete = false;
        ImGui::SetNextWindowPos(ImGui::GetMousePos());
        ImGui::OpenPopup(id);
    }
    if (!ImGui::BeginPopup(id))
        return;
    const auto n = selection(u).size();
    if (!n)
        ImGui::CloseCurrentPopup();
    else
    {
        ImGui::TextDisabled("%s", n == 1 ? "Delete the selected item?" : ("Delete " + std::to_string(n) + " selected items?").c_str());
        ImGui::Separator();
        const bool confirm = ImGui::MenuItem("Delete");
        tips::show(tips::Id::DeleteConfirm);
        if (confirm || ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
            ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false))
        {
            delete_selected(u);
            ImGui::CloseCurrentPopup();
        }
    }
    ImGui::EndPopup();
}

// ---------------------------------------------------------------- keys
/* Called from keys(); nothing here fires while a text field has the keyboard. */
void edit_keys(Ui &u)
{
    namespace kb = rsr::keys;
    if (ImGui::GetIO().WantTextInput)
        return;
    if (kb::pressed("redirect.undo", true))
        history_step(u, true);
    else if (kb::pressed("redirect.redo", true))
        history_step(u, false);
    if (kb::pressed("redirect.copy"))
        copy_selection(u);
    if (kb::pressed("redirect.paste"))
        paste(u);
    if (kb::pressed("redirect.delete"))
        delete_selected(u);
    if (kb::pressed("redirect.delete_confirm") && !selection(u).empty())
        edit_state().askDelete = true;
}

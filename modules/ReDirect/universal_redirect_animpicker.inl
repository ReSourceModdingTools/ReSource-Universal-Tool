/* Add animation: choose an actor, search the animations its model can play, preview one on the actor in the scene
   view, and place it on the actor's track with one click (or by dragging it onto a lane). Placed clips are moved,
   trimmed and reordered on the timeline.
   Everything comes from data: the clip types offered are the registry clip types whose preview names a sequence
   param (registry clip_types[].preview.sequence) and that accept the actor (compatible()); the animations are the
   sequences the actor's model declares in the scene packages (model -> rig -> sequences, model_animation_guids) plus
   the actor's local preview.rseq files. The clip's sequence param is the sequence asset's file stem, the name the
   worker resolves (registry animation_sources). Shown names are derived from those names: the leading words every
   animation of the model shares are dropped, the rest is spaced and capitalised.
   Included inside namespace skit, after the timeline/clip helpers and before inspector(). */

/* Defined later in universal_redirect_ui.inl. */
fs::path data_file(const Ui &u, const std::string &ref);
ActorClip load_actor_clip(const std::string &sequence, const fs::path &rseq, const fs::path &rig,
                          const std::shared_ptr<const ModelPreview> &model,
                          const std::shared_ptr<const std::vector<Package>> &packages);
ActorClip load_package_clip(std::shared_ptr<const std::vector<Package>> set, std::uint64_t guid,
                            const std::string &name, std::shared_ptr<const ModelPreview> model);
std::pair<const Package *, const Asset *> asset_by_guid(const std::vector<Package> &set, std::uint64_t guid);

/* AnimEntry, AnimList and AnimContext are declared in universal_redirect.hpp. */
struct AnimJob
{
    std::shared_future<AnimList> list;
    std::shared_ptr<std::atomic<int>> done = std::make_shared<std::atomic<int>>(0),
                                      total = std::make_shared<std::atomic<int>>(0);
};
struct Picker
{
    std::string actor;  /* actor the panel lists; follows the selection */
    std::string filter;
    std::string playAs; /* chosen clip type; empty: the first one that fits the actor */
    std::string chosen; /* selected animation name */
    bool focusSearch = false;
    std::map<std::string, AnimContext> context;
    std::map<std::string, AnimJob> jobs; /* key: model and package set, or the actor's local files */
    std::map<std::string, std::size_t> shared; /* per actor: leading words all its animations share */
    /* Preview on the actor in the scene view, on its own clock; stops when playback starts. */
    std::string auditionActor, auditionKey;
    double auditionStart = 0;
    std::map<std::string, std::shared_future<ActorClip>> clips;
    AnimEntry dragged;
    std::string draggedActor;
    rsr::ui::ListView list; // position in the animation list while reading inserts and re-sorts rows
};
Picker &picker()
{
    static Picker p;
    return p;
}

// ---------------------------------------------------------------- names (lower() is RUT core's)
std::vector<std::string> words(std::string_view name)
{
    std::vector<std::string> out;
    std::string w;
    for (char c : name)
        if (c == '_' || c == '-' || c == ' ' || c == '.')
        {
            if (!w.empty())
                out.push_back(std::move(w)), w.clear();
        }
        else
            w += c;
    if (!w.empty())
        out.push_back(std::move(w));
    return out;
}
/* Leading words every name shares (0 for fewer than 2 names); never all of any name. */
std::size_t shared_words(const std::vector<std::string> &names)
{
    if (names.size() < 2)
        return 0;
    auto first = words(names.front());
    std::size_t n = first.size();
    for (auto &x : names)
    {
        auto w = words(x);
        std::size_t k = 0;
        while (k < n && k < w.size() && lower(w[k]) == lower(first[k]))
            ++k;
        n = std::min(k, w.size() ? w.size() - 1 : 0);
    }
    return n;
}
/* A readable name: its words after the shared ones, spaced, the first capitalised. */
std::string readable(std::string_view name, std::size_t skip)
{
    auto w = words(name);
    std::string out;
    for (std::size_t i = std::min(skip, w.size() ? w.size() - 1 : 0); i < w.size(); ++i)
        out += (out.empty() ? "" : " ") + lower(w[i]);
    if (!out.empty())
        out[0] = char(std::toupper((unsigned char)out[0]));
    return out;
}
/* The name an animation is shown by, with the actor's shared words dropped once its list is known. */
std::string animation_label(const std::string &actor, std::string_view name)
{
    auto &sh = picker().shared;
    auto it = sh.find(actor);
    return readable(name, it == sh.end() ? 0 : it->second);
}

// ---------------------------------------------------------------- registry
const V *registry_clip(const Ui &u, std::string_view type)
{
    const V *reg = member(u.inspect, "registry");
    const V *list = reg ? member(*reg, "clip_types") : nullptr;
    if (is_array(list))
        for (auto &c : list->GetArray())
            if (text_of(member(c, "type")) == type)
                return &c;
    return nullptr;
}
/* The param of a clip type that holds the animation name, from the registry preview; empty when it names none. */
std::string sequence_param(const Ui &u, std::string_view type)
{
    const V *c = registry_clip(u, type);
    const V *pv = c ? member(*c, "preview") : nullptr;
    return pv ? text_of(member(*pv, "sequence")) : std::string();
}
/* Clip types that play an animation on this track, in registry order. */
std::vector<const ClipType *> animation_types(Ui &u, int track)
{
    std::vector<const ClipType *> out;
    for (auto &t : u.types)
        if (!sequence_param(u, t.type).empty() && compatible(u, t, track, nullptr))
            out.push_back(&t);
    return out;
}

// ---------------------------------------------------------------- actors and tracks
std::string actor_of_selection(Ui &u)
{
    if (u.sel.kind == Kind::Actor)
    {
        auto *a = rows(u, "actors");
        return a && u.sel.a >= 0 && unsigned(u.sel.a) < a->Size() ? text_of(member((*a)[unsigned(u.sel.a)], "id"))
                                                                     : std::string();
    }
    if ((u.sel.kind == Kind::Track || u.sel.kind == Kind::Clip) && u.sel.a >= 0)
        return track_actor(u, u.sel.a);
    return {};
}
std::string actor_name(Ui &u, const std::string &id)
{
    return id_name(u, id);
}
std::vector<int> actor_tracks(Ui &u, const std::string &id)
{
    std::vector<int> out;
    if (auto *t = rows(u, "tracks"))
        for (unsigned i = 0; i < t->Size(); ++i)
            if (track_actor(u, int(i)) == id)
                out.push_back(int(i));
    return out;
}
/* Clip types that play an animation on this actor: checked on its track, else by its category before it has one. */
std::vector<const ClipType *> actor_animation_types(Ui &u, const std::string &actor)
{
    auto tracks = actor_tracks(u, actor);
    if (!tracks.empty())
        return animation_types(u, tracks.front());
    std::vector<const ClipType *> out;
    const int i = find_row(u, "actors", actor);
    const auto cat =
        i >= 0 ? category_of(u, text_of(member((*rows(u, "actors"))[unsigned(i)], "classname"))) : std::string();
    for (auto &ty : u.types)
        if (!sequence_param(u, ty.type).empty() && ty.receiver != "world" &&
            (ty.anyCategory || std::find(ty.categories.begin(), ty.categories.end(), cat) != ty.categories.end()))
            out.push_back(&ty);
    return out;
}

// ---------------------------------------------------------------- discovery
void describe(AnimEntry &e, const AnimationInfo *info)
{
    e.search.clear();
    for (auto &w : words(e.name))
        e.search += lower(w) + " ";
    if (!info)
        return;
    e.frames = info->frames;
    e.length = info->duration > 0 ? info->duration : info->fps > 0 && info->frames ? info->frames / info->fps : 0;
    e.looping = info->looping;
    e.additive = info->delta;
    for (auto &w : words(info->activity))
        e.search += lower(w) + " ";
}
/* Every sequence the model declares that the package set holds, read for length and looping. */
AnimList package_animations(AnimContext c, std::shared_ptr<std::atomic<int>> done,
                            std::shared_ptr<std::atomic<int>> total)
{
    AnimList r;
    rsr::job_log::Job log("redirect", "animations of the model");
    try
    {
        auto [p, a] = asset_by_guid(*c.scene, c.model);
        if (!a)
        {
            r.error = "This model is not in the game files that are open.";
            return r;
        }
        const std::span<const Package> set(*c.scene);
        auto guids = model_animation_guids(set, *p, *a);
        if (auto n = unloaded_animation_banks(set, *a))
            r.error = unloaded_banks_text(n);
        std::sort(guids.begin(), guids.end());
        guids.erase(std::unique(guids.begin(), guids.end()), guids.end());
        total->store(int(guids.size()));
        rsr::job_log::step("Read animations", guids.size());
        for (auto g : guids)
        {
            auto [sp, sa] = asset_by_guid(*c.scene, g);
            ++*done;
            rsr::job_log::Item reading("animation", sa ? sa->name : hex64(g), true);
            if (!sa)
            {
                reading.note("not in the open packages");
                continue;
            }
            AnimEntry e;
            e.guid = g;
            e.name = path_text(fs::path(sa->name).stem(), false);
            AnimationInfo info;
            bool read = true;
            try
            {
                info = inspect_animation(set, *sp, *sa, *c.preview);
            }
            catch (const std::exception &x)
            {
                read = false;
                reading.fail(x.what());
            }
            if (e.name.empty())
                e.name = path_text(fs::path(info.name).stem(), false);
            if (e.name.empty())
                continue;
            describe(e, read ? &info : nullptr);
            e.unread = !read;
            r.unread += !read;
            r.items.push_back(std::move(e));
        }
        if (guids.empty())
            r.error = "This model has no animations.";
    }
    catch (const std::exception &x)
    {
        r.error = "The animation list could not be read.";
        log.fail(x.what());
    }
    return r;
}
/* The actor's own animation files (preview.rseq: name -> file), read for length. */
AnimList local_animations(std::vector<AnimEntry> items, AnimContext c, std::shared_ptr<std::atomic<int>> done)
{
    AnimList r;
    const rsr::job_log::Job log("redirect", "animation files of the actor");
    rsr::job_log::step("Read animations", items.size());
    for (auto &e : items)
    {
        ++*done;
        rsr::job_log::Item reading("animation", e.name, true);
        if (c.preview)
            if (auto got = load_actor_clip(e.name, e.rseq, e.rig, c.preview, c.scene); got.clip)
            {
                describe(e, &animation_info(*got.clip));
                r.items.push_back(std::move(e));
                continue;
            }
        describe(e, nullptr);
        e.unread = true;
        ++r.unread;
        reading.note("not read");
        r.items.push_back(std::move(e));
    }
    return r;
}
/* The scene view reports each shown actor's model and package set (see the hooks); discovery starts from it. */
void animpicker_context(Ui &, const std::string &actor, std::shared_ptr<const std::vector<Package>> scene,
                        std::uint64_t modelGuid, std::shared_ptr<const ModelPreview> model)
{
    picker().context[actor] = {std::move(scene), modelGuid, std::move(model)};
}
/* The animations listed for an actor, merged from its local files and its model's packages, sorted by shown name
   (additive layers last). */
struct Listing
{
    std::vector<const AnimEntry *> items;
    std::vector<std::string> labels, errors;
    int done = 0, total = 0, unread = 0;
    bool reading = false;
};
Listing listing(Ui &u, const std::string &actor)
{
    auto &pk = picker();
    Listing out;
    const int row = find_row(u, "actors", actor);
    if (row < 0)
        return out;
    const V &a = (*rows(u, "actors"))[unsigned(row)];
    const auto ctx = pk.context.count(actor) ? pk.context[actor] : AnimContext{};
    auto watch = [&](const std::string &key, auto start) {
        auto it = pk.jobs.find(key);
        if (it == pk.jobs.end())
        {
            AnimJob j;
            j.list = start(j);
            it = pk.jobs.emplace(key, std::move(j)).first;
        }
        auto &j = it->second;
        if (!ready(j.list))
        {
            out.reading = true;
            out.done += j.done->load();
            out.total += j.total->load();
            return;
        }
        auto &l = j.list.get();
        for (auto &e : l.items)
            out.items.push_back(&e);
        out.unread += l.unread;
        if (!l.error.empty())
            out.errors.push_back(l.error);
    };
    const V *pv = member(a, "preview");
    if (const V *files = pv ? member(*pv, "rseq") : nullptr; files && files->IsObject() && files->MemberCount())
    {
        std::vector<AnimEntry> items;
        const auto rig = data_file(u, text_of(member(*pv, "rig_file")));
        for (auto &m : members(*files))
        {
            AnimEntry e;
            e.name = m.name.GetString();
            e.rseq = data_file(u, text_of(&m.value));
            e.rig = rig;
            items.push_back(std::move(e));
        }
        const auto key = "local\n" + dump(*files) + "\n" + path_text(rig, false) + "\n" +
                         std::to_string(reinterpret_cast<std::uintptr_t>(ctx.preview.get()));
        watch(key, [&](AnimJob &j) {
            j.total->store(int(items.size()));
            return std::async(std::launch::async, [items, ctx, d = j.done] { return local_animations(items, ctx, d); })
                .share();
        });
    }
    if (ctx.scene && ctx.model && ctx.preview)
    {
        const auto key = "package\n" + std::to_string(ctx.model) + "@" +
                         std::to_string(reinterpret_cast<std::uintptr_t>(ctx.scene.get()));
        watch(key, [&](AnimJob &j) {
            return std::async(std::launch::async,
                              [ctx, d = j.done, t = j.total] { return package_animations(ctx, d, t); })
                .share();
        });
    }
    /* One entry per name: a local file overrides the package sequence of the same name, as in the worker. */
    std::set<std::string> seen;
    std::vector<const AnimEntry *> unique;
    std::vector<std::string> names;
    for (auto *e : out.items)
        if (seen.insert(e->name).second)
            unique.push_back(e), names.push_back(e->name);
    if (!out.reading)
        pk.shared[actor] = shared_words(names);
    std::vector<std::pair<std::string, const AnimEntry *>> sorted;
    for (auto *e : unique)
        sorted.push_back({animation_label(actor, e->name), e});
    std::stable_sort(sorted.begin(), sorted.end(), [](auto &x, auto &y) {
        if (x.second->additive != y.second->additive)
            return y.second->additive;
        return x.first < y.first;
    });
    out.items.clear();
    for (auto &[label, e] : sorted)
        out.labels.push_back(label), out.items.push_back(e);
    return out;
}
bool matches(const AnimEntry &e, const std::string &label, const std::string &filter)
{
    std::istringstream in(lower(filter));
    const auto hay = e.search + lower(label);
    for (std::string w; in >> w;)
        if (hay.find(w) == std::string::npos)
            return false;
    return true;
}

// ---------------------------------------------------------------- placing
std::string seconds(double s)
{
    char b[32];
    std::snprintf(b, sizeof b, "%.2f s", s);
    return b;
}
/* Adds the animation on the actor's track as 1 undo step. track < 0: the first actor track with free time at `at`;
   when every one is busy there, right after the clip that covers `at` on the first; a track is made when the actor
   has none. The clip lasts the animation's length (a single pose or an unread one fills the free time like any new
   clip), trimmed to the free gap; the sequence grows to fit it, and the playhead moves to its end so the next one
   follows it. */
bool place_animation(Ui &u, const std::string &actor, const AnimEntry &e, const ClipType &type, int track, double at)
{
    const auto param = sequence_param(u, type.type);
    if (param.empty())
        return false;
    const double f = fps(u);
    at = std::max(0., std::round(at * f) / f);
    double lo = 0, hi = 0;
    auto tracks = track >= 0 ? std::vector<int>{track} : actor_tracks(u, actor);
    int target = -1;
    for (int t : tracks)
        if (gap_at(u, t, at, lo, hi))
        {
            target = t;
            break;
        }
    if (target < 0 && !tracks.empty())
    {
        target = tracks.front();
        auto *c = clips(u, target);
        for (bool moved = true; c && moved && !gap_at(u, target, at, lo, hi);)
        {
            moved = false;
            for (auto &clip : c->GetArray())
            {
                const double s = num(member(clip, "start")), end = s + num(member(clip, "length"));
                if (at >= s && at < end)
                    at = end, moved = true;
            }
        }
    }
    std::string why;
    if (target >= 0 && !compatible(u, type, target, &why))
    {
        u.notice = type.label + ": " + why;
        return false;
    }
    if (target < 0)
        lo = 0, hi = std::numeric_limits<double>::infinity();
    const double room = hi - at;
    const double end = duration(u);
    double length = e.length > 0 && e.frames > 1 ? e.length : std::isfinite(room) ? room : end - at;
    if (std::isfinite(room))
        length = std::min(length, room);
    length = std::round(length * f) / f;
    if (length < 1 / f)
    {
        u.notice = "No free time there on " + actor_name(u, actor) + "'s track.";
        return false;
    }
    before(u);
    if (target < 0)
        target = add_track(u, actor, false);
    auto &a = u.doc.GetAllocator();
    V clip(rapidjson::kObjectType);
    clip.AddMember("id", V(unique_id(u, e.name).c_str(), a), a);
    clip.AddMember("type", V(type.type.c_str(), a), a);
    clip.AddMember("start", at, a);
    clip.AddMember("length", length, a);
    V params(rapidjson::kObjectType);
    for (auto &p : type.params)
        if (p.name == param)
            params.AddMember(V(p.name.c_str(), a), V(e.name.c_str(), a), a);
        else if (p.spec && member(*p.spec, "required") && (*p.spec)["required"].IsTrue())
            params.AddMember(V(p.name.c_str(), a), initial_value(u, p, target, at, a), a);
    clip.AddMember("params", params, a);
    if (at + length > end && member(u.doc, "duration"))
        set_member(u.doc, "duration", V(at + length), a);
    auto *c = clips(u, target);
    if (!c)
    {
        set_member((*rows(u, "tracks"))[unsigned(target)], "clips", V(rapidjson::kArrayType), a);
        c = clips(u, target);
    }
    c->PushBack(clip, a);
    u.sel = {Kind::Clip, target, int(c->Size()) - 1};
    u.time = at + length;
    touched(u);
    return true;
}
/* Puts the animation in the selected clip, keeping its timing. */
void swap_animation(Ui &u, const AnimEntry &e)
{
    auto *c = u.sel.kind == Kind::Clip ? clips(u, u.sel.a) : nullptr;
    if (!c || u.sel.b < 0 || unsigned(u.sel.b) >= c->Size())
        return;
    auto &clip = (*c)[unsigned(u.sel.b)];
    const auto param = sequence_param(u, text_of(member(clip, "type")));
    if (param.empty())
        return;
    before(u);
    auto &a = u.doc.GetAllocator();
    if (!member(clip, "params") || !clip["params"].IsObject())
        set_member(clip, "params", V(rapidjson::kObjectType), a);
    set_member(clip["params"], param.c_str(), V(e.name.c_str(), a), a);
    touched(u);
}
/* The text a clip shows on its lane: its label, else the animation it plays (readable), else its type's label. */
std::string clip_caption(Ui &u, int track, const V &clip, const ClipType *type)
{
    auto name = text_of(member(clip, "label"));
    if (!name.empty())
        return name;
    const auto param = sequence_param(u, text_of(member(clip, "type")));
    const V *ps = member(clip, "params");
    if (auto seq = param.empty() || !ps ? std::string() : text_of(member(*ps, param.c_str())); !seq.empty())
        return animation_label(track_actor(u, track), seq);
    return type ? type->label : std::string();
}

// ---------------------------------------------------------------- timeline: reorder while dragging
/* Moving a clip past the middle of its neighbour on the same track swaps the 2: the pair keeps the span it
   covered and the gap between them. Returns the start for the requested one, kept inside its (new) free gap.
   Called from the timeline's move drag in place of clamping to the gap. */
double drag_move(Ui &u, double wanted, double length)
{
    auto *c = clips(u, u.dragTrack);
    if (!c || u.dragClip < 0 || unsigned(u.dragClip) >= c->Size())
        return wanted;
    auto &me = (*c)[unsigned(u.dragClip)];
    const double cur = num(member(me, "start"));
    int left = -1, right = -1;
    double leftEnd = -std::numeric_limits<double>::infinity(), rightStart = std::numeric_limits<double>::infinity();
    const double eps = .5 / fps(u);
    for (unsigned j = 0; j < c->Size(); ++j)
    {
        if (int(j) == u.dragClip)
            continue;
        const double s = num(member((*c)[j], "start")), e = s + num(member((*c)[j], "length"));
        if (s >= cur + length - eps && s < rightStart)
            rightStart = s, right = int(j);
        if (e <= cur + eps && e > leftEnd)
            leftEnd = e, left = int(j);
    }
    auto &a = u.doc.GetAllocator();
    const double mid = wanted + length * .5;
    bool swapped = false;
    if (right >= 0)
    {
        auto &n = (*c)[unsigned(right)];
        const double ns = num(member(n, "start")), nl = num(member(n, "length"));
        if (mid > ns + nl * .5)
        {
            set_member(n, "start", V(cur), a);
            set_member(me, "start", V(ns + nl - length), a);
            swapped = true;
        }
    }
    if (!swapped && left >= 0)
    {
        auto &n = (*c)[unsigned(left)];
        const double ns = num(member(n, "start")), nl = num(member(n, "length"));
        if (mid < ns + nl * .5)
        {
            set_member(n, "start", V(cur + length - nl), a);
            set_member(me, "start", V(ns), a);
            swapped = true;
        }
    }
    if (swapped)
    {
        gap_at(u, u.dragTrack, num(member(me, "start")), u.dragLo, u.dragHi, u.dragClip);
        u.dragMoved = true;
        touched(u);
    }
    return std::clamp(wanted, u.dragLo, std::max(u.dragLo, u.dragHi - length));
}
/* A lane accepts an animation dragged from the list: it lands at the drop time on that lane. Call right after the
   lane's item (its InvisibleButton). */
void animpicker_lane_drop(Ui &u, int track, double at)
{
    auto &pk = picker();
    const ImGuiPayload *peek = ImGui::GetDragDropPayload();
    if (!peek || !peek->IsDataType("RUT_SEQ_ANIM") || track_actor(u, track) != pk.draggedActor)
        return;
    if (!ImGui::BeginDragDropTarget())
        return;
    if (ImGui::AcceptDragDropPayload("RUT_SEQ_ANIM"))
    {
        auto types = animation_types(u, track);
        const ClipType *type = nullptr;
        for (auto *t : types)
            if (t->type == pk.playAs)
                type = t;
        if (!type && !types.empty())
            type = types.front();
        if (type)
            place_animation(u, pk.draggedActor, pk.dragged, *type, track, std::max(0., at));
    }
    ImGui::EndDragDropTarget();
}

// ---------------------------------------------------------------- scene view preview
/* The animation previewed on this actor now, and the time into it; nullptr when none (no preview, playback
   running, or still loading). The scene view poses the actor with it in place of the timeline's clip. */
const AnimationClip *animpicker_audition(Ui &u, const std::string &actor, double &local)
{
    auto &pk = picker();
    if (u.playing || pk.auditionActor != actor || pk.auditionKey.empty())
        return nullptr;
    auto it = pk.clips.find(pk.auditionKey);
    if (it == pk.clips.end() || !ready(it->second) || !it->second.get().clip)
        return nullptr;
    local = ImGui::GetTime() - pk.auditionStart;
    return it->second.get().clip.get();
}
void start_audition(const std::string &actor, const AnimEntry &e)
{
    auto &pk = picker();
    const auto ctx = pk.context.count(actor) ? pk.context[actor] : AnimContext{};
    pk.auditionActor = actor;
    pk.auditionStart = ImGui::GetTime();
    pk.auditionKey.clear();
    if (!ctx.preview)
        return;
    const auto key = actor + "\n" + e.name + "\n" + std::to_string(reinterpret_cast<std::uintptr_t>(ctx.scene.get())) +
                     "\n" + std::to_string(reinterpret_cast<std::uintptr_t>(ctx.preview.get()));
    pk.auditionKey = key;
    if (pk.clips.count(key))
        return;
    /* Keep only clips still loading and the ones of the actor's current model. */
    for (auto i = pk.clips.begin(); i != pk.clips.end();)
        i = ready(i->second) && i->first.rfind(actor + "\n", 0) != 0 ? pk.clips.erase(i) : std::next(i);
    pk.clips[key] = e.guid && ctx.scene ? std::async(std::launch::async,
                                                     [scene = ctx.scene, g = e.guid, n = e.name, m = ctx.preview] {
                                                         return load_package_clip(scene, g, n, m);
                                                     })
                                              .share()
                                        : std::async(std::launch::async,
                                                     [n = e.name, r = e.rseq, g = e.rig, m = ctx.preview,
                                                      s = ctx.scene] { return load_actor_clip(n, r, g, m, s); })
                                              .share();
}
void stop_audition()
{
    picker().auditionActor.clear();
    picker().auditionKey.clear();
}

// ---------------------------------------------------------------- panel
/* Opens the panel on an actor and puts the cursor in its search ("Add animation" buttons call this). */
void animpicker_open(Ui &, const std::string &actor)
{
    auto &pk = picker();
    pk.actor = actor;
    pk.focusSearch = true;
}
/* The Add animation panel. height: the list's height in pixels, 0 to fill the remaining space. */
void animpicker_panel(Ui &u, float height)
{
    auto &pk = picker();
    const auto &t = ui::tok();
    const auto &m = ui::met();
    ImGui::PushID("animpicker");
    if (auto sel = actor_of_selection(u); !sel.empty() && sel != pk.actor)
    {
        pk.actor = sel;
        pk.chosen.clear();
    }
    auto *actors = rows(u, "actors");
    if (!pk.actor.empty() && find_row(u, "actors", pk.actor) < 0)
        pk.actor.clear();
    bench::section("Add animation");
    ui::prop_label("Character");
    ImGui::SetNextItemWidth(-FLT_MIN);
    const bool actorOpen =
        ImGui::BeginCombo("##actor", pk.actor.empty() ? "Choose a character" : actor_name(u, pk.actor).c_str());
    tips::show(tips::Id::AnimActor);
    if (!actorOpen)
        RSR_TUT_TARGET("redirect.anim.character");
    if (actorOpen)
    {
        if (actors)
            for (auto &row : actors->GetArray())
            {
                const auto id = text_of(member(row, "id"));
                ImGui::PushID(id.c_str());
                if (ImGui::Selectable(actor_name(u, id).c_str(), id == pk.actor))
                {
                    pk.actor = id;
                    pk.chosen.clear();
                    pk.focusSearch = true;
                }
                tips::show(actor_name(u, id));
                ImGui::PopID();
            }
        ImGui::EndCombo();
    }
    if (pk.auditionActor != pk.actor)
        stop_audition();
    if (pk.actor.empty())
    {
        ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
        ImGui::TextWrapped(actors && actors->Size() ? "Choose a character, or select one in the scene or the timeline."
                                                    : "Add a character first. Its animations are listed here.");
        ImGui::PopStyleColor();
        ImGui::PopID();
        return;
    }
    // How it plays: the registry's animation clip types this actor accepts.
    const auto types = actor_animation_types(u, pk.actor);
    const ClipType *type = nullptr;
    for (auto *ty : types)
        if (ty->type == pk.playAs)
            type = ty;
    if (!type && !types.empty())
        type = types.front();
    if (!type)
    {
        ui::hint_box(u.registry ? "This one cannot play animations." : "Loading...", Tone::Neutral, ui::Icon::Info);
        ImGui::PopID();
        return;
    }
    if (types.size() > 1)
    {
        ui::prop_label("Plays as");
        ImGui::SetNextItemWidth(-FLT_MIN);
        const bool asOpen = ImGui::BeginCombo("##as", type->label.c_str());
        tips::show(tips::Id::AnimPlaysAs);
        if (asOpen)
        {
            for (auto *ty : types)
            {
                if (ImGui::Selectable(ty->label.c_str(), ty == type))
                    pk.playAs = ty->type;
                tips::clip(*ty);
            }
            ImGui::EndCombo();
        }
    }
    if (pk.focusSearch)
    {
        ImGui::SetKeyboardFocusHere();
        pk.focusSearch = false;
    }
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##search", "Search animations", &pk.filter);
    tips::show(tips::Id::AnimSearch);
    RSR_TUT_TARGET("redirect.anim.search");
    const auto list = listing(u, pk.actor);
    std::vector<std::size_t> shown;
    for (std::size_t i = 0; i < list.items.size(); ++i)
        if (matches(*list.items[i], list.labels[i], pk.filter))
            shown.push_back(i);
    ui::push_font_small();
    ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
    if (list.reading)
        ImGui::TextUnformatted(list.total ? ("Reading animations " + std::to_string(list.done) + " of " +
                                             std::to_string(list.total))
                                                .c_str()
                                          : "Reading animations");
    else if (list.items.empty() && list.errors.empty())
        ImGui::TextWrapped(pk.context.count(pk.actor) ? "This model has no animations."
                                                      : "Waiting for the model to load in the 3D view.");
    else
        ImGui::TextUnformatted(
            (std::to_string(shown.size()) + " of " + std::to_string(list.items.size()) + " animations").c_str());
    ImGui::PopStyleColor();
    ImGui::PopFont();
    if (list.reading && list.total)
        ui::progress_bar(float(list.done) / float(list.total));
    for (auto &err : list.errors)
        ui::hint_box(err.c_str(), Tone::Warn, ui::Icon::Warning);
    // List: click previews on the actor, double-click or Enter adds at the playhead, drag drops onto a lane.
    const float footer = m.button_h + m.space_s * 2 + ImGui::GetTextLineHeightWithSpacing() * 2;
    const float h = height > 0 ? height : std::max(m.row_h * 4, ImGui::GetContentRegionAvail().y - footer);
    const AnimEntry *chosen = nullptr;
    for (auto *e : list.items)
        if (e->name == pk.chosen)
            chosen = e;
    bool add = false;
    if (ImGui::BeginChild("##list", {-FLT_MIN, h}, ImGuiChildFlags_Borders))
    {
        RSR_TUT_TARGET_WINDOW("redirect.anim.list");
        std::vector<std::string> names;
        for (const auto i : shown)
            names.push_back(list.items[i]->name);
        pk.list.show(pk.actor + '\n' + pk.filter);
        pk.list.anchor(std::move(names), m.row_h + ImGui::GetStyle().ItemSpacing.y);
        ImGuiListClipper clip;
        clip.Begin(int(shown.size()));
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
            {
                const AnimEntry &e = *list.items[shown[size_t(i)]];
                const std::string &label = list.labels[shown[size_t(i)]];
                ImGui::PushID(e.name.c_str());
                const std::string right = e.length > 0 && e.frames > 1 ? seconds(e.length)
                                          : e.frames == 1               ? "Pose"
                                                                        : "";
                const float rw = ImGui::CalcTextSize(right.c_str()).x;
                const ImVec2 at = ImGui::GetCursorScreenPos();
                const float w = ImGui::GetContentRegionAvail().x;
                if (ImGui::Selectable("##row", &e == chosen, ImGuiSelectableFlags_AllowDoubleClick, {0, m.row_h}))
                {
                    pk.chosen = e.name;
                    chosen = &e;
                    start_audition(pk.actor, e);
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                        add = true;
                }
                if (ImGui::BeginDragDropSource())
                {
                    pk.dragged = e;
                    pk.draggedActor = pk.actor;
                    ImGui::SetDragDropPayload("RUT_SEQ_ANIM", "", 1);
                    ImGui::TextUnformatted(label.c_str());
                    ImGui::EndDragDropSource();
                }
                {
                    std::string tip = tips::entry(tips::Id::AnimRow).text;
                    if (e.additive)
                        tip += "\nAdds motion on top of another animation.";
                    if (e.looping)
                        tip += "\nLoops.";
                    if (e.unread)
                        tip += "\nIts length could not be read.";
                    tips::show(tip);
                }
                auto *dl = ImGui::GetWindowDrawList();
                const float y = at.y + (m.row_h - ImGui::GetFontSize()) * .5f;
                dl->PushClipRect(at, {at.x + w - rw - m.space_m, at.y + m.row_h}, true);
                dl->AddText({at.x + m.space_s, y}, e.additive ? t.dim : t.text, label.c_str());
                dl->PopClipRect();
                dl->AddText({at.x + w - rw - m.space_s, y}, t.dim, right.c_str());
                ImGui::PopID();
            }
        if (ImGui::IsWindowFocused() && chosen && ImGui::IsKeyPressed(ImGuiKey_Enter, false))
            add = true;
    }
    ImGui::EndChild();
    // Footer: add at the playhead, or put the animation in the selected animation clip of this actor.
    bool hasClip = false;
    if (u.sel.kind == Kind::Clip && track_actor(u, u.sel.a) == pk.actor)
        if (auto *c = clips(u, u.sel.a); c && u.sel.b >= 0 && unsigned(u.sel.b) < c->Size())
            hasClip = !sequence_param(u, text_of(member((*c)[unsigned(u.sel.b)], "type"))).empty();
    if ((ui::primary_button(("Add at " + seconds(u.time)).c_str(), ui::Icon::Plus, {0, 0}, chosen != nullptr) ||
         add) &&
        chosen)
        place_animation(u, pk.actor, *chosen, *type, -1, u.time);
    tips::show(tips::Id::AnimAdd);
    RSR_TUT_TARGET("redirect.anim.add");
    if (hasClip)
    {
        ImGui::SameLine();
        if (ui::secondary_button("Use in selected clip", ui::Icon::Refresh, {0, 0}, chosen != nullptr) && chosen)
            swap_animation(u, *chosen);
        tips::show(tips::Id::AnimUse);
    }
    ui::push_font_small();
    ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
    ImGui::TextWrapped("Click to preview, double-click to add, or drag onto the timeline.");
    ImGui::PopStyleColor();
    ImGui::PopFont();
    ImGui::PopID();
}

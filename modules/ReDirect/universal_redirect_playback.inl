/* Sequence preview playback (docs/REDIRECT.md), included by universal_redirect_ui.inl inside namespace skit.
   Everything here comes from preview-data, which reads the registry:
   - move_segments: the set-move sequence an actor plays during each movement clip whose preview sets
     uses_move_anim (the idle or default sequence holds before and after);
   - events[].playback: the roles a clip type's preview.playback maps to its params (audio, subtitle,
     effect, origin; registry preview_playback.roles).
   Audio plays through the ReAudition animation-audio player (Miles events from the game audio bank, the
   same player ReMDL uses for animation sound); effects draw through the RUT effect preview (the EFCT scene
   renderer of the map asset catalog); subtitles are text on the view. Cues fire only while the playhead
   moves forward by playback; a scrub, seek, step or pause never triggers them. */

const V *active_move(const V *pa, double t)
{
    const V *hit = nullptr;
    if (pa)
        if (auto *sg = member(*pa, "move_segments"); is_array(sg))
            for (auto &x : sg->GetArray())
                if (t >= num(member(x, "start_time")) && t < num(member(x, "end_time")))
                    hit = &x;
    return hit;
}
const V *move_of(const V *pa, const std::string &clip)
{
    if (pa)
        if (auto *sg = member(*pa, "move_segments"); is_array(sg))
            for (auto &x : sg->GetArray())
                if (text_of(member(x, "clip")) == clip)
                    return &x;
    return nullptr;
}

/* Actor poses in the viewport. The viewport asks for an actor's pose several times a frame (its own placement, and
   every parent or reference that carries another actor on its attachments), and again every frame while the playhead
   holds. Each answer is the full sample of the shared animation preview (sample_animation: the same decode ReMDL
   plays), kept by clip, local time and loop: a repeat costs a lookup, a new time samples again. Entries not asked for
   in the previous frame are dropped, so what is kept is exactly what the view showed last. */
struct PoseSamples
{
    struct Entry
    {
        std::shared_ptr<const AnimationClip> clip; /* keeps the key's clip alive while the entry lives */
        AnimationPose pose;
        int used = 0;
    };
    std::map<std::tuple<const AnimationClip *, double, bool>, Entry> at;
    int frame = -1;
};
PoseSamples &pose_samples()
{
    static PoseSamples s;
    return s;
}
const AnimationPose &sampled_pose(const std::shared_ptr<const AnimationClip> &clip, double local, bool loop)
{
    auto &s = pose_samples();
    const int now = ImGui::GetFrameCount();
    if (now != s.frame)
    {
        std::erase_if(s.at, [&](const auto &e) { return e.second.used < now - 1; });
        s.frame = now;
    }
    auto [it, added] = s.at.try_emplace({clip.get(), local, loop});
    if (added)
    {
        it->second.clip = clip;
        it->second.pose = sample_animation(*clip, local, loop);
    }
    it->second.used = now;
    return it->second.pose;
}

/* What each scene actor shows, as last sent to the scene. A pose upload rebuilds the actor's bone palette on the
   graphics device and marks the scene changed, so the same world, pose and visibility are not sent again. The scene's
   change counter (visibility_epoch) is remembered after each upload: when anything else changed the scene since
   (actors bound again, the device reset), every remembered pose of that scene is forgotten and sent again. */
struct ScenePoses
{
    struct Shown
    {
        PreviewMatrix world{};
        std::vector<PreviewMatrix> skinning;
        bool visible = true;
    };
    std::uint64_t epoch = 0;
    std::vector<std::optional<Shown>> actors;
};
std::map<HWND, ScenePoses> &scene_poses()
{
    static std::map<HWND, ScenePoses> s;
    return s;
}
void pose_scene_actor(HWND scene, std::size_t k, const PreviewMatrix &world, std::span<const PreviewMatrix> skinning,
                      bool visible)
{
    auto &sp = scene_poses()[scene];
    if (sp.epoch != scene_view_status(scene).visibility_epoch)
        sp.actors.clear();
    if (k < sp.actors.size() && sp.actors[k] && sp.actors[k]->visible == visible && sp.actors[k]->world == world &&
        std::equal(sp.actors[k]->skinning.begin(), sp.actors[k]->skinning.end(), skinning.begin(), skinning.end()))
        return;
    set_scene_actor_pose(scene, k, world, skinning, visible);
    if (k >= sp.actors.size())
        sp.actors.resize(k + 1);
    sp.actors[k] = ScenePoses::Shown{world, {skinning.begin(), skinning.end()}, visible};
    sp.epoch = scene_view_status(scene).visibility_epoch;
}
/* After the scene's actors are bound again or the scene is destroyed. */
void forget_scene_poses(HWND scene)
{
    scene_poses().erase(scene);
}

struct Playback
{
    ::rsr::AnimationAudioPlayer audio;
    std::vector<::rsr::AnimationAudioCue> cues;
    std::string key;
    double last = 0;
    bool was = false;
    // The resolved audio bank and the package sources it was resolved from, so
    // the per-frame tick does not stat parent directories on the UI thread.
    std::vector<std::string> bankSources;
    std::weak_ptr<const std::vector<Package>> bankLoaded;
    bool bankResolved = false;
    fs::path bank;
};
Playback &playback()
{
    static Playback p;
    return p;
}

const V *event_playback(const V &e)
{
    auto *p = member(e, "playback");
    return p && p->IsObject() ? p : nullptr;
}
/* An event runs from its time to its end time (at least 1 frame, as the event overlay shows it). */
bool event_active(Ui &u, const V &e)
{
    const double t0 = num(member(e, "time")), t1 = member(e, "end_time") ? num(member(e, "end_time")) : t0;
    return u.time >= t0 && u.time <= std::max(t1, t0 + 1 / fps(u));
}

/* The game audio bank: audio/ship/general.mbnk above the located packages, else above the loaded ones. */
fs::path find_sequence_audio_bank(const std::vector<std::string> &named,
                                  const std::shared_ptr<const std::vector<Package>> &loaded)
{
    for (auto &p : named)
        if (auto bank = ::rsr::find_animation_audio_bank(path_utf8(p)); !bank.empty())
            return bank;
    if (loaded)
        for (auto &p : *loaded)
            if (auto bank = ::rsr::find_animation_audio_bank(p.path); !bank.empty())
                return bank;
    return {};
}
/* Resolved again only when the named or loaded package sources change. */
const fs::path &sequence_audio_bank(Ui &u, const std::shared_ptr<const std::vector<Package>> &loaded)
{
    auto &pb = playback();
    auto named = named_packages(u);
    if (!pb.bankResolved || named != pb.bankSources || pb.bankLoaded.lock() != loaded)
    {
        pb.bank = find_sequence_audio_bank(named, loaded);
        pb.bankSources = std::move(named);
        pb.bankLoaded = loaded;
        pb.bankResolved = true;
    }
    return pb.bank;
}

/* Audio cues from every event's audio role, prepared off the UI thread and ticked each frame. */
void playback_audio(Ui &u, const std::shared_ptr<const std::vector<Package>> &loaded,
                    std::vector<std::pair<std::string, ImU32>> &notes)
{
    auto &pb = playback();
    const auto &t = ui::tok();
    const double dur = duration(u);
    pb.cues.clear();
    if (u.hasPreview && dur > 0)
        if (auto *ev = member(u.preview, "events"); is_array(ev))
            for (auto &e : ev->GetArray())
                if (auto *p = event_playback(e))
                    if (auto name = text_of(member(*p, "audio")); !name.empty())
                        pb.cues.push_back({float(num(member(e, "time")) / dur), name, false});
    const double dt = ImGui::GetIO().DeltaTime, delta = u.time - pb.last;
    // Forward by playback: the play loop adds the frame time (less at the end, where it stops).
    const bool advancing = pb.was && delta > 0 && delta <= dt + 1e-6;
    const double before = pb.last;
    pb.last = u.time;
    pb.was = u.playing;
    if (pb.cues.empty())
    {
        if (!pb.key.empty())
        {
            pb.audio.clear();
            pb.key.clear();
        }
        return;
    }
    const auto &bank = sequence_audio_bank(u, loaded);
    std::string key = path_text(bank, false);
    for (auto &c : pb.cues)
        key += "\n" + c.name + "@" + std::to_string(c.cycle);
    const bool ready = pb.audio.prepare(key, bank, pb.cues);
    pb.key = key;
    if (!ready)
        notes.push_back({bank.empty() ? "Sounds cannot play: the game's sound bank was not found"
                                      : "Preparing sounds",
                         bank.empty() ? t.warn : t.dim});
    else if (auto st = pb.audio.status(); !st.empty())
    {
        while (!st.empty() && st.back() == '\n')
            st.pop_back();
        for (auto &c : st)
            if (c == '\n')
                c = ';';
        notes.push_back({"Sounds: " + st, t.warn});
    }
    if (advancing)
        pb.audio.tick(pb.cues, before, u.time, dur, delta, true, false);
    else /* a seek or pause: stops voices, triggers nothing */
        pb.audio.tick(pb.cues, u.time, u.time, dur, 0, u.playing, false);
}

/* Effects and subtitles of the events active at the playhead, drawn over the viewport. */
template <class Overlay> void playback_overlay(Ui &u, ImDrawList *d, ImVec2 mn, ImVec2 mx, Overlay &&overlay)
{
    if (!u.hasPreview)
        return;
    auto *ev = member(u.preview, "events");
    if (!is_array(ev))
        return;
    const auto &m = ui::met();
    const auto &t = ui::tok();
    auto *font = ImGui::GetFont();
    auto &vp = u.vp;
    std::vector<std::string> subtitles;
    bool polled = false;
    for (auto &e : ev->GetArray())
    {
        const V *p = event_playback(e);
        if (!p || !event_active(u, e))
            continue;
        const auto actor = text_of(member(e, "actor"));
        if (auto line = text_of(member(*p, "subtitle")); !line.empty())
            subtitles.push_back(actor.empty() ? line : actor + ": " + line);
        const auto effect = text_of(member(*p, "effect"));
        if (effect.empty())
            continue;
        double w[3]{}, ang[3]{};
        std::array<float, 2> at{};
        const bool placed = read3(member(*p, "origin"), w) || (!actor.empty() && actor_at(u, actor, u.time, w, ang));
        if (!vp.scene || !placed ||
            !project_scene_point(vp.scene, {mn.x, mn.y}, {float(w[0]), float(w[1]), float(w[2])}, at))
            continue;
        auto *device = studio_device();
        if (!device)
        {
            overlay("Effect " + effect + ": the effect preview needs the graphics device", t.warn);
            continue;
        }
        want_game_assets({effect});
        if (!::rsr::map::map_assets_have_packages())
        {
            overlay("Effect " + effect + ": loading game files", t.dim);
            continue;
        }
        const float edge = 2 * m.thumb;
        auto tile = ::rsr::map::map_particle_tile(device, effect, unsigned(edge), unsigned(edge), u.playing);
        if (tile.pending && !polled)
        {
            ::rsr::map::map_assets_poll(device);
            polled = true;
        } /* the request completes without the map editor open */
        if (tile.image)
        {
            const ImVec2 a{at[0] - edge * .5f, at[1] - edge * .5f}, b{at[0] + edge * .5f, at[1] + edge * .5f};
            d->AddImage((ImTextureID)(uintptr_t)tile.image, a, b);
            d->AddRect(a, b, t.line, m.radius_s);
            d->AddText(font, m.type_small, {a.x, b.y + m.space_s * .5f}, t.text, effect.c_str());
        }
        else
            overlay(tile.pending ? "Loading effect " + effect
                                 : "Effect " + effect + ": " + (tile.blocker.empty() ? "not available" : tile.blocker),
                    tile.pending ? t.dim : t.warn);
    }
    // Subtitles: centered at the bottom of the view, newest last.
    float y = mx.y - m.space_m;
    const float wrap = std::max(1.f, (mx.x - mn.x) - 4 * m.space_m);
    for (auto it = subtitles.rbegin(); it != subtitles.rend(); ++it)
    {
        const auto sz = font->CalcTextSizeA(m.type_body, FLT_MAX, wrap, it->c_str());
        y -= sz.y;
        const float x = mn.x + ((mx.x - mn.x) - sz.x) * .5f;
        d->AddRectFilled({x - m.space_s, y - m.space_s * .5f}, {x + sz.x + m.space_s, y + sz.y + m.space_s * .5f},
                         t.panel, m.radius_s);
        d->AddText(font, m.type_body, {x, y}, t.text, it->c_str(), nullptr, wrap);
        y -= m.space_s * 1.5f;
    }
}

/* The offer to port the TF|2 content a mod needs: state and worker calls. Included by redeploy_ui.inl inside namespace
   redeploy; redeploy_tf2_yard.inl draws it. A mod needs content when it holds the list that `tf2port share` writes (the
   file name comes from modules/ReDeploy/profiles/tf2port/source-content.json). `tf2port check` says what is missing and what this PC can
   make, `tf2port port` makes it in a working folder outside the game, and `redeploy install` then installs the mod and
   the made content as 2 mods, each with its own rollback. Nothing reaches the game before the port has ended. */
std::string tf2_text(const Ui &u, const char *key)
{
    return u.tf2.IsObject() ? text_of(member(u.tf2, key)) : std::string();
}
std::string tf2_label(const Ui &u)
{
    for (const auto &n : u.offer.needs)
        if (n.check.IsObject())
            if (auto label = text_of(member(n.check, "label")); !label.empty())
                return label;
    const V *all = u.tf2.IsObject() ? member(u.tf2, "sources") : nullptr;
    const V *one = all ? member(*all, tf2_text(u, "default_source").c_str()) : nullptr;
    return text_of(one ? member(*one, "label") : nullptr);
}
/* The game the offer takes its content from, as rsr::source_games names it. */
std::string tf2_game(const Ui &u)
{
    auto id = tf2_text(u, "default_source");
    for (const auto &n : u.offer.needs)
        if (n.check.IsObject())
            if (auto source = text_of(member(n.check, "source")); !source.empty())
            {
                id = std::move(source);
                break;
            }
    const V *all = u.tf2.IsObject() ? member(u.tf2, "sources") : nullptr;
    const V *one = all ? member(*all, id.c_str()) : nullptr;
    const auto shared = text_of(one ? member(*one, "id") : nullptr);
    return shared.empty() ? id : shared;
}
/* An installed mod has the file the profile names under `key` (its list, or the mark of content made on this PC). */
bool mod_holds(const Ui &u, const V &mod, const char *key)
{
    const auto name = tf2_text(u, key);
    if (const V *files = name.empty() ? nullptr : member(mod, "files"); files && files->IsArray())
        for (const auto &f : files->GetArray())
            if (text_of(member(f, "path")) == name)
                return true;
    return false;
}
/* The installed mod with the content made for `n`. */
const V *local_mod(const Ui &u, const Need &n)
{
    const auto id = lower(n.id + tf2_text(u, "local_id_suffix"));
    if (const V *m = mods(u))
        for (const auto &x : m->GetArray())
            if (n.local.empty() ? lower(text_of(member(x, "id"))) == id : text_of(member(x, "folder")) == n.local)
                return &x;
    return nullptr;
}
/* Looked up once per scan: a mod can hold many files. */
void mark_content(Ui &u)
{
    u.needing.clear();
    u.localContent.clear();
    if (const V *m = mods(u))
        for (const auto &x : m->GetArray())
        {
            if (mod_holds(u, x, "manifest"))
                u.needing.insert(text_of(member(x, "folder")));
            if (mod_holds(u, x, "local_marker"))
                u.localContent.insert(text_of(member(x, "folder")));
        }
}
/* The offer shows this installed mod in the bay, so the lanes leave it out. */
bool in_offer(const Ui &u, const std::string &folder)
{
    const auto &o = u.offer;
    if (o.step == Step::None || (u.install.open && o.step != Step::Done))
        return false;
    const auto &n = o.needs[std::min(o.at, o.needs.size() - 1)];
    return folder == n.folder || (n.placed && folder == n.local);
}
std::string check_state(const Need &n)
{
    return n.check.IsObject() ? text_of(member(n.check, "state")) : std::string();
}
bool offer_complete(const Offer &o)
{
    return std::all_of(o.needs.begin(), o.needs.end(), [](const Need &n) { return check_state(n) == "complete"; });
}
/* The offer is shown in place of the plan; a plan that cannot be installed or misses nothing is shown as it is. */
bool offering(const Ui &u)
{
    const auto &o = u.offer;
    if (o.step == Step::None)
        return false;
    return !u.install.open || (o.step != Step::Checking && o.step != Step::Ready) ||
           (u.install.error.empty() && !(o.step == Step::Ready && offer_complete(o)));
}

std::string mod_title(const V &mod);
/* Counts and rows of the answers so far; what cannot be made comes first. */
void tally_offer(Offer &o)
{
    Tally t;
    std::vector<OfferRow> bad, bare, good;
    const bool done = o.step == Step::Done;
    for (const auto &n : o.needs)
    {
        if (!n.check.IsObject())
            continue;
        const bool made = n.made.IsObject() && n.placed;
        std::set<std::string> gone, open; // guids that were not made, names made without collision
        t.needed += int(num(member(n.check, "needed")));
        t.present += int(num(member(n.check, "present")));
        if (made)
        {
            t.made += int(num(member(n.made, "ported")));
            if (const V *a = member(n.made, "missing"); a && a->IsArray())
                for (const auto &x : a->GetArray())
                    gone.insert(text_of(member(x, "guid")));
            t.missing += int(gone.size());
            if (const V *a = member(n.made, "without_collision"); a && a->IsArray())
                for (const auto &x : a->GetArray())
                    open.insert(text_of(&x));
        }
        else if (done)
            t.missing += int(num(member(n.check, "needed")) - num(member(n.check, "present")));
        if (const V *a = member(n.check, "unread"); a && a->IsArray())
            for (const auto &x : a->GetArray())
                bad.push_back({txt("resultUnread"), "warn", shown_path(text_of(member(x, "pak"))), text_of(member(x, "message"))});
        std::map<std::string, std::string> why;
        if (const V *a = made ? member(n.made, "cannot_port") : nullptr; a && a->IsArray())
            for (const auto &x : a->GetArray())
                why[text_of(member(x, "guid"))] = text_of(member(x, "reason"));
        const auto list = [&](const char *key, bool can) {
            const V *a = member(n.check, key);
            if (!a || !a->IsArray())
                return;
            for (const auto &x : a->GetArray())
            {
                const bool model = text_of(member(x, "type")) == "mdl_";
                const auto guid = text_of(member(x, "guid")), name = text_of(member(x, "name"));
                const auto reason = why.find(guid);
                /* The port makes the whole list again, so its own answer counts for a file the check left out. */
                const bool ok = made ? reason == why.end() && !gone.contains(guid) : can && !done;
                const bool plain = model && ok && (made ? open.contains(name) : text_of(member(x, "collision")) == "omit");
                ++(model ? t.models : t.materials);
                ++(ok ? t.can : t.cannot);
                t.bare += plain;
                std::string note;
                if (reason != why.end())
                    note = reason->second;
                else if (!ok)
                    note = can ? n.error : text_of(member(x, "reason"));
                else if (plain)
                    note = txt("noteNoCollision");
                else if (const auto users = count(member(x, "used_by")); !model && users)
                    note = fmt(txt(users == 1 ? "noteUsedOne" : "noteUsedMany"), {{"n", std::to_string(users)}});
                const char *label = done ? (ok ? "resultMade" : "resultLeftOut") : ok ? "resultCan" : check_state(n) == "no_source" ? "resultMissing" : "resultCannot";
                (!ok ? bad : plain ? bare : good).push_back({txt(label), !ok ? "err" : plain ? "warn" : "ok", shown_path(name), std::move(note)});
            }
        };
        list("cannot_port", false);
        list("can_port", true);
    }
    bad.insert(bad.end(), std::make_move_iterator(bare.begin()), std::make_move_iterator(bare.end()));
    bad.insert(bad.end(), std::make_move_iterator(good.begin()), std::make_move_iterator(good.end()));
    o.tally = t;
    o.rows = std::move(bad);
}

void sweep(Ui &u, const fs::path &work)
{
    if (!work.empty())
        u.sweeps.push_back(rsr::map::map_async([work] {
            std::error_code ec;
            fs::remove_all(work, ec);
        }));
}
/* Ends the running step and forgets the offer; its working folder goes once the worker has stopped. */
void offer_stop(Ui &u)
{
    auto &o = u.offer;
    if (o.task)
    {
        o.task->work = std::exchange(o.work, {});
        o.task->stop();
        u.leaving.push_back(std::move(o.task));
    }
    else
        sweep(u, std::exchange(o.work, {}));
}
void offer_leave(Ui &u)
{
    offer_stop(u);
    u.offer = Offer{};
}
void start_task(Ui &u, State &s, std::vector<std::string> a)
{
    auto &o = u.offer;
    std::error_code ec;
    if (o.work.empty())
        o.work = new_scratch_folder("rut-tf2port");
    fs::create_directories(o.work / "tmp", ec); // a failure is reported by the worker
    a.insert(a.end(), {"--work", path_text(o.work / "tmp", false)});
    o.phase.clear();
    o.done = o.total = 0;
    o.task = std::make_unique<Task>();
    o.task->job = rsr::map::map_async([owner = o.task->owner, python = s.python, a = with_game(u, s, std::move(a))] {
                                 Run r;
                                 try
                                 {
                                     r.code = process(a, python, &r.out, owner.get());
                                 }
                                 catch (const std::exception &e)
                                 {
                                     r.error = e.what();
                                 }
                                 return r;
                             });
}
/* The answer is the last line that starts an object; the worker's messages come before it. */
std::string task_result(Run r, J &d)
{
    if (const auto at = r.out.rfind("\n{"); at != std::string::npos)
        r.out.erase(0, at + 1);
    if (r.error.empty() && !parse_object(d, r.out))
        return fmt(txt("offerNoAnswer"), {{"code", std::to_string(r.code)}});
    return result(r, d, "tf2port");
}
void start_check(Ui &u, State &s)
{
    start_task(u, s, {"tf2port", "check", "--mod", u.offer.needs[u.offer.at].source});
}
void offer_check(Ui &u, State &s)
{
    auto &o = u.offer;
    offer_stop(u);
    o.step = Step::Checking;
    o.at = 0;
    o.error.clear();
    for (auto &n : o.needs)
    {
        n.error.clear();
        n.check.SetNull();
        n.made.SetNull();
        n.ported = false;
    }
    start_check(u, s);
}
/* A checked plan: its mods that hold a list are checked against this PC, once per source and game, and again when a folder of a source game was chosen. */
void offer_from_plan(Ui &u, State &s)
{
    auto &o = u.offer;
    if (u.install.declined || o.step == Step::Porting || o.step == Step::Placing || o.step == Step::Failed)
        return;
    const auto name = tf2_text(u, "manifest");
    std::vector<Need> needs;
    std::string key = game_arg(u, s);
    if (const V *m = name.empty() ? nullptr : member(u.install.plan, "mods"); m && m->IsArray())
        for (const auto &x : m->GetArray())
        {
            Need n;
            n.source = text_of(member(x, "source"));
            n.folder = text_of(member(x, "folder"));
            n.id = text_of(member(x, "id"));
            n.title = mod_title(x);
            std::error_code ec;
            if (!contains(member(x, "root_files"), name) && // a mod in an archive
                !fs::is_regular_file(fs::u8path(n.source) / fs::u8path(name), ec))
                continue;
            key += "\n" + n.source;
            needs.push_back(std::move(n));
        }
    if (o.step != Step::None && o.key == key)
        return;
    offer_leave(u);
    if (needs.empty())
        return;
    o.needs = std::move(needs);
    o.key = std::move(key);
    offer_check(u, s);
}
/* The same offer for a mod that is installed already. */
void offer_from_mod(Ui &u, State &s, const V &mod)
{
    offer_leave(u);
    Need n;
    n.source = text_of(member(mod, "path"));
    n.folder = text_of(member(mod, "folder"));
    n.id = text_of(member(mod, "id"));
    n.title = mod_title(mod);
    u.offer.enable = text_of(member(mod, "load_state")) == "enabled";
    u.offer.needs.push_back(std::move(n));
    offer_check(u, s);
}
/* Starts the next mod's port; false when all are through. */
bool port_next(Ui &u, State &s)
{
    auto &o = u.offer;
    for (; o.at < o.needs.size(); ++o.at)
        if (auto &n = o.needs[o.at]; check_state(n) == "offer")
        {
            const auto out = o.work.empty() ? fs::path() : o.work / ("mod" + std::to_string(o.at));
            n.out = path_text(out, false);
            start_task(u, s, {"tf2port", "port", "--mod", n.source, "--out", n.out});
            return true;
        }
    return false;
}
void offer_port(Ui &u, State &s)
{
    auto &o = u.offer;
    offer_stop(u); // a fresh working folder: the worker only writes to a folder that does not exist
    o.work = new_scratch_folder("rut-tf2port");
    if (u.install.open)
        o.enable = u.install.enable;
    for (auto &n : o.needs)
    {
        n.ported = n.placed = false;
        n.error.clear();
        n.made.SetNull();
    }
    o.error.clear();
    o.at = 0;
    o.step = Step::Porting;
    port_next(u, s);
}
/* Back to the offer. The game folder was not touched by the port. */
void offer_back(Ui &u)
{
    auto &o = u.offer;
    offer_stop(u);
    for (auto &n : o.needs)
    {
        n.ported = false;
        n.made.SetNull();
    }
    o.error.clear();
    o.at = 0;
    o.step = Step::Ready;
}
void offer_retry(Ui &u, State &s)
{
    auto &o = u.offer;
    if (std::none_of(o.needs.begin(), o.needs.end(), [](const Need &n) { return n.ported; }))
        return offer_port(u, s);
    o.error.clear();
    o.replan = true;
    o.step = Step::Placing;
}
void offer_decline(Ui &u, State &s)
{
    u.install.declined = true;
    offer_leave(u);
    start_install(u, s);
}
bool offer_waits_for_game(const Ui &u)
{
    return u.offer.step == Step::Placing && !busy(u) && u.running == Running::Yes;
}
/* Whether content from this place on is ported and goes into the game next. */
bool offer_places_more(const Ui &u, size_t after)
{
    const auto &o = u.offer;
    for (size_t i = after; o.step == Step::Placing && i < o.needs.size(); ++i)
        if (o.needs[i].ported && !o.needs[i].placed)
            return true;
    return false;
}
/* The mod first, then its content. A step that fails stops the rest, and Try again goes on from there. */
void place_next(Ui &u, State &s)
{
    auto &o = u.offer;
    auto &in = u.install;
    if (busy(u) || u.running == Running::Yes)
        return;
    if (in.open)
    {
        if (in.job.valid() || in.again)
            return;
        if (std::exchange(o.replan, false))
            return start_plan(u, s);
        if (!in.hasPlan || !in.error.empty())
        {
            o.error = in.error;
            o.step = Step::Failed;
            return;
        }
        o.enable = in.enable;
        return start_install(u, s);
    }
    for (o.at = 0; o.at < o.needs.size(); ++o.at)
        if (auto &n = o.needs[o.at]; n.ported && !n.placed)
        {
            const V *old = local_mod(u, n);
            const auto folder = old ? text_of(member(*old, "folder")) : n.folder + tf2_text(u, "local_id_suffix");
            std::vector<std::string> a{"redeploy", "install", "--source", n.out, "--folder", folder, "--replace"};
            if (!o.enable)
                a.push_back("--no-enable");
            if (offer_places_more(u, o.at + 1) || !u.install.queue.empty())
                a.push_back("--merge-later");
            o.placing = true;
            return start_cmd(u, s, std::move(a),
                             fmt(txt("running"), {{"action", label_of("historyActions", "install")}, {"target", folder}}));
        }
    o.at = 0;
    o.step = Step::Done;
    tally_offer(o);
    u.scanAgain = true;
    sweep(u, std::exchange(o.work, {}));
}
/* The end of an install that belongs to the offer; false: not one of them. */
bool offer_placed(Ui &u, State &s, const J &d, const std::string &error, bool installed)
{
    auto &o = u.offer;
    const bool local = std::exchange(o.placing, false);
    if (o.step != Step::Placing || !(local || installed))
        return false;
    if (!error.empty())
    {
        o.error = error;
        o.step = Step::Failed;
        u.scanAgain = true;
        if (installed)
            start_plan(u, s);
        return true;
    }
    u.scanAgain = true;
    const V *list = member(d, "mods");
    const auto folder = count(list) ? text_of(member((*list)[0], "folder")) : std::string();
    if (local)
    {
        o.needs[o.at].placed = true;
        o.needs[o.at].local = folder;
    }
    else
    {
        u.selected = folder;
        u.plugins = false;
        u.install.open = u.install.hasPlan = u.install.again = false; // waiting folders stay in the queue
    }
    return true;
}
void read_phase(Offer &o)
{
    static constexpr std::string_view kTag = "tf2port-stage ";
    std::string line;
    {
        std::scoped_lock lock(o.task->owner->mutex);
        const auto &log = o.task->owner->log;
        const auto end = log.rfind('\n');
        const auto at = end == std::string::npos ? end : log.rfind(kTag, end);
        if (at == std::string::npos)
            return;
        line = log.substr(at + kTag.size(), log.find('\n', at) - at - kTag.size());
    }
    std::istringstream in(line);
    std::string phase;
    int done = 0, total = 0;
    if (in >> phase >> done >> total)
    {
        o.phase = phase;
        o.done = done;
        o.total = total;
    }
}
void poll_offer(Ui &u, State &s)
{
    for (auto it = u.leaving.begin(); it != u.leaving.end();)
        if (ready((*it)->job))
        {
            (*it)->job.get();
            sweep(u, (*it)->work);
            it = u.leaving.erase(it);
        }
        else
        {
            (*it)->stop(); // again: the worker may not have had its job object yet
            ++it;
        }
    std::erase_if(u.sweeps, [](rsr::map::Task<void> &f) { return ready(f); });
    /* Not between the 2 installs: the scan would read a folder that is being written. */
    if (u.scanAgain && !u.scanJob.valid() && !u.histJob.valid() && !busy(u) &&
        (u.offer.step != Step::Placing || offer_waits_for_game(u)))
    {
        u.scanAgain = false;
        start_scan(u, s);
    }
    auto &o = u.offer;
    if (o.task)
        read_phase(o);
    if (o.task && ready(o.task->job))
    {
        Run r = o.task->job.get();
        o.task.reset();
        J d;
        auto &n = o.needs[o.at];
        n.error = task_result(std::move(r), d);
        if (d.IsObject())
            (o.step == Step::Checking ? n.check : n.made).Swap(d);
        if (o.step == Step::Checking)
        {
            if (++o.at < o.needs.size())
                start_check(u, s);
            else
            {
                o.at = 0;
                o.step = Step::Ready;
                tally_offer(o);
            }
        }
        else if (o.step == Step::Porting)
        {
            n.ported = n.error.empty();
            if (o.error.empty())
                o.error = n.error;
            ++o.at;
            if (!port_next(u, s))
            {
                const bool any = std::any_of(o.needs.begin(), o.needs.end(), [](const Need &x) { return x.ported; });
                o.at = 0;
                o.replan = true; // the installed files can have changed while the port ran
                o.step = any ? Step::Placing : Step::Failed;
                if (any)
                    o.error.clear();
            }
        }
    }
    if (o.step == Step::Placing)
        place_next(u, s);
}

/* Mods that come with RUT (mods, and plugins/<name>/mod.json): the worker lists, installs and removes them. Part of
   redeploy_ui.inl; drawn by redeploy_bundled_yard.inl. */
/* Installs or removes 1 bundled mod with what it needs. It is not stopped half way: each step is journaled. */
void run_bundled(Ui &u, State &s, std::vector<std::string> a, std::string id, std::string label);
void start_bundled(Ui &u, State &s, const V &mod, bool install)
{
    if (busy(u))
        return;
    const auto id = text_of(member(mod, "id"));
    std::vector<std::string> a{"bundled", install ? "install" : "remove", id};
    run_bundled(u, s, std::move(a), id, fmt(txt(install ? "bundledInstalling" : "bundledRemoving"), {{"mod", text_of(member(mod, "label"))}}));
}
void run_bundled(Ui &u, State &s, std::vector<std::string> a, std::string id, std::string label)
{
    u.cmdAgain = [&u, &s, a, id, label](const std::vector<std::string> &more) {
        auto again = a;
        again.insert(again.end(), more.begin(), more.end());
        run_bundled(u, s, std::move(again), id, label);
    };
    u.bundling = std::move(id);
    u.cmdText = std::move(label);
    u.notice.clear();
    u.bundleOwner = std::make_shared<State>();
    u.bundleStart = std::chrono::steady_clock::now();
    u.cmdJob = std::async(std::launch::async, [owner = u.bundleOwner, python = s.python, a = with_game(u, s, std::move(a))] {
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
/* What the running install says about itself (bundled_progress.py). part is of the whole install, -1 when not known. */
struct BundledProgress
{
    std::string line; // the last thing it did
    int number = 0, count = 0;
    float part = -1;
    int left = -1; // seconds
    int spent = 0;
};
std::string clock_text(int seconds)
{
    return seconds < 60 ? fmt(txt("bundledSeconds"), {{"s", std::to_string(seconds)}})
                        : fmt(txt("bundledMinutes"), {{"m", std::to_string(seconds / 60)}, {"s", std::to_string(seconds % 60)}});
}
BundledProgress bundled_progress(const Ui &u)
{
    static constexpr std::string_view kTag = "bundled-progress ", kStage = "tf2port-stage ";
    BundledProgress p;
    if (u.bundling.empty() || !u.bundleOwner)
        return p;
    p.spent = int(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - u.bundleStart).count());
    std::string numbers;
    {
        std::scoped_lock lock(u.bundleOwner->mutex);
        const std::string_view log = u.bundleOwner->log;
        for (auto end = log.rfind('\n'); end != log.npos && end > 0 && (p.line.empty() || numbers.empty());)
        {
            const auto before = log.rfind('\n', end - 1);
            const auto from = before == log.npos ? 0 : before + 1;
            auto line = log.substr(from, end - from);
            while (!line.empty() && line.back() == '\r')
                line.remove_suffix(1);
            if (line.starts_with(kTag))
            {
                if (numbers.empty())
                    numbers = line.substr(kTag.size());
            }
            else if (p.line.empty() && !line.empty() && line[0] != '{' && !line.starts_with(kStage))
                p.line = line;
            end = before;
        }
    }
    std::istringstream in(numbers);
    int parts = -1, left = -1;
    if (in >> p.number >> p.count >> parts >> left && parts >= 0)
    {
        p.part = std::min(parts / 1000.f, .99f); // full only when the job itself is over
        p.left = left;
    }
    return p;
}
/* "43%, 3 min 12 s so far, about 6 min left" */
std::string bundled_time(const BundledProgress &p)
{
    std::string out = p.part < 0 ? "" : fmt(txt("bundledPercent"), {{"n", std::to_string(int(p.part * 100))}}) + ", ";
    out += fmt(txt("bundledSpent"), {{"time", clock_text(p.spent)}});
    if (p.left >= 0)
        out += ", " + (p.left < 60 ? txt("bundledLastMinute") : fmt(txt("bundledLeft"), {{"m", std::to_string((p.left + 30) / 60)}}));
    return out;
}
std::string bundled_notes(const J &d)
{
    std::string out;
    if (const V *rows = member(d, "installed"); rows && rows->IsArray())
        for (const auto &row : rows->GetArray())
            if (const auto notes = join(member(row, "notes"), " "); !notes.empty())
                out += (out.empty() ? "" : " ") + notes;
    return out;
}
/* What went wrong, then what was installed all the same. */
std::string bundled_partly(const J &d, const std::string &error)
{
    std::string names;
    if (const V *rows = d.IsObject() ? member(d, "installed") : nullptr; rows && rows->IsArray())
        for (const auto &row : rows->GetArray())
            names += (names.empty() ? "" : ", ") + text_of(member(row, "label"));
    if (names.empty())
        return error;
    const auto notes = bundled_notes(d);
    return error + "\n" + fmt(txt("bundledPartly"), {{"mods", names}}) + (notes.empty() ? "" : "\n" + notes);
}
/* The first source game this mod needs and RUT did not find. */
const V *bundled_source_missing(const V &mod)
{
    if (const V *all = member(mod, "sources"); all && all->IsArray())
        for (const auto &x : all->GetArray())
            if (const V *f = member(x, "found"); !f || !f->IsBool() || !f->GetBool())
                return &x;
    return nullptr;
}
/* Asks for a folder of the game; what `name` names is installed once the folder was checked. */
void ask_source(Ui &u, const std::string &game, const std::string &name, bool voices)
{
    source_games::choose(game);
    u.waiting = source_games::checking(game) ? Waiting{game, name, voices} : Waiting{};
}
/* Goes on with the install that asked for a folder, or asks for the next game it needs. */
void poll_waiting(Ui &u, State &s)
{
    const auto w = u.waiting;
    auto &p = replug::view();
    if (w.name.empty() || source_games::checking(w.game))
        return;
    if (!source_games::problem(w.game).empty() || (!w.voices && !u.bundled)) // refused, the row says why; or the list was closed
    {
        u.waiting = {};
        return;
    }
    if (!source_games::read() || u.sourcesRev != source_games::revision() || busy(u) || (w.voices ? p.listJob.valid() || p.again : u.bundlesJob.valid() || u.bundlesFor != u.scanRev))
        return;
    u.waiting = {};
    if (locked(u))
        return;
    if (w.voices)
    {
        for (const auto &b : p.game.bundled)
            if (!b.files.empty() && b.files[0] == w.name && b.hasSource)
                replug::change(p, s, {"voices", w.name}, fmt(txt("voicesAdding"), {{"plugin", b.label}}));
        return;
    }
    if (const V *all = u.hasBundles ? member(u.bundles, "mods") : nullptr; all && all->IsArray())
        for (const auto &mod : all->GetArray())
            if (text_of(member(mod, "id")) == w.name)
            {
                const V *source = bundled_source_missing(mod);
                if (!source)
                    start_bundled(u, s, mod, true);
                else if (const auto next = text_of(member(*source, "game")); next != w.game) // the same one again: it was cancelled
                    ask_source(u, next, w.name, false);
                return;
            }
}
/* What was read with the old folders of the source games is read again. */
void poll_sources(Ui &u, State &s)
{
    if (!source_games::read() || u.sourcesRev == source_games::revision())
        return;
    if (std::exchange(u.sourcesRev, source_games::revision()))
    {
        u.bundlesFor = 0;
        replug::read_plugins(replug::view(), s);
        if (u.offer.step == Step::Checking || u.offer.step == Step::Ready)
            offer_check(u, s);
    }
}
/* The list follows the game folder: it is read again after each scan while it is shown. */
void poll_bundled(Ui &u, State &s)
{
    if (ready(u.bundlesJob))
    {
        J d;
        u.bundlesError = result(u.bundlesJob.get(), d, "bundled");
        u.hasBundles = u.bundlesError.empty();
        if (u.hasBundles)
            u.bundles.Swap(d);
    }
    poll_sources(u, s);
    poll_waiting(u, s);
    if (!u.bundled || !source_games::read() || !u.hasScan || u.bundlesJob.valid() || u.scanJob.valid() || busy(u) || u.bundlesFor == u.scanRev)
        return;
    u.bundlesFor = u.scanRev;
    u.bundlesJob = std::async(std::launch::async, [python = s.python, a = with_game(u, s, {"bundled", "list"})] { return run(python, a); });
}

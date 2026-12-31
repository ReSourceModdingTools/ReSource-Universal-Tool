/* Mods that come with RUT (modules/ReDeploy/bundled): the worker lists, installs and removes them. Part of
   redeploy_ui.inl; drawn by redeploy_bundled_yard.inl. */
std::vector<std::string> with_sources(const Ui &u, const V *sources, std::vector<std::string> a)
{
    if (!u.tf2Root.empty() && sources && sources->IsObject())
        for (auto x = sources->MemberBegin(); x != sources->MemberEnd(); ++x)
            a.insert(a.end(), {"--source", std::string(x->name.GetString()) + "=" + u.tf2Root});
    return a;
}
/* Installs or removes 1 bundled mod with what it needs. It is not stopped half way: each step is journaled. */
void run_bundled(Ui &u, State &s, std::vector<std::string> a, std::string id, std::string label);
void start_bundled(Ui &u, State &s, const V &mod, bool install)
{
    if (busy(u))
        return;
    const auto id = text_of(member(mod, "id"));
    std::vector<std::string> a{"bundled", install ? "install" : "remove", id};
    if (install)
        a = with_sources(u, member(u.tf2, "sources"), std::move(a));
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
    if (!u.bundled || !u.hasScan || u.bundlesJob.valid() || u.scanJob.valid() || busy(u) || u.bundlesFor == u.scanRev)
        return;
    u.bundlesFor = u.scanRev;
    auto a = with_sources(u, member(u.tf2, "sources"), {"bundled", "list"});
    u.bundlesJob = std::async(std::launch::async, [python = s.python, a = with_game(u, s, std::move(a))] { return run(python, a); });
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

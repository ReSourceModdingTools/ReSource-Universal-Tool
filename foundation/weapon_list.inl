#pragma once
/* The weapons RUT knows and their models: the scan of ReArmory's weapon reader (`rearmory workspace`), a weapon's name
   and models from the rows it writes, and the loading of such a model. Used by ReArmory and ReIgnite.
   Which weapon keys name a model a view shows, and what a model file is, comes from
   modules/ReArmory/rearmory_view.json (`views`, `model_extensions`), passed as `config`.
   Included inside rsr::universal_internal by each page's translation unit, so everything here is inline. */
namespace weapons
{
using skit::member;
using skit::parse_object;
using skit::text_of;

inline bool path_exists(const fs::path &p)
{
    std::error_code ec;
    return !p.empty() && fs::exists(p, ec);
}
inline const V *list(const V &o, const char *key)
{
    const V *v = o.IsObject() ? member(o, key) : nullptr;
    return v && v->IsArray() ? v : nullptr;
}

// ---------------------------------------------------------------- rows
/* The weapon's name; its id when no language text has the name. */
inline std::string weapon_title(const V &x)
{
    for (const char *k : {"display_name", "weapon"})
        if (auto t = text_of(member(x, k)); !t.empty())
            return t;
    return path_text(path_utf8(text_of(member(x, "project"))).filename(), false);
}
inline std::string extension(const std::string &v)
{
    const auto dot = v.find_last_of('.');
    const auto slash = v.find_last_of("/\\");
    return dot == std::string::npos || (slash != std::string::npos && dot < slash) ? std::string()
                                                                                  : lower(v.substr(dot));
}
inline bool is_model(const V &config, const std::string &v)
{
    const auto e = extension(v);
    if (auto *m = list(config, "model_extensions"); m && !e.empty())
        for (auto &x : m->GetArray())
            if (lower(text_of(&x)) == e)
                return true;
    return false;
}
/* The files a weapon references: after the #base chain (rearmory.effective_paths) when the row has them, else the
   file's own. */
inline const V *weapon_paths(const V &x)
{
    auto *paths = list(x, "effective_paths");
    return paths ? paths : list(x, "paths");
}
/* The weapon's models in preference order: the configured view keys it sets (views in the view json), then every other
   model file it references, any key; values set only inside a mod come last. */
inline std::vector<std::string> weapon_model_refs(const V &config, const V &x)
{
    std::vector<std::string> r;
    auto *paths = weapon_paths(x);
    if (!paths)
        return r;
    auto add = [&](auto &&want, bool modded) {
        for (auto &p : paths->GetArray())
            if (const auto v = text_of(member(p, "value"));
                !v.empty() && is_model(config, v) && (member(p, "mod") != nullptr) == modded &&
                want(text_of(member(p, "key"))) && std::find(r.begin(), r.end(), v) == r.end())
                r.push_back(v);
    };
    for (bool modded : {false, true})
    {
        if (auto *v = list(config, "views"))
            for (auto &view : v->GetArray())
                add([&](const std::string &k) { return lower(k) == lower(text_of(member(view, "key"))); }, modded);
        add([](const std::string &) { return true; }, modded);
    }
    return r;
}
/* The model a weapon sets for 1 view key, without its mods; empty when it sets none. */
inline std::string weapon_view_model(const V &config, const V &x, const std::string &key)
{
    if (auto *paths = weapon_paths(x))
        for (auto &p : paths->GetArray())
            if (const auto v = text_of(member(p, "value"));
                !member(p, "mod") && lower(text_of(member(p, "key"))) == lower(key) && is_model(config, v))
                return v;
    return {};
}

// ---------------------------------------------------------------- scan
/* The files of 1 scan: its snapshot (the last result for the same arguments, then the rows found so far) and its
   progress (phase and count). */
struct Scan
{
    fs::path snapshot, progress;
    fs::file_time_type snapshotTime{}, progressTime{};
    std::string phase;
    double done = 0, total = 0;
};
/* Worker arguments for the weapons in `folder` and `sources`; names come from the language text of `game` first. */
inline std::vector<std::string> scan_args(const std::string &folder, const std::string &game,
                                          const std::vector<std::string> &sources,
                                          const std::vector<std::string> &excluded)
{
    std::vector<std::string> a{"rearmory", "workspace", folder};
    const auto add = [&](const char *flag, const std::string &path) {
        if (const auto p = path_utf8(path); path_exists(p))
        {
            a.push_back(flag);
            a.push_back(path_text(p, false));
        }
    };
    if (!game.empty())
        add("--localization", game);
    for (const auto &x : sources)
        add("--source", x);
    for (const auto &x : excluded)
    {
        a.push_back("--exclude");
        a.push_back(x);
    }
    return a;
}
/* The scan keeps a snapshot and a progress file per argument set: the last result shows at once and rows found by the
   new scan stream in. */
inline void begin_scan(Scan &s, const std::vector<std::string> &args)
{
    std::string key;
    for (const auto &x : args)
        key += x + '\n';
    const auto dir = rsr::workspace_root() / "cache" / "rearmory";
    const auto stem = "workspace-" + std::to_string(std::hash<std::string>{}(key));
    s = {};
    s.snapshot = dir / (stem + ".json");
    s.progress = dir / (stem + ".progress.json");
    std::error_code ec;
    fs::create_directories(dir, ec);
    fs::remove(s.progress, ec);
}
inline void add_scan_files(const Scan &s, std::vector<std::string> &args)
{
    for (const auto &[flag, file] : {std::pair{"--progress", s.progress}, std::pair{"--snapshot", s.snapshot}})
    {
        args.push_back(flag);
        args.push_back(path_text(file, false));
    }
}
/* The snapshot when it changed since the last look. A partial one is not taken over a longer list: `shown` is how many
   rows of this same snapshot file are on the page. */
inline bool read_snapshot(Scan &s, J &d, std::size_t shown)
{
    std::error_code ec;
    const auto t = fs::last_write_time(s.snapshot, ec);
    if (s.snapshot.empty() || ec || t == s.snapshotTime)
        return false;
    /* the scan may be replacing the file at this moment: the next poll reads it */
    std::string body;
    if (!try_read(s.snapshot, body) || !parse_object(d, body) || !list(d, "weapons"))
        return false;
    s.snapshotTime = t;
    return text_of(member(d, "status")) == "complete" || !shown || shown < list(d, "weapons")->Size();
}
/* Phase and count of the running scan, from its progress file. */
inline void read_progress(Scan &s)
{
    std::error_code ec;
    const auto t = fs::last_write_time(s.progress, ec);
    if (s.progress.empty() || ec || t == s.progressTime)
        return;
    std::string body;
    J p;
    if (!try_read(s.progress, body) || !parse_object(p, body))
        return;
    s.progressTime = t;
    s.phase = text_of(member(p, "phase"));
    s.done = skit::num(member(p, "done"));
    s.total = skit::num(member(p, "total"));
}
/* "Checking files 1200 / 213248"; empty before the scan's first update. */
inline std::string scan_text(const Scan &s)
{
    if (s.phase.empty())
        return {};
    std::string t = s.phase;
    if (s.total > 0)
        t += " " + std::to_string((long long)s.done) + " / " + std::to_string((long long)s.total);
    else if (s.done > 0)
        t += " " + std::to_string((long long)s.done);
    return t;
}

// ---------------------------------------------------------------- models
struct ModelLoad
{
    std::shared_ptr<const ModelPreview> model;
    std::shared_ptr<const std::vector<Package>> packs;
    std::uint64_t guid = 0;
    std::string file, error, warning;
    std::vector<PreviewMatrix> pose; // reference pose from the model's default sequence; empty is the bind pose
    std::shared_ptr<const AnimationClip> poseClip; // that sequence, so first-person arms take the same reference pose
};
/* The loose file a reference names under 1 of the folders; empty when it is in the packages. */
inline fs::path model_file(const std::string &ref, std::initializer_list<std::string> folders)
{
    for (const auto &base : folders)
        if (!base.empty())
            if (auto p = path_utf8(base) / path_utf8(ref); path_exists(p) && fs::is_regular_file(p))
                return p;
    return {};
}
/* Loads 1 model reference: `file` when it is a loose one, else the packages of `base` and then the indexed game
   packages by name, with the package closure its materials need. For worker threads. */
inline ModelLoad load_model(const char *module, const std::string &ref, const fs::path &file,
                            const std::shared_ptr<const std::vector<Package>> &base)
{
    ModelLoad m;
    rsr::job_log::Job log(module, "open " + ref);
    using clock = std::chrono::steady_clock;
    const auto t0 = clock::now();
    auto t1 = t0;
    const auto ms = [](clock::time_point a, clock::time_point b) {
        return long(std::chrono::duration_cast<std::chrono::milliseconds>(b - a).count());
    };
    try
    {
        auto a = skit::load_actor_model(ref, file, base);
        t1 = clock::now();
        if (!a.model)
        {
            m.error = a.error.empty() ? ref + " was not found as a file or in the game packages" : a.error;
            log.fail(m.error);
            return m;
        }
        m.model = a.model;
        m.file = file.empty() ? ref : path_text(file, false);
        m.guid = a.guid;
        if (a.guid)
        {
            auto set = skit::package_closure(base, {a.guid});
            m.packs = set.packages;
            m.warning = set.error;
        }
    }
    catch (const std::exception &e)
    {
        m.error = ref + ": " + e.what();
        log.fail(e.what());
    }
    std::fprintf(stderr, "[%s] model %s: model %ld ms, closure %ld ms\n", module, ref.c_str(), ms(t0, t1),
                 ms(t1, clock::now()));
    return m;
}
/* The picture of a loaded model (material_preview_thumb): a model from the game packages goes in as its package asset,
   reference pose included; a loose file as the parsed model with its package closure for the materials. */
inline MaterialPreviewRequest thumb_request(const ModelLoad &m)
{
    MaterialPreviewRequest r;
    r.package_set = m.packs;
    if (m.packs && m.guid)
        for (const auto &p : *m.packs)
            for (const auto &a : p.assets)
                if (a.guid == m.guid && a.type == "mdl_")
                {
                    r.model_package = &p;
                    r.model_asset = &a;
                    return r;
                }
    r.model = m.model;
    return r;
}
} // namespace weapons

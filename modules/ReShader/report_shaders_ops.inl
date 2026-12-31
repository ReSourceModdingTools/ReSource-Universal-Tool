// RePort shader conversion operations (legacy ReShader batch: load, jobs, run tracking, reports).
// Merge 2026-12-19 split (research/merge-20261219/SPEC.md). Owner: P3 RePort shaders. Included by universal_shader_ui.inl in a fixed order.
void shader_load_batch(ShaderWorkspace &w, const fs::path &path)
{
    J d;
    d.Parse(read(path).c_str());
    if (d.HasParseError() || !d.IsObject() || str(d, "target") != "apex-s3" || !d.HasMember("jobs") ||
        !d["jobs"].IsArray())
        throw Error("This is not a conversion list. Choose a list saved with Save as.");
    for (auto &job : d["jobs"].GetArray())
        if (!job.IsObject())
            throw Error("This conversion list is damaged: 1 of its jobs cannot be read.");
    for (auto &job : d["jobs"].GetArray())
        for (auto k : {"source_wrapper", "source_material"})
            if (job.HasMember(k) && job[k].IsString() && !str(job, k).empty())
            {
                auto p = path_utf8(str(job, k));
                if (p.is_relative())
                    shader_string(job, d.GetAllocator(), k, path_text(fs::absolute(path.parent_path() / p), false));
            }
    w.batch.CopyFrom(d, w.batch.GetAllocator());
    w.manifest = path_text(path, false);
    w.results.clear();
    w.reportPath.clear();
    w.job = -1;
    w.revealJob = true;
    ++w.batchRev;
}
/* Drops: the shell stages dropped files per page; each new file becomes a job, a texture or a source here. */
template <class Fn> void shader_new_prepared(State &s, ShaderWorkspace &w, int page, Fn &&fn)
{
    const int slot = shader_page_slot(page);
    auto &rows = s.prepared[page];
    if (!w.preparedInit[slot])
    {
        w.preparedInit[slot] = true;
        for (auto &r : rows)
            w.preparedSeen[slot] = std::max(w.preparedSeen[slot], r.id);
        return;
    }
    for (auto &r : rows)
        if (r.id > w.preparedSeen[slot])
        {
            w.preparedSeen[slot] = r.id;
            fn(r.path);
        }
}
/* Short lowercase job id rules of convert_batch.py: a letter first, at most 12 of a-z 0-9 _. */
bool shader_valid_id(const std::string &id)
{
    if (id.empty() || id.size() > 12 || id[0] < 'a' || id[0] > 'z')
        return false;
    for (char c : id)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'))
            return false;
    return true;
}
bool shader_id_taken(ShaderWorkspace &w, const std::string &id, int except)
{
    auto &jobs = w.batch["jobs"];
    for (unsigned i = 0; i < jobs.Size(); ++i)
        if (int(i) != except && str(jobs[i], "id") == id)
            return true;
    return false;
}
std::string shader_unique_id(ShaderWorkspace &w, std::string base)
{
    std::string id;
    for (char c : base)
    {
        c = char(std::tolower((unsigned char)c));
        id += (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ? c : '_';
    }
    if (id.empty() || id[0] < 'a' || id[0] > 'z')
        id = "j" + id;
    if (id.size() > 12)
        id.resize(12);
    for (int n = 2; shader_id_taken(w, id, -1) && n < 1000; ++n)
    {
        const auto suffix = std::to_string(n);
        id = id.substr(0, std::min(id.size(), size_t(12) - suffix.size())) + suffix;
    }
    return id;
}
void shader_select_job(ShaderWorkspace &w, int index)
{
    auto &jobs = w.batch["jobs"];
    w.jobError.clear();
    if (index < 0 || index >= int(jobs.Size()))
    {
        w.job = -1;
        return;
    }
    w.job = index;
    w.showWrapper = str(jobs[index], "source_material").empty();
    for (auto k : {"id", "profile", "source_wrapper", "source_material"})
        w.fields[k] = str(jobs[index], k);
    for (auto k : {"pixel", "vertex"})
        w.fields[k] = jobs[index].HasMember(k) ? json(jobs[index][k]) : "0";
    w.settings = jobs[index].HasMember("settings") ? json(jobs[index]["settings"]) : "{}";
}
int shader_add_job(ShaderWorkspace &w, const std::string &path)
{
    auto &jobs = w.batch["jobs"];
    auto &a = w.batch.GetAllocator();
    V job(rapidjson::kObjectType);
    const auto file = path_utf8(path);
    const bool wrapper = lower(path_text(file.extension())) == ".msw";
    shader_string(job, a, "id", shader_unique_id(w, path.empty() ? std::string("job") : path_text(file.stem(), false)));
    shader_string(job, a, "profile", "auto");
    shader_string(job, a, "source_wrapper", wrapper ? path : std::string());
    shader_string(job, a, "source_material", wrapper ? std::string() : path);
    job.AddMember("pixel", 0u, a);
    job.AddMember("vertex", 0u, a);
    job.AddMember("settings", V(rapidjson::kObjectType), a);
    jobs.PushBack(job, a);
    ++w.batchRev;
    shader_select_job(w, int(jobs.Size()) - 1);
    w.revealJob = true;
    return w.job;
}
/* Live edit commit with inline validation (replaces Save job and its exceptions). */
void shader_commit_job(ShaderWorkspace &w)
{
    auto &jobs = w.batch["jobs"];
    if (w.job < 0 || w.job >= int(jobs.Size()))
        return;
    w.jobError.clear();
    if (!shader_valid_id(w.fields["id"]))
    {
        w.jobError = "Job name needs a lower case letter first, then up to 11 lower case letters, digits or _.";
        return;
    }
    if (shader_id_taken(w, w.fields["id"], w.job))
    {
        w.jobError = "Another job of this list has this Job name already. Choose a different one.";
        return;
    }
    J settings;
    settings.Parse(w.settings.c_str());
    if (settings.HasParseError() || !settings.IsObject())
    {
        char text[128];
        std::snprintf(text, sizeof(text), "Extra settings have a mistake near character %zu. Leave {} there for no "
                                          "extra settings.",
                      settings.HasParseError() ? settings.GetErrorOffset() : size_t(0));
        w.jobError = text;
        return;
    }
    auto &alloc = w.batch.GetAllocator();
    V job(rapidjson::kObjectType);
    for (auto k : {"id", "profile", "source_wrapper", "source_material"})
        shader_string(job, alloc, k, w.fields[k]);
    for (auto k : {"pixel", "vertex"})
    {
        auto text = w.fields[k].empty() ? std::string("0") : w.fields[k];
        J n;
        n.Parse(text.c_str());
        if (n.HasParseError() || !n.IsUint())
        {
            w.jobError = "Shader slots must be whole numbers, 0 or more.";
            return;
        }
        V name(k, alloc), number;
        number.SetUint(n.GetUint());
        job.AddMember(name, number, alloc);
    }
    V set;
    set.CopyFrom(settings, alloc);
    job.AddMember("settings", set, alloc);
    const auto previous = str(jobs[w.job], "id");
    jobs[w.job] = std::move(job);
    if (previous != w.fields["id"])
    {
        auto it = w.results.find(previous);
        if (it != w.results.end())
        {
            auto moved = it->second;
            w.results.erase(it);
            w.results[w.fields["id"]] = moved;
        }
    }
    ++w.batchRev;
}
std::string shader_fresh_run()
{
    return "run" + std::to_string(GetTickCount64() % 100000000ull);
}
void shader_run_batch(State &s, ShaderWorkspace &w, const V &batch, bool single)
{
    if (w.runPhase)
        throw Error("A conversion is already running. Wait for it to finish.");
    if (!batch.HasMember("jobs") || !batch["jobs"].IsArray() || batch["jobs"].Empty())
        throw Error("Add a material or shader set first.");
    auto run = w.run;
    if (!single && !shader_valid_id(run))
        throw Error(
            "Run name needs a lower case letter first, then up to 11 lower case letters, digits or _.");
    auto output = single || w.output.empty() ? path_text(rsr::workspace_root() / "projects/shader-runs" / run, false) : w.output;
    std::error_code ec;
    if (single || (w.output.empty() && fs::exists(path_utf8(output), ec)))
    {
        run = shader_fresh_run();
        output = path_text(rsr::workspace_root() / "projects/shader-runs" / run, false);
        if (!single)
            w.run = run;
    }
    auto manifest = rsr::workspace_root() / "projects" / ("shader-batch-" + std::to_string(GetTickCount64()) + ".json");
    write(manifest, json(batch));
    J req;
    req.SetObject();
    auto &alloc = req.GetAllocator();
    for (auto pair : {std::pair{"manifest", path_text(manifest, false)}, std::pair{"run", run},
                      std::pair{"output", output}, std::pair{"repak", effective_pack_tool(s)}})
        shader_string(req, alloc, pair.first, pair.second);
    req.AddMember("pack", w.pack, alloc);
    req.AddMember("verify", w.verify, alloc);
    w.runRequest = shader_request(s, "batch", req);
    w.runId = run;
    w.runPage = s.page;
    w.runPhase = 1;
    w.runIndex = -1;
    w.runCount = int(batch["jobs"].Size());
    w.runError.clear();
    w.progressSeen = w.logText.size();
    w.reportPath = path_text(path_utf8(output) / "batch-report.json", false);
    for (auto &job : batch["jobs"].GetArray())
    {
        auto &r = w.results[str(job, "id")];
        r = ShaderResult{};
        r.status = "Queued";
    }
    ++w.viewRev;
}
void shader_run_one(State &s, ShaderWorkspace &w, int index)
{
    auto &jobs = w.batch["jobs"];
    if (index < 0 || index >= int(jobs.Size()))
        throw Error("Select a job first.");
    J one;
    one.SetObject();
    auto &a = one.GetAllocator();
    one.AddMember("target", "apex-s3", a);
    V list(rapidjson::kArrayType);
    V copy;
    copy.CopyFrom(jobs[index], a);
    list.PushBack(copy, a);
    one.AddMember("jobs", list, a);
    shader_run_batch(s, w, one, true);
}
/* This run's job while it waits in the host queue. */
const State::QueuedJob *shader_run_queued(const State &s, const ShaderWorkspace &w)
{
    for (const auto &q : s.queue)
        for (const auto &a : q.args)
            if (a == w.runRequest)
                return &q;
    return nullptr;
}
/* Run status line for the shelf and status bar. */
const char *shader_run_text(const State &s, const ShaderWorkspace &w, char *out, size_t size)
{
    if (w.runPhase == 1)
        std::snprintf(out, size, "%s", s.running ? "Queued behind another task" : "Queued");
    else if (w.runIndex >= 0 && w.runCount > 0)
        std::snprintf(out, size, "Converting job %d of %d", w.runIndex + 1, w.runCount);
    else
        std::snprintf(out, size, "Starting the converter");
    return out;
}
/* Follows this workspace's batch through the host queue (queued, running, finished) and reads the worker's
   per-job progress events from the live log. Returns true once, when the run has finished. */
bool shader_track_run(State &s, ShaderWorkspace &w)
{
    if (!w.runPhase || s.page != w.runPage)
        return false;
    if (w.logText.size() < w.progressSeen)
        w.progressSeen = 0;
    for (size_t at = w.progressSeen;;)
    {
        const auto nl = w.logText.find('\n', at);
        if (nl == std::string::npos)
        {
            w.progressSeen = at;
            break;
        }
        const std::string_view line(w.logText.data() + at, nl - at);
        at = nl + 1;
        if (line.find("resource-shader-progress-v1") == std::string_view::npos)
            continue;
        J e;
        e.Parse(line.data(), line.size());
        if (e.HasParseError() || !e.IsObject() || str(e, "run") != w.runId)
            continue;
        auto &r = w.results[str(e, "id")];
        r.status = str(e, "status");
        r.reason = str(e, "reason");
        if (e.HasMember("index") && e["index"].IsInt())
            w.runIndex = e["index"].GetInt();
        if (e.HasMember("count") && e["count"].IsInt())
            w.runCount = e["count"].GetInt();
        ++w.viewRev;
    }
    if (const auto *waiting = shader_run_queued(s, w))
    {
        if (waiting->cancelled)
        {
            /* It never started, so there is no report to read. */
            w.runPhase = 0;
            w.runCancelled = true;
            w.runError.clear();
            ++w.viewRev;
            return true;
        }
        if (w.runPhase != 1)
        {
            w.runPhase = 1;
            ++w.viewRev;
        }
        return false;
    }
    /* Dequeued: the host runs one job at a time, so a running worker of this page is this run;
       otherwise it already ended. */
    if (w.runPhase == 1)
    {
        w.runPhase = 2;
        w.runCompleted = s.running && s.current.page == w.runPage ? s.completed.load() : SIZE_MAX;
        ++w.viewRev;
    }
    if (w.runCompleted != SIZE_MAX && s.completed.load() <= w.runCompleted)
        return false;
    w.runPhase = 0;
    ++w.viewRev;
    std::string text;
    int code = 0;
    {
        std::scoped_lock lock(s.mutex);
        if (auto it = s.reports.find(w.runPage); it != s.reports.end())
            text = it->second;
        if (auto c = s.reportCodes.find(w.runPage); c != s.reportCodes.end())
            code = c->second;
    }
    w.reportSeen[shader_page_slot(w.runPage)] =
        0; // always read this run's report, even when its text repeats
    w.runError.clear();
    w.runCancelled = code == job_queue::kCancelled;
    if (code != 0 && !w.runCancelled)
    {
        /* Surface the worker's own error lines (stderr is merged into the report); JSON result and event lines are
           data. */
        std::vector<std::string_view> lines;
        for (size_t at = 0; at < text.size();)
        {
            auto nl = text.find('\n', at);
            if (nl == std::string::npos)
                nl = text.size();
            std::string_view line(text.data() + at, nl - at);
            at = nl + 1;
            while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
                line.remove_suffix(1);
            while (!line.empty() && line.front() == ' ')
                line.remove_prefix(1);
            if (!line.empty() && line.front() != '{')
                lines.push_back(line);
        }
        for (size_t i = lines.size() > 3 ? lines.size() - 3 : 0; i < lines.size(); ++i)
        {
            if (!w.runError.empty())
                w.runError += '\n';
            w.runError.append(lines[i]);
        }
        if (w.runError.empty())
            w.runError = "The converter exited with code " + std::to_string(code) + ". Open the log for details.";
    }
    return true;
}
/* Jobs the finished run never reported become failures that carry the worker's error. */
void shader_settle_run(ShaderWorkspace &w)
{
    auto &jobs = w.batch["jobs"];
    for (auto &job : jobs.GetArray())
    {
        auto it = w.results.find(str(job, "id"));
        if (it == w.results.end())
            continue;
        auto &r = it->second;
        if (r.status == "Queued" || r.status == "converting")
        {
            r.status = w.runCancelled ? "cancelled" : "failed";
            r.reason = w.runCancelled       ? ""
                       : w.runError.empty()
                           ? "The conversion stopped before this one was done. The log says why."
                           : w.runError;
        }
    }
    ++w.viewRev;
}
void shader_build_views(State &s, ShaderWorkspace &w)
{
    const int busy = w.runPhase * 2 + (s.running ? 1 : 0);
    if (w.builtBatch == w.batchRev && w.builtView == w.viewRev && w.builtBusy == busy)
        return;
    w.builtBatch = w.batchRev;
    w.builtView = w.viewRev;
    w.builtBusy = busy;
    auto &jobs = w.batch["jobs"];
    w.views.resize(jobs.Size());
    w.failed = w.done = 0;
    for (unsigned i = 0; i < jobs.Size(); ++i)
    {
        auto &v = w.views[i];
        v = ShaderJobView{};
        v.id = str(jobs[i], "id");
        v.profile = shader_recipe_label(str(jobs[i], "profile"));
        const auto material = str(jobs[i], "source_material"), wrapper = str(jobs[i], "source_wrapper");
        v.source = shader_file_name(material.empty() ? wrapper : material);
        if (jobs[i].HasMember("settings"))
            v.sourceSurface =
                shader_surface(jobs[i]["settings"], path_text(path_utf8(w.manifest).parent_path(), false));
        const auto it = w.results.find(v.id);
        if (it == w.results.end())
        {
            /* Unrun jobs: a source that does not exist is reported before running. */
            std::string missing;
            for (const auto &src : {material, wrapper})
            {
                std::error_code ec;
                if (!src.empty() && !fs::exists(path_utf8(src), ec))
                {
                    missing = src;
                    break;
                }
            }
            if (!missing.empty())
            {
                v.state = 3;
                v.tone = ui::Tone::Warn;
                v.status = "Missing source";
                v.reason = "This file is not there any more: " + missing;
                v.fix = "Locate source";
                v.fixKind = 2;
                ++w.failed;
            }
            else
            {
                v.status = "Waiting";
                v.tone = ui::Tone::Dim;
            }
            continue;
        }
        const auto &r = it->second;
        v.outputSurface = r.surface;
        v.stages = r.stages;
        v.package = r.package;
        v.work = r.work;
        v.manifest = r.manifest;
        v.verified = r.verified;
        if (r.status == "exported" || r.status == "packed" || r.status == "verified_offline" ||
            r.status == "verified_readback")
        {
            v.state = 2;
            v.tone = ui::Tone::Ok;
            v.status = r.status == "exported" ? "Done" : r.status == "packed" ? "Packed" : "Verified";
            ++w.done;
        }
        else if (r.status == "failed" || r.status == "failed_verification")
        {
            v.state = 3;
            v.tone = ui::Tone::Err;
            v.status = "Failed";
            ++w.failed;
            auto reason = r.reason;
            const auto colon = reason.find(": ");
            if (colon != std::string::npos && reason.find(' ') > colon)
                reason = reason.substr(colon + 2);
            if (reason.empty())
                reason = "The conversion stopped. The log says why.";
            v.reason = reason;
            const auto low = lower(reason);
            if (low.find("slot") != std::string::npos)
            {
                v.fix = "Use default slot";
                v.fixKind = 1;
            }
            else if (low.find("no such file") != std::string::npos || low.find("not found") != std::string::npos ||
                     low.find("cannot find") != std::string::npos || low.find("missing") != std::string::npos)
            {
                v.fix = "Locate source";
                v.fixKind = 2;
            }
            else if (low.find("repak") != std::string::npos || low.find("repackage") != std::string::npos ||
                     low.find("rsx") != std::string::npos)
            {
                v.fix = "Retry without packing";
                v.fixKind = 3;
            }
            else
            {
                v.fix = "Retry";
                v.fixKind = 4;
            }
        }
        else if (r.status == "converting")
        {
            v.state = 1;
            v.tone = ui::Tone::Accent;
            v.status = "Converting";
            if (r.percent >= 0)
                v.status += " " + std::to_string(r.percent) + "%";
        }
        else if (r.status == "cancelled")
        {
            v.state = 0;
            v.tone = ui::Tone::Dim;
            v.status = "Cancelled";
        }
        else if (w.runPhase)
        {
            v.state = 0;
            v.tone = ui::Tone::Dim;
            v.status = w.runPhase == 1 && s.running ? "Queued behind another task" : "Queued";
        }
        else
        {
            v.state = 3;
            v.tone = ui::Tone::Warn;
            v.status = "Stopped";
            v.reason = w.runError.empty() ? "The conversion stopped before this one was done. The log says why." : w.runError;
            v.fix = "Retry";
            v.fixKind = 4;
            ++w.failed;
        }
    }
    if (w.failed)
        std::snprintf(w.attention, sizeof(w.attention), w.failed == 1 ? "1 needs attention" : "%d need attention",
                      w.failed);
    else
        w.attention[0] = 0;
}
void shader_read_report(State &s, ShaderWorkspace &w);
void shader_poll_report(State &s, ShaderWorkspace &w)
{
    const bool finished = shader_track_run(s, w);
    shader_read_report(s, w);
    if (finished)
        shader_settle_run(w);
}
void shader_read_report(State &s, ShaderWorkspace &w)
{
    const int slot = shader_page_slot(s.page);
    const auto stamp = shader_report_stamp(s);
    if (stamp == w.reportSeen[slot])
        return;
    w.reportSeen[slot] = stamp;
    J d;
    if (!report(s, d))
        return;
    if (d.HasMember("jobs") && d["jobs"].IsArray())
    {
        for (auto &row : d["jobs"].GetArray())
        {
            if (!row.IsObject())
                continue;
            auto &r = w.results[str(row, "id")];
            r.status = str(row, "status");
            r.reason = str(row, "reason");
            r.package = str(row, "package");
            r.work = str(row, "work_directory");
            r.manifest = str(row, "manifest");
            r.verified = flag(row, "rsx_verified");
            r.percent = -1;
            if (row.HasMember("progress_percent") && row["progress_percent"].IsUint() &&
                row["progress_percent"].GetUint() <= 100)
                r.percent = row["progress_percent"].GetInt();
            r.stages.clear();
            if (row.HasMember("pixel_count") && row["pixel_count"].IsUint() && row.HasMember("vertex_count") &&
                row["vertex_count"].IsUint())
                r.stages = "ps " + std::to_string(row["pixel_count"].GetUint()) + "  vs " +
                           std::to_string(row["vertex_count"].GetUint());
            r.surface = row.HasMember("settings") ? shader_surface(row["settings"], r.work) : ShaderSurface{};
        }
        ++w.viewRev;
    }
    if (d.HasMember("fields") && d["fields"].IsArray())
    {
        w.uberReport = json(d);
        w.uberDoc.CopyFrom(d, w.uberDoc.GetAllocator());
        ++w.uberRev;
    }
    if (d.HasMember("routes") && d["routes"].IsArray())
        w.routes.CopyFrom(d["routes"], w.routes.GetAllocator());
    /* Reflected slots fill the material and opaque flows (the particle flow has its single albedo slot). */
    if (shader_materials_context(s) && w.materialTab != 1 && d.HasMember("slots") && d["slots"].IsArray())
    {
        auto old = w.textures;
        w.textures.clear();
        for (auto &row : d["slots"].GetArray())
        {
            if (!row.HasMember("slot") || !row["slot"].IsInt())
                continue;
            ShaderWorkspace::Texture t;
            t.slot = row["slot"].GetInt();
            for (auto &prev : old)
                if (prev.slot == t.slot)
                    t = prev;
            t.status = str(row, "status");
            w.textures.push_back(t);
        }
        w.slot = 0;
    }
}

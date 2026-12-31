
void SaveJobDeleter::operator()(SaveJob *job) const
{
    if (!job)
        return;
    if (job->worker.joinable())
        job->worker.join(); // editor teardown or app exit: finish writing the file rather than abandon it
    delete job;
}
void save_before_write(State &s)
{
    auto *job = s.save_job.get();
    if (!job)
        return;
    std::unique_lock lock(job->mutex);
    job->serialized_cv.wait(lock, [job] { return job->serialized; });
}
static void save_worker(SaveJob &job, const Document &document)
{
    std::string text;
    bool ok = false;
    rsr::job_log::Job log("rebuild", "save " + filename(job.path));
    try
    {
        ok = job.native ? serialize_project(document, text, job.error) : serialize(document, text, job.error);
    }
    catch (const std::exception &e)
    {
        job.error = std::string("Cannot save map: ") + e.what();
    }
    {
        std::lock_guard lock(job.mutex);
        job.serialized = true;
    }
    job.serialized_cv.notify_all();
    if (ok)
    {
        auto temp = job.path;
        temp += L".resource-save-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                std::to_wstring(GetTickCount64()) + L".tmp";
        {
            std::ofstream f(temp, std::ios::binary | std::ios::trunc);
            if (!f || !f.write(text.data(), std::streamsize(text.size())) || !f.flush())
            {
                f.close();
                std::error_code ignored;
                std::filesystem::remove(temp, ignored); // a partial temp file is never a usable save
                job.error = "Cannot write map: " + filename(job.path);
                ok = false;
            }
        }
        if (ok && !MoveFileExW(temp.c_str(), job.path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        {
            job.error =
                "Cannot replace map (Windows error " + std::to_string(GetLastError()) + "). Temporary file retained.";
            ok = false;
        }
    }
    if (!ok)
        log.fail(job.error);
    job.ok = ok;
    job.done.store(true, std::memory_order_release);
    job.done.notify_all();
}
// Starts a background save. False when nothing was started (dialog cancelled, a save already running).
bool save(State &s, bool choose)
{
    if (s.save_job)
    {
        s.status = "A save is already in progress.";
        return false;
    }
    auto path = choose || s.path.empty() ? choose_path(true, s.path) : s.path;
    if (path.empty())
        return false;
    std::unique_ptr<SaveJob, SaveJobDeleter> job(new SaveJob);
    auto &j = *job;
    j.path = path;
    j.native = _wcsicmp(path.extension().c_str(), L".map") != 0;
    j.revision = s.editor.revision();
    j.saved_before = s.editor.saved_revision();
    const Document &document = s.editor.document();
    s.editor.set_before_write([&s] { build_before_write(s); });
    try
    {
        j.worker = std::thread([&j, &document] { save_worker(j, document); });
    }
    catch (const std::exception &e)
    {
        s.status = std::string("Cannot start save: ") + e.what();
        return false;
    }
    s.save_job = std::move(job);
    s.status = "Saving " + filename(path) + "...";
    return true;
}
// Per frame: applies a finished save. A document loaded, reset or recovered while the file was written keeps its
// own path and saved state (its saved revision no longer matches the one captured at save start).
void poll_save(State &s)
{
    if (!s.save_job || !s.save_job->done.load(std::memory_order_acquire))
        return;
    std::unique_ptr<SaveJob, SaveJobDeleter> job = std::move(s.save_job);
    job->worker.join();
    const int after = std::exchange(s.after_save_action, 0);
    if (!job->ok)
    {
        s.status = job->error;
        return;
    }
    map::remember_map_recent_project(job->path);
    s.status = "Saved " + filename(job->path);
    if (s.editor.saved_revision() != job->saved_before)
        return;
    s.path = job->path;
    s.unsaved_import = false;
    s.editor.mark_saved(job->revision);
    RSR_TUT_EVENT("rebuild.editor.saved");
    try
    {
        map::map_assets_save_document(job->path);
    }
    catch (const std::exception &e)
    {
        s.status += std::string("; asset settings: ") + e.what();
    }
    if (after)
        perform(s, after);
}
// Waits for a save that runs and applies its result, for a caller that cannot wait for the next frame.
void finish_save(State &s)
{
    if (!s.save_job)
        return;
    s.save_job->done.wait(false, std::memory_order_acquire);
    poll_save(s);
}

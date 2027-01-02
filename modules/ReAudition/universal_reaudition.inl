// Included in universal.cpp's private namespace. Only the service thread touches pipes.
namespace ReAudition
{
struct Handle
{
    HANDLE value = nullptr;
    Handle() = default;
    Handle(const Handle &) = delete;
    ~Handle() { reset(); }
    void reset()
    {
        if (value && value != INVALID_HANDLE_VALUE)
            CloseHandle(value);
        value = nullptr;
    }
};

struct Bridge
{
    Handle job, process, input, output;
    static void check(BOOL ok)
    {
        if (!ok)
            throw Error("The audio helper stopped working (Windows error " + std::to_string(GetLastError()) +
                        "). Open the file again. If it stops again, check Python in Settings.");
    }

    void launch(const std::wstring &fallback)
    {
        auto folder = root() / "modules/ReAudition/audio_authoring";
        auto script = folder / "reaudition_native.py";
        if (!fs::is_regular_file(script))
            throw Error("A part of ReAudition is missing. Install RUT again. Missing file: " + path_text(script, false));
        auto runtime = folder / "runtime/python.exe";
        if (!fs::is_regular_file(runtime))
            runtime = folder / "runtime/pythonw.exe";
        auto python = fs::is_regular_file(runtime) ? runtime.wstring() : fallback;
        bool search = !fs::path(python).is_absolute();
        auto command = quote(python) + L" -B -u " + quote(script.wstring());
        job.value = CreateJobObjectW(nullptr, nullptr);
        check(job.value != nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        check(SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof limits));

        SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
        Handle reader, writer, errors;
        check(CreatePipe(&reader.value, &input.value, &sa, 0));
        check(CreatePipe(&output.value, &writer.value, &sa, 0));
        check(SetHandleInformation(input.value, HANDLE_FLAG_INHERIT, 0));
        check(SetHandleInformation(output.value, HANDLE_FLAG_INHERIT, 0));
        errors.value =
            CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
        check(errors.value != INVALID_HANDLE_VALUE);
        STARTUPINFOW si{sizeof si};
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = reader.value;
        si.hStdOutput = writer.value;
        si.hStdError = errors.value;
        PROCESS_INFORMATION pi{};
        if (python.empty() ||
            !spawn_process(search ? nullptr : python.c_str(), command.data(),
                           CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS, folder.c_str(), si, pi, job.value))
        {
            auto code = GetLastError();
            if (python.empty() || code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND)
                throw Error("Audio editing needs Python 3.12 or newer. Set it in Settings. "
                            "Not found: " +
                            path_text(fs::path(python), false));
            check(FALSE);
        }
        process.value = pi.hProcess;
        CloseHandle(pi.hThread);
    }

    std::string exchange(const std::string &line)
    {
        for (size_t pos = 0; pos < line.size();)
        {
            DWORD written = 0;
            check(WriteFile(input.value, line.data() + pos, DWORD(line.size() - pos), &written, nullptr));
            pos += written;
        }
        std::string reply;
        char buf[16384];
        do
        {
            DWORD count = 0;
            check(ReadFile(output.value, buf, sizeof buf, &count, nullptr));
            if (!count)
                throw Error("The audio helper closed unexpectedly. Open the file again.");
            reply.append(buf, count);
        } while (reply.back() != '\n');
        return reply;
    }
};

struct Request
{
    std::string action, line, bus;
    std::function<void()> prepare;
};
struct Result
{
    J data;
    std::string action, failure;
    std::vector<std::string> events;
    std::vector<std::pair<std::string, float>> buses;
    bool opened = false, levels = false;
    float peak = 0;
};

class Service
{
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<Request> pending;
    std::optional<Request> meter;
    // Deque end insertions preserve references. Never combine across transport/project changes.
    std::map<std::string, Request *> gains;
    std::deque<std::unique_ptr<Result>> ready, retired;
    std::thread worker;
    std::wstring interpreter = L"python.exe";
    bool quitting = false, parked = false;
    HANDLE activeJob = nullptr;

    void run()
    {
        std::unique_ptr<Bridge> bridge;
        for (;;)
        {
            Request req;
            std::deque<std::unique_ptr<Result>> garbage;
            {
                std::unique_lock lock(mutex);
                wake.wait(lock, [&] {
                    return quitting || !retired.empty() || !pending.empty() || (!parked && meter.has_value());
                });
                garbage.swap(retired);
                if (quitting)
                    break;
                if (!pending.empty())
                {
                    auto &front = pending.front();
                    if (front.action == "gain")
                    {
                        auto it = gains.find(front.bus);
                        if (it != gains.end() && it->second == &front)
                            gains.erase(it);
                    }
                    req = std::move(front);
                    pending.pop_front();
                }
                else if (!parked && meter)
                {
                    req = std::move(*meter);
                    meter.reset();
                }
                else
                    continue;
            }
            auto reply = std::make_unique<Result>();
            reply->action = req.action;
            // The meter and the faders ask many times a second and are not jobs.
            std::optional<rsr::job_log::Job> log;
            if (req.action != "poll" && req.action != "gain")
                log.emplace("audio", req.action);
            try
            {
                if (!bridge)
                {
                    bridge = std::make_unique<Bridge>();
                    bridge->launch(interpreter);
                    std::lock_guard lock(mutex);
                    activeJob = bridge->job.value;
                    if (quitting)
                        break;
                }
                if (req.prepare)
                {
                    try
                    {
                        req.prepare();
                    }
                    catch (const std::exception &e)
                    {
                        auto &d = reply->data;
                        d.SetObject();
                        rapidjson::Value error;
                        error.SetString(e.what(), d.GetAllocator());
                        d.AddMember("error", error, d.GetAllocator());
                        if (log)
                            log->fail(e.what());
                        std::lock_guard lock(mutex);
                        ready.push_back(std::move(reply));
                        continue;
                    }
                }
                const rsr::job_log::Program service(GetProcessId(bridge->process.value), "audio helper");
                auto wire = bridge->exchange(req.line);
                auto &d = reply->data;
                d.Parse(wire.c_str());
                if (!d.IsObject())
                    throw Error("The audio helper gave an answer that cannot be read. Open the file again.");
                if (log && d.HasMember("error") && d["error"].IsString())
                    log->fail(d["error"].GetString());
                if (d.HasMember("events"))
                {
                    if (!d["events"].IsArray() || d["events"].Empty())
                        throw Error("This file has no events that can be read.");
                    for (auto &v : d["events"].GetArray())
                    {
                        if (!v.IsString())
                            throw Error("This file has an event without a name.");
                        reply->events.emplace_back(v.GetString());
                    }
                    reply->opened = true;
                }
                if (d.HasMember("buses"))
                {
                    if (!d["buses"].IsArray())
                        throw Error("The buses of this file cannot be read.");
                    for (auto &v : d["buses"].GetArray())
                    {
                        if (!v.IsString())
                            throw Error("This file has a bus without a name.");
                        float gain = 0;
                        if (d.HasMember("gains") && d["gains"].IsObject())
                        {
                            auto &restored = d["gains"];
                            if (restored.HasMember(v) && restored[v].IsNumber())
                                gain = restored[v].GetFloat();
                        }
                        reply->buses.emplace_back(v.GetString(), gain);
                    }
                    reply->levels = true;
                }
                if (d.HasMember("master") && d["master"].IsArray())
                    for (auto &v : d["master"].GetArray())
                        if (v.IsNumber())
                            reply->peak = std::max(reply->peak, v.GetFloat());
            }
            catch (const std::exception &e)
            {
                reply->failure = e.what();
                if (log)
                    log->fail(e.what());
                // Release a failed session's backlog outside the render-facing lock.
                std::deque<Request> abandoned;
                std::map<std::string, Request *> stale;
                {
                    std::lock_guard lock(mutex);
                    activeJob = nullptr;
                    stale.swap(gains);
                    abandoned.swap(pending);
                    meter.reset();
                }
                bridge.reset();
            }
            std::lock_guard lock(mutex);
            ready.push_back(std::move(reply));
        }
        if (bridge)
        {
            bridge->input.reset();
            WaitForSingleObject(bridge->process.value, 1800);
        }
        std::lock_guard lock(mutex);
        activeJob = nullptr;
    }

  public:
    void configure(const std::wstring &python)
    {
        if (!worker.joinable() && !python.empty())
            interpreter = python;
    }
    ~Service() { shutdown(); }
    void shutdown()
    {
        if (!worker.joinable())
            return;
        {
            std::lock_guard lock(mutex);
            quitting = true;
        }
        wake.notify_one();
        if (WaitForSingleObject(worker.native_handle(), 2200) == WAIT_TIMEOUT)
        {
            std::lock_guard lock(mutex);
            if (activeJob)
                TerminateJobObject(activeJob, 1);
        }
        worker.join();
    }
    void park(bool value)
    {
        {
            std::lock_guard lock(mutex);
            parked = value;
        }
        wake.notify_one();
    }
    void send(const char *action, std::initializer_list<std::pair<const char *, std::string>> fields = {},
              const std::string &bus = {}, float db = 0, std::function<void()> prepare = {},
              const std::vector<std::pair<const char *, double>> &numbers = {},
              const std::vector<std::pair<const char *, bool>> &flags = {})
    {
        rapidjson::StringBuffer buf;
        rapidjson::Writer<rapidjson::StringBuffer> w(buf);
        w.StartObject();
        w.Key("action");
        w.String(action);
        for (auto &[key, val] : fields)
        {
            w.Key(key);
            w.String(val.c_str());
        }
        for (auto &[key, val] : numbers)
        {
            w.Key(key);
            w.Double(val);
        }
        for (auto &[key, val] : flags)
        {
            w.Key(key);
            w.Bool(val);
        }
        if (std::strcmp(action, "gain") == 0)
        {
            w.Key("bus");
            w.String(bus.c_str());
            w.Key("db");
            w.Double(db);
        }
        w.EndObject();
        Request req{action, std::string(buf.GetString()) + "\n", bus, std::move(prepare)};
        if (!worker.joinable())
            worker = std::thread([this] { run(); });
        {
            std::lock_guard lock(mutex);
            if (req.action == "poll")
            {
                meter = std::move(req);
            }
            else if (req.action == "gain")
            {
                auto &slot = gains[bus];
                if (slot)
                {
                    *slot = std::move(req);
                    return;
                }
                slot = &pending.emplace_back(std::move(req));
            }
            else
            {
                gains.clear();
                pending.push_back(std::move(req));
            }
        }
        wake.notify_one();
    }
    std::unique_ptr<Result> take()
    {
        std::unique_lock lock(mutex, std::try_to_lock);
        if (!lock || ready.empty())
            return {};
        auto result = std::move(ready.front());
        ready.pop_front();
        return result;
    }
    void retire(std::unique_ptr<Result> old)
    {
        {
            std::lock_guard lock(mutex);
            retired.push_back(std::move(old));
        }
        wake.notify_one();
    }
};

Service &service()
{
    static Service s;
    return s;
}

struct Page
{
#include "reaudition_discovery.inl"
    rsr::map::Task<std::vector<FoundBank>> scanning;
    std::vector<FoundBank> foundBanks;
    bool scanStarted = false;
    fs::path scanGame; // the chosen game
    unsigned scanRevision = 0; // of the folders chosen for the source games

    void pollDiscovery()
    {
        const auto game = rsr::map::watched_game_folder();
        if (!scanStarted || ((scanRevision != source_games::revision() || scanGame != game) && !scanning.valid()))
        {
            scanGame = game;
            scanStarted = true;
            scanRevision = source_games::revision();
            scanning = rsr::map::map_async([folders = state().milesFolders] {
                return rsr::job_log::run("audio", "find audio banks", nullptr, [&] { return discoverBanks(folders); });
            });
        }
        if (scanning.valid() && scanning.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        {
            try
            {
                foundBanks = scanning.get();
            }
            catch (const std::exception &e)
            {
                notice = e.what();
            }
        }
    }

    void rememberFolder(const std::string &file)
    {
        auto dir = fs::u8path(file).parent_path();
        auto &folders = state().milesFolders;
        if (dir.empty())
            return;
        for (auto &saved : folders)
            if (!_wcsicmp(saved.c_str(), dir.c_str()))
                return;
        folders.push_back(dir);
        shell_save(state());
    }
    std::string path, project, ship, language = "english", eventName, bankName, destination;
    std::string source, status, notice, busy, wavBus;
    std::vector<std::string> events;
    std::vector<std::pair<std::string, float>> buses;
    int selected = 0;
    bool stock = false, polling = false, monitoring = false;
    double nextPoll = 0;
    float peak = 0;

    void consume()
    {
        auto &api = service();
        // Bound UI work even after a long playback or page switch.
        for (int i = 0; i < 4; ++i)
        {
            auto result = api.take();
            if (!result)
                break;
            auto &d = result->data;
            if (result->action == "poll")
                polling = false;
            if (result->action == busy)
                busy.clear();
            if (!result->failure.empty())
            {
                notice = result->failure;
                events.swap(result->events);
                buses.swap(result->buses);
                resetStudio();
                clips.clear();
                audio = {};
                source.clear();
                busIndex = selected = actionIndex = 0;
                running = paused = false;
                busy.clear();
                polling = monitoring = false;
                status = "Disconnected";
                peak = 0;
            }
            else
            {
                if (d.HasMember("error"))
                    notice = str(d, "error");
                if (d.HasMember("notice"))
                    notice = str(d, "notice");
                if (d.HasMember("state"))
                    status = str(d, "state");
                if (d.HasMember("levels") && d["levels"].IsObject())
                {
                    serviceLevels.clear();
                    for (auto bus = d["levels"].MemberBegin(); bus != d["levels"].MemberEnd(); ++bus)
                        if (bus->value.IsNumber())
                            serviceLevels[bus->name.GetString()] = bus->value.GetFloat();
                }
                if (result->action == "flow")
                    receiveFlow(d);
                if (result->opened)
                {
                    events.swap(result->events);
                    stock = flag(d, "stock");
                    selected = 0;
                    source = str(d, "source");
                    monitoring = false;
                    destination.clear();
                    buses.clear();
                    loadSession(d);
                }
                if (result->levels)
                {
                    buses.swap(result->buses);
                    busIndex = 0;
                }
                if (result->opened)
                {
                    if (stock)
                        rememberFolder(source);
                    projectFile = path;
                    readStudio();
                    if (native.decode && !clips.empty())
                        selectBankAudio(false);
                }
                if (result->action == "play" && !d.HasMember("error"))
                    monitoring = true;
                if (status == "Exited" || status == "stopped")
                {
                    monitoring = false;
                    serviceLevels.clear();
                }
                if (d.HasMember("error") && result->action == "play")
                    running = false;
                if (status == "Exited" || status == "stopped")
                    running = false;
                peak = result->peak;
            }
            api.retire(std::move(result));
        }
        if (monitoring && !polling && busy.empty() && ImGui::GetTime() >= nextPoll)
        {
            nextPoll = ImGui::GetTime() + 1.0 / 30;
            polling = true;
            api.send("poll");
        }
    }

    void open()
    {
        retireBank();
        const bool bankFile = bankReader && path.size() >= 5 && matches(path.substr(path.size() - 5), ".mbnk");
        if (bankFile && !fs::exists(root() / "modules/ReAudition/audio_authoring/reaudition_stock_catalog.py"))
        {
            stop();
            busy = "open bank";
            readBank(path, false);
            return;
        }
        if (path.size() >= 4 && matches(path.substr(path.size() - 4), ".wav") &&
            (wavBus.empty() || !fs::exists(root() / "modules/ReAudition/audio_authoring/reaudition_native.py")))
        {
            readWave();
            return;
        }
        stop();
        busy = "open";
        notice.clear();
        // The service owns Miles events and buses; the native reader adds the bank's raw sounds.
        if (bankFile)
            readBank(path, true);
        service().send("open", {{"path", path},
                                {"ship", ship},
                                {"project", project},
                                {"language", language},
                                {"event", eventName},
                                {"bank", bankName},
                                {"wavBus", wavBus}});
    }

    // Shell status row (approved mockup footer): live key labels from the registry plus session counts.
    void statusRow()
    {
        const auto &m = ui::met();
        auto hint = [&](const char *id, const char *verb, bool first = false) {
            const auto key = rsr::keys::label(id);
            if (key.empty())
                return;
            if (!first)
                ImGui::SameLine(0, m.space_l);
            ui::status_hint(key.c_str(), verb);
        };
        hint("audio.play_pause", running && !paused ? "Stop" : "Play", true);
        ImGui::SameLine(0, m.space_l);
        ui::status_hint("F", "Fit");
        if (tab == 2 && !mix)
        {
            ImGui::SameLine(0, m.space_l);
            ui::status_hint("Del", "Remove");
        }
        hint("audio.commands", "Commands");
        const auto counts = std::to_string(events.size()) + " events  " + std::to_string(clips.size()) + " sounds  " +
                            std::to_string(buses.empty() ? 0 : buses.size() - 1) + " buses";
        const float x = ImGui::GetWindowWidth() - ImGui::CalcTextSize(counts.c_str()).x - m.space_l;
        if (x > ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + m.space_l)
        {
            ImGui::SameLine(x);
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", counts.c_str());
        }
    }

    void draw(std::vector<std::string> &dropped)
    {
        pollDiscovery();
        consume();
        tutorialSound();
        captureStep();
        if (!dropped.empty() && busy.empty())
        {
            if (dropped.size() == 1)
            {
                if (confirmReplace(GetActiveWindow()))
                {
                    path = std::move(dropped.front());
                    open();
                }
            }
            else
                notice = "Open one Miles project, bank or WAV at a time.";
            dropped.clear();
        }
        workspace();
    }
#include "reaudition_workspace.inl"
#include "reaudition_capture.inl"
#include "reaudition_tutorial.inl"
};
Page &page()
{
    static Page p;
    return p;
}
} // namespace ReAudition

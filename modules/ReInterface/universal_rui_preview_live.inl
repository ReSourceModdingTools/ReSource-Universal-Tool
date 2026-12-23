/* Live RUI playback shared by ReInterface and ReConnect (research/rui_preview/PLAN.md 4.3). The resident
   evaluator simulates one live instance per slot; each frame it returns replaces the static bindings. */
struct RuiLiveReply
{
    J report;
    std::vector<std::pair<double, J>> frames;
    bool hasReport = false, done = false;
    std::string error;
};
/* A Python script that stays running: it reads its stdin, a reader thread hands over each line it prints. */
struct RuiResident
{
    std::mutex m;
    std::condition_variable ready;
    HANDLE input = nullptr, output = nullptr, job = nullptr;
    std::thread reader;
    bool alive = false;
    virtual ~RuiResident() = default; /* each kind calls stop() first, while receive() still exists */
    virtual void receive(std::string_view line) = 0;
    void stop()
    {
        if (input)
        {
            CloseHandle(input);
            input = nullptr;
        }
        if (job)
        {
            CloseHandle(job);
            job = nullptr;
        } /* ends the evaluator, so the reader sees the end */
        if (reader.joinable())
            reader.join();
        if (output)
        {
            CloseHandle(output);
            output = nullptr;
        }
    }
    void launch(const std::string &python, const wchar_t *script, const std::vector<std::wstring> &arguments)
    {
        stop();
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        HANDLE inRead = nullptr, outWrite = nullptr;
        if (!CreatePipe(&inRead, &input, &sa, 0) || !CreatePipe(&output, &outWrite, &sa, 0))
        {
            if (inRead)
                CloseHandle(inRead);
            stop(); /* closes whichever pipe ends were made */
            throw Error("Cannot create the RUI evaluator pipes");
        }
        SetHandleInformation(input, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(output, HANDLE_FLAG_INHERIT, 0);
        STARTUPINFOW si{sizeof(si)};
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = inRead;
        si.hStdOutput = outWrite;
        si.hStdError = outWrite;
        const auto home = root();
        std::wstring command;
        std::vector<std::wstring> words{wide(python), L"-B", L"-u", (home / L"modules/ReInterface/rui" / script).wstring(),
                                        executable().wstring()};
        words.insert(words.end(), arguments.begin(), arguments.end());
        for (const auto &a : words)
        {
            if (!command.empty())
                command += L' ';
            command += quote(a);
        }
        job = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        PROCESS_INFORMATION pi{};
        const bool made =
            job && SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits) &&
            rsr::spawn_process(nullptr, command.data(), CREATE_NO_WINDOW, home.c_str(), si, pi, job);
        CloseHandle(inRead);
        CloseHandle(outWrite);
        if (!made)
        {
            stop();
            throw Error("Cannot start the RUI evaluator. " + rsr::python_missing_text());
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        {
            std::scoped_lock lock(m);
            alive = true;
        }
        reader = std::thread([this, pipe = output] {
            std::string buffer;
            char b[65536];
            DWORD n = 0;
            while (ReadFile(pipe, b, sizeof b, &n, nullptr) && n)
            {
                const size_t from = buffer.size();
                buffer.append(b, n);
                size_t begin = 0;
                for (size_t end = buffer.find('\n', from); end != std::string::npos; end = buffer.find('\n', begin))
                {
                    receive(std::string_view(buffer).substr(begin, end - begin));
                    begin = end + 1;
                }
                buffer.erase(0, begin);
            }
            {
                std::scoped_lock lock(m);
                alive = false;
            }
            ready.notify_all();
        });
    }
};
/* The resident evaluator (modules/ReInterface/rui/rui_preview_serve.py): requests go down its stdin. */
struct RuiLiveEval : RuiResident
{
    std::mutex sending;
    std::map<int, std::deque<RuiLiveReply>> replies; /* one queue per live request */
    std::string python, noise;
    int last = 0;
    ~RuiLiveEval() override { stop(); }
    void start(const std::string &py)
    {
        stop();
        python = py;
        noise.clear();
        launch(py, L"rui_preview_serve.py", {});
    }
    void receive(std::string_view line) override
    {
        if (line.empty() || line == "\r")
            return;
        J d;
        if (d.Parse(line.data(), line.size()).HasParseError() || !d.IsObject() || !d.HasMember("id") ||
            !d["id"].IsInt())
        {
            std::scoped_lock lock(m);
            noise = line;
            return;
        }
        RuiLiveReply r;
        r.done = d.HasMember("done") && d["done"].IsBool() && d["done"].GetBool();
        if (d.HasMember("error") && d["error"].IsString())
            r.error = d["error"].GetString();
        if (d.HasMember("report") && d["report"].IsObject())
        {
            r.report.CopyFrom(d["report"], r.report.GetAllocator());
            r.hasReport = true;
        }
        if (d.HasMember("timeline") && d["timeline"].IsArray())
            for (auto &f : d["timeline"].GetArray())
            {
                J copy;
                copy.CopyFrom(f, copy.GetAllocator());
                const double t = copy.IsObject() && copy.HasMember("time") && copy["time"].IsNumber() ? copy["time"].GetDouble() : 0.0;
                r.frames.emplace_back(t, std::move(copy));
            }
        const int id = d["id"].GetInt();
        {
            std::scoped_lock lock(m);
            if (const auto q = replies.find(id); q != replies.end())
                q->second.push_back(std::move(r));
        }
        ready.notify_all();
    }
    /* Sends new values for a slot; the evaluator drops whatever it was still doing for that slot. */
    /* step: seconds per simulated frame (0 = the spacing of times). measures: JSON object text of renderer
       measurements fed back to the callback (PLAN.md 4.2), or empty. */
    int request(const std::string &py, const std::string &slot, const std::string &path, const std::string &args,
                const std::vector<double> &times, int replaces, double step = 0.0, const std::string &measures = {})
    {
        std::scoped_lock one(sending);
        bool running = false;
        {
            std::scoped_lock lock(m);
            running = alive;
        }
        if (!running || py != python)
            start(py);
        int id = 0;
        {
            std::scoped_lock lock(m);
            replies.erase(replaces);
            id = ++last;
            replies[id];
        }
        J d;
        d.SetObject();
        auto &a = d.GetAllocator();
        d.AddMember("id", id, a);
        d.AddMember("slot", V(slot.c_str(), a), a);
        d.AddMember("path", V(path.c_str(), a), a);
        d.AddMember("arguments", V(args.c_str(), a), a);
        V list(rapidjson::kArrayType);
        for (double t : times)
            list.PushBack(t, a);
        d.AddMember("times", std::move(list), a);
        if (step > 0.0)
            d.AddMember("step", step, a);
        if (J fed; !measures.empty() && !fed.Parse(measures.c_str()).HasParseError() && fed.IsObject())
            d.AddMember("measures", V(fed, a), a);
        rapidjson::StringBuffer b;
        rapidjson::Writer<rapidjson::StringBuffer> w(b);
        d.Accept(w);
        std::string line = b.GetString();
        line += '\n';
        for (size_t at = 0; at < line.size();)
        {
            DWORD n = 0;
            if (!WriteFile(input, line.data() + at, DWORD(line.size() - at), &n, nullptr) || !n)
                throw Error("The RUI evaluator stopped");
            at += n;
        }
        return id;
    }
    /* The caller has everything it wanted from this request. */
    void forget(int id)
    {
        std::scoped_lock lock(m);
        replies.erase(id);
    }
    /* The next reply for a request, if one is in; wait blocks until there is one. */
    bool take(int id, RuiLiveReply &out, bool wait)
    {
        std::unique_lock lock(m);
        const auto there = [&] {
            const auto q = replies.find(id);
            return q == replies.end() || !q->second.empty() || !alive;
        };
        if (wait)
            ready.wait(lock, there);
        const auto q = replies.find(id);
        if (q == replies.end())
            return false;
        if (!q->second.empty())
        {
            out = std::move(q->second.front());
            q->second.pop_front();
            return true;
        }
        if (alive)
            return false;
        out = RuiLiveReply{};
        out.done = true;
        out.error = "The RUI evaluator stopped" + (noise.empty() ? std::string() : ": " + noise);
        replies.erase(q);
        return true;
    }
};
/* What the running game shows for each RUI (modules/ReInterface/rui/rui_preview_follow.py). */
struct RuiLiveFeed : RuiResident
{
    struct State
    {
        std::shared_ptr<const J> game; /* the captured state, empty while the RUI is not on screen */
        std::string text;              /* the same state as the preview takes it */
        std::string phase, message;
        int instances = 0;
        unsigned updates = 0;
    };
    std::map<std::string, State> states;
    std::string noise;
    std::vector<std::wstring> following;
    ~RuiLiveFeed() override { stop(); }
    /* Follows these RUIs in the game with this process id; nothing happens when it already does. */
    void follow(const std::string &python, const fs::path &game, unsigned long pid, int instance,
                const std::vector<std::string> &paths)
    {
        std::vector<std::wstring> wanted{game.wstring(), std::to_wstring(pid), std::to_wstring(instance)};
        for (const auto &path : paths)
            wanted.push_back(path_utf8(path).wstring());
        if (wanted == following)
            return;
        end();
        launch(python, L"rui_preview_follow.py", wanted);
        following = std::move(wanted);
    }
    void end()
    {
        stop();
        following.clear();
        states.clear();
        noise.clear();
    }
    State state(const std::string &path)
    {
        std::scoped_lock lock(m);
        const auto found = states.find(path);
        State out = found == states.end() ? State{} : found->second;
        if (!alive && !following.empty())
        {
            out.game.reset();
            out.phase = "stopped";
            out.message = "The game reader stopped" + (noise.empty() ? std::string() : ": " + noise);
        }
        return out;
    }
    void receive(std::string_view line) override
    {
        J d;
        const bool parsed = !line.empty() && !d.Parse(line.data(), line.size()).HasParseError() && d.IsObject();
        std::scoped_lock lock(m);
        if (!parsed || !d.HasMember("path"))
        {
            if (line.find_first_not_of("\r\n ") != std::string_view::npos)
                noise = line;
            return;
        }
        auto &to = states[str(d, "path")];
        to.phase = str(d, "phase");
        to.message = str(d, "message");
        to.game.reset();
        to.text.clear();
        if (d.HasMember("state") && d["state"].IsObject())
        {
            auto game = std::make_shared<J>();
            game->CopyFrom(d["state"], game->GetAllocator());
            to.text = json(*game);
            to.game = std::move(game);
            to.instances = d["instances"].GetInt();
            ++to.updates;
        }
    }
};
RuiLiveEval &rui_live_eval()
{
    static RuiLiveEval e;
    return e;
}

/* Notes whether the game draws the RUI inside the 3D scene. */
void rui_live_note_scene(J &project, const V &report)
{
    const auto scene = report.FindMember("in_scene");
    const auto held = project.FindMember("preview_bindings");
    if (scene == report.MemberEnd() || held == project.MemberEnd() || !held->value.IsObject())
        return;
    held->value.RemoveMember("in_scene");
    held->value.AddMember("in_scene", V(scene->value, project.GetAllocator()), project.GetAllocator());
}

/* Puts one evaluated frame into the project's bindings: the frame's values replace the static ones. */
void rui_live_merge_frame(J &project, const V &frame)
{
    if (!project.IsObject() || !frame.IsObject())
        return;
    auto &a = project.GetAllocator();
    if (!project.HasMember("preview_bindings") || !project["preview_bindings"].IsObject())
    {
        project.RemoveMember("preview_bindings");
        project.AddMember("preview_bindings", V(rapidjson::kObjectType), a);
    }
    auto &bindings = project["preview_bindings"];
    for (const char *kind : {"scalars", "words", "images", "geometry", "dimensions", "text"})
    {
        const auto values = frame.FindMember(kind);
        if (values == frame.MemberEnd() || !values->value.IsObject())
            continue;
        if (!bindings.HasMember(kind) || !bindings[kind].IsObject())
        {
            bindings.RemoveMember(kind);
            bindings.AddMember(V(kind, a), V(rapidjson::kObjectType), a);
        }
        auto &into = bindings[kind];
        for (auto m = values->value.MemberBegin(); m != values->value.MemberEnd(); ++m)
        {
            into.RemoveMember(m->name);
            into.AddMember(V(m->name, a), V(m->value, a), a);
        }
    }
    /* Whole-frame facts: taken as they are, never merged with an earlier frame's. */
    for (const char *kind : {"transform_calls", "transform_runs", "hidden", "approximate", "error", "in_scene"})
    {
        bindings.RemoveMember(kind);
        if (const auto value = frame.FindMember(kind); value != frame.MemberEnd())
            bindings.AddMember(V(kind, a), V(value->value, a), a);
    }
}

// RePort Packages lane: the running port as its own events describe it, and the log without those event lines.
/* `porting port --events` writes 1 JSON line per event to the job log:
   kind progress (value 0 to 100), stage (stage, count), asset (id, path, state), asset-converted (path, outputs),
   each with time in seconds since 1970. */
struct PortStep
{
    std::string name;
    std::uint64_t count = 0;
    double begun = 0, ended = 0;
};
struct PortRun
{
    bool started = false; // a port ran since the queue last changed
    float progress = 0;   // 0 to 1
    std::size_t place = 0; // its place in the history of all jobs, or later
    double begun = 0, ended = 0, last = 0; // seconds since 1970; last: newest event taken
    std::vector<PortStep> steps;
    std::map<std::string, std::string> states;              // row id or path to its last state
    std::map<std::string, std::vector<std::string>> outputs; // source path to the converted models
    std::string state_of(const std::string &id, const std::string &path) const
    {
        auto it = states.find(id);
        if (it == states.end())
            it = states.find(path);
        return it == states.end() ? std::string() : it->second;
    }
};
struct PortLog
{
    std::size_t read = 0; // bytes of the job log already taken
    std::string text;     // the log a person reads
    std::string tail;     // last line, still being written
    int lines = 0;
};
double port_clock()
{
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}
std::string port_step_label(const std::string &stage)
{
    static const std::map<std::string, std::string> labels{{"inspect", "Check the files"},
                                                           {"dependencies", "Find the files they use"},
                                                           {"convert", "Convert"},
                                                           {"pack", "Pack RPAK"},
                                                           {"check", "Read back and check"}};
    const auto it = labels.find(stage);
    return it == labels.end() ? stage : it->second;
}
std::string port_duration(double seconds)
{
    const auto whole = std::uint64_t(std::max(0., seconds));
    char text[48];
    if (whole >= 60)
        std::snprintf(text, sizeof text, "%llu min %02llu s", (unsigned long long)(whole / 60),
                      (unsigned long long)(whole % 60));
    else
        std::snprintf(text, sizeof text, "%.1f s", std::max(0., seconds));
    return text;
}
void port_run_event(PortRun &run, const J &event, bool again)
{
    const auto kind = str(event, "kind");
    const double time = event.HasMember("time") && event["time"].IsNumber() ? event["time"].GetDouble() : port_clock();
    // The log may still hold earlier runs, and is read again after its oldest part was dropped.
    if (!run.started || run.ended != 0 || time < run.begun || (again && time <= run.last))
        return;
    run.last = std::max(run.last, time);
    if (kind == "progress" && event.HasMember("value") && event["value"].IsNumber())
        run.progress = std::clamp(float(event["value"].GetDouble() / 100), run.progress, 1.f);
    else if (kind == "stage")
    {
        if (!run.steps.empty() && run.steps.back().ended == 0)
            run.steps.back().ended = time;
        PortStep step;
        step.name = str(event, "stage");
        step.count = event.HasMember("count") && event["count"].IsUint64() ? event["count"].GetUint64() : 0;
        step.begun = time;
        run.steps.push_back(std::move(step));
    }
    else if (kind == "asset")
        for (const char *key : {"id", "path"})
        {
            if (const auto name = str(event, key); !name.empty())
                run.states[name] = str(event, "state");
        }
    else if (kind == "asset-converted")
    {
        auto &files = run.outputs[str(event, "path")];
        files.clear();
        if (event.HasMember("outputs") && event["outputs"].IsArray())
            for (const auto &file : event["outputs"].GetArray())
                if (file.IsString())
                    files.push_back(file.GetString());
    }
}
/* Takes the new part of the job log; events go to the run, everything else to the readable log. Caller holds the
   state's mutex. */
void port_read_log(PortLog &log, PortRun &run, const std::string &source, bool idle)
{
    bool again = false;
    if (source.size() < log.read) // cleared, or its oldest part was dropped
    {
        again = true;
        log = {};
    }
    if (source.size() > log.read)
    {
        log.tail.append(source, log.read);
        log.read = source.size();
        std::size_t start = 0, end;
        for (; (end = log.tail.find('\n', start)) != std::string::npos; start = end + 1)
        {
            const std::string_view line(log.tail.data() + start, end - start);
            if (line.starts_with("{\"kind\":"))
            {
                J event;
                event.Parse(line.data(), line.size());
                if (!event.HasParseError() && event.IsObject())
                {
                    port_run_event(run, event, again);
                    continue;
                }
            }
            log.text.append(line).push_back('\n');
            ++log.lines;
        }
        log.tail.erase(0, start);
    }
    if (idle && !log.tail.empty())
    {
        log.text.append(log.tail).push_back('\n');
        ++log.lines;
        log.tail.clear();
    }
}
void port_run_begin(PortRun &run)
{
    run = {};
    run.started = true;
    run.begun = std::floor(port_clock() * 1000) / 1000; // event times are whole milliseconds
}
void port_run_end(PortRun &run)
{
    if (!run.started || run.ended != 0)
        return;
    run.ended = port_clock();
    if (!run.steps.empty() && run.steps.back().ended == 0)
        run.steps.back().ended = run.ended;
}

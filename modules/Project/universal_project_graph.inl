// Project graph editing (included by universal_project.cpp): node places, wire edits, undo and their file.
// A wire is a value in a job's recorded command. Which value it is, and which assets fit, comes from the tool
// catalog, the bindings stored with every asset and the assets the command already reads.
// Everything is kept beside the project so an edit never rewrites or reloads the project store.
const V *project_member(const V &v, const char *key)
{
    if (!v.IsObject())
        return nullptr;
    auto it = v.FindMember(key);
    return it == v.MemberEnd() ? nullptr : &it->value;
}
bool project_flag(const V *v, const char *key)
{
    const V *x = v ? project_member(*v, key) : nullptr;
    return x && x->IsBool() && x->GetBool();
}
std::string project_path_key(std::string_view text)
{
    auto wide = path_utf8(text).lexically_normal().make_preferred().wstring();
    if (!wide.empty())
        CharLowerBuffW(wide.data(), DWORD(wide.size()));
    return path_text(fs::path(wide), false);
}
fs::path project_edits_file(const State &s)
{
    return path_utf8(s.projectFile + ".graph.json");
}
std::vector<ProjectArg> project_recorded_args(const V &job)
{
    std::vector<ProjectArg> out;
    if (const V *argv = project_member(job, "argv"); argv && argv->IsArray())
        for (auto &x : argv->GetArray())
            if (x.IsString())
                out.push_back({x.GetString()});
    return out;
}
std::vector<ProjectArg> project_args(const State &s, const ProjectUi &v, unsigned j)
{
    auto &job = s.projectGraph["jobs"][j];
    auto it = v.wires.find(ueng_cstr(job, "id"));
    return it == v.wires.end() ? project_recorded_args(job) : it->second;
}
std::vector<std::string> project_ids(const V &row, const char *key)
{
    std::vector<std::string> out;
    if (const V *list = project_member(row, key); list && list->IsArray())
        for (auto &x : list->GetArray())
            if (x.IsString())
                out.push_back(x.GetString());
    return out;
}
std::vector<std::string> project_job_inputs(const State &s, const ProjectUi &v, unsigned j)
{
    auto &job = s.projectGraph["jobs"][j];
    auto it = v.wiredInputs.find(ueng_cstr(job, "id"));
    return it == v.wiredInputs.end() ? project_ids(job, "inputs") : it->second;
}
std::vector<std::string> project_job_outputs(const State &s, const ProjectUi &v, unsigned j)
{
    auto &job = s.projectGraph["jobs"][j];
    auto it = v.wiredOutputs.find(ueng_cstr(job, "id"));
    return it == v.wiredOutputs.end() ? project_ids(job, "outputs") : it->second;
}
// The job that writes an asset as it is wired now. Empty when nothing writes it.
std::string project_producer(const State &s, const ProjectUi &v, unsigned a)
{
    auto &asset = s.projectGraph["artifacts"][a];
    auto it = v.madeBy.find(ueng_cstr(asset, "id"));
    return it == v.madeBy.end() ? std::string(ueng_cstr(asset, "producer")) : it->second;
}
constexpr size_t kProjectNone = size_t(-1);
struct ProjectSlot
{
    size_t at = 0, optionAt = kProjectNone; /* value token; the option token in front of it */
    std::string option;
    const V *field = nullptr;
    int asset = -1;
    bool equals = false; /* --option=value in 1 token */
    bool out = false;    /* the tool writes this path */
};
struct ProjectContract
{
    const V *tool = nullptr, *action = nullptr;
    size_t first = 1; /* first token after the tool and its action */
    std::vector<ProjectSlot> slots;
};
bool project_many(const V *field)
{
    if (!project_flag(field, "multiple"))
        return false;
    const V *group = project_member(*field, "group_size");
    return !group || !group->IsInt() || group->GetInt() <= 1;
}
// Split a command into the values it passes, each tied to its catalog field when the tool has one.
ProjectContract project_contract(const State &s, const ProjectUi &v, unsigned j, const std::vector<ProjectArg> &args)
{
    ProjectContract c;
    if (args.empty())
        return c;
    int best = -1;
    for (const char *group : {"tools", "auxiliaryTools"})
        if (const V *tools = project_member(s.catalog, group); tools && tools->IsArray())
            for (auto &tool : tools->GetArray())
            {
                const V *actions = project_member(tool, "actions");
                if (args[0].text != ueng_cstr(tool, "id") || !actions || !actions->IsArray())
                    continue;
                for (auto &action : actions->GetArray())
                {
                    const auto command = project_ids(action, "command");
                    bool same = command.size() < args.size();
                    for (size_t i = 0; same && i < command.size(); ++i)
                        same = args[i + 1].text == command[i];
                    if (same && int(command.size()) > best)
                    {
                        best = int(command.size());
                        c.tool = &tool;
                        c.action = &action;
                        c.first = 1 + command.size();
                    }
                }
            }
    std::vector<const V *> positional;
    const V *fields = c.action ? project_member(*c.action, "fields") : nullptr;
    if (fields && fields->IsArray())
        for (auto &f : fields->GetArray())
            if (project_flag(&f, "positional"))
                positional.push_back(&f);
    auto &arts = s.projectGraph["artifacts"];
    std::unordered_map<std::string, int> reads, writes;
    for (auto &id : project_ids(s.projectGraph["jobs"][j], "inputs"))
        if (auto it = v.artifactAt.find(id); it != v.artifactAt.end())
            reads.emplace(project_path_key(ueng_cstr(arts[it->second], "path")), int(it->second));
    for (auto &id : project_ids(s.projectGraph["jobs"][j], "outputs"))
        if (auto it = v.artifactAt.find(id); it != v.artifactAt.end())
            writes.emplace(project_path_key(ueng_cstr(arts[it->second], "path")), int(it->second));
    auto resolve = [&](ProjectSlot &slot) {
        // The same output options the job recorder knows (OUTPUT_OPTIONS in universal_project_hooks.py).
        slot.out = slot.option == "--output" || slot.option == "--out" || slot.option == "-o";
        const auto &arg = args[slot.at];
        if (!arg.id.empty())
        {
            if (auto it = v.artifactAt.find(arg.id); it != v.artifactAt.end())
                slot.asset = int(it->second);
            return;
        }
        const auto text = slot.equals ? arg.text.substr(arg.text.find('=') + 1) : arg.text;
        auto &paths = slot.out ? writes : reads;
        if (auto it = paths.find(project_path_key(text)); it != paths.end())
            slot.asset = it->second;
    };
    size_t next = 0, optionAt = kProjectNone;
    const V *current = nullptr;
    std::string option;
    int take = 0; /* values the option still reads; -1 reads up to the next option */
    for (size_t i = c.first; i < args.size(); ++i)
    {
        const auto &text = args[i].text;
        const bool isOption = text.size() > 1 && text[0] == '-' && !std::isdigit((unsigned char)text[1]);
        if (isOption)
        {
            const auto eq = text.find('=');
            option = text.substr(0, eq);
            current = nullptr;
            if (fields && fields->IsArray())
                for (auto &f : fields->GetArray())
                    for (auto &name : project_ids(f, "options"))
                        if (name == option)
                            current = &f;
            take = 0;
            optionAt = i;
            if (eq != std::string::npos)
            {
                c.slots.push_back({i, i, option, current, -1, true});
                resolve(c.slots.back());
            }
            else if (!current)
                take = 1;
            else if (std::string_view(ueng_cstr(*current, "kind")) != "boolean")
            {
                const V *group = project_member(*current, "group_size");
                take = project_many(current) && !project_flag(current, "repeat") ? -1
                       : group && group->IsInt()                                ? std::max(1, group->GetInt())
                                                                                : 1;
            }
            continue;
        }
        if (take)
        {
            c.slots.push_back({i, optionAt, option, current});
            if (take > 0)
                --take;
        }
        else
        {
            const V *field = next < positional.size() ? positional[next] : nullptr;
            c.slots.push_back({i, kProjectNone, "", field});
            if (field && !project_flag(field, "multiple"))
                ++next;
        }
        resolve(c.slots.back());
    }
    return c;
}
std::string project_slot_label(const ProjectSlot &slot)
{
    if (slot.field)
        return ueng_cstr(*slot.field, "label");
    return slot.option.empty() ? std::string("its input") : slot.option;
}
bool project_same_slot(const ProjectSlot &a, const ProjectSlot &b)
{
    return a.field == b.field && a.option == b.option;
}
// Jobs done inside a window of RUT record their files, but not the options that were set there.
std::string project_no_command(const V &job)
{
    return project_tool_label(ueng_cstr(job, "module")) + " " + ueng_cstr(job, "action") +
           " was done in its own window, which does not record its options. There is no command to rewire";
}
// The command a run really uses. Open inputs are left out, or block the run when the tool needs them.
std::vector<std::string> project_command(const State &s, const ProjectUi &v, unsigned j)
{
    const auto args = project_args(s, v, j);
    if (args.empty())
        throw Error(project_no_command(s.projectGraph["jobs"][j]));
    std::vector<char> drop(args.size(), 0);
    if (std::any_of(args.begin(), args.end(), [](auto &a) { return a.open; }))
    {
        const auto c = project_contract(s, v, j, args);
        for (auto &slot : c.slots)
        {
            if (!args[slot.at].open)
                continue;
            bool filled = false, optionUsed = false, later = false;
            for (auto &other : c.slots)
            {
                if (args[other.at].open)
                    continue;
                filled |= project_same_slot(slot, other);
                optionUsed |= slot.optionAt != kProjectNone && other.optionAt == slot.optionAt;
                later |= slot.option.empty() && other.option.empty() && other.at > slot.at &&
                         !project_same_slot(slot, other);
            }
            if (!filled && (slot.out || !slot.field || project_flag(slot.field, "required") || later))
                throw Error((slot.out ? "Connect a file to " : "Connect an input to ") + project_slot_label(slot) + " of " +
                            project_tool_label(args[0].text) + " before running it");
            drop[slot.at] = 1;
            if (slot.optionAt != kProjectNone && !optionUsed)
                drop[slot.optionAt] = 1;
        }
    }
    std::vector<std::string> out;
    for (size_t i = 0; i < args.size(); ++i)
        if (!drop[i])
            out.push_back(args[i].text);
    return out;
}
// A file the tool finds next to, or inside, a path it was given.
bool project_companion(const std::string &file, const std::string &given)
{
    if (file.starts_with(given + "\\"))
        return true;
    const auto a = path_utf8(file), b = path_utf8(given);
    const auto stem = path_text(b.stem(), false);
    return a.parent_path() == b.parent_path() && !stem.empty() && path_text(a.filename(), false).starts_with(stem);
}
std::vector<std::string> project_effective_inputs(const State &s, const ProjectUi &v, unsigned j,
                                                  const std::vector<ProjectArg> &args)
{
    auto &job = s.projectGraph["jobs"][j];
    auto &arts = s.projectGraph["artifacts"];
    const auto recorded = project_recorded_args(job);
    const auto before = project_contract(s, v, j, recorded), after = project_contract(s, v, j, args);
    std::set<std::string> named, used, kept;
    for (auto &slot : before.slots)
        if (slot.asset >= 0 && !slot.out)
            named.insert(ueng_cstr(arts[unsigned(slot.asset)], "id"));
    std::vector<std::string> out;
    for (auto &slot : after.slots)
        if (!args[slot.at].open && !slot.out)
        {
            kept.insert(project_path_key(args[slot.at].text));
            if (slot.asset >= 0)
                used.insert(ueng_cstr(arts[unsigned(slot.asset)], "id"));
        }
    for (auto &id : project_ids(job, "inputs"))
    {
        bool keep = used.count(id) != 0;
        auto it = v.artifactAt.find(id);
        if (!named.count(id) && it != v.artifactAt.end())
        {
            const auto file = project_path_key(ueng_cstr(arts[it->second], "path"));
            bool owned = false;
            for (auto &slot : before.slots)
            {
                if (slot.out)
                    continue;
                const auto given = project_path_key(recorded[slot.at].text);
                if (!given.empty() && project_companion(file, given))
                {
                    owned = true;
                    keep |= kept.count(given) != 0;
                }
            }
            keep |= !owned;
        }
        if (keep)
        {
            out.push_back(id);
            used.erase(id);
        }
    }
    out.insert(out.end(), used.begin(), used.end());
    return out;
}
// Recorded outputs, with the files whose output wires were changed taken off or put on.
std::vector<std::string> project_effective_outputs(const State &s, const ProjectUi &v, unsigned j,
                                                   const std::vector<ProjectArg> &args)
{
    auto &job = s.projectGraph["jobs"][j];
    auto &arts = s.projectGraph["artifacts"];
    std::set<std::string> lost, now;
    for (auto &slot : project_contract(s, v, j, project_recorded_args(job)).slots)
        if (slot.out && slot.asset >= 0)
            lost.insert(ueng_cstr(arts[unsigned(slot.asset)], "id"));
    for (auto &slot : project_contract(s, v, j, args).slots)
        if (slot.out && slot.asset >= 0 && !args[slot.at].open)
            now.insert(ueng_cstr(arts[unsigned(slot.asset)], "id"));
    std::vector<std::string> out;
    for (auto &id : project_ids(job, "outputs"))
        if (!lost.count(id) || now.count(id))
        {
            out.push_back(id);
            now.erase(id);
        }
    out.insert(out.end(), now.begin(), now.end());
    return out;
}
void project_writers(const State &s, ProjectUi &v)
{
    v.madeBy.clear();
    for (bool add : {false, true}) /* a file taken from 1 job and given to another ends with its new writer */
        for (auto &[id, outputs] : v.wiredOutputs)
            if (auto j = v.jobAt.find(id); j != v.jobAt.end())
            {
                const auto recorded = project_ids(s.projectGraph["jobs"][j->second], "outputs");
                const auto &from = add ? outputs : recorded, &in = add ? recorded : outputs;
                for (auto &x : from)
                    if (std::find(in.begin(), in.end(), x) == in.end())
                        if (auto a = v.artifactAt.find(x); a != v.artifactAt.end())
                            if (add || id == ueng_cstr(s.projectGraph["artifacts"][a->second], "producer"))
                                v.madeBy[x] = add ? id : std::string();
            }
}
// The fields of this job's tool that an asset's own bindings name.
std::vector<std::string> project_bound_fields(const V &asset, const std::string &tool, const std::string &jobAction,
                                              const ProjectContract &c)
{
    std::vector<std::string> out;
    const V *bindings = project_member(asset, "bindings");
    if (!bindings || !bindings->IsArray())
        return out;
    for (auto &b : bindings->GetArray())
    {
        if (tool != ueng_cstr(b, "tool"))
            continue;
        const std::string_view action = ueng_cstr(b, "action");
        bool fits = action == jobAction || (c.action && action == ueng_cstr(*c.action, "id"));
        if (!fits)
        {
            // An action the tool does not list (for example the module's own Open) does not narrow the field.
            fits = true;
            if (const V *actions = c.tool ? project_member(*c.tool, "actions") : nullptr)
                for (auto &a : actions->GetArray())
                    fits &= action != ueng_cstr(a, "id");
        }
        if (fits)
            out.push_back(ueng_cstr(b, "field"));
    }
    return out;
}
// Every place in job j that can read asset a. Empty with a reason when there is none.
std::vector<ProjectChoice> project_choices(const State &s, const ProjectUi &v, unsigned a, unsigned j, std::string &why)
{
    std::vector<ProjectChoice> out;
    auto &arts = s.projectGraph["artifacts"];
    auto &job = s.projectGraph["jobs"][j];
    const auto args = project_args(s, v, j);
    if (args.empty())
    {
        why = project_no_command(job);
        return out;
    }
    const auto c = project_contract(s, v, j, args);
    const std::string tool = args[0].text, action = ueng_cstr(job, "action");
    const auto &asset = arts[a];
    const auto bound = project_bound_fields(asset, tool, action, c);
    const V *bindings = project_member(asset, "bindings");
    const bool typed = bindings && bindings->IsArray() && !bindings->Empty();
    auto names = [&](const V *field) {
        return field && std::find(bound.begin(), bound.end(), ueng_cstr(*field, "key")) != bound.end();
    };
    auto fits = [&](const ProjectSlot &slot) {
        if (slot.out)
            return false;
        if (names(slot.field))
            return true;
        if (slot.asset < 0)
            return false;
        const auto &other = arts[unsigned(slot.asset)];
        if (std::string_view(ueng_cstr(asset, "kind")) == ueng_cstr(other, "kind") &&
            (typed || project_path_key(path_text(path_utf8(ueng_cstr(asset, "path")).extension())) ==
                          project_path_key(path_text(path_utf8(ueng_cstr(other, "path")).extension()))))
            return true;
        for (auto &field : project_bound_fields(other, tool, action, c))
            if (std::find(bound.begin(), bound.end(), field) != bound.end())
                return true;
        return false;
    };
    for (auto &slot : c.slots)
        if (slot.asset == int(a) && !args[slot.at].open && !slot.out)
        {
            why = "Already connected";
            return out;
        }
    for (size_t k = 0; k < c.slots.size(); ++k)
    {
        const auto &slot = c.slots[k];
        const bool open = args[slot.at].open;
        if (!fits(slot))
            continue;
        const auto label = project_slot_label(slot);
        if (open)
            out.push_back({a, j, ProjectChoice::Open, slot.at, "", slot.equals, "Connect to " + label});
        else
            out.push_back({a, j, ProjectChoice::Replace, slot.at, "", slot.equals,
                           "Replace " +
                               (slot.asset >= 0 ? std::string(ueng_cstr(arts[unsigned(slot.asset)], "name"))
                                                : args[slot.at].text) +
                               " in " + label});
        // A list grows after its last value. Without a catalog entry, 2 recorded values show that it is a list.
        size_t last = slot.at, count = 0;
        bool final = true;
        for (size_t n = 0; n < c.slots.size(); ++n)
            if (project_same_slot(slot, c.slots[n]))
            {
                ++count;
                last = c.slots[n].at;
                final &= n <= k || !fits(c.slots[n]);
            }
        if (final && (slot.field ? project_many(slot.field) : count > 1))
        {
            const bool again = !slot.option.empty() &&
                               (slot.field ? project_flag(slot.field, "repeat") || slot.equals
                                           : slot.optionAt != kProjectNone);
            out.push_back({a, j, ProjectChoice::Add, last + 1, again ? slot.option : "", false, "Add to " + label});
        }
    }
    if (const V *fields = c.action ? project_member(*c.action, "fields") : nullptr; fields && fields->IsArray())
        for (auto &f : fields->GetArray())
        {
            if (!names(&f) || std::any_of(c.slots.begin(), c.slots.end(), [&](auto &x) { return x.field == &f; }))
                continue;
            const auto options = project_ids(f, "options");
            size_t at = args.size();
            if (options.empty())
            {
                at = c.first;
                for (auto &slot : c.slots)
                    if (slot.option.empty())
                        at = slot.at + 1;
            }
            out.push_back({a, j, ProjectChoice::Add, at, options.empty() ? "" : options.back(), false,
                           std::string("Connect to ") + ueng_cstr(f, "label")});
        }
    if (out.empty())
        why = project_tool_label(tool) + " " + action + " does not read " + ueng_cstr(asset, "kind") + " files";
    return out;
}
std::string project_file_type(const V &asset)
{
    return ueng_cstr(asset, "kind") + project_path_key(path_text(path_utf8(ueng_cstr(asset, "path")).extension()));
}
// The output path of job j that is exactly asset a, or why its wire is fixed.
size_t project_output_slot(const State &s, const ProjectUi &v, unsigned a, unsigned j,
                           const std::vector<ProjectArg> &args, std::string &why)
{
    auto &job = s.projectGraph["jobs"][j];
    const auto name = std::string(ueng_cstr(s.projectGraph["artifacts"][a], "name"));
    if (args.empty())
    {
        why = project_no_command(job);
        return kProjectNone;
    }
    bool folder = false;
    for (auto &slot : project_contract(s, v, j, args).slots)
        if (slot.out && !args[slot.at].open)
        {
            if (slot.asset == int(a))
                return slot.at;
            folder = true;
        }
    const auto tool = project_tool_label(args[0].text);
    why = folder ? tool + " writes " + name + " into its output folder and picks the name itself, so this wire is fixed"
                 : tool + " chooses where it writes " + name + ". Its command has no output path to rewire";
    return kProjectNone;
}
// Every output path of job j that can write asset a instead. Source files are never written over.
std::vector<ProjectChoice> project_output_choices(const State &s, const ProjectUi &v, unsigned a, unsigned j,
                                                  std::string &why)
{
    std::vector<ProjectChoice> out;
    auto &arts = s.projectGraph["artifacts"];
    const auto args = project_args(s, v, j);
    const auto &asset = arts[a];
    if (args.empty())
    {
        why = project_no_command(s.projectGraph["jobs"][j]);
        return out;
    }
    const auto tool = project_tool_label(args[0].text);
    const std::string name = ueng_cstr(asset, "name"), id = ueng_cstr(s.projectGraph["jobs"][j], "id");
    if (!*ueng_cstr(asset, "producer"))
    {
        why = name + " is a source file. A tool may not write over it";
        return out;
    }
    const auto writer = project_producer(s, v, a);
    if (auto other = v.jobAt.find(writer); writer != id && other != v.jobAt.end())
        if (project_output_slot(s, v, a, other->second, project_args(s, v, other->second), why) == kProjectNone)
            return out;
    why = tool + " has no output path that can be rewired";
    for (auto &slot : project_contract(s, v, j, args).slots)
    {
        if (!slot.out)
            continue;
        const bool open = args[slot.at].open;
        if (slot.asset < 0)
        {
            why = tool + " writes a folder and names the files itself, so its outputs are fixed";
            continue;
        }
        const auto &old = arts[unsigned(slot.asset)];
        if (slot.asset == int(a) && !open)
        {
            why = "Already connected";
            return {};
        }
        if (project_file_type(asset) != project_file_type(old))
        {
            why = tool + " writes " + ueng_cstr(old, "kind") + " files here, not " + ueng_cstr(asset, "kind");
            continue;
        }
        out.push_back({a, j, open ? ProjectChoice::Open : ProjectChoice::Replace, slot.at, "", slot.equals,
                       open ? "Write " + name : "Write " + name + " instead of " + ueng_cstr(old, "name"), true});
    }
    return out;
}
// The files that asset `to` names inside itself and that `from` can replace.
std::vector<ProjectChoice> project_links(const State &s, const ProjectUi &v, unsigned from, unsigned to, std::string &why)
{
    std::vector<ProjectChoice> out;
    auto &arts = s.projectGraph["artifacts"];
    const auto &asset = arts[to];
    const std::string name = ueng_cstr(asset, "name");
    if (auto j = v.jobAt.find(project_producer(s, v, to)); j != v.jobAt.end())
    {
        why = name + " is written by " + project_tool_label(ueng_cstr(s.projectGraph["jobs"][j->second], "module")) +
              ". Connect the file to that tool instead";
        return out;
    }
    const auto kinds = project_ids(s.catalog, "referenceKinds");
    if (std::find(kinds.begin(), kinds.end(), ueng_cstr(asset, "kind")) == kinds.end())
    {
        why = name + " does not name other files inside it. Connect the file to the input of a tool";
        return out;
    }
    why = name + " names no file of this kind";
    for (auto &id : project_ids(asset, "inputs"))
    {
        auto old = v.artifactAt.find(id);
        if (old == v.artifactAt.end())
            continue;
        if (old->second == from)
        {
            why = "Already connected";
            return {};
        }
        if (project_file_type(arts[old->second]) == project_file_type(arts[from]))
            out.push_back({from, to, ProjectChoice::Link, 0, id, false,
                           std::string("Replace ") + ueng_cstr(arts[old->second], "name") + " in " + name});
    }
    return out;
}
std::vector<ProjectArg> project_choose(const State &s, const ProjectChoice &c, std::vector<ProjectArg> args)
{
    auto &asset = s.projectGraph["artifacts"][c.asset];
    ProjectArg value{ueng_cstr(asset, "path"), ueng_cstr(asset, "id")};
    if (c.op == ProjectChoice::Add)
    {
        auto at = args.insert(args.begin() + std::ptrdiff_t(c.at), std::move(value));
        if (!c.option.empty())
            args.insert(at, ProjectArg{c.option});
        return args;
    }
    if (c.equals)
        value.text = args[c.at].text.substr(0, args[c.at].text.find('=') + 1) + value.text;
    args[c.at] = std::move(value);
    return args;
}
std::vector<ProjectArg> project_cut(const State &s, const ProjectUi &v, unsigned a, unsigned j)
{
    auto &arts = s.projectGraph["artifacts"];
    auto args = project_args(s, v, j);
    const auto c = project_contract(s, v, j, args);
    if (args.empty())
        throw Error(project_no_command(s.projectGraph["jobs"][j]));
    bool cut = false;
    for (auto &slot : c.slots)
        if (slot.asset == int(a) && !args[slot.at].open && !slot.out)
        {
            args[slot.at].open = cut = true;
            args[slot.at].id = ueng_cstr(arts[a], "id");
        }
    if (cut)
        return args;
    const auto file = project_path_key(ueng_cstr(arts[a], "path"));
    for (auto &slot : c.slots)
        if (!args[slot.at].open && !slot.out && project_companion(file, project_path_key(args[slot.at].text)))
            throw Error(std::string(ueng_cstr(arts[a], "name")) + " is read together with " +
                        path_text(path_utf8(args[slot.at].text).filename()) + ". Disconnect that input instead");
    throw Error(std::string("The tool finds ") + ueng_cstr(arts[a], "name") +
                " by itself. It is not part of the command, so it cannot be disconnected");
}
std::vector<ProjectArg> project_cut_output(const State &s, const ProjectUi &v, unsigned a, unsigned j)
{
    auto args = project_args(s, v, j);
    std::string why;
    const size_t at = project_output_slot(s, v, a, j, args, why);
    if (at == kProjectNone)
        throw Error(why);
    args[at].open = true;
    args[at].id = ueng_cstr(s.projectGraph["artifacts"][a], "id");
    return args;
}
bool project_is_link(const ProjectUi &v, const ProjectUi::Edge &e)
{
    return v.nodes[size_t(e.from)].kind == 0 && v.nodes[size_t(e.to)].kind == 0;
}
// Why a wire cannot be moved or taken off. Empty when it can.
std::string project_fixed(const State &s, const ProjectUi &v, const ProjectUi::Edge &e)
{
    const auto &a = v.nodes[size_t(e.from)], &b = v.nodes[size_t(e.to)];
    if (a.kind == 2 || b.kind == 2)
        return "Open this group to reach its wires";
    try
    {
        if (b.kind == 1)
            project_cut(s, v, a.index, b.index);
        else if (a.kind == 1)
            project_cut_output(s, v, b.index, a.index);
        else
        {
            const auto kinds = project_ids(s.catalog, "referenceKinds");
            if (std::find(kinds.begin(), kinds.end(), ueng_cstr(s.projectGraph["artifacts"][b.index], "kind")) ==
                kinds.end())
                return project_companion(project_path_key(a.path), project_path_key(b.path))
                           ? b.title + " finds " + a.title + " by its file name, so this wire is fixed"
                           : "This wire records where " + b.title + " came from. No tool runs on it";
        }
    }
    catch (const Error &error)
    {
        return error.what();
    }
    return {};
}
// A file named inside another file can be swapped for another one, but not left out.
std::string project_cut_reason(const State &s, const ProjectUi &v, const ProjectUi::Edge &e)
{
    auto why = project_fixed(s, v, e);
    if (why.empty() && project_is_link(v, e))
        why = v.nodes[size_t(e.to)].title + " needs a file here. Drop another file of the same kind on it to replace " +
              v.nodes[size_t(e.from)].title;
    return why;
}
bool project_wire_open(const State &s, const ProjectUi &v, ProjectUi::Edge &e)
{
    if (e.open < 0)
        e.open = project_fixed(s, v, e).empty();
    return e.open == 1;
}
/* ---------------------------------------------------------------- geometry kept beside the node list */
ImVec2 project_out_port(const ProjectNode &n)
{
    return {n.pos.x + n.size.x, n.pos.y + n.size.y * .5f};
}
// Input port i of a job with `count` wires. Port `count` is the free one.
float project_port_y(const ProjectNode &n, int count, int i)
{
    if (n.kind != 1 || !count)
        return n.size.y * .5f;
    const float gap = std::min(16.f, (n.size.y * .5f - 8) / ((count + 1) * .5f));
    return n.size.y * .5f + (float(i) - float(count - 1) * .5f) * gap;
}
void project_size_jobs(ProjectUi &v)
{
    for (auto &n : v.nodes)
        n.inputs = 0;
    for (auto &e : v.edges)
        ++v.nodes[size_t(e.to)].inputs;
    for (auto &n : v.nodes)
        if (n.kind == 1)
            n.size.y = std::max(74.f, 16.f + float(n.inputs + 1) * 8);
}
void project_place_ports(ProjectUi &v, int node)
{
    const int first = v.inStart[size_t(node)], last = v.inStart[size_t(node) + 1];
    std::sort(v.inEdges.begin() + first, v.inEdges.begin() + last, [&](int a, int b) {
        const auto &x = v.nodes[size_t(v.edges[size_t(a)].from)], &y = v.nodes[size_t(v.edges[size_t(b)].from)];
        return std::tuple(x.pos.y, x.pos.x, a) < std::tuple(y.pos.y, y.pos.x, b);
    });
    for (int i = first; i < last; ++i)
        v.edges[size_t(v.inEdges[size_t(i)])].in = project_port_y(v.nodes[size_t(node)], last - first, i - first);
}
void project_edge_box(ProjectUi &v, ProjectUi::Edge &e)
{
    const auto a = project_out_port(v.nodes[size_t(e.from)]);
    const auto &n = v.nodes[size_t(e.to)];
    const ImVec2 b{n.pos.x, n.pos.y + e.in};
    const float dx = std::max(projectColumnGap * .5f, std::abs(b.x - a.x) * .5f);
    e.box = {std::min(a.x, b.x) - dx, std::min(a.y, b.y), std::max(a.x, b.x) + dx, std::max(a.y, b.y)};
}
void project_branch_box(ProjectUi &v, ProjectUi::Branch &g)
{
    g.lo = g.innerLo = {FLT_MAX, FLT_MAX};
    g.hi = g.innerHi = {-FLT_MAX, -FLT_MAX};
    for (int i : g.nodes)
    {
        const auto &n = v.nodes[size_t(i)];
        g.lo = {std::min(g.lo.x, n.pos.x), std::min(g.lo.y, n.pos.y)};
        g.hi = {std::max(g.hi.x, n.pos.x + n.size.x), std::max(g.hi.y, n.pos.y + n.size.y)};
        if (!n.inner)
            continue;
        g.innerLo = {std::min(g.innerLo.x, n.pos.x), std::min(g.innerLo.y, n.pos.y)};
        g.innerHi = {std::max(g.innerHi.x, n.pos.x + n.size.x), std::max(g.innerHi.y, n.pos.y + n.size.y)};
    }
}
ImVec4 project_box(const ProjectNode &n)
{
    return {n.pos.x, n.pos.y, n.pos.x + n.size.x, n.pos.y + n.size.y};
}
// Bounds and wire lists in flat arrays, so drawing and hit tests on very large graphs only touch what is in view.
void project_geometry(ProjectUi &v)
{
    const size_t count = v.nodes.size();
    project_size_jobs(v);
    v.boxes.resize(count);
    v.lo = {FLT_MAX, FLT_MAX};
    v.hi = {-FLT_MAX, -FLT_MAX};
    for (size_t i = 0; i < count; ++i)
    {
        const auto b = v.boxes[i] = project_box(v.nodes[i]);
        v.lo = {std::min(v.lo.x, b.x), std::min(v.lo.y, b.y)};
        v.hi = {std::max(v.hi.x, b.z), std::max(v.hi.y, b.w)};
    }
    if (!count)
        v.lo = v.hi = {0, 0};
    auto lists = [&](std::vector<int> &start, std::vector<int> &list, int ProjectUi::Edge::*end) {
        start.assign(count + 1, 0);
        for (auto &e : v.edges)
            ++start[size_t(e.*end) + 1];
        for (size_t i = 0; i < count; ++i)
            start[i + 1] += start[i];
        list.resize(v.edges.size());
        auto at = start;
        for (size_t i = 0; i < v.edges.size(); ++i)
            list[size_t(at[size_t(v.edges[i].*end)]++)] = int(i);
    };
    lists(v.inStart, v.inEdges, &ProjectUi::Edge::to);
    lists(v.outStart, v.outEdges, &ProjectUi::Edge::from);
    for (size_t i = 0; i < count; ++i)
        project_place_ports(v, int(i));
    for (auto &e : v.edges)
        project_edge_box(v, e);
    for (auto &g : v.branches)
        project_branch_box(v, g);
    // The minimap draws at most 1 rectangle for each run of filled cells once nodes outnumber its cells.
    constexpr int cols = 100, rows = 60;
    v.mini.clear();
    if (count > size_t(cols * rows))
    {
        std::vector<char> cell(size_t(cols * rows), 0);
        const float cw = (v.hi.x - v.lo.x) / cols, ch = (v.hi.y - v.lo.y) / rows;
        auto at = [](float x, float size, int n) { return std::clamp(int(x / size), 0, n - 1); };
        for (auto &b : v.boxes)
            for (int y = at(b.y - v.lo.y, ch, rows); y <= at(b.w - v.lo.y, ch, rows); ++y)
                for (int x = at(b.x - v.lo.x, cw, cols); x <= at(b.z - v.lo.x, cw, cols); ++x)
                    cell[size_t(y * cols + x)] = 1;
        for (int y = 0; y < rows; ++y)
            for (int x = 0; x < cols; ++x)
                if (cell[size_t(y * cols + x)])
                {
                    const int from = x;
                    while (x + 1 < cols && cell[size_t(y * cols + x + 1)])
                        ++x;
                    v.mini.push_back({v.lo.x + float(from) * cw, v.lo.y + float(y) * ch, v.lo.x + float(x + 1) * cw,
                                      v.lo.y + float(y + 1) * ch});
                }
    }
    ++v.buildId;
}
void project_move(ProjectUi &v, int node, ImVec2 pos)
{
    auto &n = v.nodes[size_t(node)];
    n.pos = pos;
    v.boxes[size_t(node)] = project_box(n);
    for (int i = v.inStart[size_t(node)]; i < v.inStart[size_t(node) + 1]; ++i)
        project_edge_box(v, v.edges[size_t(v.inEdges[size_t(i)])]);
    for (int i = v.outStart[size_t(node)]; i < v.outStart[size_t(node) + 1]; ++i)
    {
        const int to = v.edges[size_t(v.outEdges[size_t(i)])].to;
        project_place_ports(v, to);
        for (int k = v.inStart[size_t(to)]; k < v.inStart[size_t(to) + 1]; ++k)
            project_edge_box(v, v.edges[size_t(v.inEdges[size_t(k)])]);
    }
}
std::string project_view_key(const ProjectUi &v)
{
    return v.importGrid ? "imports" : !v.overview ? v.builtFocus : v.grouped ? "overview" : "ungrouped";
}
/* ---------------------------------------------------------------- saved edits */
void project_edits_load(State &s, ProjectUi &v)
{
    v.views.clear();
    v.wires.clear();
    v.wiredInputs.clear();
    v.wiredOutputs.clear();
    v.madeBy.clear();
    v.follow.clear();
    v.undo.clear();
    v.redo.clear();
    v.editsUnread = false;
    std::error_code ec;
    if (v.captureDemo || s.projectFile.empty())
        return;
    if (v.saving.valid())
        v.saving.wait();
    const auto file = project_edits_file(s);
    if (!fs::is_regular_file(file, ec))
        return;
    J doc;
    doc.Parse(read(file).c_str());
    if (doc.HasParseError() || std::string_view(ueng_cstr(doc, "schema")) != "resource-project-graph-v1")
    {
        v.editsUnread = true;
        throw Error("The saved node positions and wires could not be read: " + path_text(file));
    }
    if (const V *views = project_member(doc, "views"); views && views->IsObject())
        for (auto &row : views->GetObj())
        {
            auto &view = v.views[row.name.GetString()];
            if (const V *places = project_member(row.value, "places"); places && places->IsObject())
                for (auto &p : places->GetObj())
                    if (p.value.IsArray() && p.value.Size() == 2 && p.value[0].IsNumber() && p.value[1].IsNumber())
                        view.places[p.name.GetString()] = {p.value[0].GetFloat(), p.value[1].GetFloat()};
            for (auto &key : project_ids(row.value, "expanded"))
                view.expanded.insert(key);
        }
    if (const V *wires = project_member(doc, "wires"); wires && wires->IsObject())
        for (auto &row : wires->GetObj())
            if (row.value.IsArray())
            {
                auto &args = v.wires[row.name.GetString()];
                for (auto &x : row.value.GetArray())
                    if (x.IsString())
                        args.push_back({x.GetString()});
                    else if (x.IsObject())
                        args.push_back({ueng_cstr(x, "value"), ueng_cstr(x, "asset"), project_flag(&x, "open")});
            }
    if (const V *follow = project_member(doc, "follow"); follow && follow->IsObject())
        for (auto &row : follow->GetObj())
            if (row.value.IsString())
                v.follow[row.name.GetString()] = row.value.GetString();
    v.saveCommands = !v.wires.empty() && !project_member(doc, "commands");
}
// A workflow reads the saved wires, so they must be on disk before it starts.
void project_edits_flush(ProjectUi &v)
{
    if (v.saving.valid())
        v.saving.get();
}
void project_edits_save(State &s, ProjectUi &v)
{
    if (v.captureDemo || s.projectFile.empty())
        return;
    J doc;
    doc.SetObject();
    auto &alloc = doc.GetAllocator();
    auto text = [&](const std::string &x) { return V(x.c_str(), rapidjson::SizeType(x.size()), alloc); };
    doc.AddMember("schema", "resource-project-graph-v1", alloc);
    V views(rapidjson::kObjectType), wires(rapidjson::kObjectType);
    for (auto &[name, view] : v.views)
    {
        if (view.places.empty() && view.expanded.empty())
            continue;
        V row(rapidjson::kObjectType), places(rapidjson::kObjectType), expanded(rapidjson::kArrayType);
        for (auto &[key, pos] : view.places)
        {
            V xy(rapidjson::kArrayType);
            xy.PushBack(pos.x, alloc).PushBack(pos.y, alloc);
            places.AddMember(text(key), xy, alloc);
        }
        for (auto &key : view.expanded)
            expanded.PushBack(text(key), alloc);
        row.AddMember("places", places, alloc).AddMember("expanded", expanded, alloc);
        views.AddMember(text(name), row, alloc);
    }
    for (auto &[job, args] : v.wires)
    {
        V row(rapidjson::kArrayType);
        for (auto &arg : args)
            if (arg.id.empty() && !arg.open)
                row.PushBack(text(arg.text), alloc);
            else
            {
                V x(rapidjson::kObjectType);
                x.AddMember("value", text(arg.text), alloc).AddMember("asset", text(arg.id), alloc);
                x.AddMember("open", arg.open, alloc);
                row.PushBack(x, alloc);
            }
        wires.AddMember(text(job), row, alloc);
    }
    // What a workflow runs for each changed job (universal_project_wires.py), or why it cannot.
    V commands(rapidjson::kObjectType), follow(rapidjson::kObjectType);
    for (auto &[id, args] : v.wires)
        if (auto j = v.jobAt.find(id); j != v.jobAt.end())
        {
            V row(rapidjson::kObjectType);
            try
            {
                const auto command = project_command(s, v, j->second);
                if (project_effective_outputs(s, v, j->second, args) != project_ids(s.projectGraph["jobs"][j->second], "outputs"))
                    throw Error("The output wire of " + project_tool_label(args[0].text) +
                                " was moved to another file, but a workflow always writes to its own new folder. "
                                "Use Run downstream, or restore its recorded wires");
                V list(rapidjson::kArrayType);
                for (auto &x : command)
                    list.PushBack(text(x), alloc);
                row.AddMember("args", list, alloc);
            }
            catch (const Error &error)
            {
                row = V(rapidjson::kObjectType);
                row.AddMember("error", text(error.what()), alloc);
            }
            commands.AddMember(text(id), row, alloc);
        }
    for (auto &[from, to] : v.follow)
        follow.AddMember(text(from), text(to), alloc);
    doc.AddMember("views", views, alloc).AddMember("wires", wires, alloc);
    doc.AddMember("commands", commands, alloc).AddMember("follow", follow, alloc);
    if (v.saving.valid())
        v.saving.get();
    const bool keep = std::exchange(v.editsUnread, false);
    v.saving = std::async(std::launch::async, [file = project_edits_file(s), body = json(doc), keep] {
        if (keep)
            fs::copy_file(file, path_utf8(path_text(file) + ".unreadable"), fs::copy_options::overwrite_existing);
        auto next = path_utf8(path_text(file) + ".tmp");
        write(next, body);
        publish_rename(next, file);
    });
}
void project_stale_jobs(ProjectUi &v)
{
    std::set<unsigned> jobs(v.staleProducers.begin(), v.staleProducers.end());
    for (auto &[id, args] : v.wires)
        if (auto it = v.jobAt.find(id); it != v.jobAt.end())
            jobs.insert(it->second);
    v.staleJobs.assign(jobs.begin(), jobs.end());
    v.staleLabel = "Run " + std::to_string(size_t(v.stale) + v.staleJobs.size()) + " stale";
}
// A rerun is recorded as a new job. It takes over the place of the run it repeats, and a wire edit ends once a run
// with that command exists; the older record then shows what it really read.
void project_follow_runs(State &s, ProjectUi &v)
{
    if (v.wires.empty() && v.views.empty())
        return;
    auto &jobs = s.projectGraph["jobs"];
    auto join = [](const std::vector<std::string> &args) {
        std::string out;
        for (auto &x : args)
            out += x + '\n';
        return out;
    };
    std::unordered_map<std::string, unsigned> newest;
    for (unsigned j = 0; j < jobs.Size(); ++j)
        if (auto args = project_ids(jobs[j], "argv"); !args.empty())
            newest[join(args)] = j;
    std::map<unsigned, std::vector<unsigned>> runs; /* newest run: earlier runs of the same command that have edits */
    std::set<std::string> known;
    for (auto &[id, args] : v.wires)
        known.insert(id);
    for (auto &[name, view] : v.views)
    {
        if (name.starts_with("j:"))
            known.insert(name.substr(2));
        for (auto &[key, pos] : view.places)
            if (key.starts_with("j:"))
                known.insert(key.substr(2));
    }
    for (auto &id : known)
        if (auto it = v.jobAt.find(id); it != v.jobAt.end())
            try
            {
                auto next = newest.find(join(project_command(s, v, it->second)));
                if (next != newest.end() && next->second > it->second)
                    runs[next->second].push_back(it->second);
            }
            catch (const Error &)
            {
                // An open input has no run to follow yet.
            }
    bool changed = false;
    for (auto &[latest, earlier] : runs)
    {
        std::sort(earlier.begin(), earlier.end());
        const std::string to = ueng_cstr(jobs[latest], "id");
        for (auto j : earlier)
            if (const std::string from = ueng_cstr(jobs[j], "id"); v.wires.erase(from))
            {
                v.follow[from] = to;
                changed = true;
            }
        for (auto &[name, view] : v.views)
        {
            if (view.places.count("j:" + to))
                continue;
            std::optional<ImVec2> place;
            for (auto j : earlier)
                if (auto it = view.places.find(std::string("j:") + ueng_cstr(jobs[j], "id")); it != view.places.end())
                {
                    place = it->second;
                    it->second.y += 74 + projectRowGap;
                }
            if (place)
            {
                view.places["j:" + to] = *place;
                changed = true;
            }
        }
        const auto name = std::string("j:") + ueng_cstr(jobs[earlier.back()], "id");
        if (auto it = v.views.find(name); it != v.views.end() && !v.views.count("j:" + to))
        {
            auto copy = it->second;
            v.views.emplace("j:" + to, std::move(copy));
            changed = true;
        }
    }
    if (changed)
        project_edits_save(s, v);
}
/* ---------------------------------------------------------------- changes and undo */
void project_job_look(State &s, const ProjectUi &v, ProjectNode &n)
{
    auto &job = s.projectGraph["jobs"][n.index];
    const char *l;
    n.tone = project_job_status(job, l);
    n.status = l;
    n.dashed = false;
    if (n.tone == pui::Tone::Accent && job.HasMember("progressPercent") && job["progressPercent"].IsUint() &&
        job["progressPercent"].GetUint() <= 100)
        n.status += " " + std::to_string(job["progressPercent"].GetUint()) + "%";
    const bool edited = v.wires.count(ueng_cstr(job, "id")) != 0;
    if (edited || (n.tone == pui::Tone::Ok && std::binary_search(v.staleJobs.begin(), v.staleJobs.end(), n.index)))
    {
        n.status = edited ? "Wires changed" : "Needs rerun";
        n.dashed = true;
        n.tone = pui::Tone::Warn;
    }
}
void project_set_wires(State &s, ProjectUi &v, const std::string &id, const std::optional<std::vector<ProjectArg>> &args)
{
    auto found = v.jobAt.find(id);
    if (found == v.jobAt.end())
        return; /* the job left the project */
    const unsigned j = found->second;
    auto readers = [&](bool add) {
        for (auto &input : project_job_inputs(s, v, j))
            if (auto it = v.artifactAt.find(input); it != v.artifactAt.end())
            {
                auto &list = v.consumers[it->second];
                auto at = std::lower_bound(list.begin(), list.end(), j);
                if (add && (at == list.end() || *at != j))
                    list.insert(at, j);
                else if (!add && at != list.end() && *at == j)
                    list.erase(at);
            }
    };
    readers(false);
    const auto written = project_job_outputs(s, v, j);
    v.wires.erase(id);
    v.wiredInputs.erase(id);
    v.wiredOutputs.erase(id);
    const auto recorded = project_recorded_args(s.projectGraph["jobs"][j]);
    const bool same = args && args->size() == recorded.size() &&
                      std::equal(args->begin(), args->end(), recorded.begin(), [](auto &a, auto &b) {
                          return !a.open && project_path_key(a.text) == project_path_key(b.text);
                      });
    if (args && !same)
    {
        v.wiredInputs[id] = project_effective_inputs(s, v, j, *args);
        v.wiredOutputs[id] = project_effective_outputs(s, v, j, *args);
        v.wires[id] = *args;
    }
    readers(true);
    project_writers(s, v);
    v.rebuild |= written != project_job_outputs(s, v, j);
    project_stale_jobs(v);
    v.detailFor = "\x01";
    // Redraw only this job's wires. A new neighbour that is not on the canvas yet needs a rebuild.
    auto node = v.nodeAt.find("j:" + id);
    if (node == v.nodeAt.end())
        return;
    const int to = node->second;
    project_job_look(s, v, v.nodes[size_t(to)]);
    std::erase_if(v.edges, [&](auto &e) { return e.to == to && v.nodes[size_t(e.from)].kind == 0; });
    for (auto &input : project_job_inputs(s, v, j))
        if (auto from = v.nodeAt.find("a:" + input); from != v.nodeAt.end())
            v.edges.push_back({from->second, to});
        else if (v.artifactAt.count(input))
            v.rebuild = true;
}
void project_apply(State &s, ProjectUi &v, const ProjectChange &change, bool forward)
{
    for (auto &p : change.places)
    {
        auto &places = v.views[p.view].places;
        const auto &value = forward ? p.after : p.before;
        if (value)
            places[p.key] = *value;
        else
            places.erase(p.key);
        if (p.view != project_view_key(v))
            continue;
        auto node = v.nodeAt.find(p.key);
        if (value && node != v.nodeAt.end())
            v.nodes[size_t(node->second)].pos = *value;
        else
            v.rebuild = true;
    }
    for (auto &w : change.wires)
        project_set_wires(s, v, w.job, forward ? w.after : w.before);
    for (auto &x : change.links)
        project_request(s, "relink",
                        {"--artifact", x.asset, "--from", forward ? x.before : x.after, "--to",
                         forward ? x.after : x.before});
    project_geometry(v);
    project_edits_save(s, v);
}
void project_commit(State &s, ProjectUi &v, ProjectChange change)
{
    if (change.places.empty() && change.wires.empty() && change.links.empty())
        return;
    v.redo.clear();
    v.undo.push_back(std::move(change));
    project_apply(s, v, v.undo.back(), true);
}
void project_undo(State &s, ProjectUi &v, bool redo)
{
    auto &from = redo ? v.redo : v.undo;
    auto &to = redo ? v.undo : v.redo;
    if (from.empty())
        return;
    to.push_back(std::move(from.back()));
    from.pop_back();
    project_apply(s, v, to.back(), redo);
}
void project_note_place(const ProjectUi &v, ProjectChange &change, const std::string &key, std::optional<ImVec2> after)
{
    const auto view = project_view_key(v);
    std::optional<ImVec2> before;
    if (auto it = v.views.find(view); it != v.views.end())
        if (auto p = it->second.places.find(key); p != it->second.places.end())
            before = p->second;
    change.places.push_back({view, key, before, after});
}
// Keep a node on the canvas once it has no wire that would bring it there.
void project_hold(const ProjectUi &v, ProjectChange &change, const std::string &key)
{
    if (auto it = v.nodeAt.find(key); it != v.nodeAt.end())
        project_note_place(v, change, key, v.nodes[size_t(it->second)].pos);
}
std::optional<std::vector<ProjectArg>> project_saved_wires(const ProjectUi &v, const std::string &job)
{
    auto it = v.wires.find(job);
    return it == v.wires.end() ? std::nullopt : std::optional(it->second);
}
void project_note_cut(State &s, ProjectUi &v, ProjectChange &change, const std::string &asset, const std::string &job)
{
    auto a = v.artifactAt.find(asset);
    auto j = v.jobAt.find(job);
    if (a == v.artifactAt.end() || j == v.jobAt.end())
        throw Error("This wire is no longer in the project");
    change.wires.push_back({job, project_saved_wires(v, job), project_cut(s, v, a->second, j->second)});
    project_hold(v, change, "a:" + asset);
    project_hold(v, change, "j:" + job);
}
void project_note_output(State &s, ProjectUi &v, ProjectChange &change, const std::string &asset,
                         const std::string &job)
{
    auto a = v.artifactAt.find(asset);
    auto j = v.jobAt.find(job);
    if (a == v.artifactAt.end() || j == v.jobAt.end())
        throw Error("This wire is no longer in the project");
    change.wires.push_back({job, project_saved_wires(v, job), project_cut_output(s, v, a->second, j->second)});
    project_hold(v, change, "a:" + asset);
    project_hold(v, change, "j:" + job);
}
void project_disconnect(State &s, ProjectUi &v, const std::string &from, const std::string &to)
{
    ProjectChange change;
    if (!to.starts_with("j:"))
    {
        const auto a = v.nodeAt.find(from), b = v.nodeAt.find(to);
        if (a == v.nodeAt.end() || b == v.nodeAt.end())
            throw Error("This wire is no longer in the project");
        if (const auto why = project_cut_reason(s, v, {a->second, b->second}); !why.empty())
            throw Error(why);
        project_note_output(s, v, change, to.substr(2), from.substr(2));
        project_commit(s, v, std::move(change));
        return;
    }
    project_note_cut(s, v, change, from.substr(2), to.substr(2));
    project_commit(s, v, std::move(change));
}
// Connect, and in the same step take the wire off the job it was dragged from.
void project_connect(State &s, ProjectUi &v, const ProjectChoice &c, const std::string &cutJob, const ImVec2 *drop)
{
    ProjectChange change;
    auto &arts = s.projectGraph["artifacts"];
    if (c.op == ProjectChoice::Link)
    {
        auto old = v.artifactAt.find(c.option);
        if (old == v.artifactAt.end())
            throw Error("The project changed. Connect the wire again");
        change.links.push_back({ueng_cstr(arts[c.job], "id"), ueng_cstr(arts[old->second], "path"),
                                ueng_cstr(arts[c.asset], "path")});
        project_commit(s, v, std::move(change));
        return;
    }
    const std::string job = ueng_cstr(s.projectGraph["jobs"][c.job], "id"), asset = ueng_cstr(arts[c.asset], "id");
    if (c.write)
    {
        // A file has 1 writer: the job that wrote it until now is left without an output.
        if (const auto writer = project_producer(s, v, c.asset); writer != job && v.jobAt.count(writer))
            project_note_output(s, v, change, asset, writer);
        for (auto &id : project_job_outputs(s, v, c.job))
            project_hold(v, change, "a:" + id);
    }
    else if (!cutJob.empty())
        project_note_cut(s, v, change, asset, cutJob);
    change.wires.push_back({job, project_saved_wires(v, job), project_choose(s, c, project_args(s, v, c.job))});
    if (drop)
        for (auto &key : {"a:" + asset, "j:" + job})
            if (!v.nodeAt.count(key))
                project_note_place(v, change, key, *drop);
    if (c.op == ProjectChoice::Replace)
        for (int i = 0; i < int(v.edges.size()); ++i)
            if (v.nodes[size_t(v.edges[size_t(i)].to)].key == "j:" + job &&
                v.nodes[size_t(v.edges[size_t(i)].from)].kind == 0)
                project_hold(v, change, v.nodes[size_t(v.edges[size_t(i)].from)].key);
    project_commit(s, v, std::move(change));
}
/* ---------------------------------------------------------------- a wire being dragged */
// Everything the start of the wire already depends on (or feeds, when dragged from an input): joining it makes a loop.
void project_wire_loop(const State &s, ProjectUi &v)
{
    v.loop.clear();
    auto &jobs = s.projectGraph["jobs"];
    std::vector<std::string> work{v.wireFrom};
    v.loop.insert(v.wireFrom);
    auto add = [&](std::string key) {
        if (v.loop.insert(key).second)
            work.push_back(std::move(key));
    };
    while (!work.empty())
    {
        const auto key = std::move(work.back());
        work.pop_back();
        const auto id = key.substr(2);
        if (key[0] == 'a')
        {
            auto a = v.artifactAt.find(id);
            if (a == v.artifactAt.end())
                continue;
            if (!v.wireBack)
            {
                if (const auto writer = project_producer(s, v, a->second); !writer.empty())
                    add("j:" + writer);
            }
            else
                for (auto j : v.consumers[a->second])
                    add(std::string("j:") + ueng_cstr(jobs[j], "id"));
        }
        else if (auto j = v.jobAt.find(id); j != v.jobAt.end())
            for (auto &x : v.wireBack ? project_job_outputs(s, v, j->second) : project_job_inputs(s, v, j->second))
                add("a:" + x);
    }
}
std::vector<ProjectChoice> project_wire_choices(const State &s, const ProjectUi &v, const std::string &target,
                                                std::string &why)
{
    std::vector<ProjectChoice> out;
    const auto &asset = v.wireBack ? target : v.wireFrom;
    const auto &reader = v.wireBack ? v.wireFrom : target;
    if (!reader.starts_with("j:"))
    {
        const auto file = v.artifactAt.find(reader.substr(2));
        if (file == v.artifactAt.end() || asset == reader)
            return out;
        if (asset.starts_with("a:"))
        {
            auto from = v.artifactAt.find(asset.substr(2));
            return from == v.artifactAt.end() ? out : project_links(s, v, from->second, file->second, why);
        }
        if (target != v.wireFrom && v.loop.count(target))
        {
            why = "That would make a loop";
            return out;
        }
        auto from = v.jobAt.find(asset.substr(2));
        return from == v.jobAt.end() ? out : project_output_choices(s, v, file->second, from->second, why);
    }
    auto j = v.jobAt.find(reader.substr(2));
    if (j == v.jobAt.end())
        return out;
    if (target != v.wireFrom && v.loop.count(target))
    {
        why = "That would make a loop";
        return out;
    }
    std::vector<std::string> assets;
    if (asset.starts_with("a:"))
        assets.push_back(asset.substr(2));
    else if (asset == reader)
        return out;
    else if (auto from = v.jobAt.find(asset.substr(2)); from != v.jobAt.end())
        assets = project_job_outputs(s, v, from->second);
    if (assets.empty())
        why = "This tool has no output yet. Run it first, then connect the result";
    for (auto &id : assets)
        if (auto a = v.artifactAt.find(id); a != v.artifactAt.end())
        {
            auto more = project_choices(s, v, a->second, j->second, why);
            if (assets.size() > 1)
                for (auto &c : more)
                    c.label = std::string(ueng_cstr(s.projectGraph["artifacts"][a->second], "name")) + "  " + c.label;
            out.insert(out.end(), std::make_move_iterator(more.begin()), std::make_move_iterator(more.end()));
        }
    return out;
}
// A wire pulled back from a tool looks for assets; every other wire looks for a tool.
bool project_pick_assets(const ProjectUi &v)
{
    return v.wireBack && v.wireFrom.starts_with("j:");
}

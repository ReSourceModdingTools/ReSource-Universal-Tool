// ReLocalize: load, compare, merge, edit and check localization (brand/module_layouts/relocalize_d.html).
// Back end: universal_relocalize.py through universal_worker.py relocalize (docs/RELOCALIZE.md). Statuses, filters,
// issue categories, colours, layout and the suggested output path come from modules/ReLocalize/relocalize/relocalize-ui.json;
// languages, columns and every value come from the back end. The session is kept in universal-settings.json
// under "relocalize" (a key settings() leaves alone).
namespace reloc_ui
{
using ui::Tone;

// ---------------------------------------------------------------- data file
struct StatusDef
{
    std::string id, label, filter;
    int priority = 0;
    Tone chip = Tone::Neutral;
    ImU32 text = 0, fill = 0;
};
struct IssueDef
{
    std::string id, status, show, label, scope, text, textAll;
    ImU32 color = 0, blocked = 0;
};
struct Config
{
    std::map<std::string, float> layout, fonts;
    std::map<std::string, ImU32> colors;
    std::map<std::string, std::string> text, encodings, newlines;
    std::map<std::string, std::pair<std::string, float>> icons; // name -> SVG path data, stroke width
    std::string outputPath, installable, notInstallable, error;
    std::vector<StatusDef> statuses;
    std::vector<IssueDef> issues;
};
// "#rrggbb" or "#rrggbbaa"; anything else is 0 (the caller's fallback applies).
ImU32 rgba(const std::string &c)
{
    if ((c.size() != 7 && c.size() != 9) || c[0] != '#')
        return 0;
    const auto n = std::strtoull(c.c_str() + 1, nullptr, 16);
    const unsigned a = c.size() == 9 ? unsigned(n & 255) : 255u, rgb = unsigned(c.size() == 9 ? n >> 8 : n);
    return IM_COL32((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, a);
}
Tone tone_named(const std::string &name)
{
    return name == "err" ? Tone::Err : name == "warn" ? Tone::Warn : name == "ok" ? Tone::Ok
           : name == "accent" ? Tone::Accent : name == "dim" ? Tone::Dim : Tone::Neutral;
}
const Config &cfg()
{
    static Config c = [] {
        Config c;
        const auto file = root() / "modules/ReLocalize/relocalize/relocalize-ui.json";
        J d;
        try
        {
            d.Parse(read(file).c_str());
        }
        catch (const std::exception &e)
        {
            c.error = e.what();
            return c;
        }
        if (d.HasParseError() || !d.IsObject())
        {
            c.error = "This file cannot be read: " + path_text(file, false);
            return c;
        }
        auto numbers = [&](const char *name, std::map<std::string, float> &out) {
            if (d.HasMember(name) && d[name].IsObject())
                for (auto &m : d[name].GetObj())
                    if (m.value.IsNumber())
                        out[m.name.GetString()] = float(m.value.GetDouble());
        };
        auto texts = [&](const char *name, std::map<std::string, std::string> &out) {
            if (d.HasMember(name) && d[name].IsObject())
                for (auto &m : d[name].GetObj())
                    if (m.value.IsString())
                        out[m.name.GetString()] = m.value.GetString();
        };
        numbers("layout", c.layout);
        numbers("fonts", c.fonts);
        std::map<std::string, std::string> colors;
        texts("colors", colors);
        for (const auto &[k, v] : colors)
            c.colors[k] = rgba(v);
        texts("text", c.text);
        texts("encoding_names", c.encodings);
        texts("newline_names", c.newlines);
        if (d.HasMember("icons") && d["icons"].IsObject())
            for (auto &m : d["icons"].GetObj())
                if (m.value.IsObject() && m.value.HasMember("path"))
                    c.icons[m.name.GetString()] = {str(m.value, "path"),
                                                   m.value.HasMember("stroke") && m.value["stroke"].IsNumber()
                                                       ? float(m.value["stroke"].GetDouble())
                                                       : 1.f};
        c.outputPath = str(d, "output_path");
        if (d.HasMember("output_states") && d["output_states"].IsObject())
        {
            c.installable = str(d["output_states"], "installable");
            c.notInstallable = str(d["output_states"], "not_installable");
        }
        if (d.HasMember("statuses") && d["statuses"].IsArray())
            for (auto &v : d["statuses"].GetArray())
            {
                StatusDef s{str(v, "id"), str(v, "label"), str(v, "filter")};
                s.priority = v.HasMember("priority") && v["priority"].IsInt() ? v["priority"].GetInt() : 0;
                s.chip = tone_named(str(v, "chip"));
                s.text = rgba(str(v, "text"));
                s.fill = rgba(str(v, "fill"));
                c.statuses.push_back(s);
            }
        if (d.HasMember("issues") && d["issues"].IsArray())
            for (auto &v : d["issues"].GetArray())
            {
                IssueDef i{str(v, "id"), str(v, "status"), str(v, "show"), str(v, "label"), str(v, "scope"),
                           str(v, "text"), str(v, "text_all")};
                i.color = rgba(str(v, "color"));
                i.blocked = v.HasMember("color_blocked") ? rgba(str(v, "color_blocked")) : i.color;
                c.issues.push_back(i);
            }
        return c;
    }();
    return c;
}
float sc()
{
    return ui::met().scale;
}
// Layout values are pixels at scale 1; a value missing from the data file falls back to a share of the space.
float lay(const char *key, float share_of)
{
    const auto &l = cfg().layout;
    const auto it = l.find(key);
    return it != l.end() ? std::round(it->second * sc()) : share_of;
}
// Colour from the data file, else the kit token given.
ImU32 col(const char *key, ImU32 fallback)
{
    const auto it = cfg().colors.find(key);
    return it != cfg().colors.end() && it->second ? it->second : fallback;
}
ImVec4 col4(const char *key, ImU32 fallback)
{
    return ImGui::ColorConvertU32ToFloat4(col(key, fallback));
}
// Text from the data file with {placeholders} filled, else the fallback text.
std::string fill(const std::string &pattern, const std::map<std::string, std::string> &values);
std::string say(const char *key, const std::string &fallback, const std::map<std::string, std::string> &values = {})
{
    const auto it = cfg().text.find(key);
    return fill(it != cfg().text.end() ? it->second : fallback, values);
}
std::string named(const std::map<std::string, std::string> &names, const std::string &id)
{
    const auto it = names.find(id);
    return it != names.end() ? it->second : id;
}
// Fonts: the kit faces at the sizes the data file gives; a missing size uses the kit size of that face.
enum class Face
{
    Regular,
    Semibold,
    Mono,
    Brand
};
ImFont *face_font(Face f)
{
    if (f == Face::Brand)
        return ui::role_font(ui::FontRole::Brand);
    if (f == Face::Regular)
        return ImGui::GetIO().FontDefault ? ImGui::GetIO().FontDefault : ImGui::GetFont();
    f == Face::Mono ? ui::push_font_mono() : ui::push_font_semibold();
    ImFont *font = ImGui::GetFont();
    ui::pop_font();
    return font;
}
void push(Face f, const char *size)
{
    const auto &m = ui::met();
    const auto it = cfg().fonts.find(size);
    const float px = it != cfg().fonts.end() ? it->second * sc() : f == Face::Mono ? m.type_small : m.type_body;
    ImGui::PushFont(face_font(f), px);
}
void pop()
{
    ImGui::PopFont();
}
int status_index(std::string_view id)
{
    const auto &st = cfg().statuses;
    for (std::size_t i = 0; i < st.size(); ++i)
        if (st[i].id == id)
            return int(i);
    return -1;
}
const IssueDef *issue_def(std::string_view id)
{
    for (const auto &d : cfg().issues)
        if (d.id == id)
            return &d;
    return nullptr;
}
std::string fill(const std::string &pattern, const std::map<std::string, std::string> &values)
{
    std::string out;
    for (std::size_t i = 0; i < pattern.size();)
    {
        const auto close = pattern[i] == '{' ? pattern.find('}', i) : std::string::npos;
        if (close != std::string::npos)
            if (const auto it = values.find(pattern.substr(i + 1, close - i - 1)); it != values.end())
            {
                out += it->second;
                i = close + 1;
                continue;
            }
        out += pattern[i++];
    }
    return out;
}

// ---------------------------------------------------------------- back-end model
struct Src
{
    std::string label, format, keyKind, language, family, encoding, newline;
    bool bom = false;
    int entries = 0;
    std::vector<std::pair<std::string, std::string>> duplicates; // key, lines
};
struct Hit
{
    int src;
    std::string value;
    int line;
};
struct Conflict
{
    struct Value
    {
        std::string source, value;
        int line;
    };
    std::string key, chosen, value, how;
    std::vector<Value> values;
};
struct Ref
{
    std::string token, file;
    int line;
};
struct Glyph
{
    std::string codepoint, character, name;
    std::vector<std::string> keys;
};
struct Compared
{
    int referenceCount = 0, count = 0;
    std::vector<std::string> missing, extra, untranslated;
};
struct Output
{
    std::string path, format, encoding, newline, blocker;
    bool bom = false, installable = false;
};
struct Model
{
    std::vector<Src> sources;
    bool hashSpace = false;
    std::map<std::string, std::map<std::string, std::vector<Hit>>> langs; // language -> canon -> hits in load order
    std::map<std::string, std::string> display;                           // canon -> shown key
    std::string reference;
    std::map<std::string, Compared> compare;
    int referenced = -1;
    std::map<std::string, std::vector<Ref>> unresolved;
    std::vector<std::pair<std::string, int>> fonts;
    std::map<std::string, int> scanCounts, fontCounts; // given --scan / --font path -> references / codepoints
    std::map<std::string, std::vector<Glyph>> glyphs;
    std::string mergeLanguage;
    std::vector<Conflict> conflicts;
    bool checked = false;
};
struct Step
{
    std::string name;
    std::vector<std::string> args;
    int code = -1; // -1 not reached, -2 the worker could not start
    std::string out, error;
};
struct Job
{
    std::vector<Step> steps;
    std::vector<fs::path> temp;
    fs::path stage;  // merge output that the next edit step reads
    fs::path target; // final output of a write
    std::pair<std::string, std::string> written; // language and the choices and edits a write puts in the file
};
struct Row
{
    std::string canon;
    unsigned statuses = 0;
};
struct Issue
{
    const IssueDef *def;
    std::string scope, text, language, canon;
    ImU32 color = 0;
};
struct LogLine
{
    std::string kind, text;
};
struct Ui
{
    bool restored = false;
    std::vector<std::string> paths, scans, fonts;
    std::string reference, language, out;
    int prefer = 0; // 0 last wins, 1 first wins
    std::map<std::string, std::pair<std::string, std::string>> picks; // canon -> shown key, source label
    std::map<std::string, std::pair<std::string, std::string>> sets;  // canon -> shown key, value
    std::map<std::string, std::string> removes;                       // canon -> shown key
    // Choices and edits of the languages not selected right now, kept until written or the sources change.
    struct Edits
    {
        std::map<std::string, std::pair<std::string, std::string>> picks, sets;
        std::map<std::string, std::string> removes;
    };
    std::map<std::string, Edits> stash;
    std::map<std::string, std::string> written; // language -> its choices and edits as last written to a file
    Model m;
    std::future<Job> job;
    unsigned pending = 0, running = 0;
    bool writeQueued = false, writeMerged = false;
    std::vector<Output> outputs;
    std::vector<LogLine> log;
    std::vector<std::string> warnings, errors;
    std::vector<Row> rows;
    std::vector<int> visible;
    std::vector<Issue> issues;
    bool rowsDirty = true;
    std::string selected, editText, editKey;
    int filter = -1; // status index, -1 all
    char search[256]{};
    std::string searchKey;
    ui::ListView list;
    bool placeList = false; // the rows were refiltered and the list has not been placed yet
    int tab = 0;
    float headRightW = 0;  // width of the header's right group, measured last frame
    bool scrollToSelected = false;
};
Ui &view()
{
    static Ui u;
    return u;
}
enum : unsigned
{
    RunLoad = 1,
    RunCheck = 2,
    RunMerge = 4
};

// ---------------------------------------------------------------- keys (same rules as universal_relocalize.py)
std::string lower(std::string s)
{
    for (auto &c : s)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
std::string hex16(std::uint64_t v)
{
    char b[17];
    std::snprintf(b, sizeof(b), "%016llx", static_cast<unsigned long long>(v));
    return b;
}
bool is_hash(const std::string &k)
{
    return k.size() == 16 && std::all_of(k.begin(), k.end(), [](char c) { return std::isxdigit(static_cast<unsigned char>(c)); });
}
std::string canon_of(const Model &m, const std::string &key, const std::string &cond, bool hashKind)
{
    std::string base;
    if (!m.hashSpace)
        base = lower(key);
    else if (hashKind)
        base = lower(key);
    else
        base = hex16(rsr::string_to_guid(key));
    return cond.empty() ? base : base + ' ' + lower(cond);
}
// A key as the back end shows it ("TOKEN", "TOKEN [$X360]" or a LOCL hash) to its row key.
std::string canon_shown(const Model &m, const std::string &shown)
{
    const auto space = shown.find(' ');
    const auto key = shown.substr(0, space);
    const auto cond = space == std::string::npos ? std::string() : shown.substr(space + 1);
    return canon_of(m, key, cond, m.hashSpace && is_hash(lower(key)));
}
const std::string &shown(const Model &m, const std::string &canon)
{
    const auto it = m.display.find(canon);
    return it != m.display.end() ? it->second : canon;
}
std::string file_name(const std::string &label)
{
    const auto cut = label.find("::");
    if (cut != std::string::npos)
        return label.substr(cut + 2);
    return path_text(fs::path(path_utf8(label)).filename(), false);
}

// ---------------------------------------------------------------- settings
fs::path settings_file()
{
    return rsr::workspace_root() / "universal-settings.json";
}
/* Tutorials (app/tutorials/tut_relocalize.cpp): while the practice files are open, the stored session stays the user's.
   The files in use before, with their unwritten edits, come back when the tutorial ends. */
struct TutorialSession
{
    bool practice = false;            // the practice files are open
    std::optional<std::string> files; // practice files to open once the running job has ended
    bool restore = false;             // put the user's own session back once the running job has ended
};
TutorialSession &tutorial_session()
{
    static TutorialSession t;
    return t;
}
void save_session(const Ui &u)
{
    if (tutorial_session().practice)
        return;
    std::scoped_lock lock(rsr::user_settings_mutex);
    J d;
    try
    {
        if (fs::exists(settings_file()))
            d.Parse(read(settings_file()).c_str());
    }
    catch (const std::exception &)
    {
        return; // never replace a settings file that could not be read
    }
    if (d.HasParseError() || !d.IsObject())
        d.SetObject();
    auto &a = d.GetAllocator();
    V o(rapidjson::kObjectType);
    auto list = [&](const char *name, const std::vector<std::string> &items) {
        V arr(rapidjson::kArrayType);
        for (const auto &p : items)
            arr.PushBack(V(p.c_str(), a), a);
        o.AddMember(V(name, a), arr, a);
    };
    list("sources", u.paths);
    list("scan", u.scans);
    list("fonts", u.fonts);
    o.AddMember("reference", V(u.reference.c_str(), a), a);
    o.AddMember("language", V(u.language.c_str(), a), a);
    o.AddMember("prefer", V(rapidjson::StringRef(u.prefer ? "first" : "last")), a);
    d.RemoveMember("relocalize");
    d.AddMember("relocalize", o, a);
    try
    {
        write(settings_file(), json(d));
    }
    catch (const std::exception &)
    {
    }
}
void restore_session(Ui &u)
{
    u.restored = true;
    J d;
    try
    {
        if (!fs::exists(settings_file()))
            return;
        d.Parse(read(settings_file()).c_str());
    }
    catch (const std::exception &)
    {
        return;
    }
    if (d.HasParseError() || !d.IsObject() || !d.HasMember("relocalize") || !d["relocalize"].IsObject())
        return;
    const auto &o = d["relocalize"];
    auto list = [&](const char *name, std::vector<std::string> &items) {
        if (o.HasMember(name) && o[name].IsArray())
            for (auto &v : o[name].GetArray())
                if (v.IsString())
                    items.push_back(v.GetString());
    };
    list("sources", u.paths);
    list("scan", u.scans);
    list("fonts", u.fonts);
    u.reference = str(o, "reference");
    u.language = str(o, "language");
    u.prefer = str(o, "prefer") == "first";
}

// ---------------------------------------------------------------- jobs
fs::path temp_json(Job &j, const std::string &text)
{
    static std::atomic<unsigned> n{0};
    const auto dir = fs::temp_directory_path() / "ReSource" / "relocalize";
    fs::create_directories(dir);
    const auto p = dir / (std::to_string(GetCurrentProcessId()) + "-" + std::to_string(++n) + ".json");
    write(p, text);
    j.temp.push_back(p);
    return p;
}
std::vector<std::string> with_paths(std::vector<std::string> head, const std::vector<std::string> &paths)
{
    head.insert(head.end(), paths.begin(), paths.end());
    return head;
}
template <class Choices> std::string resolutions_json(const Choices &u)
{
    J d(rapidjson::kObjectType);
    auto &a = d.GetAllocator();
    for (const auto &[canon, pick] : u.picks)
    {
        V item(rapidjson::kObjectType);
        item.AddMember("source", V(pick.second.c_str(), a), a);
        d.AddMember(V(pick.first.c_str(), a), item, a);
    }
    return json(d);
}
template <class Changes> std::string edits_json(const Changes &u)
{
    J d(rapidjson::kObjectType);
    auto &a = d.GetAllocator();
    V set(rapidjson::kObjectType), remove(rapidjson::kArrayType);
    for (const auto &[canon, kv] : u.sets)
        if (!u.removes.count(canon))
            set.AddMember(V(kv.first.c_str(), a), V(kv.second.c_str(), a), a);
    for (const auto &[canon, key] : u.removes)
        remove.PushBack(V(key.c_str(), a), a);
    d.AddMember("set", set, a);
    d.AddMember("remove", remove, a);
    return json(d);
}
// The choices and edits of the language on screen (Ui) or of another one (Ui::Edits) that no written file holds.
template <class Changes> bool unwritten(const Ui &u, const std::string &language, const Changes &c)
{
    if (c.picks.empty() && c.sets.empty() && c.removes.empty())
        return false;
    const auto it = u.written.find(language);
    return it == u.written.end() || it->second != resolutions_json(c) + edits_json(c);
}
void merge_args(Ui &u, Job &j, std::vector<std::string> &args)
{
    args = with_paths({"relocalize", "merge"}, u.paths);
    args.insert(args.end(), {"--language", u.language, "--prefer", u.prefer ? "first" : "last"});
    if (!u.picks.empty())
        args.insert(args.end(), {"--resolutions", path_text(temp_json(j, resolutions_json(u)), false)});
}
Job run(Job j, std::string python)
{
    for (auto &step : j.steps)
    {
        if (step.name == "edit" && !j.stage.empty())
            step.args[2] = path_text(j.stage, false);
        try
        {
            step.code = process(step.args, python, &step.out, nullptr);
        }
        catch (const std::exception &e)
        {
            step.code = -2;
            step.error = e.what();
        }
        if (step.code != 0)
            break;
    }
    std::error_code ec;
    for (const auto &p : j.temp)
        fs::remove(p, ec);
    if (!j.stage.empty())
        fs::remove(j.stage, ec);
    return j;
}
void start(Ui &u, State &s, unsigned what)
{
    if (u.job.valid())
    {
        u.pending |= what;
        return;
    }
    Job j;
    if (u.paths.empty())
    {
        u.m = {};
        u.rowsDirty = true;
        return;
    }
    if (what & RunLoad)
        j.steps.push_back({"load", with_paths({"relocalize", "load"}, u.paths)});
    if (what & RunCheck)
    {
        auto args = with_paths({"relocalize", "check"}, u.paths);
        if (!u.reference.empty())
            args.insert(args.end(), {"--reference", u.reference});
        if (!u.scans.empty())
        {
            args.push_back("--scan");
            args.insert(args.end(), u.scans.begin(), u.scans.end());
        }
        if (!u.fonts.empty())
        {
            args.push_back("--font");
            args.insert(args.end(), u.fonts.begin(), u.fonts.end());
        }
        j.steps.push_back({"check", args});
    }
    if ((what & RunMerge) && !u.language.empty())
    {
        Step st{"merge"};
        merge_args(u, j, st.args);
        j.steps.push_back(st);
    }
    if (what & RunLoad)
        j.steps.front().args.push_back("--entries");
    if (j.steps.empty())
        return;
    for (const auto &st : j.steps)
        u.log.push_back({"run", "relocalize " + st.args[1]});
    u.running = what;
    u.job = std::async(std::launch::async, run, std::move(j), s.python);
}
// Writes the selected language to the new file: merge (conflict choices kept) then the pending edits.
// Files are only written under a new name, so a name in use gets the next free number.
fs::path free_output(const fs::path &wanted)
{
    auto free = wanted;
    std::error_code ec;
    for (int n = 2; fs::exists(free, ec); ++n)
        free = wanted.parent_path() / (wanted.stem().native() + L"_" + std::to_wstring(n) + wanted.extension().native());
    return free;
}
void start_write(Ui &u, State &s, bool withEdits)
{
    if (u.job.valid() || u.language.empty() || u.out.empty())
        return;
    Job j;
    j.target = free_output(fs::path(path_utf8(u.out)));
    const auto target = path_text(j.target, false);
    const bool edits = withEdits && (!u.sets.empty() || !u.removes.empty());
    if (withEdits)
        j.written = {u.language, resolutions_json(u) + edits_json(u)};
    Step merge{"merge-write"};
    merge_args(u, j, merge.args);
    if (edits)
    {
        const auto dir = fs::temp_directory_path() / "ReSource" / "relocalize";
        fs::create_directories(dir);
        j.stage = dir / (std::to_string(GetCurrentProcessId()) + "-stage" + j.target.extension().string());
        std::error_code ec;
        fs::remove(j.stage, ec);
        merge.args.insert(merge.args.end(), {"--out", path_text(j.stage, false)});
        j.steps.push_back(merge);
        const auto spec = temp_json(j, edits_json(u));
        j.steps.push_back({"edit",
                           {"relocalize", "edit", "", "--edits", path_text(spec, false), "--out", target}});
    }
    else
    {
        merge.args.insert(merge.args.end(), {"--out", target});
        j.steps.push_back(merge);
    }
    for (const auto &st : j.steps)
        u.log.push_back({"run", "relocalize " + st.args[1]});
    u.running = 0;
    u.job = std::async(std::launch::async, run, std::move(j), s.python);
}

// ---------------------------------------------------------------- results
J parse_result(const std::string &out)
{
    J d;
    // The worker prints 1 JSON object line; other lines (Python notices) are skipped, the last object wins.
    for (std::size_t at = 0; at < out.size();)
    {
        auto end = out.find('\n', at);
        if (end == std::string::npos)
            end = out.size();
        if (out[at] == '{')
        {
            J line;
            line.Parse(out.c_str() + at, end - at);
            if (!line.HasParseError() && line.IsObject())
                d.Swap(line);
        }
        at = end + 1;
    }
    if (!d.IsObject())
        d.SetObject();
    return d;
}
std::vector<std::string> strings(const V &v, const char *key)
{
    std::vector<std::string> out;
    if (v.IsObject() && v.HasMember(key) && v[key].IsArray())
        for (auto &x : v[key].GetArray())
            if (x.IsString())
                out.push_back(x.GetString());
    return out;
}
int integer(const V &v, const char *key, int fallback = 0)
{
    return v.IsObject() && v.HasMember(key) && v[key].IsInt() ? v[key].GetInt() : fallback;
}
void take_sources(Model &m, const V &d)
{
    m.sources.clear();
    if (!d.HasMember("sources") || !d["sources"].IsArray())
        return;
    for (auto &v : d["sources"].GetArray())
    {
        Src s{str(v, "path"), str(v, "format"), str(v, "key_kind"), str(v, "language"), str(v, "family"),
              str(v, "encoding"), str(v, "newline")};
        s.bom = v.HasMember("bom") && v["bom"].IsBool() && v["bom"].GetBool();
        s.entries = integer(v, "entries");
        if (v.HasMember("duplicates") && v["duplicates"].IsArray())
            for (auto &dup : v["duplicates"].GetArray())
            {
                std::string lines;
                if (dup.HasMember("lines") && dup["lines"].IsArray())
                    for (auto &l : dup["lines"].GetArray())
                        if (l.IsInt())
                            lines += (lines.empty() ? "" : " and ") + std::to_string(l.GetInt());
                s.duplicates.push_back({str(dup, "key"), lines});
            }
        m.sources.push_back(std::move(s));
    }
    m.hashSpace = std::any_of(m.sources.begin(), m.sources.end(), [](const Src &s) { return s.keyKind == "hash"; });
}
void take_load(Model &m, const J &d)
{
    take_sources(m, d);
    m.langs.clear();
    m.display.clear();
    std::map<std::string, int> index;
    for (std::size_t i = 0; i < m.sources.size(); ++i)
        index[m.sources[i].label] = int(i);
    if (!d.HasMember("entries") || !d["entries"].IsArray())
        return;
    std::map<std::string, std::string> names; // hash -> token name from token files
    for (auto &v : d["entries"].GetArray())
    {
        const auto it = index.find(str(v, "source"));
        if (it == index.end())
            continue;
        const auto key = str(v, "key");
        // `[english]TOKEN` shadow lines are kept by the writer but are not tokens.
        if (key.empty() || key.front() == '[')
            continue;
        const auto &src = m.sources[it->second];
        const bool hashKind = src.keyKind == "hash";
        const auto cond = str(v, "conditional");
        const auto canon = canon_of(m, key, cond, hashKind);
        m.langs[src.language][canon].push_back({it->second, str(v, "value"), integer(v, "line")});
        if (!hashKind)
            m.display[canon] = key + (cond.empty() ? "" : " " + cond);
        else
            m.display.emplace(canon, key + (cond.empty() ? "" : " " + cond));
    }
}
void take_check(Ui &u, const J &d)
{
    auto &m = u.m;
    m.checked = true;
    m.compare.clear();
    m.unresolved.clear();
    m.glyphs.clear();
    m.fonts.clear();
    m.scanCounts.clear();
    m.fontCounts.clear();
    m.referenced = integer(d, "referenced", -1);
    if (d.HasMember("scans") && d["scans"].IsArray())
        for (auto &v : d["scans"].GetArray())
            m.scanCounts[str(v, "path")] = integer(v, "references");
    if (d.HasMember("font_inputs") && d["font_inputs"].IsArray())
        for (auto &v : d["font_inputs"].GetArray())
            m.fontCounts[str(v, "path")] = integer(v, "codepoints");
    m.reference.clear();
    if (d.HasMember("compare") && d["compare"].IsArray())
        for (auto &v : d["compare"].GetArray())
        {
            m.reference = str(v, "reference");
            if (str(v, "language").empty())
                continue;
            Compared c{integer(v, "reference_count"), integer(v, "count"), strings(v, "missing"), strings(v, "extra"),
                       strings(v, "untranslated")};
            m.compare[str(v, "language")] = std::move(c);
        }
    if (m.reference.empty())
        m.reference = !u.reference.empty() ? u.reference : (m.langs.size() == 1 ? m.langs.begin()->first : "");
    if (d.HasMember("references") && d["references"].IsArray())
        for (auto &v : d["references"].GetArray())
        {
            auto &list = m.unresolved[str(v, "language")];
            if (v.HasMember("unresolved") && v["unresolved"].IsArray())
                for (auto &r : v["unresolved"].GetArray())
                {
                    Ref ref{str(r, "token"), "", 0};
                    if (r.HasMember("uses") && r["uses"].IsArray() && !r["uses"].Empty())
                    {
                        ref.file = str(r["uses"][0], "file");
                        ref.line = integer(r["uses"][0], "line");
                    }
                    list.push_back(ref);
                    m.display.emplace(canon_shown(m, ref.token), ref.token);
                }
        }
    if (d.HasMember("fonts") && d["fonts"].IsArray())
        for (auto &v : d["fonts"].GetArray())
            m.fonts.push_back({str(v, "font"), integer(v, "codepoints")});
    if (d.HasMember("glyphs") && d["glyphs"].IsArray())
        for (auto &v : d["glyphs"].GetArray())
        {
            auto &list = m.glyphs[str(v, "language")];
            if (v.HasMember("missing") && v["missing"].IsArray())
                for (auto &g : v["missing"].GetArray())
                    list.push_back({str(g, "codepoint"), str(g, "character"), str(g, "name"), strings(g, "keys")});
        }
}
void take_merge(Model &m, const J &d)
{
    m.conflicts.clear();
    m.mergeLanguage = str(d, "language");
    if (d.HasMember("conflicts") && d["conflicts"].IsArray())
        for (auto &v : d["conflicts"].GetArray())
        {
            Conflict c{str(v, "key"), str(v, "chosen"), str(v, "value"), str(v, "resolved_by")};
            if (v.HasMember("values") && v["values"].IsArray())
                for (auto &x : v["values"].GetArray())
                    c.values.push_back({str(x, "source"), str(x, "value"), integer(x, "line")});
            m.conflicts.push_back(std::move(c));
        }
}
void take_output(Ui &u, const J &d)
{
    if (!d.HasMember("output") || !d["output"].IsObject())
        return;
    const auto &o = d["output"];
    Output out{str(o, "path"), str(o, "format"), str(o, "encoding"), str(o, "newline"), str(o, "blocker")};
    out.bom = o.HasMember("bom") && o["bom"].IsBool() && o["bom"].GetBool();
    out.installable = o.HasMember("installable") && o["installable"].IsBool() && o["installable"].GetBool();
    u.outputs.push_back(out);
}
void pick_defaults(Ui &u);
void poll(Ui &u, State &s)
{
    if (!u.job.valid() || u.job.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return;
    auto j = u.job.get();
    const auto ran = u.running;
    u.running = 0;
    u.warnings.clear();
    u.errors.clear();
    for (auto &st : j.steps)
    {
        if (st.code == -2)
            u.errors.push_back(st.error), u.log.push_back({"error", st.error});
        if (st.code < 0)
            continue; // not reached after an earlier failure, or not started
        const auto d = parse_result(st.out);
        for (const auto &w : strings(d, "warnings"))
            u.warnings.push_back(w), u.log.push_back({"warning", w});
        for (const auto &e : strings(d, "errors"))
            u.errors.push_back(e), u.log.push_back({"error", e});
        if (st.code != 0 && !d.HasMember("errors"))
            u.log.push_back({"error", "The job \"" + st.args[1] + "\" stopped without saying why (code " + std::to_string(st.code) + "). Try it again."});
        if (st.code != 0)
            continue;
        if (st.name == "load")
            take_load(u.m, d);
        else if (st.name == "check")
            take_check(u, d);
        else if (st.name == "merge")
            take_merge(u.m, d);
        else if (st.name == "merge-write" || st.name == "edit")
        {
            if (st.name == "merge-write")
                take_merge(u.m, d);
            take_output(u, d);
            if (st.name == "edit" || j.steps.size() == 1)
            {
                u.tab = 1;
                if (!j.written.first.empty())
                    u.written[j.written.first] = j.written.second;
            }
        }
    }
    u.rowsDirty = true;
    if (ran & RunLoad)
    {
        pick_defaults(u);
        // The language is known only after the first load; its merge follows.
        const bool merged = std::any_of(j.steps.begin(), j.steps.end(), [](const Step &st) { return st.name == "merge"; });
        if (!u.language.empty() && u.m.mergeLanguage != u.language && !merged)
            u.pending |= RunMerge;
    }
    if (u.pending)
    {
        const auto next = u.pending;
        u.pending = 0;
        start(u, s, next);
    }
}

// ---------------------------------------------------------------- rows and issues
std::vector<std::string> languages(const Ui &u)
{
    std::vector<std::string> out;
    for (const auto &[lang, keys] : u.m.langs)
        out.push_back(lang);
    return out;
}
std::string suggested_output(const Ui &u)
{
    const auto &pattern = cfg().outputPath;
    if (pattern.empty())
        return {};
    for (const auto &s : u.m.sources)
        if (s.language == u.language && s.label.find("::") == std::string::npos)
        {
            const fs::path p(path_utf8(s.label));
            return path_text(fs::path(path_utf8(fill(pattern, {{"dir", path_text(p.parent_path(), false)},
                                                               {"family", s.family},
                                                               {"language", s.language},
                                                               {"stem", path_text(p.stem(), false)},
                                                               {"ext", path_text(p.extension(), false)}}))),
                             false);
        }
    return {};
}
void pick_defaults(Ui &u)
{
    const auto langs = languages(u);
    auto has = [&](const std::string &l) { return std::find(langs.begin(), langs.end(), l) != langs.end(); };
    if (!u.language.empty() && !has(u.language))
        u.language.clear();
    if (u.language.empty())
        for (const auto &l : langs)
            if (l != (u.reference.empty() ? u.m.reference : u.reference))
            {
                u.language = l;
                break;
            }
    if (u.language.empty() && !langs.empty())
        u.language = langs.front();
    if (u.out.empty())
        u.out = suggested_output(u);
}
const std::vector<Hit> *hits(const Ui &u, const std::string &lang, const std::string &canon)
{
    const auto l = u.m.langs.find(lang);
    if (l == u.m.langs.end())
        return nullptr;
    const auto k = l->second.find(canon);
    return k == l->second.end() ? nullptr : &k->second;
}
const Conflict *conflict(const Ui &u, const std::string &canon)
{
    if (u.m.mergeLanguage != u.language)
        return nullptr;
    for (const auto &c : u.m.conflicts)
        if (canon_shown(u.m, c.key) == canon)
            return &c;
    return nullptr;
}
// Merged value of a token in a language: conflict choice, then merge order, then the pending edit.
std::optional<std::string> value(const Ui &u, const std::string &lang, const std::string &canon, bool edits = true)
{
    if (lang == u.language && edits)
    {
        if (u.removes.count(canon))
            return std::nullopt;
        if (const auto e = u.sets.find(canon); e != u.sets.end())
            return e->second.second;
    }
    if (lang == u.language)
        if (const auto *c = conflict(u, canon))
            return c->value;
    const auto *h = hits(u, lang, canon);
    if (!h || h->empty())
        return std::nullopt;
    return u.prefer ? h->front().value : h->back().value;
}
std::string reference_language(const Ui &u)
{
    return !u.m.reference.empty() ? u.m.reference : u.reference;
}
void build_rows(Ui &u)
{
    // An edit can change the selected token's status or text; it stays listed where the user is working on it.
    for (const int i : u.visible)
        if (std::size_t(i) < u.rows.size() && u.rows[i].canon == u.selected)
        {
            u.list.hold(u.selected);
            break;
        }
    u.rows.clear();
    u.issues.clear();
    const auto ref = reference_language(u), lang = u.language;
    std::map<std::string, unsigned> rows;
    auto mark = [&](const std::string &canon, const char *id) {
        auto &bits = rows[canon];
        if (const int i = status_index(id); i >= 0)
            bits |= 1u << i;
    };
    auto add_all = [&](const std::string &l) {
        if (const auto it = u.m.langs.find(l); it != u.m.langs.end())
            for (const auto &[canon, h] : it->second)
                rows[canon];
    };
    add_all(ref);
    add_all(lang);
    const bool pair = !lang.empty() && !ref.empty() && lang != ref;
    if (pair)
    {
        for (auto &[canon, bits] : rows)
        {
            const bool inRef = hits(u, ref, canon), inLang = value(u, lang, canon).has_value();
            if (inRef && !inLang)
                mark(canon, "missing");
            if (!inRef && inLang)
                mark(canon, "extra");
        }
        if (const auto c = u.m.compare.find(lang); c != u.m.compare.end())
            for (const auto &k : c->second.untranslated)
                if (const auto canon = canon_shown(u.m, k); !u.sets.count(canon) && !u.removes.count(canon))
                    mark(canon, "untranslated");
    }
    if (u.m.mergeLanguage == lang)
        for (const auto &c : u.m.conflicts)
            mark(canon_shown(u.m, c.key), "conflict");
    if (const auto it = u.m.unresolved.find(lang); it != u.m.unresolved.end())
        for (const auto &r : it->second)
            mark(canon_shown(u.m, r.token), "unresolved");
    if (const auto it = u.m.glyphs.find(lang); it != u.m.glyphs.end())
        for (const auto &g : it->second)
            for (const auto &k : g.keys)
                mark(canon_shown(u.m, k), "glyph");
    for (const auto &[canon, kv] : u.sets)
        mark(canon, "edited");
    for (const auto &[canon, key] : u.removes)
        mark(canon, "edited");
    for (auto &[canon, bits] : rows)
    {
        if (!bits)
            mark(canon, "ok");
        u.rows.push_back({canon, rows[canon]});
    }

    // Issues, every language the back end reported on. A finding shared by every loaded language is 1 row
    // with the data file's "all" scope.
    const auto all = say("all_scope", "all");
    auto push = [&](const char *id, std::map<std::string, std::string> values, const std::string &language,
                    const std::string &canon, bool everyLanguage = false) {
        const auto *def = issue_def(id);
        if (!def)
            return;
        values.emplace("language", everyLanguage ? all : language);
        values.emplace("reference", ref);
        values.emplace("all", all);
        const auto &text = everyLanguage && !def->textAll.empty() ? def->textAll : def->text;
        u.issues.push_back({def, fill(def->scope, values), fill(text, values), everyLanguage ? "" : language, canon,
                            def->color});
    };
    const std::size_t languageCount = u.m.langs.size();
    for (const auto &c : u.m.conflicts)
    {
        std::string places;
        for (std::size_t i = 0; i < c.values.size(); ++i)
            places += (i ? (i + 1 == c.values.size() ? " and " : ", ") : "") + file_name(c.values[i].source) +
                      " line " + std::to_string(c.values[i].line);
        if (c.how == "prefer")
            push("conflict", {{"key", c.key}, {"places", places}}, u.m.mergeLanguage, canon_shown(u.m, c.key));
    }
    for (const auto &[l, c] : u.m.compare)
    {
        if (!c.missing.empty() || !c.untranslated.empty())
            push("missing",
                 {{"missing", std::to_string(c.missing.size())},
                  {"reference_count", std::to_string(c.referenceCount)},
                  {"untranslated", std::to_string(c.untranslated.size())}},
                 l, "");
        if (!c.extra.empty())
            push("extra", {{"extra", std::to_string(c.extra.size())}}, l, "");
    }
    {
        std::map<std::string, std::vector<std::string>> langsOf; // canon -> languages missing it
        std::map<std::string, const Ref *> first;
        for (const auto &[l, refs] : u.m.unresolved)
            for (const auto &r : refs)
            {
                const auto canon = canon_shown(u.m, r.token);
                langsOf[canon].push_back(l);
                first.emplace(canon, &r);
            }
        for (const auto &[canon, langs] : langsOf)
        {
            const auto &r = *first[canon];
            const std::map<std::string, std::string> v{{"key", r.token}, {"file", r.file}, {"line", std::to_string(r.line)}};
            if (languageCount > 1 && langs.size() == languageCount)
                push("reference", v, "", canon, true);
            else
                for (const auto &l : langs)
                    push("reference", v, l, canon);
        }
    }
    std::string fonts;
    for (const auto &f : u.fonts)
        fonts += (fonts.empty() ? "" : ", ") + f;
    {
        std::map<std::string, std::vector<std::pair<std::string, const Glyph *>>> byCodepoint;
        for (const auto &[l, list] : u.m.glyphs)
            for (const auto &g : list)
                byCodepoint[g.codepoint].push_back({l, &g});
        for (const auto &[cp, uses] : byCodepoint)
        {
            auto keys_of = [&](const Glyph &g) {
                std::string keys;
                for (const auto &k : g.keys)
                    keys += (keys.empty() ? "" : ", ") + k;
                return keys;
            };
            const bool every = languageCount > 1 && uses.size() == languageCount;
            for (const auto &[l, g] : uses)
            {
                push("glyph", {{"codepoint", g->codepoint}, {"name", g->name}, {"keys", keys_of(*g)}, {"fonts", fonts}},
                     l, g->keys.empty() ? "" : canon_shown(u.m, g->keys.front()), every);
                if (every)
                    break;
            }
        }
    }
    for (const auto &s : u.m.sources)
        for (const auto &[key, lines] : s.duplicates)
            push("duplicate", {{"key", key}, {"source", file_name(s.label)}, {"lines", lines}}, s.language,
                 canon_of(u.m, key, "", s.keyKind == "hash"));
    for (const auto &o : u.outputs)
    {
        std::string encoding = named(cfg().encodings, o.encoding);
        if (o.bom)
            encoding += ", " + say("bom", "BOM");
        if (!o.newline.empty())
            encoding += ", " + named(cfg().newlines, o.newline);
        push("output",
             {{"name", file_name(o.path)},
              {"path", o.path},
              {"encoding", encoding},
              {"state", o.installable ? cfg().installable : cfg().notInstallable}},
             "", "");
        if (!o.installable && !u.issues.empty() && u.issues.back().def->id == "output")
            u.issues.back().color = u.issues.back().def->blocked;
    }
    for (const auto &w : u.warnings)
        push("warning", {{"text", w}}, "", "");
    for (const auto &e : u.errors)
        push("error", {{"text", e}}, "", "");
    u.rowsDirty = false;
    u.searchKey = "\x01"; // refilter
}
int top_status(unsigned bits)
{
    const auto &st = cfg().statuses;
    int best = -1;
    for (std::size_t i = 0; i < st.size(); ++i)
        if ((bits >> i) & 1u)
            if (best < 0 || st[i].priority < st[best].priority)
                best = int(i);
    return best;
}
bool contains(const std::string &hay, const std::string &needle)
{
    return lower(hay).find(needle) != std::string::npos;
}
void refilter(Ui &u)
{
    const std::string key = std::to_string(u.filter) + "|" + u.search;
    if (key == u.searchKey)
        return;
    u.searchKey = key;
    u.list.show(key + "|" + u.language);
    u.placeList = true;
    u.visible.clear();
    const auto needle = lower(u.search);
    const auto ref = reference_language(u);
    for (std::size_t i = 0; i < u.rows.size(); ++i)
    {
        const auto &r = u.rows[i];
        bool matches = u.filter < 0 || ((r.statuses >> u.filter) & 1u);
        if (matches && !needle.empty())
        {
            const auto a = value(u, ref, r.canon), b = value(u, u.language, r.canon);
            matches = contains(shown(u.m, r.canon), needle) || (a && contains(*a, needle)) || (b && contains(*b, needle));
        }
        if (u.list.keep(r.canon, matches))
            u.visible.push_back(int(i));
    }
}
void select(Ui &u, const std::string &canon)
{
    u.selected = canon;
    u.editKey.clear();
    u.scrollToSelected = true;
}

// ---------------------------------------------------------------- edits
void set_language(Ui &u, State &s, const std::string &lang)
{
    if (lang == u.language)
        return;
    // The new-file path follows the language only while it is the suggested one.
    const bool suggested = u.out.empty() || u.out == suggested_output(u);
    u.stash[u.language] = {std::move(u.picks), std::move(u.sets), std::move(u.removes)};
    u.picks.clear();
    u.sets.clear();
    u.removes.clear();
    u.language = lang;
    if (auto it = u.stash.find(lang); it != u.stash.end())
    {
        u.picks = std::move(it->second.picks);
        u.sets = std::move(it->second.sets);
        u.removes = std::move(it->second.removes);
        u.stash.erase(it);
    }
    u.editKey.clear();
    if (suggested)
        u.out = suggested_output(u);
    u.rowsDirty = true;
    save_session(u);
    start(u, s, RunMerge);
}
void add_path(Ui &u, State &s, std::vector<std::string> &list, const std::string &p, unsigned what)
{
    if (p.empty() || std::find(list.begin(), list.end(), p) != list.end())
        return;
    list.push_back(p);
    save_session(u);
    start(u, s, what);
}
void remove_path(Ui &u, State &s, std::vector<std::string> &list, std::size_t i, unsigned what)
{
    list.erase(list.begin() + std::ptrdiff_t(i));
    save_session(u);
    start(u, s, what);
}
// File or folder, picked from a small menu under the button that opened it.
std::string pick_menu(const char *id)
{
    std::string picked;
    if (ImGui::BeginPopup(id))
    {
        if (ImGui::MenuItem("File"))
            picked = pick(false);
        if (ImGui::MenuItem("Folder"))
            picked = pick(true);
        ImGui::EndPopup();
    }
    return picked;
}

// ---------------------------------------------------------------- drawing helpers
// Stroked 20 x 20 SVG path from the data file (M L H V C Z, absolute or relative), centred in `size`.
void svg_icon(ImDrawList *d, const char *name, ImVec2 centre, float size, ImU32 color)
{
    const auto it = cfg().icons.find(name);
    if (it == cfg().icons.end())
        return;
    const auto &[path, stroke] = it->second;
    const float k = size / 20.f;
    const ImVec2 o{centre.x - size * .5f, centre.y - size * .5f};
    auto at = [&](float x, float y) { return ImVec2{o.x + x * k, o.y + y * k}; };
    float x = 0, y = 0, sx = 0, sy = 0;
    bool open = false;
    auto flush = [&](bool closed) {
        if (open)
            d->PathStroke(color, closed ? ImDrawFlags_Closed : ImDrawFlags_None, stroke * k);
        open = false;
    };
    const char *p = path.c_str();
    char cmd = 0;
    auto number = [&](float &v) {
        while (*p == ' ' || *p == ',')
            ++p;
        char *end = nullptr;
        v = std::strtof(p, &end);
        const bool ok = end != p;
        p = end;
        return ok;
    };
    while (*p)
    {
        while (*p == ' ' || *p == ',')
            ++p;
        if (!*p)
            break;
        if (std::isalpha(static_cast<unsigned char>(*p)))
            cmd = *p++;
        const bool rel = std::islower(static_cast<unsigned char>(cmd));
        float a = 0, b = 0;
        switch (std::tolower(static_cast<unsigned char>(cmd)))
        {
        case 'm':
            if (!number(a) || !number(b))
                return;
            flush(false);
            x = rel ? x + a : a, y = rel ? y + b : b;
            sx = x, sy = y;
            d->PathLineTo(at(x, y));
            open = true;
            cmd = rel ? 'l' : 'L'; // further pairs are lines
            break;
        case 'l':
            if (!number(a) || !number(b))
                return;
            x = rel ? x + a : a, y = rel ? y + b : b;
            d->PathLineTo(at(x, y));
            break;
        case 'h':
            if (!number(a))
                return;
            x = rel ? x + a : a;
            d->PathLineTo(at(x, y));
            break;
        case 'v':
            if (!number(a))
                return;
            y = rel ? y + a : a;
            d->PathLineTo(at(x, y));
            break;
        case 'c':
        {
            float c[6];
            for (auto &v : c)
                if (!number(v))
                    return;
            if (rel)
                for (int i = 0; i < 6; i += 2)
                    c[i] += x, c[i + 1] += y;
            d->PathBezierCubicCurveTo(at(c[0], c[1]), at(c[2], c[3]), at(c[4], c[5]));
            x = c[4], y = c[5];
            break;
        }
        case 'z':
            x = sx, y = sy;
            flush(true);
            break;
        default:
            return; // unsupported command: stop rather than draw garbage
        }
    }
    flush(false);
}
// Text drawn with an ellipsis inside [a, b].
void ellipsis(ImDrawList *d, ImVec2 a, ImVec2 b, const std::string &text, ImU32 color)
{
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::RenderTextEllipsis(d, a, b, b.x, text.c_str(), text.c_str() + text.size(), nullptr);
    ImGui::PopStyleColor();
}
float line_h()
{
    return ImGui::GetFontSize() * 1.33f; // CSS "normal" line height of Segoe UI, as in the mockup
}
// Header button: .sec (panel fill, field border) or .primary (accent fill), icon then label.
bool button(const char *label, const char *icon, bool primary, bool enabled = true)
{
    auto *window = ImGui::GetCurrentWindow();
    const float h = lay("button_height", ui::met().button_h);
    const float pad = primary ? lay("primary_padding_x", ui::met().space_l) : lay("button_padding_x", ui::met().space_m);
    const float iconS = lay("icon_size", ImGui::GetFontSize()), gap = lay("icon_gap", ui::met().space_s);
    push(primary ? Face::Semibold : Face::Regular, "body");
    const char *end = ImGui::FindRenderedTextEnd(label);
    const auto ts = ImGui::CalcTextSize(label, end);
    const float w = pad * 2 + (icon ? iconS + gap : 0) + ts.x;
    const auto p = ImGui::GetCursorScreenPos();
    const ImRect bb(p, {p.x + w, p.y + h});
    ImGui::ItemSize(bb);
    const auto id = window->GetID(label);
    bool hit = false;
    if (ImGui::ItemAdd(bb, id))
    {
        bool hovered = false, held = false;
        hit = ImGui::ButtonBehavior(bb, id, &hovered, &held) && enabled;
        const auto &t = ui::tok();
        auto *d = window->DrawList;
        const ImU32 fill = primary ? col(hovered && enabled ? "primary_hover" : "primary", t.accent)
                                   : col(hovered && enabled ? "button_hover" : "button", t.panel);
        d->AddRectFilled(bb.Min, bb.Max, enabled ? fill : ui::with_alpha(fill, .5f), ui::met().radius_s);
        if (!primary)
            d->AddRect(bb.Min, bb.Max, col("field_border", t.line), ui::met().radius_s);
        const ImU32 fg = primary ? t.on_accent : t.text;
        const ImU32 ink = enabled ? fg : ui::with_alpha(fg, .45f);
        float x = bb.Min.x + pad;
        if (icon)
        {
            svg_icon(d, icon, {x + iconS * .5f, bb.GetCenter().y}, iconS, ink);
            x += iconS + gap;
        }
        d->AddText({x, bb.Min.y + (h - ts.y) * .5f}, ink, label, end);
    }
    pop();
    return hit;
}
// Small text button (.small): "Add", "Remove from <lang>", "Show".
bool small_button(const char *label, const char *colorKey, const char *fallbackFace = "small")
{
    push(Face::Regular, fallbackFace);
    ImGui::PushStyleColor(ImGuiCol_Text, col4(colorKey, ui::tok().dim));
    ImGui::PushStyleColor(ImGuiCol_Button, 0);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ui::tok().hover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ui::tok().hover);
    const bool hit = ImGui::Button(label);
    ImGui::PopStyleColor(4);
    pop();
    return hit;
}
float small_button_w(const char *label)
{
    push(Face::Regular, "small");
    const float w = ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2;
    pop();
    return w;
}
// "Add##rl-scan" -> "scan": what the tutorials call a small button.
std::string tutorial_action(const char *action)
{
    const std::string_view a(action), mark("##rl-");
    const auto at = a.find(mark);
    return std::string(at == a.npos ? a : a.substr(at + mark.size()));
}
// Section bar (.bar): title on the left, optional small button on the right, bottom line.
bool bar(const char *title, const char *action = nullptr)
{
    const auto &t = ui::tok();
    const auto p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x, h = lay("bar_height", ui::met().header_h);
    const float pad = lay("pane_padding", ui::met().pad);
    auto *d = ImGui::GetWindowDrawList();
    d->AddLine({p.x, p.y + h - 1}, {p.x + w, p.y + h - 1}, t.line);
    push(Face::Semibold, "bar");
    d->AddText({p.x + pad, p.y + (h - ImGui::GetFontSize()) * .5f}, col("bar_title", t.text), title);
    pop();
    bool hit = false;
    if (action)
    {
        const float bw = small_button_w(action);
        push(Face::Regular, "small");
        const float fh = ImGui::GetFrameHeight();
        pop();
        ImGui::SetCursorScreenPos({p.x + w - pad - bw + ImGui::GetStyle().FramePadding.x, p.y + (h - fh) * .5f});
        hit = small_button(action, "label");
        RSR_TUT_CONTROL_N("relocalize.small.", tutorial_action(action));
    }
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy({w, h});
    return hit;
}
// Section title (.title): 15 px semibold caps with an optional "Add" on the right.
bool title_row(const std::string &title, const char *action)
{
    const auto &t = ui::tok();
    ImGui::Dummy({0, lay("section_title_top", ui::met().space_m)});
    const auto p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x, pad = lay("pane_padding", ui::met().pad);
    push(Face::Regular, "small");
    const float h = action ? ImGui::GetFrameHeight() : 0;
    pop();
    push(Face::Semibold, "label");
    const float th = ImGui::GetFontSize();
    const float rowH = std::max(h, th);
    ImGui::GetWindowDrawList()->AddText({p.x + pad, p.y + (rowH - th) * .5f}, col("label", t.dim), title.c_str());
    pop();
    bool hit = false;
    if (action)
    {
        ImGui::SetCursorScreenPos({p.x + w - lay("title_action_inset", ui::met().space_s) - small_button_w(action), p.y});
        hit = small_button(action, "label");
        RSR_TUT_CONTROL_N("relocalize.small.", tutorial_action(action));
    }
    ImGui::SetCursorScreenPos({p.x, p.y + rowH});
    ImGui::Dummy({w, lay("section_title_bottom", ui::met().space_xs)});
    return hit;
}
void status_pill(ImDrawList *d, ImVec2 at, float rowH, int status)
{
    if (status < 0)
        return;
    const auto &st = cfg().statuses[status];
    push(Face::Regular, "status");
    const auto ts = ImGui::CalcTextSize(st.label.c_str());
    const float h = lay("status_height", ts.y + ui::met().space_xs), px = lay("status_padding_x", ui::met().space_s);
    const ImVec2 a{at.x, at.y + (rowH - h) * .5f}, b{a.x + ts.x + px * 2, a.y + h};
    d->AddRectFilled(a, b, st.fill, ui::met().radius_s);
    d->AddText({a.x + px, a.y + (h - ts.y) * .5f}, st.text, st.label.c_str());
    pop();
}
// How the text of a file is stored; the new file keeps it.
std::string stored_as(const std::string &encoding, bool bom, const std::string &newline)
{
    std::string t = named(cfg().encodings, encoding);
    if (bom)
        t += ", " + say("bom", "BOM");
    if (!newline.empty())
        t += ", " + named(cfg().newlines, newline);
    return t;
}
std::string source_detail(const Src &s)
{
    std::string t = s.language;
    if (!s.duplicates.empty())
        t += ", " + (s.duplicates.size() == 1 ? say("duplicate_one", "1 duplicate key")
                                              : say("duplicate_many", "{n} duplicate keys",
                                                    {{"n", std::to_string(s.duplicates.size())}}));
    return t;
}
// Field frame (.sel / textarea): bg fill, 1 px border, accent border while focused.
void field_style_push()
{
    const auto &t = ui::tok();
    ImGui::PushStyleColor(ImGuiCol_FrameBg, t.bg);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, t.bg);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, t.bg);
    ImGui::PushStyleColor(ImGuiCol_Border, col("field_border", t.line));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, ui::met().radius_s);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                        {lay("field_padding_x", ui::met().space_m), lay("field_padding_y", ui::met().space_s)});
}
void field_style_pop()
{
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(4);
}
void focus_border()
{
    if (ImGui::IsItemActive())
        ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ui::tok().accent,
                                            ui::met().radius_s);
}
// Header combo (.sel): current value and the mockup's chevron, the list of languages the back end reported.
std::string language_combo(const char *id, const std::string &current, const std::vector<std::string> &langs)
{
    std::string picked;
    push(Face::Regular, "body");
    const float iconS = lay("icon_size", ImGui::GetFontSize()), gap = lay("icon_gap", ui::met().space_s);
    float textW = ImGui::CalcTextSize(current.c_str()).x;
    for (const auto &l : langs)
        textW = std::max(textW, ImGui::CalcTextSize(l.c_str()).x);
    field_style_push();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                        {lay("field_padding_x", ui::met().space_m), (lay("field_height", ui::met().control_h) - ImGui::GetFontSize()) * .5f});
    const float w = textW + gap + iconS + ImGui::GetStyle().FramePadding.x * 2;
    ImGui::SetNextItemWidth(w);
    const auto p = ImGui::GetCursorScreenPos();
    const bool open = ImGui::BeginCombo(id, current.c_str(), ImGuiComboFlags_NoArrowButton);
    const float h = ImGui::GetItemRectSize().y;
    svg_icon(ImGui::GetWindowDrawList(), "dropdown", {p.x + w - ImGui::GetStyle().FramePadding.x - iconS * .5f, p.y + h * .5f},
             iconS, ui::tok().text);
    if (open)
    {
        for (const auto &l : langs)
            if (ImGui::Selectable(l.c_str(), l == current))
                picked = l;
        ImGui::EndCombo();
    }
    ImGui::PopStyleVar();
    field_style_pop();
    pop();
    return picked;
}
void small_label(const char *text)
{
    push(Face::Regular, "small");
    const float fh = lay("button_height", ui::met().button_h);
    const auto p = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddText({p.x, p.y + (fh - ImGui::GetFontSize()) * .5f}, col("label", ui::tok().dim), text);
    ImGui::Dummy({ImGui::CalcTextSize(text).x, fh});
    pop();
}
void separator()
{
    const float h = lay("button_height", ui::met().button_h), sh = lay("header_separator_height", h * .6f);
    const auto p = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddRectFilled({p.x, p.y + (h - sh) * .5f}, {p.x + std::max(1.f, sc()), p.y + (h + sh) * .5f},
                                              col("separator", ui::tok().line));
    ImGui::Dummy({std::max(1.f, sc()), h});
}

// ---------------------------------------------------------------- header
void header(Ui &u, State &s)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    const float h = lay("header_height", m.header_h), gap = lay("header_gap", m.space_s);
    const float bh = lay("button_height", m.button_h);
    const auto p0 = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    auto *d = ImGui::GetWindowDrawList();
    d->AddRectFilled(p0, {p0.x + w, p0.y + h}, t.raised);
    d->AddLine({p0.x, p0.y + h - 1}, {p0.x + w, p0.y + h - 1}, col("header_border", t.line));
    const float y = p0.y + (h - bh) * .5f;
    ImGui::SetCursorScreenPos({p0.x + lay("header_padding", m.space_l), y});
    // Title (h1): Saira SemiBold at the data file's title size.
    push(Face::Brand, "title");
    {
        const auto p = ImGui::GetCursorScreenPos();
        const auto ts = ImGui::CalcTextSize("ReLocalize");
        d->AddText({p.x, p.y + (bh - ts.y) * .5f}, t.text, "ReLocalize");
        ImGui::Dummy({ts.x, bh});
    }
    pop();
    ImGui::SameLine(0, lay("header_title_gap", gap));
    if (button("Load", "load", false))
        ImGui::OpenPopup("##rl-load");
    RSR_TUT_TARGET("relocalize.load");
    add_path(u, s, u.paths, pick_menu("##rl-load"), RunLoad | RunCheck | RunMerge);
    ImGui::SameLine(0, gap);
    separator();
    ImGui::SameLine(0, gap);
    const auto langs = languages(u);
    small_label("Reference");
    ImGui::SameLine(0, gap);
    ImGui::SetCursorScreenPos({ImGui::GetCursorScreenPos().x, y + (bh - lay("field_height", m.control_h)) * .5f});
    if (const auto r = language_combo("##rl-ref", reference_language(u), langs); !r.empty() && r != u.reference)
    {
        u.reference = r;
        u.rowsDirty = true;
        save_session(u);
        start(u, s, RunCheck);
    }
    RSR_TUT_TARGET("relocalize.reference");
    ImGui::SameLine(0, gap);
    ImGui::SetCursorScreenPos({ImGui::GetCursorScreenPos().x, y});
    small_label("Language");
    ImGui::SameLine(0, gap);
    ImGui::SetCursorScreenPos({ImGui::GetCursorScreenPos().x, y + (bh - lay("field_height", m.control_h)) * .5f});
    if (const auto l = language_combo("##rl-lang", u.language, langs); !l.empty())
        set_language(u, s, l);
    RSR_TUT_TARGET("relocalize.language_box");
    ImGui::SameLine(0, gap);
    ImGui::SetCursorScreenPos({ImGui::GetCursorScreenPos().x, y});
    separator();
    ImGui::SameLine(0, gap);
    const bool busy = u.job.valid();
    if (button("Check", "check", false, !busy && !u.paths.empty()))
        start(u, s, RunLoad | RunCheck | RunMerge);
    RSR_TUT_CONTROL("relocalize.check");
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", busy              ? "Wait until the running work is done."
                                : u.paths.empty() ? "Load a language file first."
                                                  : "Load the files again and look for missing texts and conflicts.");
    ImGui::SameLine(0, gap);
    const bool canWrite = !busy && !u.language.empty() && !u.out.empty();
    if (button("Merge", "merge", false, canWrite))
        start_write(u, s, false);
    RSR_TUT_TARGET("relocalize.merge");
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", (busy               ? std::string("Wait until the running work is done.")
                                 : u.language.empty() ? "Load a language file first."
                                 : u.out.empty()      ? "Choose the new file on the right first."
                                                      : "Combine every " + u.language +
                                                            " source into the new file. Conflicts use the texts you "
                                                            "chose; edits are left out.")
                                    .c_str());

    // Right group, right-aligned by its width measured last frame: New file field, primary action.
    const float right = p0.x + w - lay("header_padding", m.space_l);
    ImGui::SameLine(0, gap);
    const float startX = std::max(ImGui::GetCursorScreenPos().x, right - u.headRightW);
    ImGui::SetCursorScreenPos({startX, y});
    small_label("New file");
    ImGui::SameLine(0, gap);
    {
        // .sel mono: path text and the folder icon inside 1 frame.
        const float fh = lay("field_height", m.control_h), fw = lay("output_field_width", w / 4);
        const float iconS = lay("icon_size", m.icon_button), padX = lay("field_padding_x", m.space_m);
        const ImVec2 a{ImGui::GetCursorScreenPos().x, y + (bh - fh) * .5f}, b{a.x + fw, a.y + fh};
        d->AddRectFilled(a, b, t.bg, m.radius_s);
        ImGui::SetCursorScreenPos(a);
        push(Face::Mono, "mono");
        ImGui::PushStyleColor(ImGuiCol_FrameBg, 0);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {padX, (fh - ImGui::GetFontSize()) * .5f});
        ImGui::SetNextItemWidth(fw - iconS - padX);
        ImGui::InputTextWithHint("##rl-out", "Choose a new file", &u.out);
        const bool active = ImGui::IsItemActive();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort) && !u.out.empty())
            ImGui::SetTooltip("%s", u.out.c_str());
        RSR_TUT_STRING("relocalize.out", &u.out);
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
        pop();
        d->AddRect(a, b, active ? t.accent : col("field_border", t.line), m.radius_s);
        ImGui::SetCursorScreenPos({b.x - padX - iconS, a.y});
        if (ImGui::InvisibleButton("##rl-out-pick", {iconS + padX, fh}))
            if (auto p = pick(false, true); !p.empty())
                u.out = p;
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
            ImGui::SetTooltip("Choose the new file");
        RSR_TUT_TARGET("relocalize.out_pick");
        svg_icon(d, "new_file", {b.x - padX - iconS * .5f, a.y + fh * .5f}, iconS,
                 ImGui::IsItemHovered() ? t.text : col("label", t.dim));
        ImGui::SetCursorScreenPos({b.x, y});
        ImGui::Dummy({0, bh});
    }
    ImGui::SameLine(0, gap);
    const bool edits = !u.sets.empty() || !u.removes.empty();
    if (button("Write file", "write", true, canWrite && (edits || !u.picks.empty())))
        start_write(u, s, true);
    RSR_TUT_TARGET("relocalize.write");
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", (busy                           ? std::string("Wait until the running work is done.")
                                 : u.language.empty()           ? "Load a language file first."
                                 : u.out.empty()                ? "Choose the new file first."
                                 : !edits && u.picks.empty()    ? "Change a text or choose a conflict text first."
                                                                : "Write " + u.language +
                                                                      " with your edits and chosen texts to the new "
                                                                      "file. A name in use gets a number.")
                                    .c_str());
    u.headRightW = ImGui::GetItemRectMax().x - startX;
    ImGui::SetCursorScreenPos(p0);
    ImGui::Dummy({w, h});
}

// ---------------------------------------------------------------- left: sources, languages, scans, fonts
// Rows of user paths (scan folders, fonts): mono path, count on the right; right-click removes.
// Returns the index the user removed, else -1.
int path_rows(const char *id, const std::vector<std::string> &list, const std::map<std::string, int> &counts,
              const char *countText)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    const float pad = lay("pane_padding", m.pad), h = lay("path_row_height", m.row_h);
    for (std::size_t i = 0; i < list.size(); ++i)
    {
        ImGui::PushID(id);
        ImGui::PushID(int(i));
        const auto p = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x;
        ImGui::InvisibleButton("##row", {w, h});
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
            ImGui::SetTooltip("%s", list[i].c_str());
        RSR_TUT_TARGET_N("relocalize.path.", file_name(list[i]));
        bool removed = false;
        if (ImGui::BeginPopupContextItem("##ctx"))
        {
            removed = ImGui::MenuItem("Remove");
            ImGui::EndPopup();
        }
        auto *d = ImGui::GetWindowDrawList();
        std::string tail;
        if (const auto c = counts.find(list[i]); c != counts.end())
            tail = say(countText, std::string("{n} ") + countText, {{"n", std::to_string(c->second)}});
        push(Face::Regular, "small");
        const float tw = tail.empty() ? 0 : ImGui::CalcTextSize(tail.c_str()).x;
        if (tw > 0)
            d->AddText({p.x + w - pad - tw, p.y + (h - ImGui::GetFontSize()) * .5f}, t.dim, tail.c_str());
        pop();
        push(Face::Mono, "mono");
        const float fy = p.y + (h - ImGui::GetFontSize()) * .5f;
        ellipsis(d, {p.x + pad, fy}, {p.x + w - pad - tw - (tw > 0 ? lay("header_gap", m.space_s) : 0), fy + ImGui::GetFontSize() * 1.4f},
                 list[i], col("code", t.text));
        pop();
        ImGui::PopID();
        ImGui::PopID();
        if (removed)
            return int(i);
    }
    return -1;
}
// A loaded source belongs to a user path when its label is that path or lies under it. Windows paths compare without
// regard to separator style or letter case, so a typed, pasted or picked form of the same path all match.
bool source_under(std::string_view label, std::string_view path)
{
    if (path.empty() || label.size() < path.size())
        return false;
    const auto same = [](char a, char b) {
        if (a == '/')
            a = '\\';
        if (b == '/')
            b = '\\';
        return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
    };
    for (std::size_t i = 0; i < path.size(); ++i)
        if (!same(label[i], path[i]))
            return false;
    const char last = path.back();
    return label.size() == path.size() || last == '/' || last == '\\' || label[path.size()] == '/' ||
           label[path.size()] == '\\' || label.compare(path.size(), 2, "::") == 0;
}
void sources_pane(Ui &u, State &s)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    const float pad = lay("pane_padding", m.pad);
    if (bar("SOURCES", "Add##rl-add"))
        ImGui::OpenPopup("##rl-add");
    add_path(u, s, u.paths, pick_menu("##rl-add"), RunLoad | RunCheck | RunMerge);
    ImGui::BeginChild("##rl-src-body", {0, 0}, 0, 0);
    RSR_TUT_TARGET_WINDOW("relocalize.sources");
    auto *d = ImGui::GetWindowDrawList();
    // Loaded sources, as the back end resolved them (folders expand to their files).
    for (std::size_t i = 0; i < u.m.sources.size(); ++i)
    {
        const auto &src = u.m.sources[i];
        ImGui::PushID(int(i));
        const auto p = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x, h = lay("source_row_height", m.row_h * 1.8f);
        const bool on = src.language == u.language;
        if (ImGui::InvisibleButton("##src", {w, h}))
            set_language(u, s, src.language);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
            ImGui::SetTooltip("%s\nStored as %s", src.label.c_str(),
                              stored_as(src.encoding, src.bom, src.newline).c_str());
        RSR_TUT_CONTROL_N("relocalize.source.", file_name(src.label));
        int remove = -1;
        if (ImGui::BeginPopupContextItem("##ctx"))
        {
            for (std::size_t k = 0; k < u.paths.size(); ++k)
                if (source_under(src.label, u.paths[k]) &&
                    ImGui::MenuItem(src.label.size() == u.paths[k].size() ? "Remove" : ("Remove " + u.paths[k]).c_str()))
                    remove = int(k);
            ImGui::EndPopup();
        }
        if (on)
        {
            d->AddRectFilled(p, {p.x + w, p.y + h}, col("selected_row", ui::with_alpha(t.accent, .18f)));
            d->AddRectFilled(p, {p.x + lay("selected_bar_width", 3 * sc()), p.y + h}, t.accent);
        }
        else if (ImGui::IsItemHovered())
            d->AddRectFilled(p, {p.x + w, p.y + h}, t.hover);
        d->AddLine({p.x, p.y + h - 1}, {p.x + w, p.y + h - 1}, t.line);
        // 2 lines: name (row size, semibold) and detail (small), centred in the row.
        push(Face::Semibold, "row");
        const float l1 = line_h();
        pop();
        push(Face::Regular, "small");
        const float l2 = line_h();
        pop();
        const float top = p.y + (h - l1 - lay("source_line_gap", m.space_xs) - l2) * .5f;
        const float iconS = lay("source_icon_size", l1), x = p.x + pad + iconS + lay("header_gap", m.space_s);
        svg_icon(d, "source", {p.x + pad + iconS * .5f, top + l1 * .5f}, iconS, col("source_icon", t.dim));
        push(Face::Regular, "small");
        const auto count = std::to_string(src.entries);
        const float cw = ImGui::CalcTextSize(count.c_str()).x;
        d->AddText({p.x + w - pad - cw, top + (l1 - ImGui::GetFontSize()) * .5f}, t.dim, count.c_str());
        ellipsis(d, {x, top + l1 + lay("source_line_gap", m.space_xs)}, {p.x + w - pad, p.y + h}, source_detail(src),
                 col("label", t.dim));
        pop();
        push(Face::Semibold, "row");
        ellipsis(d, {x, top + (l1 - ImGui::GetFontSize()) * .5f}, {p.x + w - pad - cw - lay("header_gap", m.space_s), top + l1},
                 file_name(src.label), t.text);
        pop();
        ImGui::PopID();
        if (remove >= 0)
        {
            remove_path(u, s, u.paths, std::size_t(remove), RunLoad | RunCheck | RunMerge);
            ImGui::EndChild();
            return;
        }
    }
    // Paths given by the user that produced no source yet (still loading, or not a language file).
    std::vector<std::string> pending;
    std::map<std::string, int> none;
    for (const auto &path : u.paths)
        if (std::none_of(u.m.sources.begin(), u.m.sources.end(),
                         [&](const Src &x) { return source_under(x.label, path); }))
            pending.push_back(path);
    if (const int gone = path_rows("pending", pending, none, ""); gone >= 0)
        if (const auto it = std::find(u.paths.begin(), u.paths.end(), pending[gone]); it != u.paths.end())
        {
            remove_path(u, s, u.paths, std::size_t(it - u.paths.begin()), RunLoad | RunCheck | RunMerge);
            ImGui::EndChild();
            return;
        }

    const auto ref = reference_language(u);
    if (!u.m.langs.empty())
    {
        std::string up = ref;
        for (auto &c : up)
            c = char(std::toupper(static_cast<unsigned char>(c)));
        title_row(say("languages_title", "LANGUAGES, AGAINST {reference}", {{"reference", up}}), nullptr);
        const float nameW = lay("language_name_width", ImGui::GetContentRegionAvail().x / 4);
        const float countW = lay("language_count_width", ImGui::GetContentRegionAvail().x / 6);
        const float gap = lay("header_gap", m.space_s);
        const auto refIt = u.m.langs.find(ref);
        const int refCount = refIt != u.m.langs.end() ? int(refIt->second.size()) : 0;
        const auto langsTop = ImGui::GetCursorScreenPos();
        for (const auto &[lang, keys] : u.m.langs)
        {
            ImGui::PushID(lang.c_str());
            const auto p = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x, h = lay("language_row_height", m.row_h);
            if (ImGui::InvisibleButton("##lang", {w, h}))
                set_language(u, s, lang);
            RSR_TUT_CONTROL_N("relocalize.language.", lang);
            if (ImGui::IsItemHovered())
                d->AddRectFilled(p, {p.x + w, p.y + h}, t.hover);
            int count = int(keys.size()), present = count;
            if (const auto c = u.m.compare.find(lang); c != u.m.compare.end())
            {
                count = c->second.count;
                present = c->second.referenceCount - int(c->second.missing.size());
            }
            const float fraction = refCount > 0 ? std::clamp(float(present) / float(refCount), 0.f, 1.f) : 1.f;
            push(Face::Semibold, "row");
            d->AddText({p.x + pad, p.y + (h - ImGui::GetFontSize()) * .5f},
                       lang == ref ? col("reference_language", t.accent) : t.text, lang.c_str());
            pop();
            const float mh = lay("meter_height", 6 * sc());
            const float bx = p.x + pad + nameW + gap, bw = std::max(0.f, w - pad * 2 - nameW - countW - gap * 2);
            const float by = p.y + (h - mh) * .5f;
            d->AddRectFilled({bx, by}, {bx + bw, by + mh}, col("meter_track", t.line), mh * .5f);
            d->AddRectFilled({bx, by}, {bx + bw * fraction, by + mh},
                             ui::tone_color(fraction >= 1.f ? Tone::Ok : Tone::Warn), mh * .5f);
            push(Face::Regular, "small");
            const auto n = std::to_string(count);
            d->AddText({p.x + w - pad - ImGui::CalcTextSize(n.c_str()).x, p.y + (h - ImGui::GetFontSize()) * .5f}, t.dim,
                       n.c_str());
            pop();
            ImGui::PopID();
        }
        const ImVec2 langsEnd(langsTop.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y);
        RSR_TUT_TARGET_RECT("relocalize.languages", langsTop, langsEnd);
    }
    if (title_row("SCAN FOR REFERENCES", "Add##rl-scan"))
        ImGui::OpenPopup("##rl-scan-pick");
    add_path(u, s, u.scans, pick_menu("##rl-scan-pick"), RunCheck);
    if (const int gone = path_rows("scan", u.scans, u.m.scanCounts, "references"); gone >= 0)
        remove_path(u, s, u.scans, std::size_t(gone), RunCheck);
    if (title_row("FONTS", "Add##rl-font"))
        ImGui::OpenPopup("##rl-font-pick");
    add_path(u, s, u.fonts, pick_menu("##rl-font-pick"), RunCheck);
    if (const int gone = path_rows("font", u.fonts, u.m.fontCounts, "characters"); gone >= 0)
        remove_path(u, s, u.fonts, std::size_t(gone), RunCheck);
    ImGui::Dummy({0, lay("section_title_bottom", m.space_xs)});
    ImGui::EndChild();
}

// ---------------------------------------------------------------- centre: filters and token table
// Filter chip (.chip): label, then the count in semibold, coloured by the status when its chip tone is set.
bool filter_chip(const char *id, const std::string &label, int count, ImU32 countColor, bool on)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    const float h = lay("chip_height", m.chip_h), px = lay("chip_padding_x", m.space_m);
    push(Face::Regular, "chip");
    const auto lw = ImGui::CalcTextSize(label.c_str()).x;
    pop();
    const auto n = std::to_string(count);
    push(Face::Semibold, "chip");
    const auto nw = ImGui::CalcTextSize(n.c_str()).x;
    pop();
    const float space = lay("chip_gap", m.space_xs);
    const auto p = ImGui::GetCursorScreenPos();
    const bool hit = ImGui::InvisibleButton(id, {px * 2 + lw + space + nw, h});
    auto *d = ImGui::GetWindowDrawList();
    const ImU32 fill = on ? col("selected_chip", ui::with_alpha(t.accent, .2f)) : ImGui::IsItemHovered() ? t.hover : t.raised;
    d->AddRectFilled(p, ImGui::GetItemRectMax(), fill, m.radius_s);
    const ImU32 fg = on ? col("selected_text", t.accent) : col("chip_text", t.text);
    push(Face::Regular, "chip");
    const float ty = p.y + (h - ImGui::GetFontSize()) * .5f;
    d->AddText({p.x + px, ty}, fg, label.c_str());
    pop();
    push(Face::Semibold, "chip");
    d->AddText({p.x + px + lw + space, ty}, on ? fg : countColor ? countColor : fg, n.c_str());
    pop();
    return hit;
}
void table_pane(Ui &u)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    const auto &st = cfg().statuses;
    {
        const auto p = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x, h = lay("filter_bar_height", m.chip_h + m.space_s * 2);
        const float px = lay("filter_padding_x", m.space_m), ch = lay("chip_height", m.chip_h);
        ImGui::GetWindowDrawList()->AddLine({p.x, p.y + h - 1}, {p.x + w, p.y + h - 1}, t.line);
        std::vector<int> counts(st.size(), 0);
        for (const auto &r : u.rows)
            for (std::size_t i = 0; i < st.size(); ++i)
                counts[i] += (r.statuses >> i) & 1u;
        const float y = p.y + (h - ch) * .5f;
        ImGui::SetCursorScreenPos({p.x + px, y});
        auto chip = [&](int index, const std::string &label, int count, ImU32 countColor) {
            if (filter_chip(("##rl-chip" + std::to_string(index)).c_str(), label, count, countColor, u.filter == index))
            {
                u.filter = u.filter == index ? -1 : index;
                u.searchKey.clear();
            }
            RSR_TUT_CONTROL_N("relocalize.chip.", label);
            ImGui::SameLine(0, lay("chip_gap", m.space_xs));
        };
        chip(-1, "All", int(u.rows.size()), 0);
        for (std::size_t i = 0; i < st.size(); ++i)
            if (!st[i].filter.empty())
                chip(int(i), st[i].filter, counts[i], st[i].chip != Tone::Neutral ? st[i].text : 0);
        const float searchW = lay("search_width", w / 4);
        const float sx = std::max(ImGui::GetCursorScreenPos().x, p.x + w - px - searchW);
        push(Face::Regular, "chip");
        field_style_push();
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {ImGui::GetStyle().FramePadding.x, (ch - ImGui::GetFontSize()) * .5f});
        ImGui::SetCursorScreenPos({sx, y});
        if (ui::search_field("##rl-search", u.search, int(sizeof(u.search)), "Search tokens or text", nullptr, searchW))
            u.searchKey.clear();
        focus_border();
        ImGui::PopStyleVar();
        field_style_pop();
        pop();
        ImGui::SetCursorScreenPos(p);
        ImGui::Dummy({w, h});
    }
    refilter(u);

    const auto ref = reference_language(u);
    if (u.rows.empty())
    {
        ImGui::Dummy({0, m.space_xl});
        ImGui::Indent(lay("pane_padding", m.pad));
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(t.dim), "%s",
                           u.job.valid()     ? "Loading"
                           : u.paths.empty() ? "Choose Load to open language files, a folder of them or a game package (.rpak)."
                                             : "The loaded sources have no texts. Choose Load to add another file.");
        ImGui::Unindent(lay("pane_padding", m.pad));
        return;
    }
    const auto flags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerH |
                       ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_PadOuterX;
    const float cellX = lay("cell_padding_x", m.space_m);
    const float rowH = lay("table_row_height", m.row_h), headH = lay("table_header_height", m.row_h);
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, {cellX, 0});
    ImGui::PushStyleColor(ImGuiCol_TableBorderLight, t.line);
    ImGui::PushStyleColor(ImGuiCol_TableHeaderBg, col("table_header", t.raised));
    if (ImGui::BeginTable("##rl-table", 4, flags))
    {
        const float avail = ImGui::GetContentRegionAvail().x;
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("TOKEN", ImGuiTableColumnFlags_WidthFixed, lay("token_column_width", avail / 4));
        ImGui::TableSetupColumn(ref.empty() ? "##ref" : ref.c_str(), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(u.language.empty() || u.language == ref ? "##lang" : u.language.c_str(),
                                ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("STATUS", ImGuiTableColumnFlags_WidthFixed, lay("status_column_width", avail / 8));
        // Header row (th): table_header fill, 15 px semibold label colour, bottom line.
        ImGui::TableNextRow(ImGuiTableRowFlags_Headers, headH);
        for (int c = 0; c < 4; ++c)
        {
            ImGui::TableSetColumnIndex(c);
            const char *name = ImGui::TableGetColumnName(c);
            const auto p = ImGui::GetCursorScreenPos();
            ImGui::PushID(c);
            ImGui::TableHeader("##h");
            ImGui::PopID();
            if (name && name[0] != '#')
            {
                push(Face::Semibold, "label");
                ImGui::GetWindowDrawList()->AddText({p.x, p.y + (headH - ImGui::GetFontSize()) * .5f}, col("label", t.dim),
                                                    name);
                pop();
            }
        }
        if (u.placeList)
        {
            std::vector<std::string> keys;
            keys.reserve(u.visible.size());
            for (const int i : u.visible)
                keys.push_back(u.rows[i].canon);
            u.list.anchor(std::move(keys), rowH, headH);
            u.placeList = false;
        }
        else
            u.list.stay();
        ImGuiListClipper clip;
        clip.Begin(int(u.visible.size()), rowH);
        int scrollTo = -1;
        if (u.scrollToSelected)
        {
            for (std::size_t i = 0; i < u.visible.size(); ++i)
                if (u.rows[u.visible[i]].canon == u.selected)
                    scrollTo = int(i);
            if (scrollTo >= 0)
                clip.IncludeItemByIndex(scrollTo);
            u.scrollToSelected = false;
        }
        const auto selectedBg = col("selected_row", ui::with_alpha(t.accent, .18f));
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
            {
                const auto &r = u.rows[u.visible[i]];
                ImGui::TableNextRow(0, rowH);
                ImGui::TableNextColumn();
                const bool on = r.canon == u.selected;
                if (on)
                    ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, selectedBg);
                ImGui::PushID(i);
                const auto rowTop = ImGui::GetCursorScreenPos();
                ImGui::PushStyleColor(ImGuiCol_Header, 0);
                ImGui::PushStyleColor(ImGuiCol_HeaderActive, 0);
                ImGui::PushStyleColor(ImGuiCol_HeaderHovered, on ? 0 : t.hover);
                if (ImGui::Selectable("##row", on, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap,
                                      {0, rowH}))
                    select(u, r.canon);
                RSR_TUT_CONTROL_N("relocalize.token.", shown(u.m, r.canon));
                ImGui::PopStyleColor(3);
                if (i == scrollTo)
                    ImGui::SetScrollHereY(.5f);
                auto *d = ImGui::GetWindowDrawList();
                if (on)
                {
                    const float x0 = ImGui::GetWindowPos().x;
                    d->AddRectFilled({x0, rowTop.y}, {x0 + lay("selected_bar_width", 3 * sc()), rowTop.y + rowH}, t.accent);
                }
                auto cell_text = [&](const std::string &text, ImU32 color) {
                    const auto p = ImGui::GetCursorScreenPos();
                    const float cw = ImGui::GetContentRegionAvail().x;
                    const float ty = p.y + (rowH - ImGui::GetFontSize()) * .5f;
                    ellipsis(d, {p.x, ty}, {p.x + cw, ty + ImGui::GetFontSize() * 1.4f}, text, color);
                };
                ImGui::SetCursorScreenPos(rowTop);
                push(Face::Mono, "mono");
                cell_text(shown(u.m, r.canon), col("code", t.text));
                pop();
                auto cell = [&](const std::string &lang) {
                    ImGui::TableNextColumn();
                    if (lang.empty())
                        return;
                    push(Face::Regular, "row");
                    if (const auto v = value(u, lang, r.canon))
                        cell_text(*v, t.text);
                    else
                        cell_text(say("missing_cell", "missing"), col("missing_cell", t.faint));
                    pop();
                };
                cell(ref);
                cell(u.language == ref ? std::string() : u.language);
                ImGui::TableNextColumn();
                status_pill(d, ImGui::GetCursorScreenPos(), rowH, top_status(r.statuses));
                ImGui::PopID();
            }
        ImGui::EndTable();
    }
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar();
}

// ---------------------------------------------------------------- right: token inspector
void inspector_pane(Ui &u, State &s)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    const bool has = !u.selected.empty();
    const bool inLang = has && value(u, u.language, u.selected, false).has_value();
    const bool removed = has && u.removes.count(u.selected) > 0;
    std::string action;
    if (has && inLang && !removed)
        action = "Remove from " + u.language + "##rl-remove";
    else if (removed)
        action = "Keep in " + u.language + "##rl-keep";
    if (bar("TOKEN", action.empty() ? nullptr : action.c_str()))
    {
        if (removed)
            u.removes.erase(u.selected);
        else
        {
            u.removes[u.selected] = shown(u.m, u.selected);
            u.sets.erase(u.selected);
        }
        u.editKey.clear();
        u.rowsDirty = true;
    }
    const float gapY = lay("inspector_gap", m.space_m), labelGap = lay("label_gap", m.space_xs);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,
                        {lay("inspector_padding_x", m.pad), lay("inspector_padding_y", m.space_m)});
    ImGui::BeginChild("##rl-insp", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding, 0);
    RSR_TUT_TARGET_WINDOW("relocalize.inspector");
    ImGui::PopStyleVar();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {m.space_s, 0});
    if (!has)
    {
        push(Face::Regular, "small");
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(t.dim), "Click a token in the table to edit its text.");
        pop();
        ImGui::PopStyleVar();
        ImGui::EndChild();
        return;
    }
    const auto key = shown(u.m, u.selected);
    const float w = ImGui::GetContentRegionAvail().x;
    auto block_gap = [&] { ImGui::Dummy({0, gapY}); };
    push(Face::Mono, "token");
    ImGui::PushTextWrapPos(0);
    ImGui::TextColored(col4("token", t.text), "%s", key.c_str());
    ImGui::PopTextWrapPos();
    pop();
    const auto ref = reference_language(u);
    auto label = [&](const std::string &text) {
        block_gap();
        push(Face::Semibold, "label");
        ImGui::TextColored(col4("label", t.dim), "%s", text.c_str());
        pop();
        ImGui::Dummy({0, labelGap});
    };
    // textarea: field padding, row size text, wrapped, as tall as its text.
    auto text_field = [&](const char *id, std::string &text, bool readOnly) {
        push(Face::Regular, "row");
        field_style_push();
        const auto &fp = ImGui::GetStyle().FramePadding;
        const float h = ImGui::CalcTextSize((text + (readOnly ? "" : " ")).c_str(), nullptr, false, w - fp.x * 2).y +
                        fp.y * 2;
        bool changed = ImGui::InputTextMultiline(
            id, &text, {w, std::max(h, ImGui::GetFontSize() + fp.y * 2)},
            ImGuiInputTextFlags_WordWrap | (readOnly ? ImGuiInputTextFlags_ReadOnly : 0) | ImGuiInputTextFlags_NoHorizontalScroll);
        if (readOnly)
            RSR_TUT_TARGET("relocalize.reference_text");
        else if (RSR_TUT_STRING("relocalize.text", &text))
            changed = true;
        focus_border();
        field_style_pop();
        pop();
        return changed;
    };
    if (!ref.empty() && ref != u.language)
    {
        label(ref);
        auto v = value(u, ref, u.selected).value_or(std::string());
        text_field("##rl-ref-value", v, true);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
            ImGui::SetTooltip("%s is the reference; the new file is written for %s", ref.c_str(), u.language.c_str());
    }
    if (!u.language.empty())
    {
        label(u.language);
        if (u.editKey != u.selected)
        {
            u.editKey = u.selected;
            u.editText = value(u, u.language, u.selected).value_or(std::string());
        }
        ImGui::BeginDisabled(removed);
        if (text_field("##rl-lang-value", u.editText, false))
        {
            const auto original = value(u, u.language, u.selected, false);
            if (original && *original == u.editText)
                u.sets.erase(u.selected);
            else
                u.sets[u.selected] = {key, u.editText};
            u.rowsDirty = true;
        }
        ImGui::EndDisabled();
    }
    if (const auto *c = conflict(u, u.selected))
    {
        // Title row with the Last wins / First wins segments (merge --prefer) on the right.
        block_gap();
        const auto title = "CONFLICT IN " + std::to_string(c->values.size()) + " SOURCES";
        const auto p = ImGui::GetCursorScreenPos();
        static const char *const prefer[] = {"Last wins", "First wins"};
        push(Face::Regular, "small");
        const float spx = lay("segment_padding_x", m.space_m), spy = lay("segment_padding_y", m.space_s);
        const float sh = ImGui::GetFontSize() * 1.33f + spy * 2;
        float sw[2], total = 0;
        for (int i = 0; i < 2; ++i)
            total += sw[i] = ImGui::CalcTextSize(prefer[i]).x + spx * 2;
        pop();
        push(Face::Semibold, "label");
        ImGui::GetWindowDrawList()->AddText({p.x, p.y + (sh - ImGui::GetFontSize()) * .5f}, col("label", t.dim),
                                            title.c_str());
        pop();
        auto *d = ImGui::GetWindowDrawList();
        float x = p.x + w - total;
        const ImVec2 sa{x, p.y}, sb{x + total, p.y + sh};
        for (int i = 0; i < 2; ++i)
        {
            ImGui::SetCursorScreenPos({x, p.y});
            ImGui::PushID(i);
            if (ImGui::InvisibleButton("##prefer", {sw[i], sh}) && u.prefer != i)
            {
                u.prefer = i;
                u.picks.erase(u.selected); // the order rule decides this token again
                save_session(u);
                start(u, s, RunMerge);
            }
            RSR_TUT_CONTROL_N("relocalize.prefer.", i ? "first" : "last");
            ImGui::PopID();
            const bool onSeg = u.prefer == i;
            if (onSeg)
                d->AddRectFilled({x, p.y}, {x + sw[i], p.y + sh}, col("selected_chip", ui::with_alpha(t.accent, .2f)));
            else if (ImGui::IsItemHovered())
                d->AddRectFilled({x, p.y}, {x + sw[i], p.y + sh}, t.hover);
            push(Face::Regular, "small");
            d->AddText({x + spx, p.y + (sh - ImGui::GetFontSize()) * .5f},
                       onSeg ? col("selected_text", t.accent) : col("chip_text", t.text), prefer[i]);
            pop();
            x += sw[i];
        }
        d->AddRect(sa, sb, col("field_border", t.line), m.radius_s);
        ImGui::SetCursorScreenPos({p.x, p.y + sh});
        ImGui::Dummy({w, labelGap});
        // Candidates (.cand): radio, value, "file, line N"; picking one is merge --resolutions.
        const float cpx = lay("candidate_padding_x", m.space_s), cpy = lay("candidate_padding_y", m.space_s);
        const float radio = lay("radio_size", ImGui::GetFontSize() * .7f);
        for (std::size_t i = 0; i < c->values.size(); ++i)
        {
            const auto &v = c->values[i];
            const bool picked = c->how != "value" && v.source == c->chosen;
            ImGui::PushID(int(i));
            const auto pos = ImGui::GetCursorScreenPos();
            const float textX = cpx + radio + lay("header_gap", m.space_s), textW = w - textX - cpx;
            push(Face::Regular, "body");
            const float vh = ImGui::CalcTextSize(v.value.c_str(), nullptr, false, textW).y;
            pop();
            push(Face::Regular, "small");
            const float wh = line_h();
            pop();
            const float h = cpy * 2 + vh + wh;
            if (ImGui::InvisibleButton("##cand", {w, h}) && !picked)
            {
                u.picks[u.selected] = {c->key, v.source};
                u.sets.erase(u.selected);
                u.editKey.clear();
                start(u, s, RunMerge);
            }
            RSR_TUT_CONTROL_N("relocalize.candidate.", file_name(v.source));
            const bool hover = ImGui::IsItemHovered();
            d->AddRectFilled(pos, {pos.x + w, pos.y + h},
                             picked ? col("candidate_picked", ui::with_alpha(t.accent, .18f)) : hover ? t.hover : col("candidate", t.raised),
                             m.radius_s);
            d->AddRect(pos, {pos.x + w, pos.y + h}, picked ? t.accent : col("candidate_border", t.line), m.radius_s);
            push(Face::Regular, "body");
            const ImVec2 dot{pos.x + cpx + radio * .5f, pos.y + cpy + ImGui::GetFontSize() * .6f};
            d->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {pos.x + textX, pos.y + cpy}, t.text, v.value.c_str(), nullptr,
                       textW);
            pop();
            d->AddCircle(dot, radio * .5f, picked ? t.accent : col("field_border", t.dim), 0, std::max(1.f, sc()));
            if (picked)
                d->AddCircleFilled(dot, radio * .3f, t.accent);
            push(Face::Regular, "small");
            ui::text_fit(d, {pos.x + textX, pos.y + cpy + vh}, pos.x + ImGui::GetItemRectSize().x, col("label", t.dim),
                         (file_name(v.source) + ", line " + std::to_string(v.line)).c_str());
            pop();
            ImGui::PopID();
            if (i + 1 < c->values.size())
                ImGui::Dummy({0, lay("candidate_gap", m.space_xs)});
        }
    }
    // Glyphs of this token in the selected language.
    {
        const auto glyphTop = ImGui::GetCursorScreenPos();
        label("GLYPHS");
        std::vector<const Glyph *> missing;
        if (const auto it = u.m.glyphs.find(u.language); it != u.m.glyphs.end())
            for (const auto &g : it->second)
                for (const auto &k : g.keys)
                    if (canon_shown(u.m, k) == u.selected)
                        missing.push_back(&g);
        std::string fonts;
        for (const auto &f : u.fonts)
            fonts += (fonts.empty() ? "" : ", ") + f;
        push(Face::Regular, "small");
        ImGui::PushStyleColor(ImGuiCol_Text, col4("label", t.dim));
        ImGui::PushTextWrapPos(0);
        if (u.fonts.empty())
            ImGui::TextUnformatted("Add a font on the left to check that it can draw every character.");
        else if (missing.empty())
            ImGui::TextUnformatted(say("every_glyph", "Every character is in {fonts}", {{"fonts", fonts}}).c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
        pop();
        const float cell = lay("glyph_cell_size", ImGui::GetFrameHeight()), gap = lay("candidate_gap", m.space_xs);
        push(Face::Regular, "glyph");
        for (std::size_t i = 0; i < missing.size(); ++i)
        {
            const auto *g = missing[i];
            const auto ts = ImGui::CalcTextSize(g->character.c_str());
            const float cw = std::max(cell, ts.x + gap * 2);
            if (i > 0)
            {
                ImGui::SameLine(0, gap);
                if (ImGui::GetContentRegionAvail().x < cw)
                    ImGui::NewLine();
            }
            const auto p = ImGui::GetCursorScreenPos();
            ImGui::Dummy({cw, cell});
            auto *d = ImGui::GetWindowDrawList();
            d->AddRectFilled(p, {p.x + cw, p.y + cell}, col("glyph_fill", t.raised), m.radius_s);
            d->AddRect(p, {p.x + cw, p.y + cell}, col("glyph_border", t.line), m.radius_s);
            d->AddText({p.x + (cw - ts.x) * .5f, p.y + (cell - ts.y) * .5f}, col("glyph_text", t.text), g->character.c_str());
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                ImGui::SetTooltip("%s %s", g->codepoint.c_str(), g->name.c_str());
        }
        pop();
        const ImVec2 glyphEnd(glyphTop.x + w, ImGui::GetCursorScreenPos().y);
        RSR_TUT_TARGET_RECT("relocalize.glyphs", glyphTop, glyphEnd);
    }
    // Every other loaded language (.refl): semibold name column, value.
    std::vector<std::pair<std::string, std::string>> others;
    for (const auto &[lang, keys] : u.m.langs)
        if (lang != ref && lang != u.language)
            if (const auto v = value(u, lang, u.selected))
                others.push_back({lang, *v});
    if (!others.empty())
    {
        const auto othersTop = ImGui::GetCursorScreenPos();
        label("OTHER LANGUAGES");
        const float nameW = lay("other_language_name_width", w / 4), gap = lay("icon_gap", m.space_s);
        for (const auto &[lang, v] : others)
        {
            const float y0 = ImGui::GetCursorPosY();
            push(Face::Semibold, "small");
            ImGui::TextUnformatted(lang.c_str());
            pop();
            ImGui::SameLine(0, 0);
            ImGui::SetCursorPos({ImGui::GetStyle().WindowPadding.x + nameW + gap, y0});
            push(Face::Regular, "small");
            ImGui::PushTextWrapPos(0);
            ImGui::TextUnformatted(v.c_str());
            ImGui::PopTextWrapPos();
            pop();
        }
        const ImVec2 othersEnd(othersTop.x + w, ImGui::GetCursorScreenPos().y);
        RSR_TUT_TARGET_RECT("relocalize.other_languages", othersTop, othersEnd);
    }
    ImGui::Dummy({0, lay("inspector_padding_y", m.space_m)});
    ImGui::PopStyleVar();
    ImGui::EndChild();
}

// ---------------------------------------------------------------- bottom: issues, output, log
void show_issue(Ui &u, State &s, const Issue &is)
{
    if (is.def->show == "output")
        u.tab = 1;
    else if (is.def->show == "log")
        u.tab = 2;
    else
    {
        if (!is.language.empty())
            set_language(u, s, is.language);
        u.filter = is.def->status.empty() ? -1 : status_index(is.def->status);
        u.searchKey.clear();
        if (!is.canon.empty())
            select(u, is.canon);
    }
}
void issues_pane(Ui &u, State &s)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    const float barH = lay("bar_height", m.header_h), pad = lay("pane_padding", m.pad);
    const auto p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    auto *d = ImGui::GetWindowDrawList();
    d->AddRectFilled(p, {p.x + w, p.y + barH}, t.panel);
    d->AddLine({p.x, p.y + barH - 1}, {p.x + w, p.y + barH - 1}, t.line);
    // Tabs (.tab): 17 px, the open one in text colour with an accent underline.
    const std::string tabs[] = {"Issues " + std::to_string(u.issues.size()), "Output", "Log"};
    const float tpx = lay("tab_padding_x", m.space_xs), tgap = lay("tab_gap", m.space_s);
    float x = p.x + pad;
    push(Face::Regular, "tab");
    for (int i = 0; i < 3; ++i)
    {
        const auto ts = ImGui::CalcTextSize(tabs[i].c_str());
        ImGui::SetCursorScreenPos({x, p.y});
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("##tab", {ts.x + tpx * 2, barH}))
            u.tab = i;
        RSR_TUT_CONTROL_N("relocalize.tab.", i == 0 ? "issues" : i == 1 ? "output" : "log");
        ImGui::PopID();
        d->AddText({x + tpx, p.y + (barH - ts.y) * .5f}, u.tab == i || ImGui::IsItemHovered() ? t.text : col("tab", t.dim),
                   tabs[i].c_str());
        if (u.tab == i)
            d->AddRectFilled({x, p.y + barH - lay("tab_underline", 2 * sc())}, {x + ts.x + tpx * 2, p.y + barH}, t.accent);
        x += ts.x + tpx * 2 + tgap;
    }
    pop();
    if (u.m.checked)
    {
        push(Face::Regular, "small");
        const auto info = "Checked " + std::to_string(u.m.sources.size()) + " sources against " + reference_language(u);
        const auto ts = ImGui::CalcTextSize(info.c_str());
        const ImVec2 at{std::max(x, p.x + w - pad - ts.x), p.y + (barH - ts.y) * .5f};
        ui::text_fit(d, at, p.x + w - pad, col("label", t.dim), info.c_str());
        if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(at, {p.x + w - pad, at.y + ts.y}))
            ImGui::SetTooltip("%s", info.c_str());
        pop();
    }
    ImGui::SetCursorScreenPos({p.x, p.y + barH});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {lay("issue_padding_x", m.space_l), lay("issue_padding_y", m.space_xs)});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
    ImGui::BeginChild("##rl-issues", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding, 0);
    const float rowH = lay("issue_row_height", m.row_h * .7f), colGap = lay("issue_column_gap", m.space_s);
    const float kindW = lay("issue_kind_width", w / 16), scopeW = lay("issue_scope_width", w / 12);
    auto mono_row = [&](const std::string &a, ImU32 ac, const std::string &b, ImU32 bc, const std::string &text,
                        const char *show) {
        const auto at = ImGui::GetCursorScreenPos();
        const float rw = ImGui::GetContentRegionAvail().x;
        float showW = 0;
        if (show)
        {
            push(Face::Regular, "small");
            showW = ImGui::CalcTextSize(show, nullptr, true).x + lay("icon_gap", m.space_s) * 2;
            pop();
        }
        auto *dl = ImGui::GetWindowDrawList();
        push(Face::Mono, "mono");
        const float ty = at.y + (rowH - ImGui::GetFontSize()) * .5f, fh = ImGui::GetFontSize() * 1.4f;
        ellipsis(dl, {at.x, ty}, {at.x + kindW, ty + fh}, a, ac);
        ellipsis(dl, {at.x + kindW + colGap, ty}, {at.x + kindW + colGap + scopeW, ty + fh}, b, bc);
        const float tx = at.x + kindW + scopeW + colGap * 2;
        ellipsis(dl, {tx, ty}, {at.x + rw - showW - (show ? colGap : 0), ty + fh}, text, t.text);
        pop();
        ImGui::Dummy({rw - showW, rowH});
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
            ImGui::SetTooltip("%s", text.c_str());
        bool hit = false;
        if (show)
        {
            ImGui::SameLine(0, 0);
            const auto sp = ImGui::GetCursorScreenPos();
            hit = ImGui::InvisibleButton(show, {showW, rowH});
            if (ImGui::IsItemHovered())
                dl->AddRectFilled(sp, {sp.x + showW, sp.y + rowH}, t.hover, m.radius_s);
            push(Face::Regular, "small");
            const auto ts = ImGui::CalcTextSize(show, nullptr, true);
            dl->AddText({sp.x + (showW - ts.x) * .5f, sp.y + (rowH - ts.y) * .5f}, col("show", t.accent), show,
                        ImGui::FindRenderedTextEnd(show));
            pop();
        }
        return hit;
    };
    if (u.tab == 0)
    {
        if (u.issues.empty())
            mono_row("", t.dim, "", t.dim, u.m.checked ? "No issues" : "Load sources and check them", nullptr);
        for (std::size_t i = 0; i < u.issues.size(); ++i)
        {
            const auto &is = u.issues[i];
            ImGui::PushID(int(i));
            if (mono_row(is.def->label, t.dim, is.scope, is.color, is.text, "Show##show"))
                show_issue(u, s, is);
            RSR_TUT_CONTROL_N("relocalize.show_issue.", is.def->id + (is.language.empty() ? "" : "." + is.language));
            ImGui::PopID();
        }
    }
    else if (u.tab == 1)
    {
        if (u.outputs.empty())
            mono_row("", t.dim, "", t.dim, "Nothing written yet", nullptr);
        for (std::size_t i = 0; i < u.outputs.size(); ++i)
        {
            const auto &o = u.outputs[i];
            const auto *def = issue_def("output");
            ImGui::PushID(int(i));
            mono_row(def ? def->label : "output", t.dim, o.installable ? cfg().installable : cfg().notInstallable,
                     def ? (o.installable ? def->color : def->blocked) : t.text,
                     o.path + (o.blocker.empty() ? "" : ". " + o.blocker), nullptr);
            ImGui::PopID();
        }
    }
    else
    {
        for (std::size_t i = 0; i < u.log.size(); ++i)
        {
            const auto &l = u.log[i];
            const auto *def = issue_def(l.kind);
            ImGui::PushID(int(i));
            mono_row(l.kind, t.dim, "", def ? def->color : t.dim, l.text, nullptr);
            ImGui::PopID();
        }
        if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY())
            ImGui::SetScrollHereY(1);
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
}
void footer(Ui &u)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    const float h = lay("footer_height", m.chip_h), pad = lay("header_padding", m.space_l);
    const auto p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    auto *d = ImGui::GetWindowDrawList();
    d->AddRectFilled(p, {p.x + w, p.y + h}, t.raised);
    d->AddLine(p, {p.x + w, p.y}, col("header_border", t.line));
    push(Face::Regular, "small");
    const float ty = p.y + (h - ImGui::GetFontSize()) * .5f;
    const bool busy = u.job.valid();
    const ImU32 dot = busy ? t.accent : !u.errors.empty() ? t.err : t.ok;
    const float ds = lay("status_dot", 8 * sc());
    d->AddCircleFilled({p.x + pad + ds * .5f, p.y + h * .5f}, ds * .5f, dot);
    const auto left = busy ? std::string("Working")
                           : std::to_string(u.rows.size()) + " tokens, " + std::to_string(u.m.langs.size()) +
                                 " languages, " + std::to_string(u.m.sources.size()) + " sources";
    std::size_t edits = unwritten(u, u.language, u) ? u.sets.size() + u.removes.size() : 0;
    for (const auto &[lang, e] : u.stash)
        if (unwritten(u, lang, e))
            edits += e.sets.size() + e.removes.size();
    float end = p.x + w - pad;
    if (edits)
    {
        const auto right = std::to_string(edits) + (edits == 1 ? " unsaved edit" : " unsaved edits") +
                           ", written to a new file";
        end -= ImGui::CalcTextSize(right.c_str()).x;
        d->AddText({end, ty}, col("label", t.dim), right.c_str());
        end -= m.space_m;
    }
    ui::text_fit(d, {p.x + pad + ds + lay("footer_gap", m.space_m), ty}, end, col("label", t.dim), left.c_str());
    pop();
    ImGui::Dummy({w, h});
    RSR_TUT_TARGET("relocalize.footer");
}

// Closing RUT with choices or edits that are in no file. Writing runs as a job, so RUT closes after it.
bool confirm_close(HWND owner)
{
    auto &u = view();
    auto &s = state();
    std::vector<std::string> open; // each language has a file of its own; the next one is asked about after this one
    if (unwritten(u, u.language, u))
        open.push_back(u.language);
    for (const auto &[lang, e] : u.stash)
        if (unwritten(u, lang, e))
            open.push_back(lang);
    if (open.empty())
        return true;
    const auto language = open.front();
    std::string named;
    for (const auto &lang : open)
        named += (named.empty() ? "" : ", ") + lang;
    const int answer = rsr::dialogs::message(owner,
                                             (L"The texts have unsaved changes: " + wide(named) + L". Save them first?").c_str(),
                                             L"ReLocalize", MB_YESNOCANCEL | MB_ICONQUESTION);
    if (answer == IDNO)
        return true;
    if (answer == IDYES)
    {
        s.page = ReLocalizePage;
        s.workspace = true;
        set_language(u, s, language);
        if (u.out.empty())
            u.errors.push_back("Choose the new file first, then use Write file.");
        else
            return close_when_saved(owner, [&u, &s, started = false]() mutable {
                poll(u, s);
                if (u.job.valid())
                    return CloseAnswer::Waiting;
                if (!unwritten(u, u.language, u))
                    return CloseAnswer::Done;
                if (std::exchange(started, true))
                    return CloseAnswer::Stopped;
                start_write(u, s, true);
                return u.job.valid() ? CloseAnswer::Waiting : CloseAnswer::Stopped;
            });
    }
    return false;
}

// ---------------------------------------------------------------- tutorials
struct TutorialKept
{
    std::vector<std::string> paths, scans, fonts;
    std::string reference, language, out, selected, search;
    int prefer, filter, tab;
    decltype(Ui::picks) picks, sets;
    decltype(Ui::removes) removes;
    decltype(Ui::stash) stash;
    std::vector<Output> outputs;
    decltype(Ui::written) written;
};
// The user's own session, held from the first change a tutorial makes until it has been put back.
std::optional<TutorialKept> &tutorial_kept()
{
    static std::optional<TutorialKept> k;
    return k;
}
void tutorial_keep(const Ui &u)
{
    if (auto &k = tutorial_kept(); !k)
        k = TutorialKept{u.paths, u.scans, u.fonts, u.reference, u.language, u.out, u.selected, u.search,
                         u.prefer, u.filter, u.tab, u.picks, u.sets, u.removes, u.stash, u.outputs, u.written};
    tutorial_session().restore = false;
    ui::tutorial::on_exit([] {
        tutorial_session().restore = true;
        tutorial_session().files.reset();
    });
}
void tutorial_restore(Ui &u, State &s)
{
    auto &session = tutorial_session();
    session.restore = false;
    if (!tutorial_kept())
        return;
    const auto k = std::move(*tutorial_kept());
    tutorial_kept().reset();
    u.filter = k.filter;
    u.tab = k.tab;
    u.search[k.search.copy(u.search, sizeof u.search - 1)] = 0;
    u.searchKey.clear();
    if (!session.practice)
        return; // only the view was changed
    session.practice = false;
    // Files of their own that the user added during the tutorial stay in the lists.
    auto back = [](std::vector<std::string> &now, std::vector<std::string> before) {
        for (const auto &p : now)
            if (!ui::tutorial::in_workspace(fs::path(path_utf8(p))) &&
                std::find(before.begin(), before.end(), p) == before.end())
                before.push_back(p);
        now = std::move(before);
    };
    back(u.paths, k.paths);
    back(u.scans, k.scans);
    back(u.fonts, k.fonts);
    u.reference = k.reference;
    u.language = k.language;
    u.out = k.out;
    u.selected = k.selected;
    u.prefer = k.prefer;
    u.picks = k.picks;
    u.sets = k.sets;
    u.removes = k.removes;
    u.stash = k.stash;
    u.outputs = k.outputs;
    u.written = k.written;
    u.editKey.clear();
    u.rowsDirty = true;
    u.m = {};
    save_session(u);
    start(u, s, RunLoad | RunCheck | RunMerge);
}
// "sources=a,b;scan=c;font=d" with example paths: the practice files to have open.
void tutorial_load(Ui &u, State &s, const std::string &wanted)
{
    Ui fresh;
    std::istringstream in(wanted);
    for (std::string part; std::getline(in, part, ';');)
    {
        const auto at = part.find('=');
        if (at == std::string::npos)
            continue;
        const auto name = part.substr(0, at);
        auto &list = name == "scan" ? fresh.scans : name == "font" ? fresh.fonts : fresh.paths;
        std::istringstream items(part.substr(at + 1));
        for (std::string item; std::getline(items, item, ',');)
            list.push_back(path_text(ui::tutorial::example(item.c_str()), false));
    }
    auto &session = tutorial_session();
    session.practice = true;
    u.paths = fresh.paths;
    u.scans = fresh.scans;
    u.fonts = fresh.fonts;
    u.reference = u.language = u.out = u.selected = u.editKey = u.editText = std::string();
    u.prefer = u.tab = 0;
    u.filter = -1;
    u.search[0] = 0;
    u.searchKey.clear();
    u.picks.clear();
    u.sets.clear();
    u.removes.clear();
    u.stash.clear();
    u.outputs.clear();
    u.m = {};
    u.rowsDirty = true;
    start(u, s, RunLoad | RunCheck | RunMerge);
}
bool tutorial_practice(const Ui &u, const char *file)
{
    const auto &session = tutorial_session();
    return session.practice && !session.files && !session.restore && u.m.checked &&
           std::any_of(u.m.sources.begin(), u.m.sources.end(),
                       [&](const Src &x) { return file_name(x.label) == file; });
}
void tutorial_hooks(Ui &u, State &s)
{
    auto &session = tutorial_session();
    if (const char *wanted = RSR_TUT_REQUEST("relocalize.load_example"))
    {
        tutorial_keep(u);
        session.files = wanted;
    }
    if (session.files && !u.job.valid())
    {
        const auto files = std::move(*session.files);
        session.files.reset();
        tutorial_load(u, s, files);
    }
    else if (session.restore && !u.job.valid())
        tutorial_restore(u, s);
    if (const char *wanted = RSR_TUT_REQUEST("relocalize.show")) // "tab=0;filter=conflict;query=text;token=KEY;language=x"
    {
        tutorial_keep(u);
        std::istringstream in(wanted);
        for (std::string part; std::getline(in, part, ';');)
        {
            const auto at = part.find('=');
            const auto name = part.substr(0, at), value = at == std::string::npos ? std::string() : part.substr(at + 1);
            if (name == "tab")
                u.tab = std::atoi(value.c_str());
            else if (name == "filter")
                u.filter = value.empty() ? -1 : status_index(value);
            else if (name == "query")
                u.search[value.copy(u.search, sizeof u.search - 1)] = 0;
            else if (name == "token")
            {
                for (const auto &r : u.rows)
                    if (shown(u.m, r.canon) == value && u.selected != r.canon)
                    {
                        select(u, r.canon);
                        break;
                    }
            }
            else if (session.practice && name == "language")
                set_language(u, s, value);
            else if (session.practice && name == "reference" && value != u.reference)
            {
                u.reference = value;
                u.rowsDirty = true;
                start(u, s, RunCheck);
            }
        }
        u.searchKey.clear();
    }
    const bool idle = !session.files && !u.job.valid();
    const bool open = tutorial_practice(u, "practice_french.txt");
    RSR_TUT_STATE("relocalize.idle", idle);
    RSR_TUT_STATE("relocalize.example_open", open);
    RSR_TUT_STATE("relocalize.addon_open",
                  open && u.m.mergeLanguage == u.language && tutorial_practice(u, "addon_french.txt"));
    RSR_TUT_STATE("relocalize.scanned", open && !u.m.scanCounts.empty());
    RSR_TUT_STATE("relocalize.font_checked", open && !u.m.fontCounts.empty());
    RSR_TUT_STATE("relocalize.french", open && u.language == "french");
    RSR_TUT_STATE("relocalize.german", open && u.language == "german");
    RSR_TUT_STATE("relocalize.reference_german", open && idle && u.m.reference == "german");
    RSR_TUT_STATE("relocalize.selected", !u.selected.empty());
    RSR_TUT_STATE("relocalize.conflict_shown", open && conflict(u, u.selected) != nullptr);
    RSR_TUT_STATE("relocalize.picked", open && !u.picks.empty());
    RSR_TUT_STATE("relocalize.first_wins", open && idle && u.prefer == 1);
    RSR_TUT_STATE("relocalize.edited", open && !u.sets.empty());
    RSR_TUT_STATE("relocalize.changed", open && (!u.sets.empty() || !u.removes.empty() || !u.picks.empty()));
    RSR_TUT_STATE("relocalize.removed", open && !u.removes.empty());
    RSR_TUT_STATE("relocalize.written", open && !u.outputs.empty());
    RSR_TUT_STATE("relocalize.locl_open", tutorial_practice(u, "localization_french.json"));
}

// ---------------------------------------------------------------- page
void draw(State &s)
{
    auto &u = view();
    if (!u.restored)
    {
        restore_session(u);
        start(u, s, RunLoad | RunCheck | RunMerge);
    }
    poll(u, s);
    tutorial_hooks(u, s);
    if (u.rowsDirty)
        build_rows(u);
    const auto &m = ui::met();
    const auto &t = ui::tok();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
    ImGui::BeginChild("relocalize-page", {0, 0}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    header(u, s);
    if (!cfg().error.empty())
        ui::hint_box(cfg().error.c_str(), Tone::Warn, ui::Icon::Warning);
    const auto origin = ImGui::GetCursorScreenPos();
    const auto avail = ImGui::GetContentRegionAvail();
    const float footH = lay("footer_height", m.chip_h), gap = std::max(1.f, lay("pane_gap", 1));
    const float bodyH = avail.y - footH;
    const auto rows = ui::pane_sides(origin, {avail.x, bodyH}, {},
                                     {"relocalize.issues", lay("issues_height", avail.y / 5), 3 * m.row_h},
                                     3 * m.row_h, gap, true);
    const float topH = rows.rest;
    const auto columns = ui::pane_sides(origin, {avail.x, topH},
                                        {"relocalize.sources", lay("sources_width", avail.x / 5), ui::pane_list_least()},
                                        {"relocalize.inspector", lay("inspector_width", avail.x / 4), ui::pane_form_least()},
                                        ui::pane_form_least(), gap);
    ImGui::GetWindowDrawList()->AddRectFilled(origin, {origin.x + avail.x, origin.y + bodyH}, col("pane_gap", t.line));
    const float centreW = columns.rest;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.panel);
    ImGui::SetCursorScreenPos(origin);
    ImGui::BeginChild("##rl-left", {columns.first, topH}, 0, ImGuiWindowFlags_NoScrollbar);
    sources_pane(u, s);
    ImGui::EndChild();
    ImGui::SetCursorScreenPos({origin.x + columns.first + gap, origin.y});
    ImGui::BeginChild("##rl-centre", {centreW, topH}, 0, ImGuiWindowFlags_NoScrollbar);
    RSR_TUT_TARGET_WINDOW("relocalize.table");
    table_pane(u);
    ImGui::EndChild();
    ImGui::SetCursorScreenPos({origin.x + columns.first + gap * 2 + centreW, origin.y});
    ImGui::BeginChild("##rl-right", {columns.second, topH}, 0,
                      ImGuiWindowFlags_NoScrollbar);
    inspector_pane(u, s);
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.bg);
    ImGui::SetCursorScreenPos({origin.x, origin.y + topH + gap});
    ImGui::BeginChild("##rl-bottom", {avail.x, std::max(0.f, bodyH - topH - gap)}, 0, ImGuiWindowFlags_NoScrollbar);
    RSR_TUT_TARGET_WINDOW("relocalize.issues");
    issues_pane(u, s);
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::SetCursorScreenPos({origin.x, origin.y + bodyH});
    footer(u);
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
}
bool loading()
{
    return view().job.valid();
}
// --ui-capture only: sources, scan folders and fonts named by RUT_RELOCALIZE_CAPTURE_SOURCES, _SCAN and _FONTS
// (paths separated by ';'), e.g. the tests/fixtures/relocalize data; the first conflict, else the first issue row,
// is selected. Nothing is drawn from built-in sample values.
void capture_sample(State &s)
{
    auto &u = view();
    auto env = [](const wchar_t *name) {
        std::vector<std::string> out;
        std::array<wchar_t, 32768> b{};
        const auto n = GetEnvironmentVariableW(name, b.data(), DWORD(b.size()));
        if (!n || n >= b.size())
            return out;
        std::wstring all(b.data(), n);
        for (std::size_t at = 0; at <= all.size();)
        {
            const auto end = std::min(all.find(L';', at), all.size());
            if (end > at)
                out.push_back(path_text(fs::path(all.substr(at, end - at)), false));
            at = end + 1;
        }
        return out;
    };
    auto sources = env(L"RUT_RELOCALIZE_CAPTURE_SOURCES");
    if (sources.empty())
        return;
    if (u.job.valid())
        u.job.wait();
    poll(u, s);
    u = Ui{};
    u.restored = true;
    u.paths = sources;
    u.scans = env(L"RUT_RELOCALIZE_CAPTURE_SCAN");
    u.fonts = env(L"RUT_RELOCALIZE_CAPTURE_FONTS");
    start(u, s, RunLoad | RunCheck | RunMerge);
    while (u.job.valid())
    {
        u.job.wait();
        poll(u, s); // starts the merge once the load has named the language
    }
    build_rows(u);
    for (const auto &r : u.rows)
        if (const int c = status_index("conflict"); c >= 0 && ((r.statuses >> c) & 1u))
        {
            select(u, r.canon);
            return;
        }
    for (const auto &is : u.issues)
        if (!is.canon.empty())
        {
            select(u, is.canon);
            return;
        }
}
} // namespace reloc_ui

/* Sequence module (skit creator): edits *.rutseq.json projects (docs/REDIRECT.md).
   Everything offered here comes from the worker: clip types, params, entity classes, entity modes and
   support status from `sequence inspect`, the field layout of actors, nodes, triggers, markers,
   tracks and the project from `sequence schema`, problems and entity placement from `sequence validate`,
   and motion from `sequence preview-data`. Only project data is saved; selection, camera, zoom,
   playhead, entity mode and export folder are view state. */
namespace skit
{
/* Types (Param .. Ui) and the shared entry points are declared in universal_redirect.hpp. */
/* A short plain message above the module; the technical reason, if any, shows on hover. */
void tell(Ui &u, std::string text, std::string detail = {})
{
    if (!detail.empty())
        u.logQueue.push_back("ReDirect: " + text + "\n" + detail);
    u.notice = std::move(text);
    u.noticeDetail = std::move(detail);
}
Ui &view()
{
    static Ui u;
    return u;
}

// ---------------------------------------------------------------- JSON helpers
/* Member range without the Windows GetObject macro. */
template <class T> auto members(T &v)
{
    using I = decltype(v.MemberBegin());
    struct R
    {
        I b, e;
        I begin() const { return b; }
        I end() const { return e; }
    };
    return R{v.MemberBegin(), v.MemberEnd()};
}
const V *member(const V &o, const char *k)
{
    return o.IsObject() && o.HasMember(k) ? &o[k] : nullptr;
}
std::string text_of(const V *v)
{
    return v && v->IsString() ? std::string(v->GetString(), v->GetStringLength()) : std::string();
}
double num(const V *v, double fallback)
{
    return v && v->IsNumber() ? v->GetDouble() : fallback;
}
bool is_array(const V *v)
{
    return v && v->IsArray();
}
std::string dump(const V &v)
{
    rapidjson::StringBuffer b;
    rapidjson::Writer<rapidjson::StringBuffer> w(b);
    v.Accept(w);
    return b.GetString();
}
std::string pretty(const V &v)
{
    rapidjson::StringBuffer b;
    rapidjson::PrettyWriter<rapidjson::StringBuffer> w(b);
    w.SetIndent(' ', 2);
    v.Accept(w);
    return std::string(b.GetString()) + "\n";
}
/* Worker stdout is 1 JSON object; any log line before it is skipped. */
bool parse_object(J &d, const std::string &text)
{
    for (size_t at = 0; (at = text.find('{', at)) != std::string::npos; ++at)
    {
        if (at && text[at - 1] != '\n')
            continue;
        d.Parse<rapidjson::kParseStopWhenDoneFlag>(text.c_str() + at);
        if (!d.HasParseError() && d.IsObject())
            return true;
    }
    return false;
}
V &array_member(V &o, const char *k, J::AllocatorType &a)
{
    if (!o.HasMember(k))
        o.AddMember(V(k, a), V(rapidjson::kArrayType), a);
    else if (!o[k].IsArray())
        o[k].SetArray();
    return o[k];
}
void set_member(V &o, const char *k, V &&v, J::AllocatorType &a)
{
    if (o.HasMember(k))
        o[k] = std::move(v);
    else
        o.AddMember(V(k, a), std::move(v), a);
}
V vec3(const double p[3], J::AllocatorType &a)
{
    V v(rapidjson::kArrayType);
    for (int i = 0; i < 3; ++i)
        v.PushBack(p[i], a);
    return v;
}
bool read3(const V *v, double out[3])
{
    if (!v || !v->IsArray() || v->Size() < 3)
        return false;
    for (unsigned i = 0; i < 3; ++i)
    {
        if (!(*v)[i].IsNumber())
            return false;
        out[i] = (*v)[i].GetDouble();
    }
    return true;
}
std::string field_label(std::string key)
{
    for (auto &c : key)
        if (c == '_')
            c = ' ';
    if (!key.empty())
        key[0] = char(std::toupper((unsigned char)key[0]));
    return key;
}
/* Plain words for the worker's fixed status and option values; any value the worker adds later still reads
   through field_label. */
std::string support_text(const std::string &status)
{
    if (status == "supported")
        return "Works in game";
    if (status == "partial")
        return "Partly works in game";
    if (status == "unsupported")
        return "Preview only, not in game yet";
    return status.empty() ? "Not known yet" : field_label(status);
}
/* An entry of a plain-name table the worker passes from the registry ({label, help} by key); nullptr when absent. */
const V *registry_entry(const Ui &u, const char *table, const std::string &key)
{
    const V *reg = member(u.inspect, "registry");
    const V *t = reg ? member(*reg, table) : nullptr;
    const V *e = t && t->IsObject() ? member(*t, key.c_str()) : nullptr;
    return e && e->IsObject() ? e : nullptr;
}
/* The registry's label of `key` in `table`, else field_label(key). */
std::string registry_label(const Ui &u, const char *table, const std::string &key)
{
    const auto l = text_of(registry_entry(u, table, key) ? member(*registry_entry(u, table, key), "label") : nullptr);
    return l.empty() ? field_label(key) : l;
}
std::string registry_help(const Ui &u, const char *table, const std::string &key)
{
    const V *e = registry_entry(u, table, key);
    return e ? text_of(member(*e, "help")) : std::string();
}
/* Entity placement modes by the registry's entity_modes names. */
std::string mode_text(const Ui &u, const std::string &mode)
{
    return registry_label(u, "entity_mode_names", mode);
}
std::string placement_text(const std::string &where)
{
    if (where == "file")
        return "Added to the map";
    if (where == "runtime")
        return "Created when the scene plays";
    return field_label(where);
}
V *rows(Ui &u, const char *k);
#include "universal_redirect_tooltips.inl"
#include "universal_redirect_bench.inl"
/* Label and help for a schema property: its schema title and description when the worker gives them. */
std::string schema_label(const char *key, const V &ps)
{
    if (auto *t = ps.IsObject() && ps.HasMember("title") && ps["title"].IsString() ? &ps["title"] : nullptr)
        return t->GetString();
    if (!std::strcmp(key, "id"))
        return "Name";
    return field_label(key);
}
void schema_help(const V &ps)
{
    tips::setting(ps);
}
std::string escape_pointer(std::string_view k)
{
    std::string o;
    for (char c : k)
    {
        if (c == '~')
            o += "~0";
        else if (c == '/')
            o += "~1";
        else
            o += c;
    }
    return o;
}
std::vector<std::string> pointer_parts(std::string_view p)
{
    std::vector<std::string> parts;
    if (p.empty())
        return parts;
    size_t at = p[0] == '/' ? 1 : 0;
    while (at <= p.size())
    {
        auto end = p.find('/', at);
        if (end == std::string_view::npos)
            end = p.size();
        std::string part;
        for (size_t i = at; i < end; ++i)
        {
            if (p[i] == '~' && i + 1 < end)
            {
                part += p[i + 1] == '1' ? '/' : '~';
                ++i;
            }
            else
                part += p[i];
        }
        parts.push_back(std::move(part));
        at = end + 1;
    }
    return parts;
}
int index_of(const std::string &s)
{
    int v = -1;
    std::from_chars(s.data(), s.data() + s.size(), v);
    return v;
}
std::string joined(const V *list, const char *sep = ", ")
{
    std::string o;
    if (is_array(list))
        for (auto &x : list->GetArray())
            if (x.IsString())
            {
                if (!o.empty())
                    o += sep;
                o += x.GetString();
            }
    return o;
}

// ---------------------------------------------------------------- project access
double fps(const Ui &u)
{
    const double f = num(member(u.doc, "fps"), 0);
    return f > 0 ? f : 1;
}
double duration(const Ui &u)
{
    return std::max(0., num(member(u.doc, "duration"), 0));
}
V *rows(Ui &u, const char *k)
{
    auto *v = u.doc.IsObject() && u.doc.HasMember(k) ? &u.doc[k] : nullptr;
    return v && v->IsArray() ? v : nullptr;
}
const char *kind_key(Kind k)
{
    switch (k)
    {
    case Kind::Actor:
        return "actors";
    case Kind::Node:
        return "skit_nodes";
    case Kind::Trigger:
        return "triggers";
    case Kind::Marker:
        return "markers";
    case Kind::Track:
        return "tracks";
    default:
        return "";
    }
}
/* The registry's entity_kinds key of a kind; empty for kinds that are not map objects. */
const char *entity_kind_key(Kind k)
{
    switch (k)
    {
    case Kind::Actor:
        return "actor";
    case Kind::Node:
        return "skit_node";
    case Kind::Trigger:
        return "trigger";
    default:
        return "";
    }
}
/* Plain name of a kind: the registry's entity_kinds label for map objects, else the editor's own word. */
std::string kind_label(const Ui &u, Kind k)
{
    if (const V *e = *entity_kind_key(k) ? registry_entry(u, "entity_kinds", entity_kind_key(k)) : nullptr)
        if (auto l = text_of(member(*e, "label")); !l.empty())
            return l;
    switch (k)
    {
    case Kind::Actor:
        return "Actor";
    case Kind::Node:
        return "Node";
    case Kind::Trigger:
        return "Trigger volume";
    case Kind::Marker:
        return "Marker";
    case Kind::Track:
        return "Track";
    case Kind::Clip:
        return "Clip";
    default:
        return "Scene settings";
    }
}
/* Plural heading for a row family ("actors", ...): the registry's fields label, else the kind's name. */
std::string rows_label(const Ui &u, std::string_view key)
{
    if (const V *e = registry_entry(u, "fields", std::string(key)))
        if (auto l = text_of(member(*e, "label")); !l.empty())
            return l;
    for (Kind k : {Kind::Actor, Kind::Node, Kind::Trigger, Kind::Marker, Kind::Track})
        if (key == kind_key(k))
            return kind_label(u, k) + "s";
    return field_label(std::string(key));
}
/* Plain place of a selection, for problem rows: "Actor soldier_1", "Clip walk on track soldier_1". */
std::string where_text(Ui &u, const Sel &s);
std::string row_name(Ui &u, Kind kind, int index);
std::string track_title(Ui &u, int index);
std::string clip_title(Ui &u, const V &clip);
std::string named_caption(Ui &u, const V &clip);
std::string id_name(Ui &u, const std::string &id);
ui::Icon kind_icon(Kind k)
{
    switch (k)
    {
    case Kind::Actor:
        return ui::Icon::Person;
    case Kind::Node:
        return ui::Icon::Target;
    case Kind::Trigger:
        return ui::Icon::Cube;
    case Kind::Marker:
        return ui::Icon::Flag;
    case Kind::Track:
        return ui::Icon::Layers;
    default:
        return ui::Icon::Sequence;
    }
}
V *clips(Ui &u, int track)
{
    auto *t = rows(u, "tracks");
    if (!t || track < 0 || track >= int(t->Size()))
        return nullptr;
    auto &row = (*t)[unsigned(track)];
    return row.IsObject() && row.HasMember("clips") && row["clips"].IsArray() ? &row["clips"] : nullptr;
}
V *selected(Ui &u)
{
    const auto &s = u.sel;
    if (s.kind == Kind::Project)
        return u.doc.IsObject() ? &u.doc : nullptr;
    if (s.kind == Kind::Clip)
    {
        auto *c = clips(u, s.a);
        return c && s.b >= 0 && s.b < int(c->Size()) ? &(*c)[unsigned(s.b)] : nullptr;
    }
    auto *r = rows(u, kind_key(s.kind));
    return r && s.a >= 0 && s.a < int(r->Size()) ? &(*r)[unsigned(s.a)] : nullptr;
}
std::string sel_pointer(const Sel &s)
{
    if (s.kind == Kind::Project)
        return "";
    if (s.kind == Kind::Clip)
        return "/tracks/" + std::to_string(s.a) + "/clips/" + std::to_string(s.b);
    return std::string("/") + kind_key(s.kind) + "/" + std::to_string(s.a);
}
Sel from_pointer(std::string_view p)
{
    auto parts = pointer_parts(p);
    Sel s;
    if (parts.size() < 2)
        return s;
    const int i = index_of(parts[1]);
    if (i < 0)
        return s;
    for (Kind k : {Kind::Actor, Kind::Node, Kind::Trigger, Kind::Marker})
        if (parts[0] == kind_key(k))
            return {k, i, -1};
    if (parts[0] == "tracks")
    {
        if (parts.size() >= 4 && parts[2] == "clips" && index_of(parts[3]) >= 0)
            return {Kind::Clip, i, index_of(parts[3])};
        return {Kind::Track, i, -1};
    }
    return s;
}
void clamp_selection(Ui &u)
{
    if (u.sel.kind != Kind::Project && !selected(u))
        u.sel = {};
}
const ClipType *clip_type(const Ui &u, std::string_view type)
{
    for (auto &t : u.types)
        if (t.type == type)
            return &t;
    return nullptr;
}
std::string category_of(const Ui &u, std::string_view classname)
{
    for (auto &c : u.classes)
        if (c.classname == classname)
            return c.category;
    return {};
}
std::string track_actor(Ui &u, int track)
{
    auto *t = rows(u, "tracks");
    if (!t || track < 0 || track >= int(t->Size()))
        return {};
    return text_of(member((*t)[unsigned(track)], "actor"));
}
int find_row(Ui &u, const char *key, std::string_view id)
{
    auto *r = rows(u, key);
    if (!r)
        return -1;
    for (unsigned i = 0; i < r->Size(); ++i)
        if (text_of(member((*r)[i], "id")) == id)
            return int(i);
    return -1;
}
/* Pointer of any id in the shared namespace (actors, nodes, triggers, markers, clips). */
std::string id_pointer(Ui &u, std::string_view id)
{
    if (id.empty())
        return {};
    for (Kind k : {Kind::Actor, Kind::Node, Kind::Trigger, Kind::Marker})
    {
        const int i = find_row(u, kind_key(k), id);
        if (i >= 0)
            return sel_pointer({k, i, -1});
    }
    if (auto *t = rows(u, "tracks"))
        for (unsigned i = 0; i < t->Size(); ++i)
            if (auto *c = clips(u, int(i)))
                for (unsigned j = 0; j < c->Size(); ++j)
                    if (text_of(member((*c)[j], "id")) == id)
                        return sel_pointer({Kind::Clip, int(i), int(j)});
    return {};
}
/* Ids of actors, nodes, triggers, markers and clips share 1 namespace (format contract). */
void shared_ids(Ui &u, std::set<std::string> &ids)
{
    for (const char *k : {"actors", "skit_nodes", "triggers", "markers"})
        if (auto *r = rows(u, k))
            for (auto &row : r->GetArray())
                ids.insert(text_of(member(row, "id")));
    if (auto *t = rows(u, "tracks"))
        for (auto &track : t->GetArray())
            if (auto *c = member(track, "clips"); is_array(c))
                for (auto &clip : c->GetArray())
                    ids.insert(text_of(member(clip, "id")));
}
void track_ids(Ui &u, std::set<std::string> &ids)
{
    if (auto *t = rows(u, "tracks"))
        for (auto &row : t->GetArray())
            ids.insert(text_of(member(row, "id")));
}
/* Any typed name as a valid id: lowercase letters, digits and _, starting with a letter. */
std::string id_from(std::string_view text)
{
    std::string clean;
    for (char c : text)
    {
        c = char(std::tolower((unsigned char)c));
        const char k = std::isalnum((unsigned char)c) ? c : '_';
        if (k != '_' || (!clean.empty() && clean.back() != '_'))
            clean += k;
    }
    while (!clean.empty() && clean.back() == '_')
        clean.pop_back();
    if (!clean.empty() && !std::isalpha((unsigned char)clean[0]))
        clean = "id_" + clean;
    return clean;
}
std::string unique_id(Ui &u, std::string base, bool track = false)
{
    std::string clean = id_from(base);
    if (clean.empty())
        clean = "id";
    std::set<std::string> ids;
    if (track)
        track_ids(u, ids);
    else
        shared_ids(u, ids);
    for (int n = 1;; ++n)
    {
        auto id = clean + "_" + std::to_string(n);
        if (!ids.contains(id))
            return id;
    }
}
bool valid_id(std::string_view id)
{
    if (id.empty() || !(id[0] >= 'a' && id[0] <= 'z'))
        return false;
    for (char c : id)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'))
            return false;
    return true;
}
/* Entity placement of an item as decided by validate for the current entity mode. */
const V *placement_of(Ui &u, std::string_view id)
{
    if (!u.hasValidation)
        return nullptr;
    if (auto *p = member(u.validation, "entity_placement"); is_array(p))
        for (auto &e : p->GetArray())
            if (text_of(member(e, "id")) == id)
                return &e;
    return nullptr;
}
const V *required_entity(Ui &, const V &root, std::string_view id)
{
    if (auto *p = member(root, "entity_required"); is_array(p))
        for (auto &e : p->GetArray())
            if (text_of(member(e, "id")) == id)
                return &e;
    return nullptr;
}

// ---------------------------------------------------------------- history
void touched(Ui &u)
{
    u.dirty = true;
    ++u.rev;
    u.editAt = ImGui::GetTime();
}
/* History is recorded by EditFrame (universal_redirect_edit.inl): 1 step per change, a held widget is 1 step. */
void before(Ui &u)
{
    (void)u;
}
void track_history(Ui &u)
{
    (void)u;
}
void restore(Ui &u, std::vector<std::string> &from, std::vector<std::string> &to)
{
    if (from.empty())
        return;
    J d;
    d.Parse(from.back().c_str());
    if (d.HasParseError())
        return;
    to.push_back(dump(u.doc));
    from.pop_back();
    u.doc.Swap(d);
    clamp_selection(u);
    touched(u);
}

// ---------------------------------------------------------------- worker
bool ask_other_mods(State &s, const V &question, const wchar_t *title, std::vector<std::string> &answer)
{
    const V *lines = member(question, "lines");
    const auto count = lines && lines->IsArray() ? lines->Size() : 0;
    const auto head = text_of(member(question, "head"));
    s.log += head + "\n";
    // Half of the screen for the list, with 2 rows for each line because a long one wraps.
    const auto fit = std::max(1, GetSystemMetrics(SM_CYFULLSCREEN) / (GetSystemMetrics(SM_CYMENU) * 4));
    std::string text = head + "\n\n";
    for (rapidjson::SizeType i = 0; i < count; ++i)
    {
        const auto line = text_of(&(*lines)[i]) + "\n";
        s.log += line;
        if (int(i) < fit)
            text += line;
    }
    if (int(count) > fit)
        text += "and " + std::to_string(count - fit) + " more, listed in the log\n";
    text += "\n" + text_of(member(question, "ask"));
    const int pressed = dialogs::message(GetActiveWindow(), wide(text).c_str(), title, MB_YESNOCANCEL | MB_ICONQUESTION);
    if (pressed != IDYES && pressed != IDNO)
        return false;
    answer = {text_of(member(question, "option")), text_of(member(question, pressed == IDYES ? "yes" : "no"))};
    return true;
}
Run run(const std::string &python, std::vector<std::string> args)
{
    Run r;
    try
    {
        r.code = process(args, python, &r.out, nullptr);
    }
    catch (const std::exception &e)
    {
        r.error = e.what();
    }
    return r;
}
void catalog_load(Ui &u);
void load_registry(Ui &u, Registry r)
{
    u.types.clear();
    u.classes.clear();
    u.categories.clear();
    u.groups.clear();
    u.entityModes.clear();
    u.registry = false;
    u.registryError.clear();
    u.registryDetail.clear();
    const char *failed = "Could not load the game's actor and clip lists";
    if (!r.inspect.error.empty())
    {
        u.registryError = failed;
        u.registryDetail = r.inspect.error;
        return;
    }
    if (!parse_object(u.inspect, r.inspect.out))
    {
        u.registryError = failed;
        u.registryDetail = "sequence inspect returned no JSON (exit " + std::to_string(r.inspect.code) + ")";
        return;
    }
    if (!parse_object(u.schema, r.schema.out))
    {
        u.registryError = failed;
        u.registryDetail = "sequence schema returned no JSON (exit " + std::to_string(r.schema.code) + ")";
        return;
    }
    const V *reg = member(u.inspect, "registry");
    const V *list = reg ? member(*reg, "clip_types") : nullptr;
    if (is_array(list))
        for (auto &c : list->GetArray())
        {
            ClipType t;
            t.type = text_of(member(c, "type"));
            t.label = text_of(member(c, "label"));
            if (t.label.empty())
                t.label = t.type;
            t.help = text_of(member(c, "help"));
            t.group = text_of(member(c, "group"));
            t.receiver = text_of(member(c, "receiver"));
            if (auto *cats = member(c, "actor_categories"); is_array(cats))
            {
                t.anyCategory = false;
                for (auto &x : cats->GetArray())
                    if (x.IsString())
                        t.categories.push_back(x.GetString());
            }
            if (auto *sup = member(c, "support"))
            {
                t.status = text_of(member(*sup, "status"));
                if (auto *x = member(*sup, "reasons"); is_array(x))
                    for (auto &v : x->GetArray())
                        if (v.IsString())
                            t.reasons.push_back(v.GetString());
                if (auto *x = member(*sup, "apis"); is_array(x))
                    for (auto &v : x->GetArray())
                        if (v.IsString())
                            t.apis.push_back(v.GetString());
            }
            if (auto *p = member(c, "params"); p && p->IsObject())
                for (auto &m : members(*p))
                    t.params.push_back({m.name.GetString(), &m.value});
            if (std::find(u.groups.begin(), u.groups.end(), t.group) == u.groups.end())
                u.groups.push_back(t.group);
            u.types.push_back(std::move(t));
        }
    if (auto *modes = reg ? member(*reg, "entity_modes") : nullptr; is_array(modes))
        for (auto &x : modes->GetArray())
            if (x.IsString())
                u.entityModes.push_back(x.GetString());
    if (auto *e = member(u.inspect, "entity_classes"); is_array(e))
        for (auto &c : e->GetArray())
        {
            EntityClass k{text_of(member(c, "classname")), text_of(member(c, "native_class")),
                          text_of(member(c, "category"))};
            if (std::find(u.categories.begin(), u.categories.end(), k.category) == u.categories.end())
                u.categories.push_back(k.category);
            u.classes.push_back(std::move(k));
        }
    std::sort(u.categories.begin(), u.categories.end());
    catalog_load(u);
    if (u.types.empty())
    {
        u.registryError = failed;
        u.registryDetail = "sequence inspect listed no clip types";
        return;
    }
    u.registry = true;
}
/* The game folder RUT's settings name (Settings > Game folder), as the install root. */
std::string game_root(const State &s)
{
    auto it = s.deps.find("gamePaks");
    return it == s.deps.end() || it->second.empty()
               ? std::string()
               : path_text(rsr::map::normalize_game_install(path_utf8(it->second)), false);
}
std::vector<std::string> inspect_args(const State &s)
{
    std::vector<std::string> a = {"sequence", "inspect"};
    if (auto g = game_root(s); !g.empty())
    {
        a.push_back("--game-root");
        a.push_back(g);
    }
    return a;
}
/* Where the worker reads aisettings and resolves relative preview paths: the game folder and the saved
   project folder. */
void source_args(const Ui &u, const State &s, std::vector<std::string> &a)
{
    if (!u.path.empty())
    {
        a.push_back("--project-dir");
        a.push_back(path_text(path_utf8(u.path).parent_path(), false));
    }
    if (auto g = game_root(s); !g.empty())
    {
        a.push_back("--game-root");
        a.push_back(g);
    }
}
/* The asset locator cache RUT's package browser maintains beside the executable. */
std::string locator_cache()
{
    return path_text(executable().parent_path() / "resource-assets.cache", false);
}
void start_registry(Ui &u, const State &s)
{
    if (u.registryJob.valid())
        return;
    u.registryError.clear();
    /* inspect and schema are independent worker runs: both start at once. */
    u.registryJob = std::async(std::launch::async, [python = s.python, args = inspect_args(s)] {
        auto schema = std::async(std::launch::async, [&python] { return run(python, {"sequence", "schema"}); });
        Registry r;
        r.inspect = run(python, args);
        r.schema = schema.get();
        return r;
    });
}
/* The worker reads a file: the live document goes to a private temp folder. Relative preview paths resolve
   against the saved project folder through --project-dir. */
fs::path write_scratch(Ui &u, const char *name = "live.rutseq.json")
{
    if (u.scratch.empty())
        u.scratch =
            fs::temp_directory_path() / "rut-sequence" / std::to_string(GetCurrentProcessId()) / "live.rutseq.json";
    fs::create_directories(u.scratch.parent_path());
    const auto file = u.scratch.parent_path() / name;
    write(file, dump(u.doc));
    return file;
}
void apply_check(Ui &u, Check c)
{
    if (c.rev < u.loadedRev)
        return; /* checked a document that has since been replaced */
    u.checkedRev = c.rev;
    J v;
    if (parse_object(v, c.validate.out) && v.HasMember("errors"))
    {
        /* technical detail of each problem goes to the job log only */
        for (const char *key : {"errors", "warnings"})
            if (auto *l = member(v, key); is_array(l))
                for (auto &e : l->GetArray())
                    if (auto det = text_of(member(e, "detail")); !det.empty())
                        u.logQueue.push_back("ReDirect check: " + text_of(member(e, "message")) + "\n" + det);
        u.validation.Swap(v);
        u.hasValidation = true;
        u.checkedFull = c.full;
        u.checkError.clear();
    }
    else
    {
        u.hasValidation = false;
        u.checkError = "Could not check the scene. See the job log.";
        u.logQueue.push_back("ReDirect check: " +
                             (!c.validate.error.empty()
                                  ? c.validate.error
                                  : "sequence validate returned no JSON (exit " + std::to_string(c.validate.code) + ")"));
    }
    J p;
    if (parse_object(p, c.preview.out) && p.HasMember("ok") && p["ok"].IsBool() && p["ok"].GetBool())
    {
        u.preview.Swap(p);
        u.hasPreview = true;
    }
    else
        u.hasPreview = false;
}
void entity_args(const std::string &mode, std::vector<std::string> &a)
{
    if (!mode.empty())
    {
        a.push_back("--entities");
        a.push_back(mode);
    }
}
/* The per-edit check skips package lookup (seconds per call); the full check and the package preview use it. */
Check run_check(const std::string &python, const std::string &file, unsigned long long rev, bool full,
                const std::string &mode, const std::vector<std::string> &sources)
{
    Check c;
    c.rev = rev;
    c.full = full;
    std::vector<std::string> a = {"sequence", "validate", "--input", file};
    if (full)
    {
        a.push_back("--locator-cache");
        a.push_back(locator_cache());
    }
    else
        a.push_back("--no-locator");
    entity_args(mode, a);
    a.insert(a.end(), sources.begin(), sources.end());
    std::vector<std::string> p = {"sequence", "preview-data", "--input", file, "--no-locator"};
    p.insert(p.end(), sources.begin(), sources.end());
    /* validate and preview-data only read the scratch file: run them side by side. */
    auto preview = std::async(std::launch::async, [&python, &p] { return run(python, p); });
    c.validate = run(python, a);
    c.preview = preview.get();
    return c;
}
std::vector<std::string> sources_of(const Ui &u, const State &s)
{
    std::vector<std::string> a;
    source_args(u, s, a);
    return a;
}
/* What the package lookup depends on: each actor's resolved model and the sequences its clips play. */
std::string package_key(const Ui &u)
{
    std::string k;
    if (!u.hasPreview)
        return k;
    if (auto *ac = member(u.preview, "actors"); is_array(ac))
        for (auto &a : ac->GetArray())
        {
            k += text_of(member(a, "id")) + "\x1f";
            if (auto *m = member(a, "model"))
                k += text_of(member(*m, "model"));
            k += "\x1e";
            if (auto *sg = member(a, "animation_segments"); is_array(sg))
                for (auto &x : sg->GetArray())
                    k += text_of(member(x, "clip")) + "=" + text_of(member(x, "sequence")) + "\x1d";
            k += "\n";
        }
    return k;
}
Run run_package_preview(const std::string &python, const std::string &file, const std::vector<std::string> &sources)
{
    std::vector<std::string> a = {"sequence", "preview-data", "--input", file, "--locator-cache", locator_cache()};
    a.insert(a.end(), sources.begin(), sources.end());
    return run(python, a);
}
/* The shared index of the game files, brought up to date first. Packages it cannot read are reported. */
#include "universal_redirect_assets.inl"
Run run_index()
{
    Run r;
    rsr::job_log::Job log("redirect", "read the index of the game files");
    if (!rsr::wait_installed_asset_index(&r.error))
    {
        log.fail(r.error);
        r.code = 2;
        return r;
    }
    r.code = 0;
    if (auto status = rsr::installed_asset_index_status(); !status.notice.empty())
    {
        r.out = "Some game files could not be read";
        rsr::job_log::warn(status.notice);
        r.detail = std::move(status.notice);
    }
    return r;
}
void apply_index(Ui &u, const std::string &root, const Run &r)
{
    u.indexedRoot = root;
    u.pkgKey.clear(); /* look up again with the updated index */
    u.indexError = r.code != 0 ? std::string("The game files could not be read") : r.out;
    if (r.code != 0)
        u.logQueue.push_back("ReDirect: reading the game files failed\n" +
                             (!r.error.empty() ? r.error : "exit " + std::to_string(r.code)));
    if (!r.detail.empty())
        u.logQueue.push_back("ReDirect: " + r.out + "\n" + r.detail);
}
void apply_package_preview(Ui &u, const Run &r)
{
    J p;
    if (parse_object(p, r.out) && p.HasMember("actors"))
    {
        u.pkg.Swap(p);
        u.hasPkg = true;
        u.pkgError.clear();
    }
    else
    {
        u.pkgError = "The game files could not be searched for models and animations. Details in the job log.";
        u.logQueue.push_back("ReDirect: game file lookup failed\n" +
                             (!r.error.empty() ? r.error
                                               : "sequence preview-data returned no JSON (exit " +
                                                     std::to_string(r.code) + ")"));
    }
}
/* Off the UI thread, 1 at a time, only when the models or sequences named changed since the last lookup. */
void schedule_package_preview(Ui &u, State &s)
{
    if (!u.open || !u.hasPreview || u.pkgJob.valid() || u.checkedRev != u.rev)
        return;
    if (u.indexJob.valid())
        return;
    if (auto root = game_root(s); !root.empty() && root != u.indexedRoot)
    {
        u.indexRoot = root;
        u.indexJob = std::async(std::launch::async, [] { return run_index(); });
        return;
    }
    auto key = package_key(u);
    if (key == u.pkgKey)
        return;
    std::string file;
    try
    {
        file = path_text(write_scratch(u, "packages.rutseq.json"), false);
    }
    catch (const std::exception &e)
    {
        u.pkgError = "The game files could not be searched for models and animations. Details in the job log.";
        u.logQueue.push_back(std::string("ReDirect: game file lookup could not start\n") + e.what());
        u.pkgKey = key;
        return;
    }
    u.pkgKey = std::move(key);
    u.pkgJob = std::async(std::launch::async, [python = s.python, file, sources = sources_of(u, s)] {
        return run_package_preview(python, file, sources);
    });
}
/* Edits re-check after a short pause; asset lookup runs only on request. */
void schedule_check(Ui &u, State &s)
{
    if (!u.open || !u.registry || u.checkJob.valid() || u.drag)
        return;
    if (u.checkedRev == u.rev && !u.fullPending)
        return;
    if (!u.fullPending && u.editAt >= 0 && ImGui::GetTime() - u.editAt < .35)
        return;
    std::string file;
    try
    {
        file = path_text(write_scratch(u), false);
    }
    catch (const std::exception &e)
    {
        u.checkError = e.what();
        u.checkedRev = u.rev;
        u.fullPending = false; /* retry on the next edit, not every frame */
        return;
    }
    const bool full = u.fullPending;
    u.fullPending = false;
    const auto rev = u.rev;
    const auto python = s.python;
    const auto mode = u.entityMode;
    const auto sources = sources_of(u, s);
    u.checkJob = std::async(std::launch::async, [=] { return run_check(python, file, rev, full, mode, sources); });
}
void set_doc(Ui &u, J &&d, const std::string &path, bool dirty)
{
    u.doc.Swap(d);
    u.path = path;
    u.dirty = dirty;
    if (!u.pendingMap.empty())
    {
        set_member(u.doc, "map_file", V(u.pendingMap.c_str(), u.doc.GetAllocator()), u.doc.GetAllocator());
        u.pendingMap.clear();
        u.dirty = true;
    }
    u.mapPending = true; /* viewport() opens the scene's map, or closes the last one */
    u.open = true;
    u.undo.clear();
    u.redo.clear();
    u.sel = {};
    u.time = 0;
    u.playing = false;
    u.pxPerSec = 0;
    u.scroll = 0;
    u.vp.framed = false;
    u.hasPreview = u.hasValidation = u.hasExport = u.hasPkg = false;
    u.pkgKey.clear();
    u.pkgError.clear();
    u.focus.clear();
    u.loadedRev = ++u.rev;
    u.editAt = -1;
}

// ---------------------------------------------------------------- file commands
std::string file_dialog(bool save, const std::string &current = {})
{
    std::vector<wchar_t> p(32768, 0);
    if (!current.empty())
    {
        auto w = wide(current);
        std::copy_n(w.c_str(), std::min(w.size(), p.size() - 1), p.data());
    }
    OPENFILENAMEW o{};
    o.lStructSize = sizeof(o);
    o.lpstrFile = p.data();
    o.nMaxFile = DWORD(p.size());
    o.lpstrFilter = L"ReDirect scene (*.rutseq.json)\0*.rutseq.json\0All files\0*.*\0\0";
    o.Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    if (!(save ? rsr::dialogs::save_file(&o) : rsr::dialogs::open_file(&o)))
        return {};
    auto path = path_text(fs::path(p.data()), false);
    if (save && !path.ends_with(".rutseq.json"))
    {
        if (path.ends_with(".json"))
            path.resize(path.size() - 5);
        path += ".rutseq.json";
    }
    return path;
}
bool save(Ui &u, bool as)
{
    if (!u.open)
        return false;
    std::string path = u.path;
    if (as || path.empty())
    {
        path = file_dialog(true, path.empty() ? text_of(member(u.doc, "name")) + ".rutseq.json" : path);
        if (path.empty())
            return false;
    }
    try
    {
        write(path_utf8(path), pretty(u.doc));
    }
    catch (const std::exception &e)
    {
        tell(u, "The scene could not be saved there.", e.what());
        return false;
    }
    if (path != u.path)
        ++u.rev; /* preview paths resolve against the new folder */
    u.path = path;
    u.dirty = false;
    return true;
}
void open_file(Ui &u, const std::string &path)
{
    J d;
    try
    {
        d.Parse(read(path_utf8(path)).c_str());
    }
    catch (const std::exception &e)
    {
        tell(u, "This file could not be opened.", e.what());
        return;
    }
    if (d.HasParseError() || !d.IsObject())
    {
        tell(u, "This file is damaged or is not a ReDirect scene.", path);
        return;
    }
    set_doc(u, std::move(d), path, false);
    tell(u, {});
}
void new_project(Ui &u, State &s)
{
    if (!u.newJob.valid())
    {
        const auto python = s.python;
        u.newFrom = u.open ? pretty(u.doc) : std::string();
        u.newJob = std::async(std::launch::async, [python] { return run(python, {"sequence", "new"}); });
    }
}
/* Starting a new sequence or opening another file replaces the open one; unsaved changes are asked about
   first (leave_prompt). */
enum Leave { LeaveNone = 0, LeaveNew = 1, LeaveOpen = 2 };
void leave_now(Ui &u, State *s, int what)
{
    if (what == LeaveNew && s)
        new_project(u, *s);
    else if (what == LeaveOpen)
        if (auto p = file_dialog(false); !p.empty())
            open_file(u, p);
}
void leave(Ui &u, State *s, int what)
{
    if (u.open && u.dirty)
        u.leaveAsk = what;
    else
        leave_now(u, s, what);
}
void leave_prompt(Ui &u, State &s)
{
    const char *id = "Unsaved changes";
    if (u.leaveAsk && !ImGui::IsPopupOpen(id))
        ImGui::OpenPopup(id);
    if (!ImGui::BeginPopupModal(id, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
        return;
    ImGui::TextUnformatted("This scene has changes that are not saved.");
    const int what = u.leaveAsk;
    int go = 0;
    if (ui::primary_button("Save"))
        go = save(u, false) ? 1 : 0;
    ImGui::SameLine();
    if (ui::secondary_button("Don't save"))
        go = 1;
    ImGui::SameLine();
    if (ui::secondary_button("Cancel"))
        go = -1;
    if (go)
    {
        u.leaveAsk = 0;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
    if (go > 0)
        leave_now(u, &s, what);
}
void do_export(Ui &u, State &s, bool choose)
{
    if (!u.open)
        return;
    if ((u.dirty || u.path.empty()) && !save(u, false))
        return;
    if (choose || u.exportDir.empty())
    {
        auto d = pick(true);
        if (d.empty())
            return;
        u.exportDir = d;
    }
    std::vector<std::string> a = {"sequence", "export", "--input", u.path, "--out", u.exportDir};
    entity_args(u.entityMode, a);
    if (auto g = game_root(s); !g.empty())
        a.insert(a.end(), {"--game-root", g});
    /* The files belong in the chosen folder, so an earlier run with another folder never stands in for this one. */
    a.insert(a.end(), {"--stage-cache", "off"});
    enqueue(s, a);
    u.exportQueued = true;
    u.exportInstall = false;
    u.hasExport = false;
    u.exportError.clear();
    u.tab = PaneExport;
}
/* Saves, then installs the scene as a mod into the game folder RUT's settings name. */
void do_install(Ui &u, State &s)
{
    if (!u.open)
        return;
    const auto g = game_root(s);
    if (g.empty())
    {
        tell(u, "Set the game folder in Settings first.");
        return;
    }
    if ((u.dirty || u.path.empty()) && !save(u, false))
        return;
    std::vector<std::string> a = {"sequence", "install", "--input", u.path, "--game", g, "--game-root", g};
    entity_args(u.entityMode, a);
    /* The files belong in the chosen folder, so an earlier run with another folder never stands in for this one. */
    a.insert(a.end(), {"--stage-cache", "off"});
    enqueue(s, a);
    u.exportQueued = true;
    u.exportInstall = true;
    u.hasExport = false;
    u.exportError.clear();
    u.tab = PaneExport;
}
void poll(Ui &u, State &s)
{
    if (ready(u.registryJob))
        load_registry(u, u.registryJob.get());
    if (ready(u.checkJob))
        apply_check(u, u.checkJob.get());
    if (ready(u.pkgJob))
        apply_package_preview(u, u.pkgJob.get());
    if (ready(u.indexJob))
        apply_index(u, u.indexRoot, u.indexJob.get());
    if (ready(u.newJob))
    {
        auto r = u.newJob.get();
        J d;
        if (u.open && u.dirty && pretty(u.doc) != u.newFrom)
            u.leaveAsk = LeaveNew; /* the open scene was edited while the new one was made */
        else if (parse_object(d, r.out))
            set_doc(u, std::move(d), "", true);
        else
            tell(u, "A new scene could not be started. See the job log.", r.error);
    }
    if (u.exportQueued && !s.running)
    {
        bool queued = false;
        for (auto &job : s.queue)
            if (job.page == ReDirectPage)
                queued = true;
        if (!queued)
        {
            u.exportQueued = false;
            std::string report;
            int code = 0;
            {
                std::scoped_lock lock(s.mutex);
                report = s.reports[ReDirectPage];
                code = s.reportCodes[ReDirectPage];
            }
            J d;
            if (parse_object(d, report) &&
                (str(d, "schema") == "rut-sequence-export-v1" || str(d, "schema") == "rut-sequence-install-v1"))
            {
                /* technical detail of the result goes to the job log only */
                std::string log;
                for (const char *k : {"detail", "details"})
                    if (const V *x = member(d, k))
                        log += (log.empty() ? "" : "\n") + (x->IsString() ? std::string(x->GetString()) : joined(x, "\n"));
                if (!log.empty())
                    u.logQueue.push_back("ReDirect " + std::string(u.exportInstall ? "install" : "save as mod") +
                                         ":\n" + log);
                u.exportResult.Swap(d);
                u.hasExport = true;
            }
            else
            {
                u.exportError = u.exportInstall ? "Could not install the scene. See the job log."
                                                : "Could not save the scene as a mod. See the job log.";
                u.logQueue.push_back("ReDirect: the " + std::string(u.exportInstall ? "install" : "export") +
                                     " gave no result (exit " + std::to_string(code) + ").");
            }
        }
    }
    if (u.playing)
    {
        u.time += ImGui::GetIO().DeltaTime;
        if (u.time >= duration(u))
        {
            u.time = duration(u);
            u.playing = false;
        }
    }
    schedule_check(u, s);
    schedule_package_preview(u, s);
}

// ---------------------------------------------------------------- problems
std::vector<Problem> problems(Ui &u)
{
    std::vector<Problem> out;
    if (!u.hasValidation)
        return out;
    auto add = [&](const char *key, Tone tone) {
        if (auto *list = member(u.validation, key); is_array(list))
            for (auto &e : list->GetArray())
            {
                auto path = text_of(member(e, "path"));
                out.push_back({tone, text_of(member(e, "code")), text_of(member(e, "message")), path,
                               from_pointer(path), text_of(member(e, "fix"))});
            }
    };
    add("errors", Tone::Err);
    add("warnings", Tone::Warn);
    if (auto *list = member(u.validation, "unsupported_ops"); is_array(list))
        for (auto &e : list->GetArray())
        {
            std::string path = text_of(member(e, "path"));
            if (path.empty())
            {
                auto actor = text_of(member(e, "actor"));
                const int i = find_row(u, "actors", actor);
                if (i >= 0)
                    path = "/actors/" + std::to_string(i) + "/" + escape_pointer(text_of(member(e, "field")));
            }
            auto what = text_of(member(e, "type"));
            if (what.empty())
                what = text_of(member(e, "field"));
            const ClipType *ct = clip_type(u, what);
            /* code keeps the technical reason (shown on hover); message is the plain line */
            out.push_back({Tone::Accent, text_of(member(e, "reason")),
                           (ct ? ct->label : field_label(what)) + " works in the preview only, not in game yet",
                           path, from_pointer(path)});
        }
    return out;
}
std::string where_text(Ui &u, const Sel &s)
{
    const Sel keep = u.sel;
    u.sel = s;
    const V *obj = selected(u);
    u.sel = keep;
    if (!obj)
        return {};
    switch (s.kind)
    {
    case Kind::Project:
        return kind_label(u, Kind::Project);
    case Kind::Track:
        return "Track " + track_title(u, s.a);
    case Kind::Clip:
        return clip_title(u, *obj) + " on " + track_title(u, s.a);
    default:
        return row_name(u, s.kind, s.a);
    }
}
/* False when the package lookup reports game files it could not open. */
bool game_files_ok(Ui &u)
{
    if (!u.hasPkg)
        return true;
    auto *src = member(u.pkg, "sources");
    auto *pk = src ? member(*src, "packages") : nullptr;
    return !pk || text_of(member(*pk, "status")) == "ok" || text_of(member(*pk, "reason")).empty();
}
Tone worst(const std::vector<Problem> &list, const std::string &pointer)
{
    Tone t = Tone::Neutral;
    for (auto &p : list)
        if (p.path == pointer || p.path.starts_with(pointer + "/"))
        {
            if (p.tone == Tone::Err)
                return Tone::Err;
            if (p.tone == Tone::Warn)
                t = Tone::Warn;
            else if (t == Tone::Neutral)
                t = p.tone;
        }
    return t;
}
void select_pointer(Ui &u, const std::string &path)
{
    u.sel = from_pointer(path);
    clamp_selection(u);
    u.focus = path;
    u.focusScroll = true;
    if (u.sel.kind == Kind::Clip)
        if (auto *c = selected(u))
            u.time = std::clamp(num(member(*c, "start")), 0., duration(u));
    if (u.sel.kind == Kind::Marker)
        if (auto *m = selected(u))
            u.time = std::clamp(num(member(*m, "time")), 0., duration(u));
}

// ---------------------------------------------------------------- authoring
const V *preview_actor(Ui &u, std::string_view id)
{
    if (!u.hasPreview)
        return nullptr;
    auto *a = member(u.preview, "actors");
    if (!is_array(a))
        return nullptr;
    for (auto &row : a->GetArray())
        if (text_of(member(row, "id")) == id)
            return &row;
    return nullptr;
}
int frame_at(Ui &u, double t)
{
    const int count = int(num(member(u.preview, "frame_count"), 0));
    if (count <= 0)
        return 0;
    const double pf = num(member(u.preview, "fps"), fps(u));
    return std::clamp(int(std::lround(t * pf)), 0, count - 1);
}
/* Actor position at a time: preview motion when present, else the authored origin. */
bool actor_at(Ui &u, std::string_view id, double t, double pos[3], double ang[3], bool *visible = nullptr)
{
    ang[0] = ang[1] = ang[2] = 0;
    if (visible)
        *visible = true;
    if (auto *p = preview_actor(u, id))
    {
        const int f = frame_at(u, t);
        auto *o = member(*p, "origin");
        auto *g = member(*p, "angles");
        auto *vis = member(*p, "visible");
        if (is_array(o) && f < int(o->Size()) && read3(&(*o)[unsigned(f)], pos))
        {
            if (is_array(g) && f < int(g->Size()))
                read3(&(*g)[unsigned(f)], ang);
            if (visible && is_array(vis) && f < int(vis->Size()) && (*vis)[unsigned(f)].IsBool())
                *visible = (*vis)[unsigned(f)].GetBool();
            return true;
        }
    }
    const int i = find_row(u, "actors", id);
    if (i < 0)
        return false;
    auto &row = (*rows(u, "actors"))[unsigned(i)];
    if (!read3(member(row, "origin"), pos))
        return false;
    read3(member(row, "angles"), ang);
    return true;
}
/* Initial value of a required param, from its registry spec. */
V initial_value(Ui &u, const Param &p, int track, double at, J::AllocatorType &a)
{
    const auto &spec = *p.spec;
    if (auto *d = member(spec, "default"))
        return V(*d, a);
    const auto type = text_of(member(spec, "type"));
    if (type == "float")
        return V(num(member(spec, "min"), 0));
    if (type == "int")
        return V(int(num(member(spec, "min"), 0)));
    if (type == "bool")
        return V(false);
    if (type == "vector")
    {
        double pos[3]{}, ang[3];
        actor_at(u, track_actor(u, track), at, pos, ang);
        return vec3(pos, a);
    }
    if (type == "actor_ref" || type == "entity_name")
    {
        auto id = track_actor(u, track);
        return V(id.c_str(), a);
    }
    if (type == "marker_ref")
    {
        auto *m = rows(u, "markers");
        return V(m && m->Size() ? text_of(member((*m)[0], "id")).c_str() : "", a);
    }
    if (type == "const")
        return V(text_of(member(spec, "const_prefix")).c_str(), a);
    return V("", a);
}
/* Free gap on a track around time t; false when t sits inside a clip. */
bool gap_at(Ui &u, int track, double t, double &lo, double &hi, int skip = -1)
{
    lo = 0;
    hi = std::numeric_limits<double>::infinity();
    auto *c = clips(u, track);
    if (!c)
        return true;
    for (unsigned i = 0; i < c->Size(); ++i)
    {
        if (int(i) == skip)
            continue;
        const double s = num(member((*c)[i], "start")), e = s + num(member((*c)[i], "length"));
        if (t >= s && t < e)
            return false;
        if (e <= t)
            lo = std::max(lo, e);
        if (s >= t)
            hi = std::min(hi, s);
    }
    return true;
}
void add_clip(Ui &u, int track, const ClipType &type, double at)
{
    auto *c = clips(u, track);
    if (!c)
        return;
    double lo, hi;
    at = std::max(0., std::round(at * fps(u)) / fps(u));
    if (!gap_at(u, track, at, lo, hi))
    {
        tell(u, "That time is already covered by a clip on this track.");
        return;
    }
    /* The new clip spans the free gap at the cursor (next clip or sequence end); trimmed afterwards. */
    const double length = std::min(hi, duration(u)) - at;
    if (length <= 0)
    {
        tell(u, "No free time at that position.");
        return;
    }
    before(u);
    auto &a = u.doc.GetAllocator();
    V clip(rapidjson::kObjectType);
    clip.AddMember("id", V(unique_id(u, type.type).c_str(), a), a);
    clip.AddMember("type", V(type.type.c_str(), a), a);
    clip.AddMember("start", at, a);
    clip.AddMember("length", length, a);
    V params(rapidjson::kObjectType);
    for (auto &p : type.params)
        if (p.spec && member(*p.spec, "required") && (*p.spec)["required"].IsTrue())
            params.AddMember(V(p.name.c_str(), a), initial_value(u, p, track, at, a), a);
    clip.AddMember("params", params, a);
    c = clips(u, track);
    c->PushBack(clip, a);
    u.sel = {Kind::Clip, track, int(c->Size()) - 1};
    touched(u);
}
int add_track(Ui &u, const std::string &actor, bool step = true)
{
    if (step)
        before(u);
    auto &a = u.doc.GetAllocator();
    V row(rapidjson::kObjectType);
    row.AddMember("id", V(unique_id(u, actor.empty() ? "world" : actor, true).c_str(), a), a);
    row.AddMember("actor", actor.empty() ? V(rapidjson::kNullType) : V(actor.c_str(), a), a);
    row.AddMember("clips", V(rapidjson::kArrayType), a);
    auto &list = array_member(u.doc, "tracks", a);
    list.PushBack(row, a);
    u.sel = {Kind::Track, int(list.Size()) - 1, -1};
    touched(u);
    return int(list.Size()) - 1;
}
int add_placed(Ui &u, Kind kind, const std::string &classname)
{
    before(u);
    auto &a = u.doc.GetAllocator();
    auto &list = array_member(u.doc, kind_key(kind), a);
    V row(rapidjson::kObjectType);
    std::string base = kind == Kind::Node ? "node" : kind == Kind::Trigger ? "trigger" : classname;
    row.AddMember("id", V(unique_id(u, base).c_str(), a), a);
    if (!classname.empty())
        row.AddMember("classname", V(classname.c_str(), a), a);
    double at[3]{u.target[0], u.target[1], u.target[2]};
    auto taken = [&] {
        for (Kind k : {Kind::Actor, Kind::Node, Kind::Trigger})
            if (auto *all = rows(u, kind_key(k)))
                for (auto &r : all->GetArray())
                {
                    double o[3]{};
                    if (read3(member(r, "origin"), o) && std::hypot(o[0] - at[0], o[1] - at[1]) < u.spacing * .5)
                        return true;
                }
        return false;
    };
    while (u.spacing > 0 && taken())
        at[0] += u.spacing;
    row.AddMember("origin", vec3(at, a), a);
    list.PushBack(row, a);
    u.sel = {kind, int(list.Size()) - 1, -1};
    touched(u);
    return int(list.Size()) - 1;
}
/* An actor comes with its own track (1 undo step). */
void add_actor(Ui &u, const std::string &classname)
{
    const int i = add_placed(u, Kind::Actor, classname);
    add_track(u, text_of(member((*rows(u, "actors"))[unsigned(i)], "id")), false);
    u.sel = {Kind::Actor, i, -1};
}
void add_marker(Ui &u)
{
    before(u);
    auto &a = u.doc.GetAllocator();
    auto &list = array_member(u.doc, "markers", a);
    V row(rapidjson::kObjectType);
    row.AddMember("id", V(unique_id(u, "marker").c_str(), a), a);
    row.AddMember("time", u.time, a);
    list.PushBack(row, a);
    u.sel = {Kind::Marker, int(list.Size()) - 1, -1};
    touched(u);
}
void delete_selected(Ui &u);
void duplicate_clip(Ui &u)
{
    if (u.sel.kind != Kind::Clip)
        return;
    auto *src = selected(u);
    if (!src)
        return;
    const double s0 = num(member(*src, "start")), len = num(member(*src, "length")), at = s0 + len;
    double lo, hi;
    if (!gap_at(u, u.sel.a, at, lo, hi) || hi - at < len)
    {
        tell(u, "No free room after the clip for a copy.");
        return;
    }
    before(u);
    auto &a = u.doc.GetAllocator();
    src = selected(u);
    V copy(*src, a);
    /* set_member: a loaded clip may lack id or start (operator[] on a missing member is undefined) */
    set_member(copy, "id", V(unique_id(u, text_of(member(*src, "type"))).c_str(), a), a);
    set_member(copy, "start", V(at), a);
    auto *c = clips(u, u.sel.a);
    c->PushBack(copy, a);
    u.sel.b = int(c->Size()) - 1;
    touched(u);
}
/* Renaming an id updates every reference to it: track actors, the start block and clip
   params whose registry type is a reference (actor_ref, entity_name, marker_ref). */
void rename_references(Ui &u, const std::string &from, const std::string &to)
{
    auto &a = u.doc.GetAllocator();
    if (u.doc.HasMember("start") && u.doc["start"].IsObject())
        for (auto &m : members(u.doc["start"]))
            if (m.value.IsString() && from == m.value.GetString())
                m.value.SetString(to.c_str(), a);
    if (auto *all = rows(u, "actors"))
        for (auto &row : all->GetArray())
            if (row.HasMember("parent") && row["parent"].IsString() && from == row["parent"].GetString())
                row["parent"].SetString(to.c_str(), a);
    if (auto *t = rows(u, "tracks"))
        for (auto &track : t->GetArray())
        {
            if (track.HasMember("actor") && track["actor"].IsString() && from == track["actor"].GetString())
                track["actor"].SetString(to.c_str(), a);
            if (!track.HasMember("clips") || !track["clips"].IsArray())
                continue;
            for (auto &clip : track["clips"].GetArray())
            {
                auto *type = clip_type(u, text_of(member(clip, "type")));
                if (!type || !clip.HasMember("params") || !clip["params"].IsObject())
                    continue;
                for (auto &p : type->params)
                {
                    auto kind = text_of(member(*p.spec, "type"));
                    if (kind != "actor_ref" && kind != "entity_name" && kind != "marker_ref")
                        continue;
                    auto &params = clip["params"];
                    if (params.HasMember(p.name.c_str()) && params[p.name.c_str()].IsString() &&
                        from == params[p.name.c_str()].GetString())
                        params[p.name.c_str()].SetString(to.c_str(), a);
                }
            }
        }
}

// ---------------------------------------------------------------- inspector widgets
void field_marker(Ui &u, const std::vector<Problem> &list, const std::string &pointer)
{
    const Tone t = worst(list, pointer);
    if (u.focus == pointer && u.focusScroll)
    {
        ImGui::SetScrollHereY(.3f);
        u.focusScroll = false;
    }
    if (t == Tone::Neutral && u.focus != pointer)
        return;
    const auto mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    ImGui::GetWindowDrawList()->AddRect({mn.x - 2, mn.y - 2}, {mx.x + 2, mx.y + 2},
                                        ui::tone_color(t == Tone::Neutral ? Tone::Accent : t), ui::met().radius_s);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
    {
        std::string tipText;
        for (auto &p : list)
            if (p.path == pointer || p.path.starts_with(pointer + "/"))
            {
                if (!tipText.empty())
                    tipText += "\n";
                tipText += p.message;
                if (!p.fix.empty())
                    tipText += "\n" + p.fix;
            }
        if (!tipText.empty())
            tips::show(tipText);
    }
}
/* Combo over the ids of row families ("actors", ...). */
bool id_combo(Ui &u, const char *id, std::string &value, std::initializer_list<const char *> keys,
              const char *none = nullptr)
{
    bool changed = false;
    const std::string shown = value.empty() && none ? none : id_name(u, value);
    const bool open = ImGui::BeginCombo(id, shown.c_str());
    tips::show(tips::Id::RefPick);
    if (open)
    {
        if (none)
        {
            if (ImGui::Selectable(none, value.empty()))
            {
                value.clear();
                changed = true;
            }
            tips::show(tips::Id::RefNone);
        }
        for (const char *k : keys)
            if (auto *r = rows(u, k))
            {
                if (r->Empty())
                    continue;
                const auto heading = rows_label(u, k);
                ImGui::SeparatorText(heading.c_str());
                for (auto &row : r->GetArray())
                {
                    auto rid = text_of(member(row, "id"));
                    if (ImGui::Selectable((id_name(u, rid) + "##" + rid).c_str(), rid == value))
                    {
                        value = rid;
                        changed = true;
                    }
                    tips::show(heading);
                }
            }
        ImGui::EndCombo();
    }
    return changed;
}
const V *registry_table(const Ui &u, const char *key)
{
    const V *reg = member(u.inspect, "registry");
    const V *t = reg ? member(*reg, key) : nullptr;
    return t && t->IsObject() ? t : nullptr;
}
/* A readable name for a raw engine name, by the registry's display_names rules: drop the first matching prefix,
   split on _, swap each word through words (an empty swap drops it), capitalise the first word. */
std::string display_name(const Ui &u, std::string raw)
{
    const V *dn = registry_table(u, "display_names");
    if (!dn)
        return field_label(raw);
    if (auto *p = member(*dn, "drop_prefixes"); is_array(p))
        for (auto &x : p->GetArray())
            if (x.IsString() && raw.size() > x.GetStringLength() && raw.compare(0, x.GetStringLength(), x.GetString()) == 0)
            {
                raw.erase(0, x.GetStringLength());
                break;
            }
    const V *words = member(*dn, "words");
    std::string out, word;
    std::istringstream in(raw);
    while (std::getline(in, word, '_'))
    {
        if (word.empty())
            continue;
        std::string key = word;
        for (auto &ch : key)
            ch = char(std::tolower(static_cast<unsigned char>(ch)));
        if (const V *w = words && words->IsObject() ? member(*words, key.c_str()) : nullptr; w && w->IsString())
        {
            word = w->GetString();
            if (word.empty())
                continue;
        }
        out += (out.empty() ? "" : " ") + word;
    }
    if (out.empty())
        return field_label(raw);
    out[0] = char(std::toupper(static_cast<unsigned char>(out[0])));
    return out;
}
/* The name an entity class is shown by. Every class picker and label goes through here. */
std::string class_label(const Ui &u, const std::string &classname)
{
    return display_name(u, classname);
}
/* Plain names: everything the UI shows for a character, object, position, zone, marker, track or clip. The stored
   ids stay untouched (scripts and references use them); a row shows its label, else a name derived from its type,
   numbered when several rows of a kind share it. Saved scenes without labels get the same derived names. */
std::string unnumbered_name(Ui &u, Kind kind, const V &row)
{
    if (auto l = text_of(member(row, "label")); !l.empty())
        return l;
    if (kind == Kind::Actor || kind == Kind::Trigger)
        if (auto c = text_of(member(row, "classname")); !c.empty())
            return class_label(u, c);
    return kind_label(u, kind);
}
std::string row_name(Ui &u, Kind kind, int index)
{
    auto *r = rows(u, kind_key(kind));
    if (!r || index < 0 || unsigned(index) >= r->Size())
        return {};
    const auto &row = (*r)[unsigned(index)];
    const auto base = unnumbered_name(u, kind, row);
    if (!text_of(member(row, "label")).empty())
        return base;
    int same = 0, nth = 0;
    for (unsigned i = 0; i < r->Size(); ++i)
        if (text_of(member((*r)[i], "label")).empty() && unnumbered_name(u, kind, (*r)[i]) == base)
        {
            ++same;
            if (int(i) == index)
                nth = same;
        }
    return same > 1 ? base + " " + std::to_string(nth) : base;
}
/* The clip group every clip of the track belongs to; empty when they differ or there are none. */
std::string track_group(Ui &u, int index)
{
    std::string group;
    if (auto *c = clips(u, index))
        for (auto &clip : c->GetArray())
        {
            const ClipType *t = clip_type(u, text_of(member(clip, "type")));
            if (!t || (!group.empty() && group != t->group))
                return {};
            group = t->group;
        }
    return group;
}
std::string track_title(Ui &u, int index)
{
    auto *tr = rows(u, "tracks");
    if (!tr || index < 0 || unsigned(index) >= tr->Size())
        return {};
    const auto &row = (*tr)[unsigned(index)];
    if (auto l = text_of(member(row, "label")); !l.empty())
        return l;
    if (auto a = text_of(member(row, "actor")); !a.empty())
    {
        const int i = find_row(u, "actors", a);
        return i >= 0 ? row_name(u, Kind::Actor, i) : display_name(u, a);
    }
    /* a track of the scene whose clips are all of 1 group, such as the camera, goes by that group */
    if (const auto group = track_group(u, index); !group.empty())
        return registry_label(u, "groups", group);
    return registry_label(u, "receivers", "world");
}
std::string clip_title(Ui &u, const V &clip)
{
    if (auto l = text_of(member(clip, "label")); !l.empty())
        return l;
    if (auto l = named_caption(u, clip); !l.empty())
        return l;
    if (const ClipType *t = clip_type(u, text_of(member(clip, "type"))))
        return t->label;
    return kind_label(u, Kind::Clip);
}
/* The plain name of any id the scene holds; a readable form of the id when nothing holds it. */
std::string id_name(Ui &u, const std::string &id)
{
    if (id.empty())
        return {};
    for (Kind k : {Kind::Actor, Kind::Node, Kind::Trigger, Kind::Marker})
        if (const int i = find_row(u, kind_key(k), id); i >= 0)
            return row_name(u, k, i);
    if (auto *tr = rows(u, "tracks"))
        for (unsigned t = 0; t < tr->Size(); ++t)
        {
            if (text_of(member((*tr)[t], "id")) == id)
                return track_title(u, int(t));
            if (auto *c = member((*tr)[t], "clips"); is_array(c))
                for (auto &clip : c->GetArray())
                    if (text_of(member(clip, "id")) == id)
                        return clip_title(u, clip);
        }
    return display_name(u, id);
}
/* The Add menu entry a catalog category belongs to (registry categories.map, else fallback_menu). */
std::string category_menu(const Ui &u, const std::string &cat, std::string *label = nullptr)
{
    const V *c = registry_table(u, "categories");
    const V *map = c ? member(*c, "map") : nullptr;
    const V *e = map && map->IsObject() ? member(*map, cat.c_str()) : nullptr;
    if (label)
        *label = e ? text_of(member(*e, "label")) : std::string();
    if (label && label->empty())
        *label = cat.empty() ? "Other" : cat;
    const std::string m = e ? text_of(member(*e, "menu")) : std::string();
    return !m.empty() ? m : c ? text_of(member(*c, "fallback_menu")) : std::string();
}
/* Classes in the registry's Add menus (menus in table order, categories inside); returns the picked class.
   only: show just that menu's classes, without the menu level. */
std::string class_menu(Ui &u, const std::string &current = {}, const std::string &only = {})
{
    std::string picked;
    auto items = [&](const std::string &cat) {
        for (auto &c : u.classes)
            if (c.category == cat)
            {
                if (ImGui::MenuItem(class_label(u, c.classname).c_str(), nullptr, c.classname == current))
                    picked = c.classname;
                tips::show(("Name in map files: " + c.classname).c_str());
            }
    };
    auto menu_body = [&](const std::string &key) {
        std::vector<std::pair<std::string, std::string>> cats;
        for (auto &cat : u.categories)
        {
            std::string label;
            if (category_menu(u, cat, &label) == key)
                cats.push_back({cat, label});
        }
        if (cats.size() == 1)
            items(cats[0].first);
        else
            for (auto &[cat, label] : cats)
                if (ImGui::BeginMenu(label.c_str()))
                {
                    items(cat);
                    ImGui::EndMenu();
                }
        return !cats.empty();
    };
    const V *menus = registry_table(u, "menus");
    if (!menus)
    {
        for (auto &cat : u.categories)
            if (ImGui::BeginMenu(cat.empty() ? "Other" : cat.c_str()))
            {
                items(cat);
                ImGui::EndMenu();
            }
        return picked;
    }
    if (!only.empty())
    {
        if (!menu_body(only))
            ImGui::TextDisabled("Nothing of this kind in the game data");
        return picked;
    }
    std::vector<std::string> used;
    for (auto &cat : u.categories)
        used.push_back(category_menu(u, cat));
    for (auto &m : members(*menus))
    {
        const std::string key = m.name.GetString();
        if (std::find(used.begin(), used.end(), key) == used.end())
            continue;
        std::string label = text_of(member(m.value, "label"));
        if (ImGui::BeginMenu((label.empty() ? field_label(key) : label).c_str()))
        {
            menu_body(key);
            ImGui::EndMenu();
        }
        tips::show(text_of(member(m.value, "help")).c_str());
    }
    return picked;
}
const V *package_actor(Ui &u, std::string_view id);
const V *segment_of(const V *pa, const std::string &clip);
std::string model_problem(const V *m);
/* NPC settings from `sequence inspect` (the game's aisettings): those whose base class is the actor's class first. */
bool settings_combo(Ui &u, const char *id, std::string &value, const std::string &classname)
{
    bool changed = false;
    auto *ns = member(u.inspect, "npc_settings");
    auto *list = ns ? member(*ns, "settings") : nullptr;
    const bool open = ImGui::BeginCombo(id, value.empty() ? "" : display_name(u, value).c_str(), ImGuiComboFlags_HeightLarge);
    tips::show(tips::Id::CharacterSettings);
    if (open)
    {
        if (!is_array(list) || list->Empty())
            ImGui::TextDisabled("No actor presets found. Set the game folder in Settings.");
        else
            for (int pass = 0; pass < 2; ++pass)
            {
                bool header = false;
                for (auto &x : list->GetArray())
                {
                    const bool own = text_of(member(x, "base_class")) == classname;
                    if (own != (pass == 0))
                        continue;
                    if (!header)
                    {
                        ImGui::SeparatorText(pass == 0 ? "Made for this kind" : "Others");
                        header = true;
                    }
                    const auto name = text_of(member(x, "name"));
                    if (ImGui::Selectable((display_name(u, name) + "##" + name).c_str(), name == value))
                    {
                        value = name;
                        changed = true;
                    }
                    tips::show(text_of(member(x, "model")));
                }
            }
        ImGui::EndCombo();
    }
    return changed;
}
bool class_combo(Ui &u, const char *id, std::string &value)
{
    bool changed = false;
    const bool open =
        ImGui::BeginCombo(id, value.empty() ? "Pick a kind" : class_label(u, value).c_str(), ImGuiComboFlags_HeightLarge);
    tips::show(value.empty() ? std::string(tips::entry(tips::Id::EntityType).text)
                             : tips::named(tips::Id::EntityType, value));
    if (open)
    {
        auto c = class_menu(u, value);
        if (!c.empty())
        {
            value = c;
            changed = true;
        }
        ImGui::EndCombo();
    }
    return changed;
}
void id_field(Ui &u, V &obj, const std::string &pointer, const std::vector<Problem> &list, bool trackId)
{
    if (u.idPointer != pointer || !u.idEditing)
    {
        u.idPointer = pointer;
        u.idText = text_of(member(obj, "id"));
    }
    ui::prop_label("Name");
    ImGui::InputText("##id", &u.idText);
    tips::show(tips::Id::IdField);
    u.idEditing = ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit())
    {
        const auto old = text_of(member(obj, "id"));
        std::set<std::string> ids;
        if (trackId)
            track_ids(u, ids);
        else
            shared_ids(u, ids);
        if (!valid_id(u.idText))
            u.idText = id_from(u.idText); /* any typed name works; it is stored in the form scripts accept */
        if (u.idText == old)
        {
        }
        else if (u.idText.empty())
            u.idText = old;
        else if (ids.contains(u.idText))
        {
            tell(u, "That name is already used.");
            u.idText = old;
        }
        else
        {
            before(u);
            obj["id"].SetString(u.idText.c_str(), u.doc.GetAllocator());
            if (!trackId)
                rename_references(u, old, u.idText);
            touched(u);
        }
    }
    field_marker(u, list, pointer + "/id");
}
void kv_editor(Ui &u, V &obj, const char *key)
{
    auto &a = u.doc.GetAllocator();
    auto &kv = obj[key];
    if (!kv.IsObject())
        return;
    const auto &m = ui::met();
    int remove = -1, i = 0;
    std::string renameFrom, renameTo;
    for (auto &e : members(kv))
    {
        ImGui::PushID(i);
        std::string k = e.name.GetString();
        const float w = (ImGui::GetContentRegionAvail().x - m.icon_button - m.space_s * 2) * .5f;
        ImGui::SetNextItemWidth(w);
        if (ImGui::InputText("##k", &k, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CharsNoBlank))
            if (!k.empty() && k != e.name.GetString() && !kv.HasMember(k.c_str()))
            {
                renameFrom = e.name.GetString();
                renameTo = k;
            }
        tips::show(tips::Id::KvName);
        ImGui::SameLine(0, m.space_s);
        ImGui::SetNextItemWidth(w);
        std::string v = e.value.IsString() ? e.value.GetString() : dump(e.value);
        if (ImGui::InputText("##v", &v))
        {
            e.value.SetString(v.c_str(), a);
            touched(u);
        }
        tips::show(tips::Id::KvValue);
        track_history(u);
        ImGui::SameLine(0, m.space_s);
        if (ui::icon_button("##rm", ui::Icon::Close, nullptr))
            remove = i;
        tips::show(tips::Id::KvRemove);
        ImGui::PopID();
        ++i;
    }
    if (!renameFrom.empty())
    {
        before(u);
        V value(kv[renameFrom.c_str()], a);
        kv.RemoveMember(renameFrom.c_str());
        kv.AddMember(V(renameTo.c_str(), a), value, a);
        touched(u);
    }
    if (remove >= 0)
    {
        before(u);
        kv.EraseMember(kv.MemberBegin() + remove);
        touched(u);
    }
    const bool addKey = ui::link_button("Add a property", ui::Icon::Plus);
    tips::show(tips::Id::KvAdd);
    if (addKey)
    {
        before(u);
        int n = 1;
        std::string k;
        do
            k = "key_" + std::to_string(n++);
        while (kv.HasMember(k.c_str()));
        kv.AddMember(V(k.c_str(), a), V("", a), a);
        touched(u);
    }
}
std::string schema_type(const V &s)
{
    auto *t = member(s, "type");
    if (!t)
        return {};
    if (t->IsString())
        return t->GetString();
    return joined(t, "|");
}
bool required_in(const V &sch, const char *key)
{
    if (auto *r = member(sch, "required"); is_array(r))
        for (auto &x : r->GetArray())
            if (x.IsString() && !std::strcmp(x.GetString(), key))
                return true;
    return false;
}
/* A string property whose pattern is the format's id pattern refers to an id. */
bool is_ref(const V &root, const V &ps)
{
    auto *defs = member(root, "$defs");
    const auto pat = text_of(member(ps, "pattern"));
    if (pat.empty())
        return false;
    if (auto *idp = defs ? member(*defs, "id") : nullptr)
        return pat == text_of(member(*idp, "pattern"));
    return pat.front() == '^' && pat.find("[a-z0-9_]") != std::string::npos;
}
using Custom = std::function<bool(const char *key, V &obj, const std::string &pointer)>;
/* Fields generated from the JSON Schema that `sequence schema` derives from the format and the registry. */
void schema_fields(Ui &u, V &obj, const V &sch, const std::string &pointer, const std::vector<Problem> &list,
                   const Custom &custom = {}, bool trackId = false)
{
    auto *props = member(sch, "properties");
    if (!props || !props->IsObject() || !obj.IsObject())
        return;
    auto &a = u.doc.GetAllocator();
    const auto &m = ui::met();
    std::vector<std::string> absent;
    /* Fixed format fields (schema const) are never shown. Fields the schema marks x-advanced and free key/value
       maps (raw engine keyvalues) go into a closed Advanced group after the rest. */
    auto advanced = [](const V &ps) {
        return (member(ps, "x-advanced") && ps["x-advanced"].IsTrue()) ||
               (schema_type(ps) == "object" && !member(ps, "properties"));
    };
    bool anyAdvanced = false;
    std::vector<std::string> absentAdvanced; /* offered under More settings even while Advanced is closed */
    auto hidden = [](const V &ps) { return member(ps, "x-hidden") && ps["x-hidden"].IsTrue(); };
    for (auto &prop : members(*props))
        if (advanced(prop.value) && !member(prop.value, "const") && !hidden(prop.value))
        {
            if (obj.HasMember(prop.name.GetString()) || required_in(sch, prop.name.GetString()))
                anyAdvanced = true;
            else
                absentAdvanced.push_back(prop.name.GetString());
        }
    bool advancedOpen = false;
    for (int pass = 0; pass < 2; ++pass)
    {
    if (pass == 1)
    {
        if (!anyAdvanced)
            break;
        ImGui::PushID(pointer.c_str());
        advancedOpen = ImGui::TreeNodeEx("Advanced", ImGuiTreeNodeFlags_SpanAvailWidth);
        tips::show(tips::Id::InsAdvanced);
        ImGui::PopID();
        if (!advancedOpen)
            break;
    }
    for (auto &prop : members(*props))
    {
        const char *key = prop.name.GetString();
        const V &ps = prop.value;
        const auto type = schema_type(ps);
        const std::string ptr = pointer + "/" + escape_pointer(key);
        if (type == "array" && member(ps, "items") && schema_type(ps["items"]) == "object")
            continue; /* rows are edited through their own selection */
        if (member(ps, "const") || hidden(ps))
            continue; /* fixed by the format or set by RUT, nothing to edit */
        if (advanced(ps) != (pass == 1))
            continue;
        ImGui::PushID(key);
        if (custom && custom(key, obj, ptr))
        {
            ImGui::PopID();
            continue;
        }
        if (!std::strcmp(key, "id"))
        {
            id_field(u, obj, pointer, list, trackId);
            ImGui::PopID();
            continue;
        }
        const bool present = obj.HasMember(key), required = required_in(sch, key);
        if (!present && !required)
        {
            if (pass == 0)
                absent.push_back(key);
            ImGui::PopID();
            continue;
        }
        const auto label = schema_label(key, ps);
        const bool removable = present && !required;
        if (type == "object")
        {
            if (!present)
                obj.AddMember(V(key, a), V(rapidjson::kObjectType), a);
            bool removed = false;
            const bool openTree =
                ImGui::TreeNodeEx(label.c_str(), (advanced(ps) ? 0 : ImGuiTreeNodeFlags_DefaultOpen) |
                                                     ImGuiTreeNodeFlags_SpanAvailWidth);
            schema_help(ps);
            if (openTree)
            {
                if (member(ps, "properties"))
                    schema_fields(u, obj[key], ps, ptr, list);
                else
                    kv_editor(u, obj, key);
                bool remove = false;
                if (removable)
                {
                    remove = ui::link_button("Remove", ui::Icon::Trash);
                    tips::show(tips::Id::InsRemoveItem);
                }
                if (remove)
                {
                    before(u);
                    obj.RemoveMember(key);
                    touched(u);
                    removed = true;
                }
                ImGui::TreePop();
            }
            if (!removed)
                field_marker(u, list, ptr);
            ImGui::PopID(); /* the loop walks the schema, so removing obj's member leaves it valid */
            continue;
        }
        const float right = removable ? m.icon_button + m.space_s : 0;
        const bool number = type == "number" || type == "integer";
        ui::prop_label(label.c_str());
        schema_help(ps);
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - right);
        /* An unset required field edits a detached value, so undo snapshots taken while it is edited
           never hold a placeholder null; it joins the document once it has a value. */
        const bool placeholder = !present;
        V unset;
        V &v = placeholder ? unset : obj[key];
        if (auto *e = member(ps, "enum"); is_array(e))
        {
            auto cur = text_of(&v);
            /* each choice by the title of its oneOf entry, its description as the tooltip */
            const V *one = member(ps, "oneOf");
            auto choice = [&](const std::string &value) -> const V * {
                if (is_array(one))
                    for (auto &o : one->GetArray())
                        if (text_of(member(o, "const")) == value)
                            return &o;
                return nullptr;
            };
            auto title = [&](const std::string &value) {
                const V *o = choice(value);
                const auto t = o ? text_of(member(*o, "title")) : std::string();
                return !t.empty() ? t : value.empty() ? value : field_label(value);
            };
            auto set_choice = [&](const char *value) {
                before(u);
                v.SetString(value, a);
                touched(u);
            };
            const bool open = ImGui::BeginCombo("##e", title(cur).c_str());
            if (const V *o = choice(cur))
                tips::setting(*o);
            else
                tips::setting(ps);
            if (open)
            {
                for (auto &x : e->GetArray())
                    if (x.IsString())
                    {
                        if (ImGui::Selectable(title(x.GetString()).c_str(), cur == x.GetString()))
                            set_choice(x.GetString());
                        if (const V *o = choice(x.GetString()))
                            tips::setting(*o);
                        else
                            tips::setting(ps);
                    }
                ImGui::EndCombo();
            }
        }
        else if (type == "string|null" || (type == "string" && is_ref(u.schema, ps)))
        {
            std::string cur = text_of(&v);
            const bool nullable = type == "string|null";
            if (id_combo(u, "##ref", cur, {"actors", "skit_nodes", "triggers", "markers"},
                         nullable || !required ? "None" : nullptr))
            {
                before(u);
                if (cur.empty() && nullable)
                    v.SetNull();
                else if (cur.empty())
                    obj.RemoveMember(key);
                else
                    v.SetString(cur.c_str(), a);
                touched(u);
            }
        }
        else if (type == "string" && !std::strcmp(key, "classname"))
        {
            std::string cur = text_of(&v);
            if (class_combo(u, "##class", cur))
            {
                before(u);
                v.SetString(cur.c_str(), a);
                touched(u);
            }
        }
        else if (type == "string" && !std::strcmp(key, "aisettings"))
        {
            std::string cur = text_of(&v);
            if (settings_combo(u, "##ais", cur, text_of(member(obj, "classname"))))
            {
                before(u);
                v.SetString(cur.c_str(), a);
                touched(u);
            }
        }
        else if (type == "string")
        {
            std::string cur = text_of(&v);
            if (ImGui::InputText("##s", &cur))
            {
                v.SetString(cur.c_str(), a);
                touched(u);
            }
            tips::setting(ps);
            track_history(u);
        }
        else if (number)
        {
            const bool hasMin = member(ps, "minimum") || member(ps, "exclusiveMinimum");
            const double mn = num(member(ps, "minimum"), num(member(ps, "exclusiveMinimum"), 0));
            if (type == "integer")
            {
                int x = v.IsInt() ? v.GetInt() : int(num(&v));
                if (ImGui::InputInt("##i", &x))
                {
                    if (hasMin)
                        x = std::max(x, int(mn));
                    v.SetInt(x);
                    touched(u);
                }
                tips::setting(ps);
            }
            else
            {
                double x = num(&v);
                if (ImGui::InputDouble("##n", &x, 0, 0, "%.4g"))
                {
                    if (hasMin)
                        x = std::max(x, mn);
                    v.SetDouble(x);
                    touched(u);
                }
                tips::setting(ps);
            }
            track_history(u);
        }
        else if (type == "boolean")
        {
            bool x = v.IsBool() && v.GetBool();
            if (ImGui::Checkbox("##b", &x))
            {
                before(u);
                v.SetBool(x);
                touched(u);
            }
            tips::setting(ps);
        }
        else if (type == "array" && member(ps, "items") && schema_type(ps["items"]) == "number")
        {
            const int n = std::max(1, int(num(member(ps, "minItems"), num(member(ps, "maxItems"), 1))));
            std::vector<double> x(size_t(n), 0.);
            if (v.IsArray())
                for (unsigned i = 0; i < v.Size() && i < unsigned(n); ++i)
                    x[i] = num(&v[i]);
            if (ImGui::InputScalarN("##vec", ImGuiDataType_Double, x.data(), n, nullptr, nullptr, "%.4g"))
            {
                V arr(rapidjson::kArrayType);
                for (double d : x)
                    arr.PushBack(d, a);
                v = arr;
                touched(u);
            }
            tips::setting(ps);
            track_history(u);
        }
        else
        {
            std::string raw = v.IsNull() ? "" : dump(v);
            if (ImGui::InputText("##raw", &raw, ImGuiInputTextFlags_EnterReturnsTrue))
            {
                J d;
                d.Parse(raw.c_str());
                if (!d.HasParseError())
                {
                    before(u);
                    v.CopyFrom(d, a);
                    touched(u);
                }
            }
            tips::setting(ps);
        }
        field_marker(u, list, ptr);
        if (placeholder)
        {
            if (!unset.IsNull() || type == "string|null") /* unset required field stays unset */
                obj.AddMember(V(key, a), unset, a);
        }
        else if (removable)
        {
            ImGui::SameLine(0, m.space_s);
            const bool unsetIt = ui::icon_button("##unset", ui::Icon::Close, nullptr);
            tips::show(tips::Id::InsUnset);
            if (unsetIt)
            {
                before(u);
                obj.RemoveMember(key);
                touched(u);
            }
        }
        ImGui::PopID();
    }
    }
    if (advancedOpen)
        ImGui::TreePop();
    absent.insert(absent.end(), absentAdvanced.begin(), absentAdvanced.end());
    if (!absent.empty())
    {
        ImGui::PushID(pointer.c_str());
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
        const bool more = ImGui::BeginCombo("##addfield", "More settings");
        tips::show(tips::Id::InsMoreSettings);
        if (!more)
            RSR_TUT_TARGET("redirect.props.more");
        if (more)
        {
            for (auto &k : absent)
            {
                const bool add = ImGui::Selectable(schema_label(k.c_str(), (*props)[k.c_str()]).c_str());
                tips::setting((*props)[k.c_str()]);
                if (add)
                {
                    const V &ps = (*props)[k.c_str()];
                    const auto type = schema_type(ps);
                    before(u);
                    V v;
                    if (type == "boolean")
                        v.SetBool(false);
                    else if (type == "integer")
                        v.SetInt(0);
                    else if (type == "number")
                        v.SetDouble(0);
                    else if (type == "object")
                        v.SetObject();
                    else if (type == "array")
                    {
                        v.SetArray();
                        for (int i = 0; i < int(num(member(ps, "minItems"), 0)); ++i)
                            v.PushBack(0., a);
                    }
                    else if (type == "string|null")
                        v.SetNull();
                    else
                        v.SetString("", a);
                    obj.AddMember(V(k.c_str(), a), v, a);
                    touched(u);
                }
            }
            ImGui::EndCombo();
        }
        ImGui::PopID();
    }
}
/* Clip params from the registry spec of the clip type. */
/* Names of game assets of the package asset type a registry asset kind declares ("asset_type"), from the
   scene's packages and the game sound bank; nullptr with a plain reason while there is no list. */
const std::vector<std::string> *asset_names(Ui &u, const V *kind, std::string &why);
/* main: only what the clip needs, has or starts with, without the setting named `skip`. */
void param_fields(Ui &u, V &clip, const ClipType &type, int track, const std::string &pointer,
                  const std::vector<Problem> &list, bool main = false, const std::string &skip = {})
{
    auto &a = u.doc.GetAllocator();
    if (!clip.HasMember("params") || !clip["params"].IsObject())
        set_member(clip, "params", V(rapidjson::kObjectType), a);
    V &params = clip["params"];
    const auto &m = ui::met();
    const V *reg = member(u.inspect, "registry");
    if (type.params.empty() && !main)
        ImGui::TextDisabled("This clip has no settings.");
    for (auto &p : type.params)
    {
        const V &spec = *p.spec;
        if (main && (p.name == skip || !(params.HasMember(p.name.c_str()) ||
                                         (member(spec, "required") && spec["required"].IsTrue()) ||
                                         (member(spec, "default") && !member(spec, "advanced")))))
            continue;
        const auto kind = text_of(member(spec, "type"));
        const bool required = member(spec, "required") && spec["required"].IsTrue();
        const char *key = p.name.c_str();
        const bool present = params.HasMember(key);
        const std::string ptr = pointer + "/params/" + escape_pointer(p.name);
        ImGui::PushID(key);
        /* The registry's own label and help for the setting when it gives them; required ones are marked. */
        std::string label = text_of(member(spec, "label"));
        if (label.empty())
            label = field_label(p.name);
        ui::prop_label((label + (required ? " *" : "")).c_str());
        /* the registry's help for the setting (help, else about); required ones say so */
        std::string help = tips::data(&spec);
        if (required && !help.empty())
            help += "\nNeeded for this clip";
        tips::show(help);
        (void)reg;
        const bool unverified = member(spec, "unverified") != nullptr;
        const float right = (present && !required ? m.icon_button + m.space_s : 0) + (unverified ? m.icon_button : 0) +
                            (kind == "vector" ? m.icon_button + m.space_s : 0);
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - right);
        const V *dflt = member(spec, "default");
        auto commit = [&](V &&v, bool step) {
            if (step)
                before(u);
            set_member(params, key, std::move(v), a);
            touched(u);
        };
        if (const auto unit = text_of(member(spec, "unit")); kind == "float" && !unit.empty())
        {
            /* a length of time runs up to the clip's own unless the registry gives an end */
            const V *mn = member(spec, "min"), *mx = member(spec, "max");
            const double lo = mn ? num(mn) : -std::numeric_limits<double>::infinity(),
                         hi = mx ? num(mx) : std::numeric_limits<double>::infinity();
            double x = present ? num(&params[key]) : num(dflt);
            if (bench::slider("##t", x, mn ? lo : 0, mx ? hi : num(member(clip, "length")), lo, hi, 0,
                              ("%.2f " + unit).c_str(), help))
                commit(V(x), false);
            track_history(u);
        }
        else if (kind == "float")
        {
            double x = present ? num(&params[key]) : num(dflt);
            if (!present)
                ImGui::PushStyleColor(ImGuiCol_Text, ui::tok().dim);
            if (ImGui::InputDouble("##f", &x, 0, 0, "%.4g"))
            {
                if (auto *mn = member(spec, "min"))
                    x = std::max(x, num(mn));
                if (auto *mx = member(spec, "max"))
                    x = std::min(x, num(mx));
                commit(V(x), false);
            }
            tips::show(help);
            if (!present)
                ImGui::PopStyleColor();
            track_history(u);
        }
        else if (kind == "int")
        {
            int x = present ? int(num(&params[key])) : int(num(dflt));
            if (!present)
                ImGui::PushStyleColor(ImGuiCol_Text, ui::tok().dim);
            if (ImGui::InputInt("##i", &x))
            {
                if (auto *mn = member(spec, "min"))
                    x = std::max(x, int(num(mn)));
                if (auto *mx = member(spec, "max"))
                    x = std::min(x, int(num(mx)));
                commit(V(x), false);
            }
            tips::show(help);
            if (!present)
                ImGui::PopStyleColor();
            track_history(u);
        }
        else if (kind == "bool")
        {
            bool x =
                present ? (params[key].IsBool() && params[key].GetBool()) : (dflt && dflt->IsBool() && dflt->GetBool());
            if (ImGui::Checkbox("##b", &x))
                commit(V(x), true);
            tips::show(help);
        }
        else if (kind == "vector")
        {
            double x[3]{};
            if (present)
                read3(&params[key], x);
            else
                read3(dflt, x);
            if (ImGui::InputScalarN("##v", ImGuiDataType_Double, x, 3, nullptr, nullptr, "%.4g"))
                commit(vec3(x, a), false);
            tips::show(help);
            track_history(u);
            ImGui::SameLine(0, m.space_s);
            const bool here = ui::icon_button("##here", ui::Icon::Target, nullptr);
            tips::show(tips::Id::InsUseActorPosition);
            if (here)
            {
                double pos[3], ang[3];
                if (actor_at(u, track_actor(u, track), u.time, pos, ang))
                    commit(vec3(pos, a), true);
            }
        }
        else if (kind == "actor_ref" || kind == "entity_name")
        {
            std::string cur = present ? text_of(&params[key]) : text_of(dflt);
            if (id_combo(u, "##ref", cur, {"actors", "skit_nodes", "triggers"}))
                commit(V(cur.c_str(), a), true);
        }
        else if (kind == "marker_ref")
        {
            std::string cur = present ? text_of(&params[key]) : text_of(dflt);
            if (id_combo(u, "##marker", cur, {"markers"}))
                commit(V(cur.c_str(), a), true);
        }
        else if (kind == "string" || kind == "asset" || kind == "ident" || kind == "const")
        {
            std::string cur = present ? text_of(&params[key]) : "";
            std::string hint = dflt ? text_of(dflt) : "";
            const auto k = text_of(member(spec, "asset_kind"));
            const V *kinds = reg ? member(*reg, "asset_kinds") : nullptr;
            const V *ak = kinds && !k.empty() ? member(*kinds, k.c_str()) : nullptr;
            std::string kindName = ak ? text_of(member(*ak, "label")) : "";
            if (kindName.empty() && !k.empty())
                kindName = field_label(k);
            std::transform(kindName.begin(), kindName.end(), kindName.begin(),
                           [](unsigned char c) { return char(std::tolower(c)); });
            std::string why;
            const std::vector<std::string> *names =
                ak && member(*ak, "asset_type") ? asset_names(u, ak, why) : nullptr;
            const bool listed = ak && member(*ak, "asset_type");
            if (hint.empty() && !kindName.empty())
                hint = listed ? "Pick or type a " + kindName + " name" : "Type the " + kindName + " name";
            const char *pickText = "Pick";
            const float pickW = listed ? ImGui::CalcTextSize(pickText).x + ImGui::GetStyle().FramePadding.x * 2 +
                                             ImGui::GetStyle().ItemSpacing.x
                                       : 0;
            ImGui::SetNextItemWidth(std::max(ImGui::GetFontSize(), ImGui::GetContentRegionAvail().x - pickW));
            if (ImGui::InputTextWithHint("##s", hint.c_str(), &cur))
                commit(V(cur.c_str(), a), false);
            tips::show(help);
            track_history(u);
            /* a code constant reads by its plain name (const_prefix stripped, display_names rules) */
            if (kind == "const" && !cur.empty())
            {
                std::string choice = cur;
                if (const auto pre = text_of(member(spec, "const_prefix"));
                    !pre.empty() && choice.size() > pre.size() && choice.compare(0, pre.size(), pre) == 0)
                    choice.erase(0, pre.size());
                ImGui::TextDisabled("%s", display_name(u, choice).c_str());
                tips::show(cur);
            }
            if (listed)
            {
                ImGui::SameLine();
                ImGui::BeginDisabled(!names);
                if (ImGui::Button(pickText))
                {
                    u.assetFilter.clear();
                    ImGui::OpenPopup("asset-list");
                }
                ImGui::EndDisabled();
                tips::show("Pick from the " + kindName + " names in the game files", {}, why);
                if (names && ImGui::BeginPopup("asset-list"))
                {
                    if (ImGui::IsWindowAppearing())
                        ImGui::SetKeyboardFocusHere();
                    const std::string find = "Search " + kindName + " names";
                    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 24);
                    ImGui::InputTextWithHint("##find", find.c_str(), &u.assetFilter);
                    tips::show(tips::entry(tips::Id::CatalogSearch).text);
                    std::string want = u.assetFilter;
                    std::transform(want.begin(), want.end(), want.begin(),
                                   [](unsigned char c) { return char(std::tolower(c)); });
                    std::vector<int> shown;
                    for (int n = 0; n < int(names->size()); ++n)
                    {
                        std::string low = (*names)[unsigned(n)];
                        std::transform(low.begin(), low.end(), low.begin(),
                                       [](unsigned char c) { return char(std::tolower(c)); });
                        if (want.empty() || low.find(want) != std::string::npos)
                            shown.push_back(n);
                    }
                    if (shown.empty())
                        ImGui::TextDisabled("Nothing matches");
                    ImGui::BeginChild("##names", {ImGui::GetFontSize() * 24, ImGui::GetTextLineHeightWithSpacing() * 14});
                    ImGuiListClipper lines;
                    lines.Begin(int(shown.size()));
                    while (lines.Step())
                        for (int r = lines.DisplayStart; r < lines.DisplayEnd; ++r)
                        {
                            const auto &name = (*names)[unsigned(shown[unsigned(r)])];
                            if (ImGui::Selectable(name.c_str(), name == cur))
                            {
                                commit(V(name.c_str(), a), true);
                                ImGui::CloseCurrentPopup();
                            }
                            tips::show(name);
                        }
                    ImGui::EndChild();
                    ImGui::EndPopup();
                }
            }
        }
        else
        {
            std::string raw = present ? dump(params[key]) : "";
            if (ImGui::InputTextWithHint("##raw", "Value", &raw, ImGuiInputTextFlags_EnterReturnsTrue))
            {
                J d;
                d.Parse(raw.c_str());
                if (!d.HasParseError())
                {
                    V v;
                    v.CopyFrom(d, a);
                    commit(std::move(v), true);
                }
            }
            tips::show(help);
        }
        field_marker(u, list, ptr);
        if (unverified)
        {
            ImGui::SameLine(0, 0);
            ui::icon(ui::Icon::Warning, ui::tok().warn);
            /* the registry's own plain reason this setting may not work in game */
            const V *uv = member(spec, "unverified");
            const auto reason = uv && uv->IsString() ? std::string(uv->GetString()) : std::string();
            tips::show(reason.empty() ? std::string("May not work in game yet") : "May not work in game yet\n" + reason);
        }
        if (present && !required)
        {
            ImGui::SameLine(0, m.space_s);
            const bool reset = ui::icon_button("##reset", ui::Icon::Close, nullptr);
            tips::show(tips::Id::InsReset);
            if (reset)
            {
                before(u);
                params.RemoveMember(key);
                touched(u);
            }
        }
        ImGui::PopID();
    }
}
/* Whether the clip runs in game, in plain words; the worker's reasons and engine functions on hover. */
void support_block(const ClipType &t)
{
    const Tone tone = t.status == "supported" ? Tone::Ok : t.status == "partial" ? Tone::Warn : Tone::Err;
    const float side = ImGui::GetTextLineHeight();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy({side, side});
    ui::draw_icon(ImGui::GetWindowDrawList(), tone == Tone::Ok ? ui::Icon::Check : ui::Icon::Warning,
                  {p.x + side * .5f, p.y + side * .5f}, side, ui::tone_color(tone));
    ImGui::SameLine(0, ui::met().space_s);
    ImGui::TextDisabled("%s", support_text(t.status).c_str());
    std::string tip = t.status == "supported" ? std::string("This works in game") : support_text(t.status);
    for (auto &r : t.reasons)
        tip += "\n" + r;
    tips::show(tip);
}
bool clip_menu_items(Ui &u, int track, double at);
bool compatible(Ui &u, const ClipType &t, int track, std::string *why);
/* Whether a clip of this type works on that actor (empty: on the scene). */
bool accepts(Ui &u, const ClipType &t, const std::string &actor, std::string *why);
void placement_line(Ui &u, const std::string &id)
{
    const V *p = placement_of(u, id);
    if (!p)
        return;
    const auto where = text_of(member(*p, "placement"));
    ImGui::TextDisabled("%s", placement_text(where).c_str());
    if (const V *r = required_entity(u, u.validation, id))
    {
        ImGui::PushStyleColor(ImGuiCol_Text, ui::tok().warn);
        ImGui::TextWrapped("This can only be added to the map, not created while the scene plays.");
        ImGui::PopStyleColor();
        tips::show(joined(member(*r, "reasons"), "\n"));
    }
}
std::shared_ptr<const AssetLocator> scene_locator();
std::string locator_stamp_now();
/* The actor row with this id. */
const V *actor_row(Ui &u, const std::string &id)
{
    if (auto *all = rows(u, "actors"))
        for (auto &row : all->GetArray())
            if (text_of(member(row, "id")) == id)
                return &row;
    return nullptr;
}
/* How many parents up `id` is from the root; `through` reports whether `ancestor` is among them. */
std::size_t parent_depth(Ui &u, const std::string &id, const std::string &ancestor = {}, bool *through = nullptr)
{
    std::set<std::string> seen;
    std::string at = id;
    while (seen.insert(at).second)
    {
        const V *row = actor_row(u, at);
        at = row ? text_of(member(*row, "parent")) : std::string();
        if (at.empty())
            break;
        if (through && at == ancestor)
            *through = true;
    }
    return seen.size() - 1;
}
/* Searchable list of every model in the package index; a typed path is accepted with Enter. */
/* Game assets through the shared map asset loader (model thumbnails, model and effect previews). The module asks the
   app to mount its loaded package set into that loader; names no loaded package holds are located off the UI thread
   (the asset locator names the package of each, then the packages that hold what those assets depend on, transitively)
   and handed to the loader as providers. Each name and package is asked for once. */
struct GameAssets
{
    std::set<std::string> asked, added;
    std::set<std::uint64_t> owners; /* assets whose missing dependencies are followed */
    std::vector<std::string> waiting;
    std::shared_future<std::pair<std::vector<std::string>, std::vector<std::uint64_t>>> job;
    const void *scanned = nullptr; /* package set the last dependency pass saw */
    int polled = -1;
};
GameAssets &game_assets()
{
    static GameAssets g;
    return g;
}
void want_game_assets(const std::vector<std::string> &names = {})
{
    namespace mp = ::rsr::map;
    universal_want_game_assets();
    auto &g = game_assets();
    if (auto *device = studio_device(); device && g.polled != ImGui::GetFrameCount())
    {
        g.polled = ImGui::GetFrameCount();
        mp::map_assets_poll(device);
    }
    for (const auto &n : names)
        if (auto key = lower(n); g.asked.insert(key).second)
            g.waiting.push_back(std::move(key));
    if (g.job.valid())
    {
        if (!ready(g.job))
            return;
        const auto found = g.job.get();
        g.job = {};
        g.owners.insert(found.second.begin(), found.second.end());
        std::vector<std::string> fresh;
        for (const auto &path : found.first)
            if (g.added.insert(path).second)
                fresh.push_back(path);
        if (!fresh.empty())
            universal_add_map_providers(std::move(fresh));
    }
    if (universal_map_packages_pending())
        return;
    auto set = mp::map_assets_resolved_packages();
    const bool rescan = !g.owners.empty() && set && set.get() != g.scanned;
    if (g.waiting.empty() && !rescan)
        return;
    g.scanned = set.get();
    g.job = std::async(std::launch::async,
                       [names = std::exchange(g.waiting, {}), owners = g.owners, set] {
                           std::pair<std::vector<std::string>, std::vector<std::uint64_t>> out;
                           try
                           {
                               const auto locator = scene_locator();
                               std::set<fs::path> loaded;
                               if (set)
                                   for (const auto &p : *set)
                                       loaded.insert(p.path);
                               auto take = [&](const LocatorLookup &hit, std::uint64_t guid) {
                                   if (hit.candidates.empty())
                                       return;
                                   out.second.push_back(guid ? guid : hit.candidates.front().guid);
                                   for (const auto &c : hit.candidates)
                                       if (loaded.count(c.source.package))
                                           return;
                                   out.first.push_back(path_text(hit.candidates.front().source.package, false));
                               };
                               for (const auto &n : names)
                                   take(locator->find_name(n), 0);
                               if (set)
                                   for (const auto &d : locator->missing_dependencies(*set))
                                       if (owners.count(d.owner_guid))
                                           take(d.lookup, d.guid);
                           }
                           catch (const std::exception &)
                           {
                               /* the locator cache is being rewritten: the names are asked again by the next request */
                           }
                           return out;
                       })
                .share();
}
/* Packages asked for are still being found or opened. */
bool game_assets_busy()
{
    const auto &g = game_assets();
    return g.job.valid() || !g.waiting.empty() || universal_map_packages_pending();
}
/* The game's model list (refreshed whenever an indexer rewrites the asset cache) with u.modelLabels and the matches
   for u.modelFilter in u.modelMatches; shared by the model list and the Add tab's Props. nullptr while it loads. */
const std::vector<std::string> *model_list(Ui &u)
{
    // Refresh the list after any indexer rewrites the asset cache, keeping the old one on screen until the new one
    // is ready. A running std::async future is never released: that would block.
    if (u.modelNamesNext.valid() && ready(u.modelNamesNext))
    {
        u.modelNames = std::exchange(u.modelNamesNext, {});
        u.modelLabels.clear();
        u.modelsFiltered = false;
        u.modelSources.clear();
    }
    if (!u.modelNames.valid() || (ready(u.modelNames) && !u.modelNamesNext.valid() &&
                                  u.modelNamesStamp != locator_stamp_now()))
    {
        u.modelNamesStamp = locator_stamp_now();
        auto &next = u.modelNames.valid() ? u.modelNamesNext : u.modelNames;
        next = std::async(std::launch::async, [] {
                   static const std::string_view suffixes[]{".rmdl", ".mdl"};
                   return scene_locator()->names_ending(suffixes);
               }).share();
    }
    if (u.modelSourcesJob.valid() && ready(u.modelSourcesJob))
    {
        for (const auto &[name, source] : u.modelSourcesJob.get())
            u.modelSources.insert_or_assign(name, source);
        u.modelSourcesJob = {};
    }
    if (!ready(u.modelNames))
        return nullptr;
    const auto &names = u.modelNames.get();
    if (u.modelLabels.size() != names.size())
    {
        u.modelLabels.clear();
        u.modelLabels.reserve(names.size());
        for (const auto &n : names)
            u.modelLabels.push_back(display_name(u, path_text(fs::path(n).stem(), false)));
        u.modelsFiltered = false;
    }
    if (!u.modelsFiltered || u.filtered != u.modelFilter)
    {
        u.filtered = u.modelFilter;
        u.modelsFiltered = true;
        u.modelMatches.clear();
        std::vector<std::string> words;
        std::istringstream in(u.modelFilter);
        for (std::string w; in >> w;)
        {
            for (auto &c : w)
                c = c == '\\' ? '/' : char(std::tolower(static_cast<unsigned char>(c)));
            words.push_back(w);
        }
        for (std::size_t i = 0; i < names.size(); ++i)
            if (std::all_of(words.begin(), words.end(),
                            [&](const std::string &w) {
                                return names[i].find(w) != std::string::npos ||
                                       lower(u.modelLabels[i]).find(w) != std::string::npos;
                            }))
                u.modelMatches.push_back(i);
    }
    return &names;
}
/* A model's thumbnail at px pixels: the stored render, else the render once its packages are loaded (its name goes to
   visible: call want_game_assets) or once its source is known (to unresolved: call model_sources_request). */
bool model_thumb(Ui &u, const std::string &name, unsigned px, ImTextureRef &texture, std::vector<std::string> &visible,
                 std::vector<std::string> &unresolved)
{
    namespace mp = ::rsr::map;
    auto *device = studio_device();
    ui::ThumbRow row;
    const auto source = u.modelSources.find(name);
    const auto frame = std::uint64_t(ImGui::GetFrameCount());
    if (source == u.modelSources.end())
        unresolved.push_back(name);
    if (auto *stored = device && source != u.modelSources.end()
                           ? mp::map_model_thumbnail_stored(device, source->second, frame)
                           : nullptr)
    {
        row.texture = ImTextureRef(reinterpret_cast<ImTextureID>(stored));
        row.has_texture = true;
    }
    else if (device && source != u.modelSources.end())
    {
        std::shared_ptr<const ModelPreview> model;
        {
            std::lock_guard lock(mp::map_assets_mutex());
            model = mp::map_assets_get_model(name);
            if (!model)
                mp::map_assets_request_model(name);
        }
        if (model)
            if (const auto th = mp::map_model_thumbnail(device, model, mp::map_assets_catalog_revision(),
                                                        frame, mp::ModelThumbnailPose::reference, {},
                                                        source->second, 0, px);
                th.image)
            {
                row.texture = ImTextureRef(reinterpret_cast<ImTextureID>(th.image));
                row.has_texture = true;
            }
        // Only models without a stored thumbnail need their packages loaded.
        visible.push_back(name);
    }
    texture = row.texture;
    return row.has_texture;
}
/* Finds where the unresolved models live, off the UI thread (1 lookup at a time). */
void model_sources_request(Ui &u, std::vector<std::string> unresolved)
{
    if (u.modelSourcesJob.valid() && ready(u.modelSourcesJob))
    {
        for (const auto &[name, source] : u.modelSourcesJob.get())
            u.modelSources.insert_or_assign(name, source);
        u.modelSourcesJob = {};
    }
    if (!unresolved.empty() && !u.modelSourcesJob.valid())
        u.modelSourcesJob = std::async(std::launch::async, [wanted = std::move(unresolved)] {
                                std::map<std::string, std::string> out;
                                try
                                {
                                    const auto locator = scene_locator();
                                    for (const auto &n : wanted)
                                    {
                                        const auto hit = locator->find_name(n);
                                        std::string source;
                                        if (!hit.candidates.empty())
                                        {
                                            const auto &c = hit.candidates.front();
                                            std::error_code ec;
                                            source = std::to_string(c.guid) + "|" +
                                                     path_text(c.source.package, false) + "|" +
                                                     std::to_string(fs::file_size(c.source.package, ec)) + "|" +
                                                     std::to_string(fs::last_write_time(c.source.package, ec)
                                                                        .time_since_epoch()
                                                                        .count());
                                        }
                                        out.emplace(n, std::move(source)); // empty: render from the model only
                                    }
                                }
                                catch (const std::exception &)
                                {
                                    /* the locator cache is being rewritten: asked again next frame */
                                }
                                return out;
                            }).share();
}
bool model_picker(Ui &u, std::string &picked)
{
    const auto &m = ui::met();
    bool done = false;
    const auto *list = model_list(u);
    if (ImGui::IsWindowAppearing())
        ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(m.label_w * 5);
    if (ImGui::InputTextWithHint("##find", "Search models", &u.modelFilter,
                                 ImGuiInputTextFlags_EnterReturnsTrue) &&
        !u.modelFilter.empty())
    {
        picked = u.modelFilter;
        done = true;
    }
    tips::show(tips::Id::ModelSearch);
    ImGui::BeginChild("##models", {m.label_w * 5, m.row_h * 12});
    if (!list)
        ImGui::TextDisabled("Loading models");
    else
    {
        const auto &names = *list;
        if (names.empty())
            ImGui::TextDisabled("No models found yet. Set the game folder in Settings.");
        std::vector<std::string> visible, unresolved;
        ImGuiListClipper clip;
        clip.Begin(int(u.modelMatches.size()));
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
            {
                const auto index = u.modelMatches[std::size_t(i)];
                const auto &name = names[index];
                ui::ThumbRow row;
                row.icon = ui::Icon::Cube;
                row.title = u.modelLabels[index].c_str();
                const auto px = unsigned(
                    std::max(1l, std::lround(double(ui::met().thumb) * ImGui::GetIO().DisplayFramebufferScale.x)));
                row.has_texture = model_thumb(u, name, px, row.texture, visible, unresolved);
                if (ui::thumb_row(("##model" + name).c_str(), row))
                {
                    picked = name;
                    done = true;
                }
                tips::show(tips::named(tips::Id::Model, name));
            }
        want_game_assets(visible);
        model_sources_request(u, std::move(unresolved));
    }
    ImGui::EndChild();
    if (done)
        ImGui::CloseCurrentPopup();
    return done;
}
std::string catalog_model_class(Ui &u);
/* The class a new prop gets: derived by the catalog from the game (the model-showing class its scripts create most). */
std::string prop_class(const Ui &u)
{
    return catalog_model_class(const_cast<Ui &>(u));
}
void set_text(Ui &u, V &obj, const char *key, const std::string &value)
{
    auto &a = u.doc.GetAllocator();
    if (value.empty())
        obj.RemoveMember(key);
    else
        set_member(obj, key, V(value.c_str(), a), a);
}
#include "universal_redirect_catalog.inl"
/* Actor fields that pick from what the sequence and the game hold: model, parent and attachment. */
Custom actor_fields(Ui &u)
{
    return [&u](const char *key, V &obj, const std::string &) {
        const auto id = text_of(member(obj, "id"));
        if (!std::strcmp(key, "model"))
        {
            ui::prop_label("Model");
            std::string value = text_of(member(obj, "model"));
            if (ImGui::InputTextWithHint("##model", "Default model", &value))
            {
                set_text(u, obj, "model", value);
                touched(u);
            }
            tips::show(value.empty() ? std::string(tips::entry(tips::Id::Model).text) : tips::named(tips::Id::Model, value));
            track_history(u);
            if (ui::link_button("Pick a model", ui::Icon::Search))
                ImGui::OpenPopup("pick-model");
            tips::show(tips::Id::PickModel);
            RSR_TUT_TARGET("redirect.props.pick_model");
            if (ImGui::BeginPopup("pick-model"))
            {
                std::string pick;
                if (model_picker(u, pick))
                {
                    before(u);
                    set_text(u, obj, "model", pick);
                    touched(u);
                }
                ImGui::EndPopup();
            }
            return true;
        }
        if (!std::strcmp(key, "parent"))
        {
            ui::prop_label("Attached to");
            const auto current = text_of(member(obj, "parent"));
            const bool open = ImGui::BeginCombo("##parent", current.empty() ? "None" : id_name(u, current).c_str());
            tips::show(tips::Id::Parent);
            if (open)
            {
                if (ImGui::Selectable("None", current.empty()) && !current.empty())
                {
                    before(u);
                    obj.RemoveMember("parent");
                    obj.RemoveMember("attachment");
                    touched(u);
                }
                tips::show(tips::Id::ParentNone);
                if (auto *all = rows(u, "actors"))
                    for (auto &row : all->GetArray())
                    {
                        const auto other = text_of(member(row, "id"));
                        bool cycle = other == id;
                        parent_depth(u, other, id, &cycle);
                        if (cycle)
                            continue;
                        if (ImGui::Selectable((id_name(u, other) + "##" + other).c_str(), other == current) && other != current)
                        {
                            before(u);
                            set_text(u, obj, "parent", other);
                            obj.RemoveMember("attachment");
                            touched(u);
                        }
                        tips::show(class_label(u, text_of(member(row, "classname"))));
                    }
                ImGui::EndCombo();
            }
            return true;
        }
        if (!std::strcmp(key, "attachment"))
        {
            const auto parent = text_of(member(obj, "parent"));
            if (parent.empty())
                return true;
            ui::prop_label("Attach point");
            const auto current = text_of(member(obj, "attachment"));
            const bool open = ImGui::BeginCombo("##attachment", current.empty() ? "Center" : current.c_str(),
                                                ImGuiComboFlags_HeightLarge);
            tips::show(tips::Id::Attachment);
            if (open)
            {
                if (ImGui::Selectable("Center", current.empty()) && !current.empty())
                {
                    before(u);
                    obj.RemoveMember("attachment");
                    touched(u);
                }
                tips::show(tips::Id::AttachmentOrigin);
                const auto it = u.vp.actorModels.find(parent);
                if (it == u.vp.actorModels.end())
                    ImGui::TextDisabled("Load a model for the object it is attached to.");
                else
                    for (auto &at : it->second->attachments)
                    {
                        if (ImGui::Selectable(at.name.c_str(), at.name == current) && at.name != current)
                        {
                            before(u);
                            set_text(u, obj, "attachment", at.name);
                            touched(u);
                        }
                        tips::show(at.name);
                    }
                ImGui::EndCombo();
            }
            return true;
        }
        return false;
    };
}
#include "universal_redirect_animpicker.inl"
/* Whether the panel shows every setting of the selected clip. */
bool &clip_more()
{
    static bool more = false;
    return more;
}
/* Moves the selected clip to a track of that actor (empty: of the scene) with room for it at the same time; a track is
   made when none has room. */
void move_clip_to(Ui &u, const std::string &actor)
{
    const int from = u.sel.a, index = u.sel.b;
    auto *c = u.sel.kind == Kind::Clip ? clips(u, from) : nullptr;
    if (!c || index < 0 || unsigned(index) >= c->Size() || track_actor(u, from) == actor)
        return;
    const double start = num(member((*c)[unsigned(index)], "start")), end = start + num(member((*c)[unsigned(index)], "length"));
    int target = -1;
    auto *tracks = rows(u, "tracks");
    for (unsigned i = 0; tracks && i < tracks->Size() && target < 0; ++i)
        if (double lo, hi; track_actor(u, int(i)) == actor && clips(u, int(i)) && gap_at(u, int(i), start, lo, hi) && hi >= end)
            target = int(i);
    before(u);
    if (target < 0)
        target = add_track(u, actor, false);
    auto &a = u.doc.GetAllocator();
    c = clips(u, from); /* a new track moved the rows */
    V moved(rapidjson::kObjectType);
    moved.Swap((*c)[unsigned(index)]);
    c->Erase(c->Begin() + index);
    auto *to = clips(u, target);
    to->PushBack(moved, a);
    u.sel = {Kind::Clip, target, int(to->Size()) - 1};
    touched(u);
}
/* The clip's main settings: who does it, when, for how long, and what its type needs. The rest is under More settings. */
void clip_fields(Ui &u, V &clip, const ClipType &type, const std::string &pointer, const std::vector<Problem> &list)
{
    const int track = u.sel.a;
    const std::string actor = track_actor(u, track), world = registry_label(u, "receivers", "world");
    const double start = num(member(clip, "start")), length = num(member(clip, "length")), frame = 1 / fps(u);
    double lo = 0, hi = 0;
    if (!gap_at(u, track, start, lo, hi, u.sel.b)) /* clips that overlap in an older scene */
        lo = 0, hi = std::numeric_limits<double>::infinity();
    const double end = std::isfinite(hi) ? hi : std::max(duration(u), start + length);
    bench::heading("Clip");
    std::optional<std::string> moveTo;
    ui::prop_label("Actor");
    ImGui::SetNextItemWidth(-FLT_MIN);
    const bool open = ImGui::BeginCombo("##clip-actor", actor.empty() ? world.c_str() : id_name(u, actor).c_str());
    tips::show(tips::Id::PanelActor);
    if (open)
    {
        auto choice = [&](const std::string &id, const std::string &label) {
            std::string why;
            const bool can = id == actor || accepts(u, type, id, &why);
            if (ImGui::Selectable((label + "##" + id).c_str(), id == actor, can ? 0 : ImGuiSelectableFlags_Disabled) && id != actor)
                moveTo = id;
            tips::show(can ? label : why);
        };
        choice("", world);
        if (auto *all = rows(u, "actors"))
            for (auto &row : all->GetArray())
                choice(text_of(member(row, "id")), id_name(u, text_of(member(row, "id"))));
        ImGui::EndCombo();
    }
    auto time = [&](const char *key, double was, double barLo, double barHi, double least, double most, tips::Id tip) {
        ImGui::SetNextItemWidth(-FLT_MIN);
        double x = was;
        if (bench::slider(key, x, barLo, barHi, least, most, frame, "%.2f s", tips::entry(tip).text))
        {
            set_member(clip, key, V(x), u.doc.GetAllocator());
            touched(u);
        }
    };
    ui::prop_label("Start");
    time("start", start, lo, std::max(lo, end - length), lo, hi - length, tips::Id::PanelStart);
    ui::prop_label("Duration");
    time("length", length, frame, end - start, frame, hi - start, tips::Id::PanelDuration);
    param_fields(u, clip, type, track, pointer, list, true, sequence_param(u, type.type));
    if (type.status != "supported")
        support_block(type);
    if (std::string why; !accepts(u, type, actor, &why))
        ui::hint_box(why.c_str(), Tone::Warn);
    for (auto &p : list)
        if (p.path == pointer || p.path.starts_with(pointer + "/"))
            ui::hint_box(p.message.c_str(), p.tone == Tone::Warn ? Tone::Warn : Tone::Err, ui::Icon::Warning);
    if (moveTo)
        move_clip_to(u, *moveTo); /* last: the clip moves */
}
void inspector_body(Ui &u, V *obj, const ClipType *type, const std::vector<Problem> &list);
/* The panel of the selection: its name, its settings, and Delete pinned at the bottom. */
void inspector(Ui &u, const std::vector<Problem> &list)
{
    V *obj = selected(u);
    if (!obj)
    {
        u.sel = {};
        obj = selected(u);
    }
    if (!obj)
        return;
    const float s = bench::sc(), h = ImGui::GetContentRegionAvail().y;
    const bool scene = u.sel.kind == Kind::Project, clip = u.sel.kind == Kind::Clip;
    const auto typeName = clip ? text_of(member(*obj, "type")) : std::string();
    const ClipType *type = clip ? clip_type(u, typeName) : nullptr;
    const Sel was = u.sel;
    const float foot = scene ? 0 : (bench::kButtonH + 16) * s;
    ImGui::BeginChild("##fields", {0, std::max(1.f, h - foot)});
    ImGui::PushItemWidth(-FLT_MIN);
    inspector_body(u, obj, type, list);
    ImGui::PopItemWidth();
    ImGui::EndChild();
    if (scene)
        return;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float y = at.y + foot - bench::kButtonH * s;
    const std::string what = lower(kind_label(u, was.kind));
    const bool remove = bench::button("##delete", ui::Icon::None, "Delete " + what, {at.x, y});
    RSR_TUT_TARGET("redirect.panel.delete");
    tips::show(tips::Id::InsDelete);
    if (clip && type)
    {
        const std::string label = clip_more() ? "Main settings" : "More settings";
        const float w = bench::button_width(label);
        if (bench::button("##more", ui::Icon::None, label, {at.x + ImGui::GetWindowWidth() - 2 * (at.x - ImGui::GetWindowPos().x) - w, y}))
            clip_more() = !clip_more();
        RSR_TUT_CONTROL("redirect.panel.more");
        tips::show(clip_more() ? tips::Id::PanelLess : tips::Id::PanelMore);
    }
    if (remove && u.sel == was)
        delete_selected(u);
}
void inspector_body(Ui &u, V *obj, const ClipType *type, const std::vector<Problem> &list)
{
    const auto pointer = sel_pointer(u.sel);
    const auto typeName = text_of(member(*obj, "type"));
    auto items = [&](const char *key) -> const V * {
        auto *p = member(u.schema, "properties");
        auto *r = p ? member(*p, key) : nullptr;
        return r ? member(*r, "items") : nullptr;
    };
    auto board = [&](const V &schema, const Custom &custom = {}, bool trackId = false) {
        schema_fields(u, *obj, schema, pointer, list, custom, trackId);
    };
    /* what the panel is about */
    {
        std::string name = where_text(u, u.sel), note = kind_label(u, u.sel.kind);
        auto icon = kind_icon(u.sel.kind);
        if (u.sel.kind == Kind::Project)
            name = text_of(member(*obj, "name"));
        else if (u.sel.kind == Kind::Actor)
            note = class_label(u, text_of(member(*obj, "classname")));
        else if (u.sel.kind == Kind::Track)
            name = track_title(u, u.sel.a);
        else if (u.sel.kind == Kind::Clip)
        {
            name = clip_caption(u, u.sel.a, *obj, type);
            if (type)
            {
                note = registry_label(u, "groups", type->group) + " clip";
                if (const auto own = bench::group_icon(u, type->group); own != ui::Icon::None)
                    icon = own;
            }
            if (const auto actor = track_actor(u, u.sel.a); !actor.empty())
                note += " on " + id_name(u, actor);
        }
        bench::title(name, icon, note);
    }
    if (u.sel.kind == Kind::Clip && type && !clip_more())
    {
        const Sel was = u.sel;
        clip_fields(u, *obj, *type, pointer, list);
        if (u.sel == was && !sequence_param(u, typeName).empty() && !track_actor(u, was.a).empty())
            animpicker_panel(u, true);
        return;
    }
    switch (u.sel.kind)
    {
    case Kind::Project:
        board(u.schema);
        break;
    case Kind::Actor:
    case Kind::Node:
    case Kind::Trigger:
    case Kind::Marker: {
        if (auto *it = items(kind_key(u.sel.kind)))
            board(*it, u.sel.kind == Kind::Actor ? actor_fields(u) : Custom{});
        const auto id = text_of(member(*obj, "id"));
        placement_line(u, id);
        if (u.sel.kind == Kind::Actor)
        {
            auto cat = category_of(u, text_of(member(*obj, "classname")));
            if (!cat.empty())
            {
                std::string catLabel;
                category_menu(u, cat, &catLabel);
                ImGui::TextDisabled("Group: %s", catLabel.c_str());
            }
            // The model the preview resolved for this actor, or what is missing and the aisettings that
            // could supply it.
            const V *pk = package_actor(u, id);
            const V *pm = pk ? member(*pk, "model") : nullptr;
            if (!pm)
                if (auto *pa = preview_actor(u, id))
                    pm = member(*pa, "model");
            if (pm)
            {
                const auto model = text_of(member(*pm, "model"));
                const auto src = text_of(member(*pm, "source"));
                if (!model.empty())
                {
                    std::string from = src;
                    if (auto *st = member(*pm, "settings"))
                        from += " " + text_of(member(*st, "name"));
                    ImGui::TextDisabled("Shown with %s", path_text(path_utf8(model).filename(), false).c_str());
                    tips::show(model + "\nfrom " + from);
                }
                if (auto why = model_problem(pm); !why.empty())
                {
                    ui::hint_box(model.empty() ? "No model. Pick a model or an actor preset."
                                               : "Parts of this model could not be found.",
                                 model.empty() ? Tone::Warn : Tone::Neutral);
                    tips::show(why);
                }
                if (!member(*obj, "aisettings"))
                    if (auto *c = member(*pm, "candidates"); is_array(c) && !c->Empty())
                    {
                        std::string pick;
                        ui::prop_label("Actor preset");
                        if (settings_combo(u, "##pickais", pick, text_of(member(*obj, "classname"))) && !pick.empty())
                        {
                            before(u);
                            set_member(*obj, "aisettings", V(pick.c_str(), u.doc.GetAllocator()), u.doc.GetAllocator());
                            touched(u);
                        }
                    }
            }
            bool hasTrack = false;
            if (auto *tr = rows(u, "tracks"))
                for (auto &row : tr->GetArray())
                    if (text_of(member(row, "actor")) == id)
                        hasTrack = true;
            if (!hasTrack)
            {
                if (ui::link_button("Add a track", ui::Icon::Plus))
                    add_track(u, id);
                tips::show(tips::Id::InsAddTrack);
            }
        }
        break;
    }
    case Kind::Track: {
        if (auto *it = items("tracks"))
            board(*it, {}, true);
        if (auto *c = member(*obj, "clips"); is_array(c))
            ImGui::TextDisabled("%s", (std::to_string(c->Size()) + (c->Size() == 1 ? " clip" : " clips")).c_str());
        if (ImGui::BeginCombo("##addclip", "Add a clip at the playhead", ImGuiComboFlags_HeightLarge))
        {
            clip_menu_items(u, u.sel.a, u.time);
            ImGui::EndCombo();
        }
        tips::show(tips::Id::InsAddClip);
        RSR_TUT_TARGET("redirect.props.add_clip");
        break;
    }
    case Kind::Clip: {
        auto *it = items("tracks");
        const V *clipSchema = nullptr;
        if (it)
            if (auto *p = member(*it, "properties"))
                if (auto *c = member(*p, "clips"))
                    clipSchema = member(*c, "items");
        const int track = u.sel.a;
        Custom custom = [&](const char *key, V &clip, const std::string &ptr) -> bool {
            if (!std::strcmp(key, "type"))
            {
                ui::prop_label("Does");
                const bool openType = ImGui::BeginCombo("##type", type ? type->label.c_str() : typeName.c_str(),
                                                        ImGuiComboFlags_HeightLarge);
                tips::show(tips::Id::InsClipType);
                if (openType)
                {
                    for (auto &g : u.groups)
                    {
                        ImGui::SeparatorText(registry_label(u, "groups", g).c_str());
                        for (auto &ct : u.types)
                            if (ct.group == g)
                            {
                                std::string l = ct.label + (ct.status == "supported" ? "" : "  (" + support_text(ct.status) + ")");
                                if (ImGui::Selectable(l.c_str(), ct.type == typeName) && ct.type != typeName)
                                {
                                    before(u);
                                    auto &a = u.doc.GetAllocator();
                                    set_member(clip, "type", V(ct.type.c_str(), a), a);
                                    /* keep params the new type also declares; add its required ones */
                                    V next(rapidjson::kObjectType);
                                    for (auto &p : ct.params)
                                    {
                                        if (clip.HasMember("params") && clip["params"].IsObject() &&
                                            clip["params"].HasMember(p.name.c_str()))
                                            next.AddMember(V(p.name.c_str(), a), V(clip["params"][p.name.c_str()], a),
                                                           a);
                                        else if (member(*p.spec, "required") && (*p.spec)["required"].IsTrue())
                                            next.AddMember(V(p.name.c_str(), a),
                                                           initial_value(u, p, track, num(member(clip, "start")), a),
                                                           a);
                                    }
                                    set_member(clip, "params", std::move(next), a);
                                    touched(u);
                                }
                                tips::clip(ct);
                            }
                    }
                    ImGui::EndCombo();
                }
                field_marker(u, list, ptr);
                return true;
            }
            if (!std::strcmp(key, "params"))
            {
                const bool openSettings =
                    ImGui::TreeNodeEx("Settings", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth);
                tips::show(tips::Id::InsSettings);
                if (openSettings)
                {
                    if (type)
                        param_fields(u, clip, *type, track, pointer, list);
                    ImGui::TreePop();
                }
                return true;
            }
            return false;
        };
        if (clipSchema)
            board(*clipSchema, custom);
        if (type)
        {
            support_block(*type);
            std::string why;
            if (!compatible(u, *type, track, &why))
                ui::hint_box(why.c_str(), Tone::Warn);
        }
        else
            ui::hint_box("This clip type is not known to this version of RUT.", Tone::Err, ui::Icon::Error);
        placement_line(u, text_of(member(*obj, "id")));
        // Where the preview takes this clip's animation from, or why it has none.
        if (auto *tr = rows(u, "tracks"); tr && track >= 0 && unsigned(track) < tr->Size())
        {
            const auto actor = text_of(member((*tr)[unsigned(track)], "actor"));
            const auto clipId = text_of(member(*obj, "id"));
            const V *sg = segment_of(package_actor(u, actor), clipId);
            if (!sg)
                sg = segment_of(preview_actor(u, actor), clipId);
            if (const V *src = sg ? member(*sg, "source") : nullptr)
            {
                const auto st = text_of(member(*src, "status"));
                if (st == "local")
                    ImGui::TextDisabled("Animation from %s",
                                        path_text(path_utf8(text_of(member(*src, "rseq"))).filename(), false).c_str());
                else if (st == "package")
                {
                    ImGui::TextDisabled("Animation found in the game files");
                    tips::show(text_of(member(*src, "name")) + "\n" + text_of(member(*src, "package")));
                }
                else if (u.pkgJob.valid())
                    ImGui::TextDisabled("Finding the animation in the game files");
                else if (auto r = text_of(member(*src, "reason")); !r.empty())
                {
                    ui::hint_box("The preview cannot show this animation.", Tone::Warn);
                    tips::show(r);
                }
            }
        }
        break;
    }
    }
    /* The animations of the selected actor, to add at the playhead. */
    if (u.sel.kind == Kind::Actor || (u.sel.kind == Kind::Track && !track_actor(u, u.sel.a).empty()))
        animpicker_panel(u, false);
}

// ---------------------------------------------------------------- timeline
bool compatible(Ui &u, const ClipType &t, int track, std::string *why)
{
    return accepts(u, t, track_actor(u, track), why);
}
bool accepts(Ui &u, const ClipType &t, const std::string &actor, std::string *why)
{
    /* the registry's receivers help says which track a clip goes on */
    if ((t.receiver == "actor" && actor.empty()) || (t.receiver == "world" && !actor.empty()))
    {
        if (why)
        {
            *why = registry_help(u, "receivers", t.receiver);
            if (why->empty())
                *why = "Goes on a " + registry_label(u, "receivers", t.receiver) + ".";
        }
        return false;
    }
    if (!t.anyCategory && !actor.empty())
    {
        const int i = find_row(u, "actors", actor);
        auto cat = i >= 0 ? category_of(u, text_of(member((*rows(u, "actors"))[unsigned(i)], "classname"))) : "";
        if (std::find(t.categories.begin(), t.categories.end(), cat) == t.categories.end())
        {
            if (why)
            {
                *why = "Only works on: ";
                for (size_t k = 0; k < t.categories.size(); ++k)
                {
                    std::string label;
                    category_menu(u, t.categories[k], &label);
                    *why += (k ? ", " : "") + label;
                }
            }
            return false;
        }
    }
    return true;
}
bool clip_menu_items(Ui &u, int track, double at)
{
    bool added = false;
    for (auto &g : u.groups)
    {
        const bool open = ImGui::BeginMenu(registry_label(u, "groups", g).c_str());
        const auto groupHelp = registry_help(u, "groups", g);
        tips::show(groupHelp.empty() ? std::string(tips::entry(tips::Id::TlClipGroup).text) : groupHelp);
        if (open)
        {
            for (auto &t : u.types)
                if (t.group == g)
                {
                    std::string why;
                    const bool ok = compatible(u, t, track, &why);
                    if (!ok)
                        ImGui::BeginDisabled();
                    const bool colored = t.status == "unsupported" || t.status == "partial";
                    if (colored)
                        ImGui::PushStyleColor(ImGuiCol_Text,
                                              t.status == "unsupported" ? ui::tok().err : ui::tok().warn);
                    if (ImGui::MenuItem(t.label.c_str(), t.status == "supported" ? nullptr
                                                         : t.status == "partial" ? "partly in game"
                                                                                 : "preview only"))
                    {
                        add_clip(u, track, t, at);
                        added = true;
                    }
                    if (colored)
                        ImGui::PopStyleColor();
                    if (!ok)
                        ImGui::EndDisabled();
                    tips::clip(t, why);
                }
            ImGui::EndMenu();
        }
    }
    return added;
}
double nice_step(double raw)
{
    if (raw <= 0)
        return 1;
    const double p = std::pow(10., std::floor(std::log10(raw)));
    for (double k : {1., 2., 5., 10.})
        if (k * p >= raw)
            return k * p;
    return 10 * p;
}
/* Snap a time to clip edges, markers, the playhead and the ends within a few pixels, else to frames. */
double snap_time(Ui &u, double t, double pxPerSec, int skipTrack, int skipClip)
{
    if (!u.snap || ImGui::GetIO().KeyAlt)
        return t;
    double best = t, bestPx = ui::met().space_s;
    auto consider = [&](double c) {
        const double d = std::abs(c - t) * pxPerSec;
        if (d < bestPx)
        {
            bestPx = d;
            best = c;
        }
    };
    consider(0);
    consider(duration(u));
    consider(u.time);
    if (auto *mk = rows(u, "markers"))
        for (auto &r : mk->GetArray())
            consider(num(member(r, "time")));
    if (auto *tr = rows(u, "tracks"))
        for (unsigned i = 0; i < tr->Size(); ++i)
            if (auto *c = clips(u, int(i)))
                for (unsigned j = 0; j < c->Size(); ++j)
                {
                    if (int(i) == skipTrack && int(j) == skipClip)
                        continue;
                    const double s = num(member((*c)[j], "start"));
                    consider(s);
                    consider(s + num(member((*c)[j], "length")));
                }
    if (best == t)
        best = std::round(t * fps(u)) / fps(u);
    return best;
}
void toggle_play(Ui &u)
{
    if (!u.playing && u.time >= duration(u))
        u.time = 0;
    u.playing = !u.playing;
}
#include "universal_redirect_edit.inl"
/* The timeline's commands besides the buttons over it, for the File menu and a right click on the ruler. */
void timeline_commands(Ui &u)
{
    namespace kb = rsr::keys;
    if (ImGui::MenuItem("Go to start", kb::label("redirect.to_start").c_str()))
    {
        u.time = 0;
        u.playing = false;
    }
    RSR_TUT_CONTROL("redirect.timeline.start");
    tips::show(tips::Id::TlStart);
    if (ImGui::MenuItem("Fit whole scene"))
    {
        u.pxPerSec = 0;
        u.scroll = 0;
    }
    RSR_TUT_CONTROL("redirect.timeline.fit");
    tips::show(tips::Id::TlFit);
    const bool snapped = ImGui::MenuItem("Snap", kb::label("redirect.snap").c_str(), &u.snap);
    if (ui::tutorial::g_live)
        ui::tutorial::detail::mark_group(RSR_TUT_FAMILY_("kit.icon_toggle.", Bool), "##snap", ImGui::GetItemRectMin(),
                                         ImGui::GetItemRectMax(), snapped);
    (void)RSR_TUT_BOOL_N("kit.icon_toggle.", "##snap", &u.snap);
    tips::show(tips::Id::TlSnap);
    ImGui::Separator();
    const bool trackMenu = ImGui::BeginMenu("Add track");
    RSR_TUT_CONTROL("redirect.timeline.add_track");
    tips::show(tips::Id::TlAddTrack);
    if (trackMenu)
    {
        if (ImGui::MenuItem(registry_label(u, "receivers", "world").c_str()))
            add_track(u, "");
        RSR_TUT_TARGET("redirect.timeline.add_track.scene");
        tips::show(tips::Id::AddSceneTrack);
        if (auto *a = rows(u, "actors"); a && !a->Empty())
        {
            ImGui::SeparatorText(registry_label(u, "receivers", "actor").c_str());
            for (auto &row : a->GetArray())
            {
                auto id = text_of(member(row, "id"));
                if (ImGui::MenuItem((id_name(u, id) + "##" + id).c_str()))
                {
                    add_track(u, id);
                    break; /* the rows moved */
                }
                tips::show(tips::Id::TlAddActorTrack);
            }
        }
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem("Add marker"))
        add_marker(u);
    RSR_TUT_CONTROL("redirect.timeline.add_marker");
    tips::show(tips::Id::AddMarker);
}
/* Sizes of the timeline at UI scale 1: the row of buttons, the ruler and 1 track. */
constexpr float kControlRow = 60, kRuler = 26, kTrackRow = 56, kTrackHead = 172;
void timeline(Ui &u, const std::vector<Problem> &list)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    auto *d = ImGui::GetWindowDrawList();
    auto &io = ImGui::GetIO();
    const float s = bench::sc();
    const auto smallType = bench::type(bench::Face::Body, 15);
    const ImVec2 page = ImGui::GetWindowPos(), pageEnd{page.x + ImGui::GetWindowWidth(), page.y + ImGui::GetWindowHeight()};
    bench::fill(page, pageEnd, t.panel);
    bench::fill(page, {pageEnd.x, page.y + std::max(1.f, s)}, bench::aside());

    const float headW = kTrackHead * s, rulerH = kRuler * s, laneH = kTrackRow * s;
    const ImVec2 origin{page.x + 16 * s, page.y + kControlRow * s};
    const float width = std::max(1.f, pageEnd.x - 16 * s - origin.x), height = std::max(1.f, pageEnd.y - 8 * s - origin.y);
    const float laneX = origin.x + headW, laneW = std::max(1.f, width - headW);
    RSR_TUT_TARGET_RECT("redirect.timeline", origin, ImVec2(origin.x + width, origin.y + height));
    const double dur = std::max(duration(u), 1 / fps(u)), fit = std::max(1., double(laneW - m.space_xl)) / dur;
    /* Zoom range: the whole sequence fits the lane, down to 1 frame per label column. */
    const double minPx = fit, maxPx = std::max(fit, fps(u) * m.label_w);
    if (u.pxPerSec <= 0)
        u.pxPerSec = fit;
    u.pxPerSec = std::clamp(u.pxPerSec, minPx, maxPx);
    u.scroll = std::clamp(u.scroll, 0., std::max(0., dur - laneW / u.pxPerSec * .5));
    auto xOf = [&](double time) {
        return float(laneX + (time - u.scroll) * u.pxPerSec);
    };
    auto timeOf = [&](float x) {
        return u.scroll + (x - laneX) / u.pxPerSec;
    };
    const bool overTimeline = ImGui::IsMouseHoveringRect(origin, {origin.x + width, origin.y + height}) &&
                              ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows);
    if (overTimeline && io.MouseWheel != 0 && io.KeyCtrl)
    {
        const double at = timeOf(io.MousePos.x);
        u.pxPerSec =
            std::clamp(u.pxPerSec * std::pow(rsr::runtime_setting("sequenceTimelineWheelZoom", 1.15), io.MouseWheel),
                       minPx, maxPx);
        u.scroll = std::max(0., at - (io.MousePos.x - laneX) / u.pxPerSec);
    }
    else if (overTimeline && (io.MouseWheelH != 0 || (io.MouseWheel != 0 && io.KeyShift)))
    {
        const float w = io.MouseWheelH != 0 ? io.MouseWheelH : io.MouseWheel;
        u.scroll = std::max(0., u.scroll - w * m.label_w / u.pxPerSec);
    }

    /* Zooms round the playhead when it is in sight, else round the middle. */
    auto zoom = [&](double factor) {
        double at = xOf(u.time) >= laneX && xOf(u.time) <= laneX + laneW ? u.time : timeOf(laneX + laneW * .5f);
        const float x = xOf(at);
        u.pxPerSec = std::clamp(u.pxPerSec * factor, minPx, maxPx);
        u.scroll = std::max(0., at - (x - laneX) / u.pxPerSec);
    };
    // Play and the time at the left; undo and zoom at the right.
    {
        const float h = bench::kButtonH * s, y = page.y + 13 * s, gap = 12 * s;
        float x = page.x + 16 * s;
        const bool wasPlaying = u.playing;
        if (bench::primary("##play", u.playing ? ui::Icon::Pause : ui::Icon::Play, "", {x, y}, {48 * s, h}))
            toggle_play(u);
        tips::show(wasPlaying ? tips::Id::TlPause : tips::Id::TlPlay);
        RSR_TUT_CONTROL("redirect.timeline.play");
        x += 48 * s + gap;
        const auto clock = bench::type(bench::Face::Saira, 24), unit = bench::type(bench::Face::Body, 16);
        char now[32], total[48];
        std::snprintf(now, sizeof now, "%.2f", u.time);
        std::snprintf(total, sizeof total, "/ %.2f s", duration(u));
        const float nowW = bench::width(clock, std::string(now)), timeW = nowW + 6 * s + bench::width(unit, std::string(total));
        ImGui::SetCursorScreenPos({x, y});
        ImGui::Dummy({timeW, h});
        tips::show(tips::named(tips::Id::TlTime, "Frame " + std::to_string(int(std::lround(u.time * fps(u))))));
        bench::text(clock, {x, y}, h, bench::strong(), now);
        bench::text(unit, {x + nowW + 6 * s, y + 2 * s}, h, t.dim, total);
        const float used = x + timeW + gap;
        const double wheel = rsr::runtime_setting("sequenceTimelineWheelZoom", 1.15), press = wheel * wheel * wheel;
        x = pageEnd.x - 16 * s - bench::button_width("Zoom in");
        const bool room = x - 2 * gap - bench::button_width("Zoom out") - bench::button_width("Undo") > used;
        /* too narrow for the words: signs, with the words on hover */
        const std::string in = room ? "Zoom in" : "+", out = room ? "Zoom out" : "-";
        x = pageEnd.x - 16 * s - bench::button_width(in);
        if (bench::button("##zoom-in", ui::Icon::None, in, {x, y}, u.pxPerSec < maxPx))
            zoom(press);
        RSR_TUT_CONTROL("redirect.timeline.zoom_in");
        tips::show(tips::Id::TlZoomIn);
        x -= gap + bench::button_width(out);
        if (bench::button("##zoom-out", ui::Icon::None, out, {x, y}, u.pxPerSec > minPx))
            zoom(1 / press);
        RSR_TUT_CONTROL("redirect.timeline.zoom_out");
        tips::show(tips::Id::TlZoomOut);
        x -= gap + bench::button_width("Undo");
        if (bench::button("##undo", ui::Icon::None, "Undo", {x, y}, !u.undo.empty()))
            history_step(u, true);
        RSR_TUT_CONTROL("redirect.timeline.undo");
        tips::show(tips::Id::EditUndo);
    }

    // Ruler.
    const float rulerEnd = origin.y + rulerH;
    const float hair = std::max(1.f, std::round(s));
    d->PushClipRect({laneX, origin.y}, {laneX + laneW, rulerEnd}, true);
    const double step = nice_step(m.label_w * .66 / u.pxPerSec);
    for (double tick = std::floor(u.scroll / step) * step; tick <= timeOf(laneX + laneW); tick += step)
    {
        const float x = std::round(xOf(tick));
        char l[32];
        std::snprintf(l, sizeof l, "%g s", std::round(tick * 1000) / 1000);
        bench::fill({x, origin.y}, {x + hair, rulerEnd}, t.line);
        bench::text(smallType, {x + 7 * s, origin.y - 2 * s}, rulerH, t.dim, l);
    }
    if (auto *mk = rows(u, "markers"))
        for (unsigned i = 0; i < mk->Size(); ++i)
            bench::flag({std::round(xOf(num(member((*mk)[i], "time")))), rulerEnd - 23 * s}, row_name(u, Kind::Marker, int(i)),
                        is_selected(u, Sel{Kind::Marker, int(i), -1}));
    /* The marker under the mouse: its flag, or its pole anywhere on the ruler; the one drawn last wins. */
    auto marker_at = [&](ImVec2 p) {
        int found = -1;
        if (auto *mk = rows(u, "markers"))
            for (unsigned i = 0; i < mk->Size(); ++i)
            {
                const float x = xOf(num(member((*mk)[i], "time")));
                if (std::abs(x - p.x) < m.space_s ||
                    (p.y >= rulerEnd - 23 * s && p.x >= x && p.x <= x + bench::flag_width(row_name(u, Kind::Marker, int(i)))))
                    found = int(i);
            }
        return found;
    };
    {
        // Skit nodes and triggers in time: a tag where a clip's params name one (diamond: node, square: trigger)
        // and at 0 for a trigger start.
        struct Tag
        {
            double time;
            Kind kind;
            int row;
            std::string text;
        };
        std::vector<Tag> tags;
        auto refer = [&](const std::string &id, double time, const std::string &by) {
            for (Kind k : {Kind::Node, Kind::Trigger})
                if (int r = find_row(u, kind_key(k), id); r >= 0)
                    tags.push_back({time, k, r, by + " uses " + kind_label(u, k) + " " + id});
        };
        if (const V *st = member(u.doc, "start"); st && text_of(member(*st, "mode")) == "trigger")
            refer(text_of(member(*st, "trigger")), 0, "The start");
        if (auto *trs = rows(u, "tracks"))
            for (auto &track : trs->GetArray())
                if (auto *cl = member(track, "clips"); is_array(cl))
                    for (auto &clip : cl->GetArray())
                        if (const V *ps = member(clip, "params"); ps && ps->IsObject())
                            for (auto &p : members(*ps))
                                if (p.value.IsString())
                                    refer(text_of(&p.value), num(member(clip, "start")),
                                          clip_title(u, clip));
        const float r = 5 * s;
        const float y = rulerEnd - r - 2 * s;
        for (auto &g : tags)
        {
            const float x = xOf(g.time);
            const ImU32 c = is_selected(u, Sel{g.kind, g.row, -1}) ? t.accent : t.dim;
            if (g.kind == Kind::Node)
                d->AddQuadFilled({x, y - r}, {x + r, y}, {x, y + r}, {x - r, y}, c);
            else
                d->AddRectFilled({x - r, y - r}, {x + r, y + r}, c);
            if (ImGui::IsMouseHoveringRect({x - r * 2, y - r * 2}, {x + r * 2, y + r * 2}) && ImGui::IsWindowHovered())
                tips::at(g.text);
        }
    }
    d->PopClipRect();
    ImGui::SetCursorScreenPos({laneX, origin.y});
    ImGui::InvisibleButton("##ruler", {laneW, rulerH});
    RSR_TUT_TARGET("redirect.timeline.ruler");
    tips::show(marker_at(io.MousePos) >= 0 ? tips::Id::TlMarker : tips::Id::TlRuler);
    if (ImGui::BeginPopupContextItem("ruler-menu"))
    {
        timeline_commands(u);
        ImGui::EndPopup();
    }
    if (ImGui::IsItemActivated())
    {
        u.dragMarker = marker_at(io.MousePos);
        if (u.dragMarker >= 0)
        {
            /* a flag held away from its pole keeps that distance */
            u.dragGrab = timeOf(io.MousePos.x) - num(member((*rows(u, "markers"))[unsigned(u.dragMarker)], "time"));
            pick(u, {Kind::Marker, u.dragMarker, -1});
            u.dragMoved = false;
        }
    }
    if (ImGui::IsItemActive())
    {
        if (u.dragMarker >= 0)
        {
            auto *mk = rows(u, "markers");
            if (mk && u.dragMarker < int(mk->Size()))
            {
                const double tm = std::max(0., snap_time(u, timeOf(io.MousePos.x) - u.dragGrab, u.pxPerSec, -1, -1));
                auto &row = (*mk)[unsigned(u.dragMarker)];
                if (num(member(row, "time")) != tm)
                {
                    set_member(row, "time", V(tm), u.doc.GetAllocator());
                    u.dragMoved = true;
                    touched(u);
                }
            }
        }
        else
        {
            u.time = std::clamp(snap_time(u, timeOf(io.MousePos.x), u.pxPerSec, -1, -1), 0., duration(u));
            u.playing = false;
        }
    }
    if (ImGui::IsItemDeactivated())
    {
        u.dragMarker = -1;
    }

    // Track lanes (vertical scroll in a child; headers scroll with them).
    ImGui::SetCursorScreenPos({origin.x, origin.y + rulerH});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, 0);
    ImGui::BeginChild("lanes", {width, std::max(1.f, height - rulerH)}, 0,
                      ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleColor();
    if (ImGui::IsWindowHovered() && io.MouseWheel != 0 && !io.KeyCtrl && !io.KeyShift)
        ImGui::SetScrollY(ImGui::GetScrollY() - io.MouseWheel * laneH);
    auto *ld = ImGui::GetWindowDrawList();
    auto *tr = rows(u, "tracks");
    const int count = tr ? int(tr->Size()) : 0;
    const ImVec2 top{origin.x, ImGui::GetCursorScreenPos().y};
    const float clipTop = 8 * s, clipH = 42 * s;
    const float edge = m.space_s;
    int hoverLane = -1;
    for (int ti = 0; ti < count; ++ti)
    {
        tr = rows(u, "tracks");
        if (!tr || ti >= int(tr->Size()))
            break;
        auto &track = (*tr)[unsigned(ti)];
        const float y = top.y + ti * laneH;
        ImGui::PushID(ti);
        const bool trackSel = is_selected(u, Sel{Kind::Track, ti, -1});
        const bool muted = track.HasMember("muted") && track["muted"].IsBool() && track["muted"].GetBool();
        const auto actor = text_of(member(track, "actor"));
        const bool inView = ImGui::IsRectVisible({origin.x, y}, {origin.x + width, y + laneH});
        const ImVec2 card{origin.x, y}, cardEnd{laneX, y + laneH};
        /* who the track belongs to; the eye shows while the mouse is on the track, and stays when it is off */
        const bool eyeShown = muted || (ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                                        ImGui::IsMouseHoveringRect(card, cardEnd));
        const ImVec2 eye{cardEnd.x - 38 * s, y + 13 * s}, eyeEnd{cardEnd.x - 8 * s, y + 43 * s};
        const bool chosen = bench::hit("##head", card, {eye.x, cardEnd.y});
        if (inView)
        {
            if (trackSel || ImGui::IsItemHovered())
                bench::fill({card.x, y + 4 * s}, {laneX - 6 * s, cardEnd.y - 4 * s}, trackSel ? t.accent_soft : t.raised,
                            5 * s);
            bench::fill({origin.x, y}, {origin.x + width, y + hair}, bench::dark() ? bench::rgb(0x2b2e34) : t.line);
            const auto group = actor.empty() ? track_group(u, ti) : std::string();
            const auto sign = group.empty() ? ui::Icon::None : bench::group_icon(u, group);
            bench::thumb(u, actor,
                         !actor.empty()                ? kind_icon(Kind::Actor)
                         : sign != ui::Icon::None ? sign
                                                       : ui::Icon::Sequence,
                         {card.x, y + 8 * s}, 40 * s);
            bench::text_within(bench::type(bench::Face::Body, 18), {card.x + 50 * s, y}, laneH,
                               eyeShown ? eye.x : cardEnd.x - 10 * s,
                               ui::with_alpha(trackSel ? bench::strong() : t.text, muted ? .5f : 1.f), track_title(u, ti));
        }
        /* The mouse picks on press; the release that ends the same click must not toggle it again. */
        if (ImGui::IsItemClicked() || (chosen && !ImGui::IsMouseReleased(ImGuiMouseButton_Left)))
            pick(u, {Kind::Track, ti, -1});
        tips::show(tips::Id::TlTrackHead);
        bool deleted = false;
        if (ImGui::BeginPopupContextItem("head-menu"))
        {
            if (ImGui::MenuItem(muted ? "Turn on" : "Turn off"))
            {
                before(u);
                set_member(track, "muted", V(!muted), u.doc.GetAllocator());
                touched(u);
            }
            tips::show(muted ? tips::Id::TlUnmute : tips::Id::TlMute);
            const bool addOpen = ImGui::BeginMenu("Add a clip at the playhead");
            tips::show(tips::Id::AddClip);
            if (addOpen)
            {
                clip_menu_items(u, ti, u.time);
                ImGui::EndMenu();
            }
            if (ImGui::MenuItem("Delete track"))
            {
                set_selection(u, {Sel{Kind::Track, ti, -1}});
                delete_selected(u);
                deleted = true;
            }
            tips::show(tips::Id::TlDeleteTrack);
            ImGui::EndPopup();
        }
        if (deleted)
        {
            ImGui::PopID();
            break;
        }
        const bool toggled = bench::hit("##mute", eye, eyeEnd);
        if (inView && (eyeShown || ImGui::IsItemFocused()))
        {
            if (ImGui::IsItemHovered())
                bench::fill(eye, eyeEnd, t.hover, 4 * s);
            ui::draw_icon(ld, muted ? ui::Icon::EyeOff : ui::Icon::Eye, {(eye.x + eyeEnd.x) * .5f, (eye.y + eyeEnd.y) * .5f},
                          18 * s, muted ? t.warn : t.dim);
        }
        if (toggled)
        {
            before(u);
            set_member(track, "muted", V(!muted), u.doc.GetAllocator());
            touched(u);
        }
        tips::show(muted ? tips::Id::TlUnmute : tips::Id::TlMute);
        // Lane.
        ImGui::SetCursorScreenPos({laneX, y});
        ImGui::InvisibleButton("##lane", {laneW, laneH},
                               ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
        animpicker_lane_drop(u, ti, timeOf(io.MousePos.x));
        if (ImGui::IsItemHovered())
            hoverLane = ti;
        auto *c = clips(u, ti);
        auto hit = [&](float mx, int &mode) -> int {
            if (!c)
                return -1;
            for (unsigned j = 0; j < c->Size(); ++j)
            {
                const double s0 = num(member((*c)[j], "start"));
                const float x0 = xOf(s0), x1 = xOf(s0 + num(member((*c)[j], "length")));
                const float e = std::min(edge, (x1 - x0) * .25f);
                if (mx >= x0 - e * .5f && mx <= x1 + e * .5f)
                {
                    mode = mx < x0 + e ? 2 : mx > x1 - e ? 3 : 1;
                    return int(j);
                }
            }
            return -1;
        };
        if (!u.drag && ImGui::IsItemHovered())
        {
            int mode = 0;
            const int j = hit(io.MousePos.x, mode);
            if (j < 0)
                tips::show(tips::Id::TlLane);
            else if (mode != 1)
                tips::show(mode == 2 ? tips::Id::TlClipStart : tips::Id::TlClipEnd);
            else
            {
                std::string s = tips::entry(tips::Id::TlClip).text;
                if (const ClipType *ct = clip_type(u, text_of(member((*c)[unsigned(j)], "type"))))
                    if (auto x = tips::clip_text(*ct); !x.empty())
                        s += "\n" + x;
                tips::show(s);
            }
        }
        if (ImGui::IsItemActivated() && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            int mode = 0;
            const int j = hit(io.MousePos.x, mode);
            if (j >= 0)
            {
                pick(u, {Kind::Clip, ti, j});
                u.drag = mode;
                u.dragTrack = ti;
                u.dragClip = j;
                auto &clip = (*c)[unsigned(j)];
                u.dragStart = num(member(clip, "start"));
                u.dragLength = num(member(clip, "length"));
                u.dragGrab = timeOf(io.MousePos.x) - u.dragStart;
                gap_at(u, ti, u.dragStart, u.dragLo, u.dragHi, j);
                u.dragMoved = false;
            }
            else
            {
                pick(u, {Kind::Track, ti, -1});
                u.time = std::clamp(snap_time(u, timeOf(io.MousePos.x), u.pxPerSec, -1, -1), 0., duration(u));
            }
        }
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
        {
            int mode = 0;
            const int j = hit(io.MousePos.x, mode);
            if (j >= 0)
            {
                u.sel = {Kind::Clip, ti, j};
                ImGui::OpenPopup("clip-menu");
            }
            else
            {
                u.menuTrack = ti;
                u.menuTime = std::max(0., timeOf(io.MousePos.x));
                ImGui::OpenPopup("lane-menu");
            }
        }
        if (ImGui::IsItemHovered() && !u.drag)
        {
            int mode = 0;
            if (hit(io.MousePos.x, mode) >= 0)
                ImGui::SetMouseCursor(mode == 1 ? ImGuiMouseCursor_Hand : ImGuiMouseCursor_ResizeEW);
        }
        if (ImGui::BeginPopup("lane-menu"))
        {
            ImGui::TextDisabled("Add a clip at %.2f s", u.menuTime);
            clip_menu_items(u, u.menuTrack, u.menuTime);
            ImGui::EndPopup();
        }
        if (ImGui::BeginPopup("clip-menu"))
        {
            if (ImGui::MenuItem("Duplicate", rsr::keys::label("redirect.duplicate").c_str()))
                duplicate_clip(u);
            tips::show(tips::Id::EditDuplicate);
            if (ImGui::MenuItem("Delete", rsr::keys::label("redirect.delete").c_str()))
                delete_selected(u);
            tips::show(tips::Id::EditDelete);
            ImGui::EndPopup();
        }
        // The clips of the track.
        c = clips(u, ti);
        if (inView)
        {
            ld->PushClipRect({laneX, y}, {laneX + laneW, y + laneH}, true);
            /* 2 passes: the selected clips lie on top. */
            for (int pass = 0; c && pass < 2; ++pass)
                for (unsigned j = 0; j < c->Size(); ++j)
                {
                    const bool sel = is_selected(u, Sel{Kind::Clip, ti, int(j)});
                    if (sel != (pass == 1))
                        continue;
                    auto &clip = (*c)[j];
                    const double s0 = num(member(clip, "start")), len = num(member(clip, "length"));
                    const float x0 = std::round(xOf(s0)), x1 = std::max(x0 + 2.f, std::round(xOf(s0 + len)) - hair);
                    if (x1 < laneX || x0 > laneX + laneW)
                        continue;
                    const ClipType *type = clip_type(u, text_of(member(clip, "type")));
                    const ImVec2 a{x0, y + clipTop}, b{x1, y + clipTop + clipH};
                    /* what keeps it from working: its type, or a problem found in it */
                    const Tone found = worst(list, "/tracks/" + std::to_string(ti) + "/clips/" + std::to_string(j));
                    const bool bad = !type || type->status == "unsupported" || found == Tone::Err || found == Tone::Accent;
                    const bool doubtful = !bad && (type->status == "partial" || found == Tone::Warn);
                    const bool over = hoverLane == ti && !u.drag && io.MousePos.x >= a.x && io.MousePos.x <= b.x;
                    const ImU32 ink = ui::with_alpha(sel ? t.on_accent : t.text, muted ? .45f : 1.f),
                                sign = sel ? ink : ui::with_alpha(t.dim, muted ? .45f : 1.f);
                    bench::fill(a, b, ui::with_alpha(sel ? t.accent : over ? t.hover : t.raised, muted ? .5f : 1.f), 4 * s);
                    const std::string name = clip_caption(u, ti, clip, type);
                    const auto face = bench::type(sel ? bench::Face::Semi : bench::Face::Body, 18);
                    /* a clip scrolled out at the left keeps its name in sight */
                    float left = std::max(a.x, laneX) + 12 * s, right = b.x - 8 * s;
                    if ((bad || doubtful) && right - left > 22 * s)
                    {
                        ui::draw_icon(ld, ui::Icon::Warning, {right - 9 * s, (a.y + b.y) * .5f}, 18 * s,
                                      sel ? ink : bad ? t.err : t.warn);
                        right -= 24 * s;
                    }
                    const auto icon = type ? bench::group_icon(u, type->group) : ui::Icon::None;
                    if (icon != ui::Icon::None && right - left > 18 * s)
                    {
                        ui::draw_icon(ld, icon, {left + 9 * s, (a.y + b.y) * .5f}, 18 * s, sign);
                        left += 27 * s;
                    }
                    if (right - left > 8 * s)
                        bench::text_within(face, {left, a.y}, clipH, right, ink, name);
                }
            ld->PopClipRect();
        }
        ImGui::PopID();
    }
    // Drag: move or trim within the free gap; release over another lane moves the clip there when it fits.
    if (u.drag)
    {
        auto *c = clips(u, u.dragTrack);
        if (!c || u.dragClip >= int(c->Size()))
            u.drag = 0;
        else if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            auto &clip = (*c)[unsigned(u.dragClip)];
            const double minLen = 1 / fps(u);
            double s0 = u.dragStart, len = u.dragLength;
            const double mt = timeOf(io.MousePos.x);
            if (u.drag == 1)
            {
                double ns = mt - u.dragGrab;
                const double a = snap_time(u, ns, u.pxPerSec, u.dragTrack, u.dragClip),
                             b = snap_time(u, ns + len, u.pxPerSec, u.dragTrack, u.dragClip) - len;
                ns = std::abs(a - ns) <= std::abs(b - ns) ? a : b;
                s0 = drag_move(u, ns, len);
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
            }
            else if (u.drag == 2)
            {
                const double end = u.dragStart + u.dragLength;
                s0 = std::clamp(snap_time(u, mt, u.pxPerSec, u.dragTrack, u.dragClip), u.dragLo, end - minLen);
                len = end - s0;
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            }
            else
            {
                const double end =
                    std::clamp(snap_time(u, mt, u.pxPerSec, u.dragTrack, u.dragClip), u.dragStart + minLen, u.dragHi);
                len = end - u.dragStart;
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            }
            if (num(member(clip, "start")) != s0 || num(member(clip, "length")) != len)
            {
                set_member(clip, "start", V(s0), u.doc.GetAllocator());
                set_member(clip, "length", V(len), u.doc.GetAllocator());
                u.dragMoved = true;
                touched(u);
            }
            if (u.drag == 1 && hoverLane >= 0 && hoverLane != u.dragTrack)
            {
                const float y = top.y + hoverLane * laneH;
                ld->AddRect({xOf(s0), y + clipTop}, {xOf(s0 + len), y + clipTop + clipH}, t.accent, 4 * s, 0, 2 * s);
            }
        }
        else
        {
            bool moved = u.dragMoved;
            if (u.drag == 1 && hoverLane >= 0 && hoverLane != u.dragTrack)
            {
                auto &clip = (*c)[unsigned(u.dragClip)];
                const double s0 = num(member(clip, "start")), len = num(member(clip, "length"));
                double lo, hi;
                // gap_at reports a free gap for a track without a clips array: only move onto a real one.
                auto *dest = clips(u, hoverLane);
                if (dest && gap_at(u, hoverLane, s0, lo, hi) && hi >= s0 + len)
                {
                    auto &a = u.doc.GetAllocator();
                    V copy(clip, a);
                    c->Erase(c->Begin() + u.dragClip);
                    dest->PushBack(copy, a);
                    u.sel = {Kind::Clip, hoverLane, int(dest->Size()) - 1};
                    moved = true;
                    touched(u);
                }
                else
                    tell(u, "The clip does not fit on that track at this time.");
            }
            (void)moved;
            u.drag = 0;
        }
    }
    ImGui::SetCursorScreenPos({top.x, top.y + count * laneH});
    if (count == 0)
    {
        ImGui::SetCursorScreenPos({laneX, top.y + m.space_s});
        ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
        ImGui::TextWrapped("No tracks yet. Use Add to place an actor. It comes with its own track, and clips on that track make "
                           "it move, animate, talk or play effects.");
        ImGui::PopStyleColor();
    }
    ImGui::Dummy({1, m.space_s});
    /* Over the tracks: past the end, the marker lines and the playhead. */
    const float childTop = ImGui::GetWindowPos().y, childEnd = childTop + ImGui::GetWindowHeight();
    const float tracksEnd = std::min(childEnd, top.y + count * laneH);
    ld->PushClipRect({laneX, childTop}, {laneX + laneW, childEnd}, true);
    if (count && xOf(dur) < laneX + laneW)
        bench::fill({std::max(laneX, xOf(dur)), childTop}, {laneX + laneW, tracksEnd}, ui::with_alpha(t.bg, .55f));
    if (auto *mk = rows(u, "markers"))
        for (unsigned i = 0; i < mk->Size(); ++i)
        {
            const float x = std::round(xOf(num(member((*mk)[i], "time"))));
            bench::fill({x, childTop}, {x + hair, childEnd},
                        is_selected(u, Sel{Kind::Marker, int(i), -1}) ? t.accent : t.dim);
        }
    const float px = std::round(xOf(u.time));
    const bool headShown = px >= laneX - 1 && px <= laneX + laneW;
    ld->PopClipRect();
    if (headShown)
        bench::fill({px, childTop}, {px + 2 * s, childEnd}, bench::strong());
    ImGui::EndChild();
    if (headShown)
    {
        bench::fill({px, origin.y}, {px + 2 * s, rulerEnd}, bench::strong());
        bench::fill({px - 6 * s, origin.y}, {px + 8 * s, origin.y + 10 * s}, bench::strong(), 2 * s);
    }
}

// ---------------------------------------------------------------- viewport
/* The shared scene view (ReBuild and ReMDL renderer) shows every actor with the model its data names, posed by the
   clip the timeline plays on it at the playhead. Models and clips load off the UI thread, keyed by what the data
   names. */
std::string asset_key(std::string_view name)
{
    std::string r(name);
    for (auto &c : r)
    {
        if (c == '\\')
            c = '/';
        c = char(std::tolower(static_cast<unsigned char>(c)));
    }
    return r;
}
/* File readers by format: loose RMDL and Source MDL meshes, RRIG skeletons. */
bool model_file(const fs::path &p)
{
    const auto e = asset_key(path_text(p.extension(), false));
    return e == ".rmdl" || e == ".mdl";
}
std::shared_ptr<const ModelPreview> read_model_file(const fs::path &p)
{
    const auto e = asset_key(path_text(p.extension(), false));
    if (e == ".rmdl")
        return load_loose_model(p);
    if (e == ".mdl")
        return std::make_shared<const ModelPreview>(preview_tf2_model_file(p));
    if (e == ".rrig")
        return load_loose_rig(p);
    throw std::runtime_error("no model reader for " + e + " files");
}
/* A path the data names, relative to the saved project file; empty when it names no existing file. */
fs::path data_file(const Ui &u, const std::string &ref)
{
    if (ref.empty())
        return {};
    fs::path p = path_utf8(ref);
    if (p.is_relative())
    {
        if (u.path.empty())
            return {};
        p = path_utf8(u.path).parent_path() / p;
    }
    // The viewport resolves every actor's files each frame: reuse the existence check until it is due again
    // instead of a filesystem stat per actor per frame on the UI thread.
    struct Checked
    {
        bool file = false;
        double at = -1;
    };
    static std::unordered_map<std::wstring, Checked> checked;
    const double now = ImGui::GetTime();
    auto &c = checked[p.native()];
    if (c.at < 0 || now - c.at >= rsr::runtime_setting("sequenceFileCheckSeconds", .5))
    {
        std::error_code ec;
        c.file = fs::is_regular_file(p, ec);
        c.at = now;
    }
    return c.file ? p : fs::path{};
}
std::shared_future<Package> open_cached(const fs::path &path);
ActorModel load_actor_model(const std::string &ref, const fs::path &file,
                            const std::shared_ptr<const std::vector<Package>> &packages)
{
    ActorModel r;
    try
    {
        if (!file.empty())
        {
            r.model = read_model_file(file);
            return r;
        }
        const auto key = asset_key(ref);
        if (packages)
            for (const auto &p : *packages)
                for (const auto &a : p.assets)
                    if (a.type == "mdl_" && asset_key(a.name) == key)
                    {
                        r.model = std::make_shared<const ModelPreview>(preview_model(p, a));
                        r.packaged = true;
                        r.guid = a.guid;
                        return r;
                    }
        /* Not in the loaded packages: the asset locator index (shared with ReSearch and the scene closure, read
           once) names the packages holding it, so the model shows without waiting for the worker's lookup. Copies
           of 1 asset (1 GUID) are the same model: the first package that opens serves it, and each package file is
           opened once for every user. Different assets under 1 name wait for the lookup, which picks the one the
           game loads. */
        std::string errors;
        if (const auto index = scene_locator())
        {
            const auto hit = index->find_name(ref);
            std::set<std::uint64_t> guids;
            for (const auto &c : hit.candidates)
                if (c.type == "mdl_")
                    guids.insert(c.guid);
            if (guids.size() == 1)
                for (const auto &c : hit.candidates)
                {
                    if (c.type != "mdl_")
                        continue;
                    try
                    {
                        const Package &p = open_cached(c.source.package).get();
                        for (const auto &a : p.assets)
                            if (a.guid == c.guid)
                            {
                                r.model = std::make_shared<const ModelPreview>(preview_model(p, a));
                                r.packaged = true;
                                r.guid = a.guid;
                                return r;
                            }
                    }
                    catch (const std::exception &e)
                    {
                        errors += "; " + path_text(c.source.package, false) + ": " + e.what();
                    }
                }
            else if (guids.size() > 1)
                errors += "; several game assets carry this name, the game file lookup picks one";
        }
        r.error = ref + ": not in the loaded or indexed game packages" + errors;
    }
    catch (const std::exception &e)
    {
        r.error = ref + ": " + e.what();
    }
    return r;
}
ActorClip load_actor_clip(const std::string &sequence, const fs::path &rseq, const fs::path &rig,
                          const std::shared_ptr<const ModelPreview> &model,
                          const std::shared_ptr<const std::vector<Package>> &packages)
{
    ActorClip r;
    try
    {
        if (!rseq.empty())
        {
            const auto source = rig.empty() ? model : read_model_file(rig);
            r.clip = load_loose_animation(rseq, *source, *model);
            return r;
        }
        const bool loaded = packages && !packages->empty();
        if (loaded)
        {
            const auto key = asset_key(sequence);
            for (const auto &p : *packages)
                for (const auto &a : p.assets)
                    if (a.type == "aseq" && asset_key(a.name) == key)
                    {
                        r.clip = load_animation(std::span<const Package>(*packages), p, a, *model);
                        return r;
                    }
        }
        r.error = "sequence " + sequence + ": actor.preview.rseq names no file for it" +
                  std::string(loaded ? ", and no loaded package has an animseq of this name"
                                     : ", and no game packages are loaded to look it up");
    }
    catch (const std::exception &e)
    {
        r.error = "sequence " + sequence + ": " + e.what();
    }
    return r;
}
/* The package preview's entry for an actor, and a clip's animation segment in an actor's preview entry. */
const V *package_actor(Ui &u, std::string_view id)
{
    if (!u.hasPkg)
        return nullptr;
    auto *a = member(u.pkg, "actors");
    if (!is_array(a))
        return nullptr;
    for (auto &row : a->GetArray())
        if (text_of(member(row, "id")) == id)
            return &row;
    return nullptr;
}
const V *segment_of(const V *pa, const std::string &clip)
{
    if (pa)
        if (auto *sg = member(*pa, "animation_segments"); is_array(sg))
            for (auto &x : sg->GetArray())
                if (text_of(member(x, "clip")) == clip)
                    return &x;
    return nullptr;
}
std::uint64_t guid_of(const V *v)
{
    const auto t = text_of(v);
    std::uint64_t g = 0;
    std::from_chars(t.data(), t.data() + t.size(), g, 16);
    return g;
}
/* The packages holding an actor's model: the one the locator named, or, when several packages (base, mods) carry
   the same asset GUID, every one of them; empty when the candidates are different assets. */
std::vector<const V *> model_packages(const V &model)
{
    if (auto *pkg = member(model, "package"); pkg && pkg->IsObject())
        return {pkg};
    std::vector<const V *> r;
    if (auto *c = member(model, "package_candidates"); is_array(c))
        for (auto &x : c->GetArray())
        {
            if (!r.empty() && text_of(member(x, "guid")) != text_of(member(*r.front(), "guid")))
                return {};
            r.push_back(&x);
        }
    return r;
}
/* Every package file the package preview names (models, sequences and their rigs), in a stable order. */
std::vector<std::string> named_packages(Ui &u)
{
    std::set<std::string> paths;
    auto add = [&](const V *o) {
        if (o && o->IsObject())
        {
            auto p = text_of(member(*o, "package"));
            if (!p.empty())
                paths.insert(p);
        }
    };
    if (u.hasPkg)
        if (auto *ac = member(u.pkg, "actors"); is_array(ac))
            for (auto &a : ac->GetArray())
            {
                if (auto *m = member(a, "model"))
                    for (auto *pkg : model_packages(*m))
                        add(pkg);
                for (auto *list : {"animation_segments", "idle_segments"})
                    if (auto *sg = member(a, list); is_array(sg))
                        for (auto &x : sg->GetArray())
                            if (auto *src = member(x, "source"); src && text_of(member(*src, "status")) == "package")
                            {
                                add(src);
                                if (auto *rig = member(*src, "rig"); is_array(rig))
                                    for (auto &r : rig->GetArray())
                                        add(&r);
                            }
            }
    return {paths.begin(), paths.end()};
}
/* The exact package files named, opened with the shared package opener (the GUI package load's). Each file opens on
   its own: 1 unreadable file (denied access, damaged) is reported and the others still serve their models. */
PackSet open_packs(const std::vector<std::string> &paths)
{
    PackSet r;
    auto set = std::make_shared<std::vector<Package>>();
    set->reserve(paths.size());
    for (auto &p : paths)
        try
        {
            set->push_back(open_cached(path_utf8(p)).get());
        }
        catch (const std::exception &e)
        {
            r.error += (r.error.empty() ? "" : "; ") + p + ": " + e.what();
        }
    if (!set->empty())
        r.packages = std::move(set);
    return r;
}
/* Package files opened for scene closures, shared by every closure job (each file is opened once). */
std::shared_future<Package> open_cached(const fs::path &path)
{
    static std::mutex m;
    static std::map<fs::path, std::shared_future<Package>> cache;
    std::lock_guard g(m);
    auto it = cache.find(path);
    if (it == cache.end())
    {
        auto job = std::async(std::launch::async, [path] { return rsr::map::open_package_file(path); });
        it = cache.emplace(path, job.share()).first;
    }
    return it->second;
}
/* The version of the shared index of the game files: it changes each time the index was brought up to date. Empty while
   it is read for the first time. */
std::string locator_stamp()
{
    const auto version = rsr::installed_asset_index_status().version;
    if (!version)
        (void)rsr::installed_asset_index(); // starts reading it
    return version ? std::to_string(version) : std::string();
}
std::string locator_stamp_now()
{
    return locator_stamp();
}
/* The shared index, waiting until it is up to date. Off the UI thread only. */
std::shared_ptr<const AssetLocator> scene_locator()
{
    std::string why;
    auto index = rsr::wait_installed_asset_index(&why);
    if (!index)
        throw Error(why);
    return index;
}
/* The scene's dependency closure: the base packages plus, for every seed asset (actor models and the materials
   their material tables name) and every dependency each asset declares, transitively, the package the asset locator
   names for it (a package already in the set first). Missing packages of a round open in parallel. */
PackSet package_closure(std::shared_ptr<const std::vector<Package>> base, std::vector<std::uint64_t> seeds)
{
    PackSet r;
    try
    {
        auto set = std::make_shared<std::vector<Package>>(*base);
        std::set<std::uint64_t> seen;
        std::vector<std::uint64_t> queue = std::move(seeds);
        std::shared_ptr<const AssetLocator> locator;
        // Indexed incrementally: each round adds only the packages opened in the last one. Entries are
        // (package, asset) indices because pushing to the set moves its packages.
        std::unordered_map<std::uint64_t, std::pair<std::size_t, std::size_t>> have;
        std::set<fs::path> open, failed;
        std::size_t indexed = 0;
        while (!queue.empty())
        {
            for (; indexed < set->size(); ++indexed)
            {
                const auto &p = (*set)[indexed];
                open.insert(p.path);
                for (std::size_t i = 0; i < p.assets.size(); ++i)
                    have.emplace(p.assets[i].guid, std::pair{indexed, i});
            }
            std::vector<std::uint64_t> next, missing;
            for (auto g : queue)
            {
                if (!g || seen.count(g))
                    continue;
                if (auto it = have.find(g); it != have.end())
                {
                    seen.insert(g);
                    const auto &deps = (*set)[it->second.first].assets[it->second.second].dependencies;
                    next.insert(next.end(), deps.begin(), deps.end());
                }
                else
                    missing.push_back(g);
            }
            std::sort(missing.begin(), missing.end());
            missing.erase(std::unique(missing.begin(), missing.end()), missing.end());
            for (auto g : missing)
                seen.insert(g); /* asked once; re-queued below only when its package is newly opened */
            if (!missing.empty())
            {
                if (!locator)
                    locator = scene_locator();
                const auto found = locator->find_guids(missing);
                std::map<fs::path, std::vector<std::uint64_t>> want;
                for (std::size_t i = 0; i < found.size() && i < missing.size(); ++i)
                {
                    const auto &c = found[i].candidates;
                    if (c.empty())
                        continue;
                    auto pick = std::find_if(c.begin(), c.end(),
                                             [&](const LocatedAsset &x) { return open.count(x.source.package) > 0; });
                    if (pick != c.end())
                        continue;
                    /* the first copy whose package has not failed to open: 1 unreadable file never hides an
                       asset another package also carries */
                    auto readable = std::find_if(c.begin(), c.end(),
                                                 [&](const LocatedAsset &x) { return !failed.count(x.source.package); });
                    if (readable != c.end())
                        want[readable->source.package].push_back(missing[i]);
                }
                std::vector<std::pair<fs::path, std::shared_future<Package>>> jobs;
                for (auto &[path, ids] : want)
                    jobs.push_back({path, open_cached(path)});
                for (auto &[path, job] : jobs)
                {
                    try
                    {
                        set->push_back(job.get());
                        for (auto g : want[path])
                        {
                            seen.erase(g);
                            next.push_back(g);
                        }
                    }
                    catch (const std::exception &e)
                    {
                        r.error += (r.error.empty() ? "" : "; ") + path_text(path.filename(), false) + ": " + e.what();
                        failed.insert(path);
                        for (auto g : want[path])
                        {
                            seen.erase(g); /* asked again next round, from another package that carries it */
                            next.push_back(g);
                        }
                    }
                }
            }
            queue = std::move(next);
        }
        r.packages = std::move(set);
    }
    catch (const std::exception &e)
    {
        r.error = e.what();
        r.packages = base;
    }
    return r;
}
std::pair<const Package *, const Asset *> asset_by_guid(const std::vector<Package> &set, std::uint64_t guid)
{
    for (auto &p : set)
        for (auto &a : p.assets)
            if (a.guid == guid)
                return {&p, &a};
    return {nullptr, nullptr};
}
ActorModel load_package_model(std::shared_ptr<const std::vector<Package>> set, std::uint64_t guid,
                              const std::string &name)
{
    ActorModel r;
    bool found = false;
    for (auto &p : *set)
        for (auto &a : p.assets)
            if (a.guid == guid)
            {
                found = true; /* the first package that reads wins; each failure is kept */
                try
                {
                    r.model = std::make_shared<const ModelPreview>(preview_model(p, a));
                    r.packaged = true;
                    r.guid = guid;
                    r.error.clear();
                    return r;
                }
                catch (const std::exception &e)
                {
                    r.error +=
                        (r.error.empty() ? name + ": " : "; ") + path_text(p.path.filename(), false) + ": " + e.what();
                }
            }
    if (!found)
        r.error = name + ": not in the package the asset locator named";
    return r;
}
ActorClip load_package_clip(std::shared_ptr<const std::vector<Package>> set, std::uint64_t guid,
                            const std::string &name, std::shared_ptr<const ModelPreview> model)
{
    ActorClip r;
    try
    {
        auto [p, a] = asset_by_guid(*set, guid);
        if (!a)
        {
            r.error = name + ": not in the package the asset locator named";
            return r;
        }
        r.clip = load_animation(std::span<const Package>(*set), *p, *a, *model);
    }
    catch (const std::exception &e)
    {
        r.error = name + ": " + e.what();
    }
    return r;
}
/* The model's reference pose (the A or T pose of its rig): every bone at its bind transform, the whole model carried
   by the root bone's frame-0 placement from its reference sequence (root world x root inverse bind), which stands
   bone-frame models upright; the same rule as map_model_thumbnails' reference_pose. Nothing animates. */
AnimationPose bind_reference_pose(const ModelPreview &model, const AnimationPose &rootSource)
{
    AnimationPose r;
    std::size_t root = model.bones.size();
    for (std::size_t i = 0; i < model.bones.size(); ++i)
        if (model.bones[i].parent < 0)
        {
            root = i;
            break;
        }
    if (root == model.bones.size() || root >= rootSource.world.size())
        return r;
    auto mul = [](const PreviewMatrix &x, const PreviewMatrix &y) {
        PreviewMatrix o{};
        for (unsigned row = 0; row < 3; ++row)
            for (unsigned c = 0; c < 4; ++c)
            {
                double v = c == 3 ? double(x[row * 4 + 3]) : 0;
                for (unsigned k = 0; k < 3; ++k)
                    v += double(x[row * 4 + k]) * double(y[k * 4 + c]);
                o[row * 4 + c] = float(v);
            }
        return o;
    };
    const auto t = mul(rootSource.world[root], model.bones[root].inverse_bind);
    for (float v : t)
        if (!std::isfinite(v))
            return r;
    r.skinning.assign(model.bones.size(), t);
    r.world.reserve(model.bones.size());
    for (const auto &bone : model.bones)
        r.world.push_back(mul(t, bone.world));
    return r;
}
/* The sequence that places the reference pose's root, chosen by the same rule as the model thumbnails: additive
   (delta) layers carry no root and leave bone-frame models lying in their bind frame, so they are skipped; the
   model's single-frame absolute sequence wins, else its first absolute sequence, in declared order. */
ActorClip load_default_clip(std::shared_ptr<const std::vector<Package>> set, std::uint64_t guid,
                            std::shared_ptr<const ModelPreview> model)
{
    ActorClip r;
    try
    {
        auto [p, a] = asset_by_guid(*set, guid);
        if (!a)
        {
            r.error = "the model is not in the scene packages";
            return r;
        }
        const auto seqs = model_animation_guids(std::span<const Package>(*set), *p, *a);
        if (seqs.empty())
        {
            r.error = "the model declares no sequences";
            return r;
        }
        std::pair<const Package *, const Asset *> first{}, single{};
        bool listed = false;
        for (auto g : seqs)
        {
            auto [sp, sa] = asset_by_guid(*set, g);
            if (!sa)
                continue;
            listed = true;
            AnimationInfo info;
            try
            {
                info = inspect_animation(std::span<const Package>(*set), *sp, *sa, *model);
            }
            catch (const std::exception &)
            {
                continue;
            }
            if (info.delta)
                continue;
            if (!first.second)
                first = {sp, sa};
            if (info.frames == 1)
            {
                single = {sp, sa};
                break;
            }
        }
        const auto pick = single.second ? single : first;
        if (!pick.second)
        {
            r.error = listed ? "the model declares only additive sequences"
                             : "no sequence of the model is in the scene packages";
            return r;
        }
        r.clip = load_animation(std::span<const Package>(*set), *pick.first, *pick.second, *model);
    }
    catch (const std::exception &e)
    {
        r.error = e.what();
    }
    return r;
}
/* Why an actor shows no model, from the preview's model report: the exact missing fields or assets and the
   aisettings that could supply one. */
std::string model_problem(const V *m)
{
    std::string r;
    if (!m)
        return r;
    if (auto *miss = member(*m, "missing"); is_array(miss))
        for (auto &x : miss->GetArray())
            if (x.IsString())
                r += (r.empty() ? "" : "; ") + text_of(&x);
    if (auto *c = member(*m, "candidates"); is_array(c) && !c->Empty())
    {
        std::string l;
        for (auto &x : c->GetArray())
            if (x.IsString())
                l += (l.empty() ? "" : ", ") + text_of(&x);
        r += (r.empty() ? "" : ". ") + std::string("NPC types that fit: ") + l;
    }
    return r;
}
/* Source AngleMatrix: [pitch, yaw, roll] degrees and an origin as a column-vector 3x4. */
PreviewMatrix actor_world(const double o[3], const double a[3])
{
    const double k = std::numbers::pi / 180, sp = std::sin(a[0] * k), cp = std::cos(a[0] * k), sy = std::sin(a[1] * k),
                 cy = std::cos(a[1] * k), sr = std::sin(a[2] * k), cr = std::cos(a[2] * k);
    return {float(cp * cy),
            float(sr * sp * cy - cr * sy),
            float(cr * sp * cy + sr * sy),
            float(o[0]),
            float(cp * sy),
            float(sr * sp * sy + cr * cy),
            float(cr * sp * sy - sr * cy),
            float(o[1]),
            float(-sp),
            float(sr * cp),
            float(cr * cp),
            float(o[2])};
}
/* The model an actor shows at a frame: the latest preview model change at or before it, else actor.model. */
std::string actor_model_ref(const V &row, const V *pa, int frame)
{
    std::string ref;
    int at = -1;
    if (pa)
        if (auto *ch = member(*pa, "model_changes"); is_array(ch))
            for (auto &c : ch->GetArray())
            {
                const int f = int(num(member(c, "frame"), -1));
                if (f >= 0 && f <= frame && f >= at)
                {
                    at = f;
                    ref = text_of(member(c, "model"));
                }
            }
    return at >= 0 ? ref : text_of(member(row, "model"));
}
/* The animation segment the timeline plays on an actor at a time (the later one where segments meet). */
const V *active_segment(const V *pa, double t)
{
    const V *hit = nullptr;
    if (pa)
        if (auto *seg = member(*pa, "animation_segments"); is_array(seg))
            for (auto &sg : seg->GetArray())
                if (t >= num(member(sg, "start_time")) && t <= num(member(sg, "end_time")))
                    hit = &sg;
    return hit;
}
/* The idle segment (set_idle_anim) an actor holds at a time, and an idle segment by clip id. */
const V *active_idle(const V *pa, double t)
{
    const V *hit = nullptr;
    if (pa)
        if (auto *sg = member(*pa, "idle_segments"); is_array(sg))
            for (auto &x : sg->GetArray())
                if (t >= num(member(x, "start_time")) && t < num(member(x, "end_time")))
                    hit = &x;
    return hit;
}
const V *idle_of(const V *pa, const std::string &clip)
{
    if (pa)
        if (auto *sg = member(*pa, "idle_segments"); is_array(sg))
            for (auto &x : sg->GetArray())
                if (text_of(member(x, "clip")) == clip)
                    return &x;
    return nullptr;
}
#include "universal_redirect_playback.inl"
#include "universal_redirect_map.inl"
/* The packages the 3D view has open, for asset name lists in the inspector. */
std::weak_ptr<const std::vector<Package>> &scene_packages()
{
    static std::weak_ptr<const std::vector<Package>> p;
    return p;
}
struct AssetNames
{
    std::string key;
    std::shared_future<std::shared_ptr<const std::vector<std::string>>> job;
    std::shared_ptr<const std::vector<std::string>> names;
    bool failed = false;
};
const std::vector<std::string> *asset_names(Ui &u, const V *kind, std::string &why)
{
    static std::map<std::string, AssetNames> lists;
    const auto type = text_of(member(*kind, "asset_type"));
    auto loaded = scene_packages().lock();
    const auto &bank = sequence_audio_bank(u, loaded);
    std::string key = path_text(bank, false) + "@" + std::to_string(reinterpret_cast<std::uintptr_t>(loaded.get()));
    auto &l = lists[type];
    if (l.key != key)
    {
        l.key = key;
        l.names.reset();
        l.failed = false;
        l.job = std::async(std::launch::async,
                           [type, loaded, bank]() -> std::shared_ptr<const std::vector<std::string>> {
                               std::set<std::string> found;
                               auto take = [&](const Package &p) {
                                   for (auto &x : p.assets)
                                       if (x.type == type && !x.name.empty())
                                           found.insert(x.name);
                               };
                               if (loaded)
                                   for (auto &p : *loaded)
                                       take(p);
                               if (!bank.empty())
                                   take(::rsr::open_audio_package(bank));
                               return std::make_shared<const std::vector<std::string>>(found.begin(), found.end());
                           })
                    .share();
    }
    if (l.job.valid() && l.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        try
        {
            l.names = l.job.get();
        }
        catch (const std::exception &)
        {
            l.failed = true;
        }
        l.job = {};
    }
    if (l.names && !l.names->empty())
        return l.names.get();
    why = l.job.valid() ? "Loading the list"
          : l.failed    ? "The game files for this list could not be read."
                        : "None found. Set the game folder in Settings.";
    return nullptr;
}
/* True while the viewport still loads what the data names (the capture waits for it). */
/* The scene's own work: the registry, the preview check, packages, models and clips. */
bool scene_loading()
{
    auto &u = view();
    auto pending = [](auto &m) {
        for (auto &[k, f] : m)
            if (!ready(f))
                return true;
        return false;
    };
    return u.registryJob.valid() || u.checkJob.valid() || u.pkgJob.valid() || u.indexJob.valid() ||
           pending(u.vp.packs) || pending(u.vp.closures) || pending(u.vp.models) || pending(u.vp.clips);
}
bool add_capture_waiting(); /* universal_redirect_add.inl */
/* Everything a capture waits for: the scene, and the Add tab's thumbnails when the capture shows it. */
bool loading()
{
    const auto &pictures = bench::portraits();
    return scene_loading() || add_capture_waiting() || (pictures.capture && pictures.waiting);
}
/* A placed entity on screen: what is drawn over the view and picked with the mouse. */
struct Handle
{
    Kind kind;
    int row;
    std::string id;
    std::string name; /* what the user calls it: its label, else its type */
    std::array<double, 3> pos{}, forward{};
    float height = 0;
    bool visible = true, held = false, turns = false;
    ImVec2 at{}, top{}, facing{}; /* facing: unit screen direction it looks along (when turns) */
    /* What the view shows and picks: the box lo..hi under world (the model's bounds, or its ReBuild marker). */
    bool box = false;
    std::array<double, 3> lo{}, hi{};
    PreviewMatrix world{};
    const struct Marked *marker = nullptr; /* its ReBuild marker (no model of its own) */
};
#include "universal_redirect_markers.inl"
/* The head of a pane that is not the selection's: its name, and the way back. */
void pane_head(Ui &u, const char *label, ui::Icon icon, const std::string &note)
{
    const float s = bench::sc();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float full = ImGui::GetContentRegionAvail().x;
    bench::title(label, icon, note);
    const ImVec2 after = ImGui::GetCursorScreenPos(), a{p.x + full - 30 * s, p.y}, b{p.x + full, p.y + 30 * s};
    if (bench::hit("##pane-back", a, b))
        u.tab = PaneProperties;
    RSR_TUT_CONTROL("redirect.pane.back");
    tips::show(tips::Id::PanelBack);
    if (ImGui::IsItemHovered())
        bench::fill(a, b, ui::tok().hover, 4 * s);
    ui::draw_icon(ImGui::GetWindowDrawList(), ui::Icon::Close, {(a.x + b.x) * .5f, (a.y + b.y) * .5f}, 16 * s, ui::tok().dim);
    ImGui::SetCursorScreenPos(after);
}
#include "universal_redirect_add.inl"
#include "universal_redirect_gizmo.inl"
#include "universal_redirect_tutorial.inl"
void viewport(Ui &u, State &s)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    auto &vp = u.vp;
    auto &io = ImGui::GetIO();
    auto *d = ImGui::GetWindowDrawList();
    auto *font = ImGui::GetFont();
    const ImVec2 mn = ImGui::GetCursorScreenPos(), size = ImGui::GetContentRegionAvail();
    const ImVec2 mx{mn.x + size.x, mn.y + size.y};
    if (size.x < 2 || size.y < 2)
        return;
    std::vector<std::pair<std::string, ImU32>> notes;
    RSR_TUT_TARGET_RECT("redirect.view", mn, mx);
    vp.actorModels.clear();
    if (!vp.scene)
        if (auto *device = studio_device())
        {
            vp.scene = create_offscreen_scene_view(studio_owner_window(), 0x5E9C, device);
            if (vp.scene)
                forget_scene_poses(vp.scene);
            vp.error = vp.scene ? "" : scene_creation_error();
            if (vp.scene)
                set_scene_orientation_helpers(vp.scene, true, true);
        }
    // Actors and the models their data names.
    const auto packages = s.ruiPackages;
    const int frame = u.hasPreview ? frame_at(u, u.time) : 0;
    const bool lookingUp = u.pkgJob.valid() || u.indexJob.valid();
    // The package files the asset locator named, opened off the UI thread and kept by their path list.
    std::shared_ptr<const std::vector<Package>> set;
    if (const auto paths = named_packages(u); !paths.empty())
    {
        std::string key;
        for (auto &p : paths)
            key += p + "\n";
        auto it = vp.packs.find(key);
        if (it == vp.packs.end())
            it = vp.packs.emplace(key, std::async(std::launch::async, [paths] { return open_packs(paths); }).share())
                     .first;
        if (!ready(it->second))
            notes.push_back(
                {"Opening the game files", t.dim});
        else
        {
            set = it->second.get().packages;
            if (const auto &err = it->second.get().error; !err.empty())
            {
                static std::set<std::string> logged; /* each failed opening goes to the job log once */
                if (logged.insert(key + err).second)
                    u.logQueue.push_back("ReDirect: some game files could not be opened\n" + err);
                notes.push_back({"Some game files could not be opened. Details in the job log.", t.warn});
            }
        }
    }
    struct Shown
    {
        unsigned row;
        std::string key;
        std::shared_ptr<const ModelPreview> model;
        int source;
        std::uint64_t guid = 0;
    };
    std::vector<Shown> shown; /* source: 0 file, 1 loaded packages, 2 located packages */
    if (auto *ac = rows(u, "actors"))
        for (unsigned i = 0; i < ac->Size(); ++i)
        {
            const auto &row = (*ac)[i];
            const auto id = text_of(member(row, "id"));
            const V *pa = preview_actor(u, id);
            const V *pv = member(row, "preview");
            std::string ref = actor_model_ref(row, pa, frame);
            fs::path file = data_file(u, ref);
            // The preview's own model file stands in for the authored model when that model is no file and no
            // preview model change applies.
            if (file.empty() && ref == text_of(member(row, "model")))
            {
                const auto rig = pv ? text_of(member(*pv, "rig_file")) : std::string();
                if (auto rf = data_file(u, rig); model_file(rf))
                {
                    ref = rig;
                    file = rf;
                }
            }
            const V *pk = package_actor(u, id);
            const std::string label = row_name(u, Kind::Actor, int(i));
            if (ref.empty())
            {
                notes.push_back({label + " has no model yet. Select it to pick one.", t.warn});
                continue;
            }
            // A located package asset when the package preview names the same model.
            std::uint64_t guid = 0;
            if (file.empty() && pk)
                if (auto *pkModel = member(*pk, "model"); pkModel && text_of(member(*pkModel, "model")) == ref)
                    if (auto pkgs = model_packages(*pkModel); !pkgs.empty())
                        guid = guid_of(member(*pkgs.front(), "guid"));
            if (guid && !set)
                continue; /* the packages are still opening (noted above) */
            const int source = !file.empty() ? 0 : guid ? 2 : 1;
            const auto key = source == 0   ? "file:" + path_text(file, false)
                             : source == 2 ? "guid:" + std::to_string(guid) + "@" +
                                                 std::to_string(reinterpret_cast<std::uintptr_t>(set.get()))
                                           : "asset:" + asset_key(ref) + "@" +
                                                 std::to_string(reinterpret_cast<std::uintptr_t>(packages.get())) +
                                                 "@" + locator_stamp_now();
            auto it = vp.models.find(key);
            /* The game file lookup named the asset an earlier load already found by name: the same model, reused
               instead of decoded again. */
            if (it == vp.models.end() && source == 2)
                for (auto &[k, f] : vp.models)
                    if (k.rfind("asset:" + asset_key(ref) + "@", 0) == 0 && ready(f) && f.get().model &&
                        f.get().guid == guid)
                    {
                        it = vp.models.emplace(key, f).first;
                        break;
                    }
            if (it == vp.models.end())
                it = vp.models
                         .emplace(key, source == 2
                                           ? std::async(std::launch::async,
                                                        [set, guid, ref] { return load_package_model(set, guid, ref); })
                                                 .share()
                                           : std::async(std::launch::async,
                                                        [ref, file, packages] {
                                                            return load_actor_model(ref, file, packages);
                                                        })
                                                 .share())
                         .first;
            if (!ready(it->second))
            {
                notes.push_back({"Loading models", t.dim});
                continue;
            }
            const auto &got = it->second.get();
            if (!got.model)
            {
                if (source == 1 && lookingUp)
                {
                    notes.push_back({"Finding models and animations in the game files", t.dim});
                    continue;
                }
                static std::set<std::string> logged; /* the reason goes to the job log once per model */
                if (!got.error.empty() && logged.insert(key + got.error).second)
                    u.logQueue.push_back("ReDirect: " + label + ": model not loaded\n" + got.error);
                notes.push_back({label + ": its model could not be loaded. Details in the job log.", t.warn});
                continue;
            }
            shown.push_back({i, key, got.model, got.packaged ? source : 0, got.packaged ? got.guid : 0});
            vp.actorModels[id] = got.model;
        }
    // The scene closure: named and loaded packages plus every package the shown models' assets, materials and their
    // dependencies need (rigs, sequences, materials, textures), found with the asset locator off the UI thread.
    std::shared_ptr<const std::vector<Package>> scene = set;
    /* Not held back while the worker's lookup runs: models found by name already show their materials and list
       their animations; package files are opened once and shared, so the closure after the lookup reuses them. */
    if (!shown.empty())
    {
        std::set<fs::path> paths;
        for (auto *src : {set.get(), packages.get()})
            if (src)
                for (auto &p : *src)
                    paths.insert(p.path);
        std::vector<std::uint64_t> seeds;
        for (auto &a : shown)
        {
            if (a.guid)
                seeds.push_back(a.guid);
            for (auto &mt : a.model->materials)
                if (mt.guid)
                    seeds.push_back(mt.guid);
        }
        std::sort(seeds.begin(), seeds.end());
        seeds.erase(std::unique(seeds.begin(), seeds.end()), seeds.end());
        std::string key;
        for (auto &p : paths)
            key += path_text(p, false) + "\n";
        for (auto g : seeds)
            key += std::to_string(g) + ",";
        key += "\nlocator " + locator_stamp_now(); /* an index update finds the closure again */
        auto it = vp.closures.find(key);
        if (it == vp.closures.end())
        {
            // The base set (each package once, named ones first) is copied only when a new closure starts,
            // not every frame.
            auto base = std::make_shared<std::vector<Package>>();
            std::set<fs::path> added;
            for (auto *src : {set.get(), packages.get()})
                if (src)
                    for (auto &p : *src)
                        if (added.insert(p.path).second)
                            base->push_back(p);
            it = vp.closures
                     .emplace(key, std::async(std::launch::async, [base, seeds] {
                                       return package_closure(base, seeds);
                                   }).share())
                     .first;
        }
        if (!ready(it->second))
            notes.push_back({"Finding materials and animations in the game files", t.dim});
        else
        {
            const auto &c = it->second.get();
            if (c.packages)
                scene = c.packages;
            if (!c.error.empty())
                notes.push_back({"Some game files could not be opened. Details in Problems.", t.warn});
        }
    }
    for (auto &a : shown)
        animpicker_context(u, text_of(member((*rows(u, "actors"))[a.row], "id")), scene, a.guid, a.model);
    /* Where an actor is this frame: the preview's placement (the authored one while the preview is stale), carried by
    its parent: on the named attachment, else keeping the authored offset. */
    std::vector<Handle> marks;
    /* Everything placed without a model of its own is shown as its ReBuild marker (universal_redirect_markers.inl). */
    std::vector<Marked> marked;
    {
        std::set<unsigned> modelled;
        for (auto &a : shown)
            modelled.insert(a.row);
        for (Kind kind : {Kind::Actor, Kind::Node, Kind::Trigger})
            if (auto *all = rows(u, kind_key(kind)))
                for (unsigned i = 0; i < all->Size(); ++i)
                {
                    if (kind == Kind::Actor && modelled.count(i))
                        continue;
                    const auto &row = (*all)[i];
                    Marked mk{kind, i, text_of(member(row, "id"))};
                    mk.marker = rm::entity_marker(row_entity_class(u, kind, row), row_entity_keys(row, nullptr));
                    marked.push_back(std::move(mk));
                }
    }
    if (vp.scene)
    {
        try
        {
            const bool fresh = u.checkedRev == u.rev;
            auto authored = [](const V &row) {
                double o[3]{}, g[3]{};
                read3(member(row, "origin"), o);
                read3(member(row, "angles"), g);
                return actor_world(o, g);
            };
            auto mul = [](const PreviewMatrix &x, const PreviewMatrix &y) {
                PreviewMatrix r{};
                for (int i = 0; i < 3; ++i)
                    for (int j = 0; j < 4; ++j)
                    {
                        for (int k = 0; k < 3; ++k)
                            r[i * 4 + j] += x[i * 4 + k] * y[k * 4 + j];
                        if (j == 3)
                            r[i * 4 + j] += x[i * 4 + 3];
                    }
                return r;
            };
            auto inverse = [](const PreviewMatrix &x) {
                PreviewMatrix r{};
                for (int i = 0; i < 3; ++i)
                {
                    for (int j = 0; j < 3; ++j)
                        r[i * 4 + j] = x[j * 4 + i];
                    for (int k = 0; k < 3; ++k)
                        r[i * 4 + 3] -= x[k * 4 + i] * x[k * 4 + 3];
                }
                return r;
            };
            /* An actor's animation pose at a time, and the root motion its sequence carries there. */
            struct Posed
            {
                AnimationPose pose;
                PreviewMatrix root{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
            };
            auto pose_at = [&](std::size_t k, double time, bool quiet) {
                const auto &row = (*rows(u, "actors"))[shown[k].row];
                const auto id = text_of(member(row, "id"));
                const V *pa = preview_actor(u, id);
                Posed out;
                auto note = [&](std::string text, ImU32 colour) {
                    if (!quiet)
                        notes.push_back({std::move(text), colour});
                };
                AnimationPose &pose = out.pose;
                if (double local = 0; const AnimationClip *aud = animpicker_audition(u, id, local))
                {
                    pose = sample_animation(*aud, local, true);
                    if (pose.skinning.size() != shown[k].model->bones.size())
                        pose.skinning.clear();
                    return out;
                }
                const V *sg = active_segment(pa, time);
                const bool move = !sg && (sg = active_move(pa, time)) != nullptr;
                const bool idle = !sg && (sg = active_idle(pa, time)) != nullptr;
                if (sg)
                {
                    // The segment's source: the package preview's (located) when present, else the per-edit
                    // preview's.
                    const auto sequence = text_of(member(*sg, "sequence"));
                    const V *ps = (move   ? move_of
                                   : idle ? idle_of
                                          : segment_of)(package_actor(u, id), text_of(member(*sg, "clip")));
                    const V *src = member(ps ? *ps : *sg, "source");
                    const auto status = src ? text_of(member(*src, "status")) : std::string();
                    fs::path rseq, rig;
                    std::uint64_t guid = 0;
                    std::string pending;
                    if (status == "local")
                    {
                        rseq = path_utf8(text_of(member(*src, "rseq")));
                        if (auto r = text_of(member(*src, "rig_file")); !r.empty())
                            rig = path_utf8(r);
                    }
                    else if (status == "package")
                    {
                        guid = guid_of(member(*src, "guid"));
                        if (!scene)
                            pending = "Loading animation " + animation_label(id, sequence);
                    }
                    else if (!src)
                    {
                        const V *pv = member(row, "preview");
                        const V *files = pv ? member(*pv, "rseq") : nullptr;
                        rseq = data_file(u, files ? text_of(member(*files, sequence.c_str())) : std::string());
                        rig = data_file(u, pv ? text_of(member(*pv, "rig_file")) : std::string());
                    }
                    else if (!ps && lookingUp)
                        pending = "Finding models and animations in the game files";
                    const std::string reason =
                        status == "unresolved" ? text_of(member(*src, "reason")) : std::string();
                    if (!pending.empty())
                        note(pending, t.dim);
                    else if (!reason.empty() && !(packages && !packages->empty()))
                        note(id_name(u, id) + ": animation " + animation_label(id, sequence) + " could not be found", t.warn);
                    else
                    {
                        const auto key = shown[k].key + "\n" + sequence + "\n" +
                                         (guid ? "guid:" + std::to_string(guid) + "@" +
                                                     std::to_string(reinterpret_cast<std::uintptr_t>(scene.get()))
                                               : path_text(rseq, false) + "\n" + path_text(rig, false));
                        auto it = vp.clips.find(key);
                        if (it == vp.clips.end())
                        {
                            auto model = shown[k].model;
                            it = vp.clips
                                     .emplace(key, guid ? std::async(std::launch::async,
                                                                     [scene, guid, sequence, model] {
                                                                         return load_package_clip(scene, guid, sequence,
                                                                                                  model);
                                                                     })
                                                              .share()
                                                        : std::async(std::launch::async,
                                                                     [sequence, rseq, rig, model, packages] {
                                                                         return load_actor_clip(sequence, rseq, rig,
                                                                                                model, packages);
                                                                     })
                                                              .share())
                                     .first;
                        }
                        if (!ready(it->second))
                            note("Loading animations", t.dim);
                        else if (const auto &c = it->second.get(); !c.clip)
                            note(id_name(u, id) + ": animation " + animation_label(id, sequence) + " could not be loaded", t.warn);
                        else
                        {
                            const double local =
                                time - num(member(*sg, "start_time")) + num(member(*sg, "initial_time"));
                            const V *again = member(*sg, "loop"); /* the clip's own Loop setting */
                            const bool loop = idle || move || animation_info(*c.clip).looping ||
                                              (again && again->IsBool() && again->GetBool());
                            pose = sampled_pose(c.clip, local, loop);
                            if (auto *own = member(*sg, "use_ref_attachment");
                                own && own->IsBool() && own->GetBool())
                            {
                                const auto o = sample_animation_origin(*c.clip, local, loop);
                                if (o.present)
                                {
                                    const double at[3]{o.position[0], o.position[1], o.position[2]},
                                        turn[3]{0, o.yaw_degrees, 0};
                                    out.root = actor_world(at, turn);
                                }
                            }
                            if (pose.skinning.size() != shown[k].model->bones.size())
                            {
                                note(id_name(u, id) + ": animation " + animation_label(id, sequence) + " does not fit this model", t.warn);
                                pose.skinning.clear();
                            }
                        }
                    }
                }
                else if (shown[k].guid && scene && scene != set)
                {
                    // No clip or idle: the model's reference pose (bind_reference_pose), its root placed by the
                    // reference sequence (load_default_clip) at frame 0. Nothing plays.
                    const auto key =
                        shown[k].key + "\ndefault@" + std::to_string(reinterpret_cast<std::uintptr_t>(scene.get()));
                    auto it = vp.clips.find(key);
                    if (it == vp.clips.end())
                    {
                        auto model = shown[k].model;
                        const auto g = shown[k].guid;
                        it = vp.clips
                                 .emplace(key,
                                          std::async(std::launch::async,
                                                     [scene, g, model] { return load_default_clip(scene, g, model); })
                                              .share())
                                 .first;
                    }
                    if (!ready(it->second))
                        note("Loading animations", t.dim);
                    else if (const auto &c = it->second.get(); c.clip)
                    {
                        pose = bind_reference_pose(*shown[k].model, sampled_pose(c.clip, 0, false));
                        if (pose.skinning.size() != shown[k].model->bones.size())
                            pose.skinning.clear();
                    }
                }
                return out;
            };
            /* Where an actor is at a time: the preview's placement (the authored one while the preview is stale),
               then what the game does with it: a reference animation plays at the reference entity or its
               attachment (following it when the clip uses the animated attachment), a parent carries it, and
               detaching leaves it where it was released. */
            std::map<std::pair<std::string, double>, PreviewMatrix> worlds;
            std::set<std::pair<std::string, double>> placing;
            // The preview's frame rate, as frame_at reads it (the parent change frames count in it).
            const double previewFps = num(member(u.preview, "fps"), fps(u));
            const double rate = previewFps > 0 ? previewFps : fps(u);
            auto shown_of = [&](const std::string &id) {
                for (std::size_t k = 0; k < shown.size(); ++k)
                    if (text_of(member((*rows(u, "actors"))[shown[k].row], "id")) == id)
                        return int(k);
                return -1;
            };
            struct Link
            {
                std::string parent, attachment;
                int since = 0;
                bool released = false;
            };
            auto link_at = [&](const std::string &id, const V &row, double time) {
                Link link{text_of(member(row, "parent")), text_of(member(row, "attachment"))};
                const V *pa = fresh ? preview_actor(u, id) : nullptr;
                const V *all = pa ? member(*pa, "parent_changes") : nullptr;
                if (is_array(all))
                {
                    link = {};
                    const int now = frame_at(u, time);
                    for (auto &c : all->GetArray())
                    {
                        const int f = int(num(member(c, "frame"), 0));
                        if (f > now)
                            break;
                        const auto parent = text_of(member(c, "parent"));
                        link = {parent, text_of(member(c, "attachment")), f,
                                parent.empty() && (!link.parent.empty() || link.released)};
                    }
                }
                return link;
            };
            std::function<PreviewMatrix(const std::string &, double, bool *)> world_at;
            auto attach_at = [&](const std::string &id, const std::string &name, double time) {
                const auto base = world_at(id, time, nullptr);
                const int k = shown_of(id);
                if (name.empty() || k < 0)
                    return base;
                pose_scene_actor(vp.scene, std::size_t(k), base, pose_at(std::size_t(k), time, true).pose.skinning,
                                     true);
                PreviewMatrix on;
                if (scene_actor_attachment(vp.scene, std::size_t(k), name, on))
                    return on;
                const auto text = id_name(u, id) + " has no attach point " + name;
                if (std::none_of(notes.begin(), notes.end(), [&](auto &n) { return n.first == text; }))
                    notes.push_back({text, t.warn});
                return base;
            };
            world_at = [&](const std::string &id, double time, bool *visible) -> PreviewMatrix {
                const V *row = actor_row(u, id);
                if (!row)
                    return actor_world(u.target, u.target);
                double p[3]{}, a[3]{};
                bool shows = true;
                read3(member(*row, "origin"), p);
                read3(member(*row, "angles"), a);
                if (fresh)
                    actor_at(u, id, time, p, a, &shows);
                if (visible)
                    *visible = shows;
                const std::pair<std::string, double> at{id, time};
                if (auto it = worlds.find(at); it != worlds.end())
                    return it->second;
                auto world = actor_world(p, a);
                if (!placing.insert(at).second)
                    return world; /* a parent or reference cycle */
                const V *pa = fresh ? preview_actor(u, id) : nullptr;
                const V *sg = active_segment(pa, time);
                const auto ref = sg ? text_of(member(*sg, "ref")) : std::string();
                const bool anchored = !ref.empty() && actor_row(u, ref);
                const V *own = sg ? member(*sg, "use_ref_attachment") : nullptr;
                const bool follows = anchored && own && own->IsBool() && own->GetBool();
                const auto link = link_at(id, *row, time);
                const V *up = link.parent.empty() ? nullptr : actor_row(u, link.parent);
                const double before = std::max(0, link.since - 1) / rate;
                if (follows)
                {
                    world = attach_at(ref, text_of(member(*sg, "ref_attachment")), time);
                    if (const int k = shown_of(id); k >= 0)
                        world = mul(world, inverse(pose_at(std::size_t(k), time, true).root));
                }
                else if (up)
                {
                    if (!link.attachment.empty())
                        world = attach_at(link.parent, link.attachment, time);
                    else if (link.since == 0)
                        world = mul(world_at(link.parent, time, nullptr),
                                    mul(inverse(authored(*up)), authored(*row)));
                    else
                        world =
                            mul(world_at(link.parent, time, nullptr),
                                mul(inverse(world_at(link.parent, before, nullptr)), world_at(id, before, nullptr)));
                }
                else if (anchored)
                {
                    world = attach_at(ref, text_of(member(*sg, "ref_attachment")), num(member(*sg, "start_time")));
                }
                else if (link.released && link.since > 0)
                {
                    /* Held at the release placement until a later clip moves the actor. */
                    double p0[3]{}, a0[3]{};
                    read3(member(*row, "origin"), p0);
                    read3(member(*row, "angles"), a0);
                    actor_at(u, id, link.since / rate, p0, a0, nullptr);
                    if (std::equal(p, p + 3, p0) && std::equal(a, a + 3, a0))
                        world = world_at(id, before, nullptr);
                }
                placing.erase(at);
                worlds[at] = world;
                return world;
            };
            auto world_of = [&](const std::string &id, bool *visible) {
                return world_at(id, u.time, visible);
            };
            // Rebind when the set of shown models or the package snapshot changes. Materials resolve from the scene
            // closure (every actor's own materials), else the located set, else the loaded packages.
            const bool located =
                set && std::any_of(shown.begin(), shown.end(), [](const Shown &a) { return a.source == 2; });
            const bool packaged = (scene && scene != set) ||
                                  (!located && packages && std::any_of(shown.begin(), shown.end(), [](const Shown &a) {
                                      return a.source == 1;
                                  }));
            const auto &matPackages = scene && scene != set ? scene : located ? set : packages;
            const std::shared_ptr<const void> owner =
                located || packaged ? std::shared_ptr<const void>(matPackages) : vp.looseOwner;
            /* Where each marker is this frame: a character where its placement puts it (facing as it does), a node
               or zone at its origin. ReBuild's markers stay axis aligned; the arrow shows the facing. */
            for (auto &mk : marked)
            {
                const auto &row = (*rows(u, kind_key(mk.kind)))[mk.row];
                double at[3]{};
                if (mk.kind == Kind::Actor)
                {
                    const auto w = world_of(mk.id, &mk.visible);
                    at[0] = w[3];
                    at[1] = w[7];
                    at[2] = w[11];
                    double facing[3];
                    forward_angles(w, facing);
                    mk.marker = rm::entity_marker(row_entity_class(u, mk.kind, row), row_entity_keys(row, facing));
                }
                else if (!read3(member(row, "origin"), at))
                    mk.visible = false;
                mk.world = translation_world(at);
            }
            std::vector<std::string> keys;
            for (auto &a : shown)
                keys.push_back(a.key);
            /* Markers after the models (scene actor shown.size() + j); a marker model is shared per style. */
            for (auto &mk : marked)
                if (mk.marker.model)
                    keys.push_back("marker:" + std::to_string(reinterpret_cast<std::uintptr_t>(mk.marker.model.get())));
            if (!vp.staged || keys != vp.bound || owner.get() != vp.boundOwner)
            {
                std::vector<std::shared_ptr<const ModelPreview>> models;
                for (auto &a : shown)
                    models.push_back(a.model);
                for (auto &mk : marked)
                    if (mk.marker.model)
                        models.push_back(mk.marker.model);
                set_scene_actors(vp.scene, models, owner,
                                 located || packaged ? std::span<const Package>(*matPackages)
                                                     : std::span<const Package>{});
                forget_scene_poses(vp.scene);
                if (models.empty() && !vp.framed)
                {
                    reset_scene_camera(vp.scene);
                    vp.cameraKey.clear(); /* an automatic reset re-applies the active sequence camera below */
                }
                vp.staged = true;
                vp.bound = std::move(keys);
                vp.boundOwner = owner.get();
                vp.posed = false;
            }
            if (!shown.empty() && !scene_view_status(vp.scene).ready)
                notes.push_back({scene_view_status(vp.scene).blocker, t.err});
            else
            {
                /* Everything is placed first (parents and references pose what they carry), then posed. */
                {
                    struct Placed
                    {
                        PreviewMatrix world;
                        AnimationPose pose;
                        bool visible = true;
                    };
                    std::vector<Placed> placed(shown.size());
                    for (std::size_t k = 0; k < shown.size(); ++k)
                    {
                        const auto id = text_of(member((*rows(u, "actors"))[shown[k].row], "id"));
                        placed[k].pose = pose_at(k, u.time, false).pose;
                        placed[k].world = world_of(id, &placed[k].visible);
                    }
                    for (std::size_t k = 0; k < shown.size(); ++k)
                        pose_scene_actor(vp.scene, k, placed[k].world, placed[k].pose.skinning,
                                             placed[k].visible);
                    std::size_t k = shown.size();
                    for (auto &mk : marked)
                        if (mk.marker.model)
                            pose_scene_actor(vp.scene, k++, mk.world, {}, mk.visible);
                }
            }
            /* Framing measures the posed actors, so it waits for the preview check and every package, model and
               clip load. */
            if (!vp.posed && (!shown.empty() || !marked.empty()) && fresh && !scene_loading())
            {
                vp.posed = true;
                if (!vp.framed)
                {
                    frame_scene_actors(vp.scene);
                    vp.framed = true;
                    // The automatic first framing must not replace an active sequence camera: it is applied again
                    // below.
                    vp.cameraKey.clear();
                }
            }
            if (vp.frameRequest)
            {
                vp.frameRequest = false;
                if (!shown.empty() || !marked.empty())
                    frame_scene_actors(vp.scene);
                else
                    reset_scene_camera(vp.scene);
            }
            // Camera clips: the view goes to the sequence camera of the frame (origin, angles with roll, optional
            // fov). The pose is applied when it changes (a cut, each step of a move), so free roam stays available
            // while a cut holds.
            if (const V *cam = u.hasPreview ? member(u.preview, "camera") : nullptr;
                is_array(cam) && frame < int(cam->Size()) && (*cam)[unsigned(frame)].IsObject())
            {
                const auto &c = (*cam)[unsigned(frame)];
                double o[3]{}, g[3]{};
                if (read3(member(c, "origin"), o))
                {
                    read3(member(c, "angles"), g);
                    /* A camera that follows an actor carries along when the actor is held by, or plays against,
                       another one: the preview data only knows the actor's own path. */
                    if (const auto target = text_of(member(c, "follow")); actor_row(u, target))
                    {
                        const double at = num(member(c, "follow_time"));
                        double p[3]{}, a[3]{};
                        read3(member(*actor_row(u, target), "origin"), p);
                        read3(member(*actor_row(u, target), "angles"), a);
                        actor_at(u, target, at, p, a, nullptr);
                        const auto own = actor_world(p, a), now = world_at(target, at, nullptr);
                        const auto yaw = [](const PreviewMatrix &w) { return std::atan2(double(w[4]), double(w[0])); };
                        const double turn = yaw(now) - yaw(own), dx = o[0] - p[0], dy = o[1] - p[1];
                        o[0] = now[3] + dx * std::cos(turn) - dy * std::sin(turn);
                        o[1] = now[7] + dx * std::sin(turn) + dy * std::cos(turn);
                        o[2] += now[11] - own[11];
                        g[1] += turn * 180 / std::numbers::pi;
                    }
                    const double fov = num(member(c, "fov"), 0);
                    notes.push_back({"Camera: " + text_of(member(c, "clip")), t.text});
                    const auto key = dump(c) + std::format(" {:.3f} {:.3f} {:.3f} {:.3f}", o[0], o[1], o[2], g[1]);
                    if (key != vp.cameraKey)
                    {
                        set_scene_camera_pose(vp.scene, {float(o[0]), float(o[1]), float(o[2])},
                                              {float(g[0]), float(g[1]), float(g[2])}, float(fov));
                        vp.cameraKey = key;
                    }
                }
            }
            else
                vp.cameraKey.clear();
            if (u.mapPending)
            {
                u.mapPending = false;
                const auto file = text_of(member(u.doc, "map_file"));
                std::error_code ec;
                if (!file.empty() && fs::exists(path_utf8(file), ec))
                    seq_map_open(file, s.ruiPackages);
                else
                {
                    seq_map_close(vp.scene);
                    if (!file.empty())
                        notes.push_back({"The scene's map file is missing", t.warn});
                }
            }
            if (seq_map_poll(vp.scene))
                if (const auto *mv = seq_map_view())
                {
                    /* The level name the game script checks: only a valid script name is written. */
                    const std::string &level = mv->level;
                    bool ident = !level.empty() && !std::isdigit(static_cast<unsigned char>(level[0]));
                    for (char ch : level)
                        ident = ident && (std::isalnum(static_cast<unsigned char>(ch)) || ch == '_');
                    if (ident && text_of(member(u.doc, "map")) != level)
                    {
                        set_text(u, u.doc, "map", level);
                        touched(u);
                    }
                }
            if (auto st = seq_map_status(); !st.empty())
                notes.push_back({st, t.dim});
            if (auto *srv = render_scene_canvas(vp.scene, unsigned(size.x), unsigned(size.y)))
            {
                // Same camera input as ReMDL: drag to look, wheel to zoom, camera keys to fly while the canvas has
                // focus.
                const auto item = ::rsr::preview_scene_canvas((ImTextureID)(uintptr_t)srv, size);
                const bool hovered = item.hovered && !scene_overlay_wants_mouse(vp.scene, {mn.x, mn.y}, {mx.x, mx.y});
                auto project = [&](const double w[3], ImVec2 &out) {
                    std::array<float, 2> at{};
                    if (!project_scene_point(vp.scene, {mn.x, mn.y}, {float(w[0]), float(w[1]), float(w[2])}, at))
                        return false;
                    out = {at[0], at[1]};
                    return true;
                };
                auto ground = [&](ImVec2 screen, double z, double out[3]) {
                    std::array<float, 3> at{};
                    if (!unproject_scene_point(vp.scene, {mn.x, mn.y}, {screen.x, screen.y}, float(z), at))
                        return false;
                    for (int i = 0; i < 3; ++i)
                        out[i] = at[i];
                    return true;
                };
                auto whole = [&](double v) {
                    return u.snap ? std::round(v) : v;
                };
                /* Every placed entity, with or without a model. */
                std::vector<Handle> handles;
                for (Kind kind : {Kind::Actor, Kind::Node, Kind::Trigger})
                    if (auto *all = rows(u, kind_key(kind)))
                        for (unsigned i = 0; i < all->Size(); ++i)
                        {
                            const auto &row = (*all)[i];
                            Handle h{kind, int(i), text_of(member(row, "id"))};
                            h.name = row_name(u, kind, int(i));
                            if (kind == Kind::Actor)
                            {
                                const auto w = world_of(h.id, &h.visible);
                                h.pos = {w[3], w[7], w[11]};
                                h.forward = {w[0], w[4], w[8]};
                                {
                                    const auto link = link_at(h.id, row, u.time);
                                    const V *sg = fresh ? active_segment(preview_actor(u, h.id), u.time) : nullptr;
                                    h.held = (!link.parent.empty() && !link.attachment.empty()) ||
                                             (sg && !text_of(member(*sg, "ref")).empty());
                                }
                                if (auto it = vp.actorModels.find(h.id); it != vp.actorModels.end())
                                    h.height = it->second->bounds_max[2];
                                /* Its model: outlined and picked by the model's bounds as posed in the view now. */
                                for (std::size_t k = 0; k < shown.size(); ++k)
                                    if (shown[k].row == i)
                                    {
                                        std::array<float, 3> low{}, high{};
                                        if (vp.staged && scene_actor_bounds(vp.scene, k, low, high))
                                        {
                                            h.box = true;
                                            h.world = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
                                            h.lo = {low[0], low[1], low[2]};
                                            h.hi = {high[0], high[1], high[2]};
                                            h.height = float(high[2] - h.pos[2]);
                                        }
                                        break;
                                    }
                            }
                            else
                            {
                                double o[3]{}, g[3]{};
                                if (!read3(member(row, "origin"), o))
                                    continue;
                                read3(member(row, "angles"), g);
                                const auto w = actor_world(o, g);
                                h.pos = {o[0], o[1], o[2]};
                                h.forward = {w[0], w[4], w[8]};
                            }
                            /* No model of its own: its ReBuild marker is what the view shows and picks. */
                            for (auto &mk : marked)
                                if (mk.kind == kind && mk.row == i)
                                {
                                    h.marker = &mk;
                                    h.box = true;
                                    h.world = mk.world;
                                    h.lo = mk.marker.mins;
                                    h.hi = mk.marker.maxs;
                                    h.height = float(mk.marker.maxs[2]);
                                    break;
                                }
                            if (!project(h.pos.data(), h.at))
                                continue;
                            const double top[3]{h.pos[0], h.pos[1], h.pos[2] + h.height};
                            if (!project(top, h.top))
                                h.top = h.at;
                            const double ahead[3]{h.pos[0] + h.forward[0], h.pos[1] + h.forward[1],
                                                  h.pos[2] + h.forward[2]};
                            ImVec2 e;
                            if (kind != Kind::Trigger && project(ahead, e))
                            {
                                const float dx = e.x - h.at.x, dy = e.y - h.at.y, l = std::sqrt(dx * dx + dy * dy);
                                if (l > 0)
                                {
                                    h.turns = true;
                                    h.facing = {dx / l, dy / l};
                                }
                            }
                            handles.push_back(std::move(h));
                        }
                auto &gizmo = sequence_gizmo_state();
                /* An armed Add pick owns the view: where it lands follows the mouse (the map surface, else the
                   ground), a click places it, Shift keeps placing, Esc stops. */
                auto &adding = add_state();
                adding.over = false;
                if (!adding.armed.label.empty() && (!u.open || !u.registry))
                    adding.armed = {};
                const bool placing = !adding.armed.label.empty();
                if (placing && ImGui::IsKeyPressed(ImGuiKey_Escape))
                    adding.armed = {};
                else if (placing && hovered)
                {
                    std::array<float, 3> onMap{};
                    double c[3]{};
                    if (seq_map_surface(vp.scene, mn, io.MousePos, onMap))
                    {
                        adding.at[0] = whole(onMap[0]);
                        adding.at[1] = whole(onMap[1]);
                        adding.at[2] = whole(onMap[2]);
                        adding.over = true;
                    }
                    else if (ground(io.MousePos, 0, c))
                    {
                        adding.at[0] = whole(c[0]);
                        adding.at[1] = whole(c[1]);
                        adding.at[2] = 0;
                        adding.over = true;
                    }
                    if (adding.over && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                    {
                        const auto pick = adding.armed;
                        if (!io.KeyShift)
                            adding.armed = {};
                        add_place(u, pick, adding.at);
                        vp.focus = true;
                    }
                }
                const bool gizmoOwns =
                    placing ? hovered : sequence_gizmo(u, gizmo, handles, vp.scene, mn, mx, hovered && !placing);
                if (gizmoOwns && hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                    vp.focus = true;
                if (!gizmoOwns || placing)
                {
                    /* New entities go where the view looks, on the ground. */
                    const ImVec2 mid{mn.x + size.x * .5f, mn.y + size.y * .5f};
                    double c[3]{}, side[3]{};
                    /* On an open map: the map surface under the view centre, so things stand at real heights. */
                    std::array<float, 3> onMap{};
                    if (seq_map_surface(vp.scene, mn, mid, onMap))
                    {
                        u.target[0] = whole(onMap[0]);
                        u.target[1] = whole(onMap[1]);
                        u.target[2] = whole(onMap[2]);
                        if (ground({mid.x + m.icon_button * 3, mid.y}, onMap[2], side))
                            u.spacing = whole(std::hypot(side[0] - onMap[0], side[1] - onMap[1]));
                    }
                    else if (ground(mid, 0, c))
                    {
                        u.target[0] = whole(c[0]);
                        u.target[1] = whole(c[1]);
                        u.target[2] = 0;
                        if (ground({mid.x + m.icon_button * 3, mid.y}, 0, side))
                            u.spacing = whole(std::hypot(side[0] - c[0], side[1] - c[1]));
                    }
                }
                marks = std::move(handles);
                const bool roamLook = scene_view_status(vp.scene).camera == SceneCameraMode::free_roam;
                const ImGuiMouseButton lookButton =
                    ::rsr::free_roam_look_button() ? ImGuiMouseButton_Right : ImGuiMouseButton_Left;
                if (hovered && ((ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !gizmoOwns) ||
                                ImGui::IsMouseClicked(ImGuiMouseButton_Right)))
                {
                    vp.focus = true;
                    if (!roamLook || ImGui::IsMouseClicked(lookButton))
                        vp.drag = true;
                }
                if (roamLook
                        ? !ImGui::IsMouseDown(lookButton)
                        : (!ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsMouseDown(ImGuiMouseButton_Right)))
                    vp.drag = false;
                if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) ||
                    ((ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right)) &&
                     !hovered))
                    vp.focus = false;
                SceneCanvasInput input{};
                input.seconds = io.DeltaTime;
                input.boost = ::rsr::keys::held("camera.boost");
                if (hovered)
                    input.wheel = io.MouseWheel;
                if (vp.drag && !gizmoOwns && !io.WantTextInput)
                {
                    const ImVec2 look = roamLook ? ::rsr::free_roam_look_delta() : io.MouseDelta;
                    input.look_x = look.x;
                    input.look_y = look.y;
                }
                if (vp.focus && ::rsr::preview_scene_keyboard_allowed(item.active))
                {
                    namespace k = ::rsr::keys;
                    input.forward = float(k::down("camera.forward")) - float(k::down("camera.backward"));
                    input.right = float(k::down("camera.right")) - float(k::down("camera.left"));
                    input.up = float(k::down("camera.up")) - float(k::down("camera.down"));
                }
                scene_canvas_input(vp.scene, input);
            }
        }
        catch (const std::exception &e)
        {
            notes.push_back({e.what(), t.err});
            vp.staged = false;
            vp.bound.clear();
            vp.boundOwner = nullptr;
        }
    }
    else
    {
        d->AddRectFilled(mn, mx, t.bg);
        notes.push_back({"3D view unavailable.", t.err});
    }
    // Overlay: what the data lacks, then the events active at the playhead.
    d->PushClipRect(mn, mx, true);
    const float px = bench::sc();
    float oy = mn.y + (u.playing ? 40 : 64) * px; /* below the buttons. Notes wrap inside the viewport so long paths stay readable. */
    auto overlay = [&](const std::string &text, ImU32 col) {
        const float wrap = std::max(1.f, size.x - 2 * m.space_m);
        d->AddText(font, m.type_small, {mn.x + m.space_m, oy}, col, text.c_str(), nullptr, wrap);
        oy += font->CalcTextSizeA(m.type_small, FLT_MAX, wrap, text.c_str()).y + m.type_small * .25f;
    };
    /* Plain status only; the full reasons for game file problems are listed in Problems, Game files. */
    if (!u.hasPreview)
        overlay(u.checkJob.valid() ? "Updating preview"
                                   : "Animation preview is paused until the errors in Problems are fixed",
                u.checkJob.valid() ? t.dim : t.warn);
    else if (auto *lo = member(u.preview, "left_out"); is_array(lo) && !lo->Empty())
        overlay("Parts with errors are left out of the preview. Details in Problems.", t.warn);
    if (u.indexJob.valid())
        overlay("Reading the game files. The first time takes a while.", t.dim);
    else if (lookingUp)
        overlay("Finding models and animations in the game files", t.dim);
    if (!u.indexError.empty() || !u.pkgError.empty() || !game_files_ok(u))
        overlay("Some game files could not be read. Details in Problems.", t.warn);
    // Clip audio at the clip time while playing (universal_redirect_playback.inl).
    playback_audio(u, packages, notes);
    scene_packages() = packages;
    {
        std::set<std::string> said;
        for (auto &[text, col] : notes)
            if (said.insert(text).second)
                overlay(text, col);
    }
    /* A new scene: say what to do first. */
    {
        bool empty = true;
        for (const char *k : {"actors", "skit_nodes", "triggers"})
            if (auto *r = rows(u, k); r && !r->Empty())
                empty = false;
        if (empty)
        {
            const char *first = "Start here: use Add to pick someone or something and click in the "
                                "view to place it. Then give it clips on the timeline below.";
            const float wrap = std::min(size.x - 2 * m.space_xl, m.label_w * 6);
            const ImVec2 ts = font->CalcTextSizeA(m.type_body, FLT_MAX, wrap, first);
            const ImVec2 at{mn.x + (size.x - ts.x) * .5f, mn.y + (size.y - ts.y) * .5f};
            d->AddRectFilled({at.x - m.space_m, at.y - m.space_m}, {at.x + ts.x + m.space_m, at.y + ts.y + m.space_m},
                             ui::with_alpha(t.panel, .9f), m.radius_s);
            d->AddText(font, m.type_body, at, t.text, first, nullptr, wrap);
        }
    }
    /* The clips running now, stacked in the bottom left corner. */
    std::vector<std::string> running;
    if (u.hasPreview)
        if (auto *ev = member(u.preview, "events"); is_array(ev))
            for (auto &e : ev->GetArray())
            {
                const double t0 = num(member(e, "time")),
                             t1 = member(e, "end_time") ? num(member(e, "end_time")) : t0 + 1 / fps(u);
                if (u.time >= t0 && u.time <= t1)
                {
                    const auto kind = text_of(member(e, "kind"));
                    const ClipType *type = clip_type(u, kind);
                    const std::string name = type ? type->label : field_label(kind);
                    auto actor = text_of(member(e, "actor"));
                    running.push_back(actor.empty() ? name : name + " on " + id_name(u, actor));
                    // In the view: at the event's own origin (effects), else at its actor.
                    double w[3]{}, ang[3]{};
                    const V *prm = member(e, "params");
                    std::array<float, 2> at{};
                    if (vp.scene &&
                        ((prm && read3(member(*prm, "origin"), w)) ||
                         (!actor.empty() && actor_at(u, actor, u.time, w, ang))) &&
                        project_scene_point(vp.scene, {mn.x, mn.y}, {float(w[0]), float(w[1]), float(w[2])}, at))
                    {
                        const float r = m.type_small * .3f;
                        d->AddCircleFilled({at[0], at[1]}, r, t.text);
                        d->AddText(font, m.type_small, {at[0] + 2 * r, at[1] - m.type_small * .5f}, t.text,
                                   name.c_str());
                    }
                }
            }
    {
        const float left = mn.x + (u.playing ? 64 : 16) * px, step = 36 * px;
        float y = mx.y - (u.playing ? 52 : 16) * px - 30 * px;
        for (auto it = running.rbegin(); it != running.rend(); ++it, y -= step)
            bench::view_label({left, y}, *it);
    }
    playback_overlay(u, d, mn, mx, overlay); /* effects and subtitles of the active clips */
    // Placed things drawn the way ReBuild draws entities: a marker's outline in a shade of its class colour (a zone's
    // volume in its colour), its facing arrow and its label above it; a model is its model. The selection outlines in
    // the accent. Clicking a model or a marker box selects the row (universal_redirect_gizmo.inl).
    if (vp.scene)
    {
        auto project = [&](const double w[3], ImVec2 &out) {
            std::array<float, 2> at{};
            if (!project_scene_point(vp.scene, {mn.x, mn.y}, {float(w[0]), float(w[1]), float(w[2])}, at))
                return false;
            out = {at[0], at[1]};
            return true;
        };
        auto place = [](const PreviewMatrix &w, const double l[3], double out[3]) {
            for (int r = 0; r < 3; ++r)
                out[r] = w[r * 4] * l[0] + w[r * 4 + 1] * l[1] + w[r * 4 + 2] * l[2] + w[r * 4 + 3];
        };
        const float line = m.type_small * .08f;
        for (auto &h : marks)
        {
            const bool chosen = is_selected(u, Sel{h.kind, h.row, -1});
            const float alpha = h.visible ? 1.f : .5f;
            const auto *mk = h.marker ? &h.marker->marker : nullptr;
            /* The selected actor stands in a ring on the ground. */
            const bool ring = chosen && h.kind == Kind::Actor && h.box && !mk;
            if (ring)
            {
                const double cx = (h.lo[0] + h.hi[0]) * .5, cy = (h.lo[1] + h.hi[1]) * .5,
                             r = std::max(h.hi[0] - h.lo[0], h.hi[1] - h.lo[1]) * .5;
                constexpr int kSteps = 48;
                ImVec2 last;
                bool had = false;
                for (int n = 0; n <= kSteps; ++n)
                {
                    const double turn = 2 * IM_PI * n / kSteps;
                    const double l[3]{cx + std::cos(turn) * r, cy + std::sin(turn) * r, h.lo[2]};
                    double w[3];
                    ImVec2 at;
                    place(h.world, l, w);
                    const bool has = project(w, at);
                    if (had && has)
                        d->AddLine(last, at, ui::with_alpha(t.accent, alpha), 2 * px);
                    last = at;
                    had = has;
                }
            }
            if (h.box && !ring && (mk || chosen))
            {
                ImVec2 q[8];
                bool all = true;
                for (int n = 0; n < 8 && all; ++n)
                {
                    const double l[3]{n & 1 ? h.hi[0] : h.lo[0], n & 2 ? h.hi[1] : h.lo[1], n & 4 ? h.hi[2] : h.lo[2]};
                    double w[3];
                    place(h.world, l, w);
                    all = project(w, q[n]);
                }
                const ImU32 edge = chosen  ? ui::with_alpha(t.accent, alpha)
                                   : mk->region ? marker_color(mk->color, alpha)
                                                : marker_color(rm::entity_marker_outline(mk->color), alpha);
                if (all)
                    for (int n = 0; n < 8; ++n)
                        for (int bit = 1; bit < 8; bit <<= 1)
                            if (!(n & bit))
                                d->AddLine(q[n], q[n | bit], edge, chosen ? line * 2 : line);
            }
            if (mk)
                for (const auto &seg : mk->arrow)
                {
                    double a[3], b[3];
                    place(h.world, seg[0].data(), a);
                    place(h.world, seg[1].data(), b);
                    ImVec2 pa, pb;
                    if (project(a, pa) && project(b, pb))
                        d->AddLine(pa, pb, chosen ? ui::with_alpha(t.accent, alpha) : marker_color(mk->color, alpha),
                                   line * 2);
                }
            /* The name above it (ReBuild labels its markers above the box); a playing scene shows none. */
            if (u.playing)
                continue;
            bench::view_label({h.top.x - bench::view_label_width(h.name) * .5f, h.top.y - (30 + 8) * px}, h.name, chosen, alpha);
        }
        /* The armed Add pick where it would land: its ReBuild marker in the accent, its name above. */
        if (auto &adding = add_state(); adding.over && !adding.armed.label.empty())
        {
            const auto mk = rm::entity_marker(add_pick_class(u, adding.armed), {});
            ImVec2 q[8];
            bool all = true;
            for (int n = 0; n < 8 && all; ++n)
            {
                const double w[3]{adding.at[0] + (n & 1 ? mk.maxs[0] : mk.mins[0]),
                                  adding.at[1] + (n & 2 ? mk.maxs[1] : mk.mins[1]),
                                  adding.at[2] + (n & 4 ? mk.maxs[2] : mk.mins[2])};
                all = project(w, q[n]);
            }
            if (all)
            {
                for (int n = 0; n < 8; ++n)
                    for (int bit = 1; bit < 8; bit <<= 1)
                        if (!(n & bit))
                            d->AddLine(q[n], q[n | bit], t.accent, line * 2);
                const ImVec2 top{(q[4].x + q[7].x) * .5f, std::min({q[4].y, q[5].y, q[6].y, q[7].y})};
                bench::view_label({top.x - bench::view_label_width(adding.armed.label) * .5f, top.y - (30 + 8) * px},
                                  adding.armed.label, true);
            }
        }
        if (vp.scene)
            sequence_gizmo_draw(u, sequence_gizmo_state(), marks, vp.scene, mn, mx,
                                ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(mn, mx), d);
    }
    if (u.playing)
    {
        /* viewfinder corners */
        const float x0 = mn.x + 40 * px, x1 = mx.x - 40 * px, y0 = mn.y + 28 * px, y1 = mx.y - 28 * px, arm = 56 * px,
                    thick = 4 * px;
        for (const float x : {x0, x1 - arm})
            for (const float y : {y0, y1 - thick})
                bench::fill({x, y}, {x + arm, y + thick}, bench::kWhite);
        for (const float x : {x0, x1 - thick})
            for (const float y : {y0, y1 - arm})
                bench::fill({x, y}, {x + thick, y + arm}, bench::kWhite);
    }
    if (const auto &armed = add_state().armed.label; u.tab == PaneAdd && !armed.empty())
    {
        /* What a click does now, on a plate over the view, under the buttons. */
        const auto face = bench::type(bench::Face::Semi, 18);
        const float line = 26 * px;
        const auto lines = bench::wrap(face, "Click in the view to place " + armed + ". Shift keeps placing, Esc stops.",
                                       std::max(1.f, size.x - 72 * px));
        float w = 0;
        for (auto &l : lines)
            w = std::max(w, bench::width(face, l));
        w += 40 * px;
        const float h = line * float(lines.size()) + 18 * px, x = mn.x + (size.x - w) * .5f;
        const ImVec2 a{x, mn.y + (u.playing ? 16 : 64) * px}, e{a.x + w, a.y + h};
        bench::fill(a, e, bench::plate_paint(), 4 * px);
        for (std::size_t n = 0; n < lines.size(); ++n)
            bench::text(face, {a.x + 20 * px, a.y + 9 * px + line * float(n)}, line, bench::strong(), lines[n]);
    }
    d->PopClipRect();
    if (u.playing)
        return;
    /* The buttons lie on the view, in a child of their own so the view does not take their clicks. */
    const float side = 16 * px, wide = bench::button_width("Full view", ui::Icon::Maximize);
    auto over = [&](const char *id, ImVec2 at, float w, auto &&draw) {
        ImGui::SetCursorScreenPos(at);
        ImGui::PushStyleColor(ImGuiCol_ChildBg, 0);
        const bool shown = ImGui::BeginChild(id, {w, bench::kButtonH * px}, ImGuiChildFlags_None,
                                             ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::PopStyleColor();
        if (shown)
            draw(ImGui::GetWindowPos());
        ImGui::EndChild();
    };
    const auto face = bench::type(bench::Face::Body, 18);
    over("view-tools", {mn.x + side, mn.y + side}, bench::width(face, "Move") + bench::width(face, "Rotate") + 56 * px,
         [&](ImVec2 p) { sequence_gizmo_tools(sequence_gizmo_state(), p); });
    over("view-frame", {mx.x - side - wide, mn.y + side}, wide, [&](ImVec2 p) {
        if (bench::button("##frame", ui::Icon::Maximize, "Full view", p))
            vp.frameRequest = true;
        RSR_TUT_CONTROL("redirect.view.frame");
        tips::show(tips::Id::VpFrameAll);
    });
}

// ---------------------------------------------------------------- problems, assets and export
void set_mode(Ui &u, const std::string &mode)
{
    if (mode == u.entityMode)
        return;
    u.entityMode = mode;
    ++u.rev;
    u.editAt = -1;
}
/* Right column: Properties of the selection, Problems (the scene's own and the game files'), Export. */
std::string count_text(int n, const char *one, const char *many)
{
    return std::to_string(n) + " " + (n == 1 ? one : many);
}
/* A flat list row whose icon carries its tone, or plain text for a neutral one. Rows that name a part of the
   sequence select it. */
struct RowList
{
    Ui &u;
    int i = 0;
    void operator()(Tone tone, ui::Icon icon, const std::string &text, const std::string &head,
                    const std::string &path, const std::string &tip = {})
    {
        const auto &t = ui::tok();
        const float s = bench::sc();
        const bool pointer = !path.empty() && path.front() == '/', sel = pointer && u.focus == path,
                   card = tone != Tone::Neutral;
        const auto title = bench::type(card ? bench::Face::Semi : bench::Face::Body, 17),
                   note = bench::type(bench::Face::Body, 16);
        const float full = ImGui::GetContentRegionAvail().x, left = (card ? 42.f : 32.f) * s,
                    wrap = std::max(1.f, full - left - 12 * s);
        const float textH = title.font->CalcTextSizeA(title.size, FLT_MAX, wrap, text.c_str()).y,
                    headH = head.empty() ? 0 : note.font->CalcTextSizeA(note.size, FLT_MAX, wrap, head.c_str()).y + 3 * s;
        const float padY = (card ? 12 : 6) * s;
        const ImVec2 a = ImGui::GetCursorScreenPos(), b{a.x + full, a.y + textH + headH + 2 * padY};
        ImGui::PushID(i++);
        if (bench::hit("##row", a, b) && pointer)
        {
            select_pointer(u, path);
            u.tab = PaneProperties;
            if (u.sel.kind == Kind::Clip && path.size() > sel_pointer(u.sel).size())
                clip_more() = true; /* the problem is in 1 of its settings */
        }
        const bool over = ImGui::IsItemHovered();
        {
            const std::string shown = !tip.empty() ? tip : pointer ? std::string() : path;
            tips::show(pointer ? tips::named(tips::Id::ProblemRow, shown) : shown);
        }
        ImGui::PopID();
        auto *d = ImGui::GetWindowDrawList();
        const ImU32 mark = ui::tone_color(tone);
        if (card)
        {
            bench::fill(a, b, pointer && over ? t.raised : t.panel, 4 * s);
        }
        else if (over && pointer)
            bench::fill(a, b, ui::with_alpha(t.text, .08f), 4 * s);
        if (sel)
            d->AddRect(a, b, t.accent, 4 * s, 0, 2 * s);
        ui::draw_icon(d, icon, {a.x + left - 16 * s, a.y + padY + title.size * .7f}, 18 * s, card ? mark : t.dim);
        d->AddText(title.font, title.size, {a.x + left, a.y + padY}, t.text, text.c_str(), nullptr,
                   wrap);
        if (!head.empty())
            d->AddText(note.font, note.size, {a.x + left, a.y + padY + textH + 3 * s}, t.dim,
                       head.c_str(), nullptr, wrap);
        ImGui::SetCursorScreenPos({a.x, b.y + (card ? 4 : 0) * s});
        ImGui::Dummy({0, 0});
    }
};
void required_rows(Ui &u, RowList &row, const V &root)
{
    if (auto *req = member(root, "entity_required"); is_array(req))
        for (auto &e : req->GetArray())
        {
            const auto id = text_of(member(e, "id"));
            row(Tone::Warn, ui::Icon::Warning, id_name(u, id) + " must be added to the map",
                "It cannot be created while the scene plays", id_pointer(u, id), joined(member(e, "reasons"), "\n"));
        }
}
void problems_pane(Ui &u, const std::vector<Problem> &list)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    int errors = 0, warnings = 0, notInGame = 0;
    for (auto &p : list)
        (p.tone == Tone::Err ? errors : p.tone == Tone::Warn ? warnings : notInGame)++;
    RowList row{u};
    if (u.checkJob.valid())
        ImGui::TextDisabled("Checking the scene");
    else if (!u.checkError.empty())
    {
        ImGui::PushStyleColor(ImGuiCol_Text, t.err);
        ImGui::TextWrapped("%s", u.checkError.c_str());
        ImGui::PopStyleColor();
    }
    else if (!u.hasValidation)
        ImGui::TextDisabled("Not checked yet.");
    else if (list.empty())
        row(Tone::Ok, ui::Icon::Check, "No problems found.", "", "");
    else
    {
        std::string sum = count_text(errors, "problem", "problems") + ", " + count_text(warnings, "warning", "warnings");
        if (notInGame)
            sum += ", " + count_text(notInGame, "part does", "parts do") + " not work in game yet";
        ImGui::TextWrapped("%s", sum.c_str());
    }
    for (auto &p : list)
        row(p.tone == Tone::Accent ? Tone::Err : p.tone,
            p.tone == Tone::Err    ? ui::Icon::Error
            : p.tone == Tone::Warn ? ui::Icon::Warning
                                   : ui::Icon::Lock,
            p.message, p.fix.empty() ? where_text(u, p.sel) : p.fix + "\n" + where_text(u, p.sel), p.path);
    if (u.hasValidation)
        required_rows(u, row, u.validation);
    // Game files: are the models, sounds and effects the sequence names in the game?
    ImGui::Spacing();
    const bool filesOpen = ui::section_header("Game files");
    tips::show(tips::Id::GameFilesSection);
    if (filesOpen)
    {
        const bool busy = u.fullPending || (u.checkJob.valid() && u.checkedFull);
        if (ui::secondary_button(busy ? "Checking game files" : "Check game files", ui::Icon::Search, {0, 0},
                                 !u.fullPending && u.registry && u.open))
            u.fullPending = true;
        tips::show(tips::Id::CheckGameFiles, busy ? tips::Why::CheckBusy : !u.open ? tips::Why::OpenFirst : tips::Why::ListsLoading);
        if (!u.indexError.empty())
            row(Tone::Warn, ui::Icon::Warning, "Some game files could not be read", u.indexError, "");
        if (!u.pkgError.empty())
            row(Tone::Warn, ui::Icon::Warning, "The game file lookup failed", u.pkgError, "");
        else if (!game_files_ok(u))
            if (auto *src = member(u.pkg, "sources"))
                if (auto *pk = member(*src, "packages"))
                    row(Tone::Warn, ui::Icon::Warning, "Some game files could not be opened",
                        text_of(member(*pk, "reason")), "");
        if (u.hasValidation)
        {
            auto *assets = member(u.validation, "assets");
            auto *lookup = assets ? member(*assets, "lookup") : nullptr;
            const auto status = text_of(lookup ? member(*lookup, "status") : nullptr);
            if (status != "ok" && !status.empty())
            {
                auto reason = text_of(lookup ? member(*lookup, "reason") : nullptr);
                row(Tone::Neutral, ui::Icon::Search, "Game files not checked in full",
                    reason.empty() ? field_label(status) : reason, "");
            }
            auto asset_rows = [&](const char *key, Tone tone, ui::Icon icon, const char *what) {
                if (auto *a = assets ? member(*assets, key) : nullptr; is_array(a))
                    for (auto &e : a->GetArray())
                    {
                        std::string path;
                        if (auto *ps = member(e, "paths"); is_array(ps) && !ps->Empty())
                            path = text_of(&(*ps)[0]);
                        auto why = text_of(member(e, "reason"));
                        row(tone, icon, text_of(member(e, "asset")) + " (" + registry_label(u, "asset_kinds", text_of(member(e, "kind"))) + ")",
                            why.empty() ? what : why, path);
                    }
            };
            asset_rows("unresolved", Tone::Err, ui::Icon::Error, "Not found in the game files");
            asset_rows("unchecked", Tone::Warn, ui::Icon::Warning, "Not checked");
            if (auto *res = assets ? member(*assets, "resolved") : nullptr; is_array(res) && !res->Empty())
                row(Tone::Ok, ui::Icon::Check, count_text(int(res->Size()), "file found", "files found"), "", "");
        }
    }
    // What the generated script relies on, for modders who want to know.
    if (u.hasValidation && ui::section_header("Technical details", -1, false))
    {
        if (auto *req = member(u.validation, "mod_requirements"); is_array(req))
            for (auto &e : req->GetArray())
                row(Tone::Neutral, ui::Icon::Code,
                    "Your mod needs " + text_of(member(e, "kind")) + " " + text_of(member(e, "name")),
                    text_of(member(e, "reason")), "");
        if (auto *apis = member(u.validation, "apis"); is_array(apis))
        {
            int ok = 0, bad = 0;
            for (auto &e : apis->GetArray())
                (member(e, "verified") && e["verified"].IsTrue() ? ok : bad)++;
            row(bad ? Tone::Warn : Tone::Ok, ui::Icon::Code,
                count_text(ok, "game function confirmed", "game functions confirmed") + ", " +
                    count_text(bad, "not confirmed", "not confirmed"),
                "", "");
            for (auto &e : apis->GetArray())
                if (!(member(e, "verified") && e["verified"].IsTrue()))
                    row(Tone::Warn, ui::Icon::Warning, text_of(member(e, "name")), text_of(member(e, "reason")), "");
        }
    }
    (void)m;
}
/* Whether the scene's objects go in the map's entity file: the worker's modes in plain words. */
void mode_selector(Ui &u)
{
    if (u.entityModes.empty())
        return;
    std::string current = u.entityMode;
    if (current.empty() && u.hasValidation)
        current = text_of(member(u.validation, "entity_mode"));
    int index = -1;
    std::vector<std::string> names;
    for (size_t i = 0; i < u.entityModes.size(); ++i)
    {
        names.push_back(mode_text(u, u.entityModes[i]));
        if (u.entityModes[i] == current)
            index = int(i);
    }
    std::vector<const char *> labels;
    for (auto &n : names)
        labels.push_back(n.c_str());
    std::vector<std::string> helps;
    for (auto &mode : u.entityModes)
        helps.push_back(registry_help(u, "entity_mode_names", mode));
    std::vector<const char *> modeTips;
    for (auto &h : helps)
        modeTips.push_back(h.c_str());
    ui::prop_label("Add objects to the map");
    tips::show(tips::Id::EntityModeLabel);
    int pickIndex = index;
    if (ui::segmented("entity-mode", &pickIndex, labels.data(), int(labels.size()), nullptr, modeTips.data()) &&
        pickIndex >= 0 && pickIndex != index)
        set_mode(u, u.entityModes[size_t(pickIndex)]);
}
void export_pane(Ui &u, State &s)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    RowList row{u};
    ImGui::TextWrapped("Save the scene as mod files in a folder, or install it to the game so it plays there.");
    const bool canRun = u.open && u.registry && !u.exportQueued;
    const tips::Why runWhy = !u.open ? tips::Why::OpenFirst : !u.registry ? tips::Why::ListsLoading : tips::Why::ExportBusy;
    if (ui::primary_button(u.exportQueued && !u.exportInstall ? "Saving" : "Save as mod", ui::Icon::Upload, {0, 0},
                           canRun))
        do_export(u, s, u.exportDir.empty());
    tips::show(tips::Id::ExportRun, runWhy);
    ImGui::SameLine(0, m.space_s);
    const bool noGame = game_root(s).empty();
    if (ui::secondary_button(u.exportQueued && u.exportInstall ? "Installing" : "Install to game",
                             ui::Icon::Download, {0, 0}, canRun && !noGame))
        do_install(u, s);
    tips::show(tips::Id::ExportInstall, noGame ? tips::Why::NoGameFolder : runWhy);
    if (!u.exportDir.empty())
    {
        if (ui::link_button("Pick another folder", ui::Icon::Folder))
            do_export(u, s, true);
        tips::show(tips::Id::ExportPickFolder);
    }
    ImGui::Spacing();
    mode_selector(u);
    ImGui::Spacing();
    if (u.exportQueued)
        ImGui::TextDisabled(u.exportInstall ? "Installing to the game" : "Saving the mod");
    else if (!u.exportError.empty())
    {
        ImGui::PushStyleColor(ImGuiCol_Text, t.err);
        ImGui::TextWrapped("%s", u.exportError.c_str());
        ImGui::PopStyleColor();
    }
    else if (!u.hasExport)
    {
        if (!u.exportDir.empty())
        {
            ImGui::TextDisabled("Last folder: %s", path_text(path_utf8(u.exportDir).filename(), false).c_str());
            tips::show(u.exportDir);
        }
    }
    else
    {
        const auto &r = u.exportResult;
        const bool ok = r.HasMember("ok") && r["ok"].IsTrue();
        /* the folder the result names (install), else the folder picked for Save as mod */
        const auto folder = !text_of(member(r, "folder")).empty() ? text_of(member(r, "folder")) : u.exportDir;
        if (ok)
        {
            const float side = bench::sc() * 24;
            const ImVec2 p = ImGui::GetCursorScreenPos();
            ImGui::Dummy({ImGui::GetContentRegionAvail().x, side});
            ui::draw_icon(ImGui::GetWindowDrawList(), ui::Icon::Check, {p.x + side * .5f, p.y + side * .5f}, side * .8f, t.ok);
            bench::text(bench::type(bench::Face::Semi, 19), {p.x + side * 1.4f, p.y}, side, bench::strong(),
                        std::string(u.exportInstall ? "Installed: " : "Saved: ") + text_of(member(u.doc, "name")));
        }
        else
            ui::chip(u.exportInstall ? "Not installed" : "Saved with problems", Tone::Err, true, nullptr);
        tips::show(ok ? tips::Id::ExportDone : tips::Id::ExportDoneProblems);
        if (!folder.empty())
        {
            if (ui::link_button("Open folder", ui::Icon::Folder))
                ShellExecuteW(nullptr, L"open", wide(folder).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            tips::show(tips::named(tips::Id::ExportOpenFolder, folder));
        }
        /* plain result: message, what to do, then notes; technical detail went to the job log */
        if (auto msg = text_of(member(r, "message")); !msg.empty())
            ImGui::TextWrapped("%s", msg.c_str());
        if (auto fix = text_of(member(r, "fix")); !fix.empty())
        {
            ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
            ImGui::TextWrapped("%s", fix.c_str());
            ImGui::PopStyleColor();
        }
        if (auto *notes = member(r, "notes"); is_array(notes))
            for (auto &n : notes->GetArray())
                if (n.IsString())
                    row(Tone::Neutral, ui::Icon::Info, n.GetString(), "", "");
        if (ui::section_header("Files written"))
            if (auto *f = member(r, "files"); is_array(f))
                for (auto &e : f->GetArray())
                {
                    const auto path = text_of(member(e, "path"));
                    const double kb = num(member(e, "bytes")) / 1024;
                    char size[32];
                    std::snprintf(size, sizeof size, kb < 10 ? "%.1f KB" : "%.0f KB", kb);
                    row(Tone::Neutral, ui::Icon::File, path_text(path_utf8(path).filename(), false), size, path);
                }
        required_rows(u, row, r);
        if (auto *un = member(r, "unsupported_ops"); is_array(un))
            for (auto &e : un->GetArray())
                row(Tone::Err, ui::Icon::Lock, "Left out, does not work in game yet: " + text_of(member(e, "reason")),
                    text_of(member(e, "where")), "");
    }
    // Every object in the scene and how it gets into the game.
    if (u.hasValidation && ui::section_header("Objects in the scene", -1, false))
        if (auto *pl = member(u.validation, "entity_placement"); is_array(pl))
            for (auto &e : pl->GetArray())
            {
                const auto id = text_of(member(e, "id"));
                const auto where = text_of(member(e, "placement"));
                row(Tone::Neutral, where == "file" ? ui::Icon::File : ui::Icon::Code,
                    id_name(u, id) + " (" + class_label(u, text_of(member(e, "classname"))) + ")", placement_text(where),
                    id_pointer(u, id));
            }
}

// ---------------------------------------------------------------- page
// The shared pane bar with this page's hover help.
void splitter(const char *id, ui::PaneSide side, float length)
{
    ui::pane_bar(id, side, length, ui::met().space_xs);
    tips::show(tips::Id::Splitter);
}
void keys(Ui &u)
{
    namespace kb = rsr::keys;
    if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) ||
        ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
        return;
    if (kb::pressed("redirect.open"))
        leave(u, nullptr, LeaveOpen);
    if (!u.open)
        return;
    edit_keys(u);
    if (kb::pressed("redirect.save"))
        save(u, false);
    if (kb::pressed("redirect.duplicate"))
        duplicate_clip(u);
    if (kb::pressed("redirect.play_pause"))
        toggle_play(u);
    if (kb::pressed("redirect.to_start"))
    {
        u.time = 0;
        u.playing = false;
    }
    if (kb::pressed("redirect.to_end"))
    {
        u.time = duration(u);
        u.playing = false;
    }
    if (kb::pressed("redirect.prev_frame", true))
    {
        u.playing = false;
        u.time = std::max(0., std::round(u.time * fps(u) - 1) / fps(u));
    }
    if (kb::pressed("redirect.next_frame", true))
    {
        u.playing = false;
        u.time = std::min(duration(u), std::round(u.time * fps(u) + 1) / fps(u));
    }
    if (kb::pressed("redirect.frame_all"))
        u.vp.frameRequest = true;
    if (kb::pressed("redirect.snap"))
        u.snap = !u.snap;
}
/* 1 line on the scene's state, for the line under the page. */
std::pair<Tone, std::string> scene_status(Ui &u, const std::vector<Problem> &list)
{
    if (u.checkJob.valid())
        return {Tone::Accent, "Checking"};
    if (!u.checkError.empty())
        return {Tone::Err, "Check could not run"};
    if (!u.hasValidation)
        return {Tone::Dim, "Not checked yet"};
    const auto errors = std::count_if(list.begin(), list.end(), [](const Problem &p) { return p.tone == Tone::Err; });
    if (errors)
        return {Tone::Err, count_text(int(errors), "error", "errors")};
    return {Tone::Ok, list.empty() ? "Ready. Scene valid" : "Ready, with notes"};
}
/* The line under the page: the scene's state. A click shows the problems. */
void status_line(Ui &u, const std::vector<Problem> &list, float height)
{
    const auto &t = ui::tok();
    const float s = bench::sc();
    const ImVec2 a = ImGui::GetCursorScreenPos(), b{a.x + ImGui::GetContentRegionAvail().x, a.y + height};
    bench::fill(a, b, t.panel);
    bench::fill(a, {b.x, a.y + std::max(1.f, s)}, bench::aside());
    const auto [tone, words] = scene_status(u, list);
    const auto face = bench::type(bench::Face::Body, 16);
    const ImVec2 end{a.x + 36 * s + bench::width(face, words) + 12 * s, b.y};
    if (bench::hit("##scene-status", a, end))
        u.tab = PaneProblems;
    RSR_TUT_CONTROL("redirect.header.status");
    tips::show(tips::Id::StatusChip);
    const bool over = ImGui::IsItemHovered();
    ImGui::GetWindowDrawList()->AddCircleFilled({a.x + 22 * s, (a.y + b.y) * .5f}, 4.5f * s,
                                                tone == Tone::Dim ? t.dim : ui::tone_color(tone));
    bench::text(face, {a.x + 36 * s, a.y}, height, over ? t.text : t.dim, words);
    ImGui::SetCursorScreenPos({a.x, b.y});
}
void header(Ui &u, State &s)
{
    const ui::TokensScope tokens(bench::header_tokens);
    ui::Module next = ui::Module::ReDirect;
    ui::area_header_begin("sequence-header", ui::Module::ReDirect, &next);
    namespace kb = rsr::keys;
    using tips::Id;
    const bool fileMenu = ui::header_menu_begin("File");
    tips::show(Id::MenuFile);
    if (fileMenu)
    {
        if (ImGui::MenuItem("New scene", nullptr, false, u.registry && !u.newJob.valid()))
            leave(u, &s, LeaveNew);
        RSR_TUT_TARGET("redirect.menu.file.new");
        tips::show(Id::FileNew, u.registry ? tips::Why::NewBusy : tips::Why::ListsLoading);
        if (ImGui::MenuItem("Open", kb::label("redirect.open").c_str()))
            leave(u, &s, LeaveOpen);
        RSR_TUT_TARGET("redirect.menu.file.open");
        tips::show(Id::FileOpen);
        ImGui::Separator();
        if (ImGui::MenuItem("Open a map", nullptr, false, u.open))
            if (auto p = seq_map_pick_file(text_of(member(u.doc, "map_file"))); !p.empty())
            {
                set_text(u, u.doc, "map_file", p);
                touched(u);
                seq_map_open(p, s.ruiPackages);
            }
        RSR_TUT_TARGET("redirect.menu.file.map");
        tips::show("Open a map file so actors stand on its real ground", {},
                   u.open ? "" : "Open or create a scene first");
        if (ImGui::MenuItem("Close the map", nullptr, false, u.open && member(u.doc, "map_file")))
        {
            set_text(u, u.doc, "map_file", {});
            touched(u);
            seq_map_close(u.vp.scene);
        }
        tips::show("Remove the map from the 3D view");
        ImGui::Separator();
        if (ImGui::MenuItem("Save", kb::label("redirect.save").c_str(), false, u.open))
            save(u, false);
        RSR_TUT_TARGET("redirect.menu.file.save");
        tips::show(Id::FileSave);
        if (ImGui::MenuItem("Save as", nullptr, false, u.open))
            save(u, true);
        RSR_TUT_TARGET("redirect.menu.file.save_as");
        tips::show(Id::FileSaveAs);
        ImGui::Separator();
        if (ImGui::MenuItem("Save as mod", nullptr, false, u.open && !u.exportQueued))
            do_export(u, s, true);
        tips::show(Id::FileExport, u.open ? tips::Why::ExportBusy : tips::Why::OpenFirst);
        if (ImGui::MenuItem("Install to game", nullptr, false, u.open && !u.exportQueued && !game_root(s).empty()))
            do_install(u, s);
        tips::show(Id::FileInstall, !u.open             ? tips::Why::OpenFirst
                                    : u.exportQueued    ? tips::Why::ExportBusy
                                                        : tips::Why::NoGameFolder);
        ImGui::Separator();
        const bool editMenu = ImGui::BeginMenu("Edit", u.open);
        RSR_TUT_CONTROL("redirect.menu.edit");
        tips::show(Id::MenuEdit, tips::Why::OpenFirst);
        if (editMenu)
        {
            if (ImGui::MenuItem("Undo", kb::label("redirect.undo").c_str(), false, !u.undo.empty()))
                history_step(u, true);
            RSR_TUT_TARGET("redirect.menu.edit.undo");
            tips::show(Id::EditUndo);
            if (ImGui::MenuItem("Redo", kb::label("redirect.redo").c_str(), false, !u.redo.empty()))
                history_step(u, false);
            tips::show(Id::EditRedo);
            ImGui::Separator();
            const bool any = !selection(u).empty();
            if (ImGui::MenuItem("Copy", kb::label("redirect.copy").c_str(), false, any))
                copy_selection(u);
            RSR_TUT_TARGET("redirect.menu.edit.copy");
            tips::show(Id::EditCopy);
            if (ImGui::MenuItem("Paste", kb::label("redirect.paste").c_str(), false,
                                u.open && !edit_state().clipboard.empty()))
                paste(u);
            RSR_TUT_TARGET("redirect.menu.edit.paste");
            tips::show(Id::EditPaste, u.open ? tips::Why::CopyFirst : tips::Why::OpenFirst);
            if (ImGui::MenuItem("Duplicate clip", kb::label("redirect.duplicate").c_str(), false, u.sel.kind == Kind::Clip))
                duplicate_clip(u);
            RSR_TUT_TARGET("redirect.menu.edit.duplicate");
            tips::show(Id::EditDuplicate);
            if (ImGui::MenuItem("Delete", kb::label("redirect.delete").c_str(), false, any))
                delete_selected(u);
            RSR_TUT_TARGET("redirect.menu.edit.delete");
            tips::show(Id::EditDelete);
            ImGui::EndMenu();
        }
        const bool timelineMenu = ImGui::BeginMenu("Timeline", u.open && u.registry);
        RSR_TUT_CONTROL("redirect.menu.timeline");
        tips::show(Id::PanelMenu, tips::Why::OpenFirst);
        if (timelineMenu)
        {
            timeline_commands(u);
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Scene settings", nullptr, u.sel.kind == Kind::Project, u.open))
        {
            u.sel = {};
            u.tab = PaneProperties;
        }
        RSR_TUT_CONTROL("redirect.menu.edit.settings");
        tips::show(Id::EditSettings);
        if (ImGui::MenuItem("Problems", nullptr, u.tab == PaneProblems, u.open))
            u.tab = PaneProblems;
        RSR_TUT_CONTROL("redirect.menu.problems");
        tips::show(Id::TabProblems, tips::Why::OpenFirst);
        if (ImGui::MenuItem("Mod settings", nullptr, u.tab == PaneExport, u.open))
            u.tab = PaneExport;
        RSR_TUT_CONTROL("redirect.menu.export");
        tips::show(Id::TabExport, tips::Why::OpenFirst);
        ui::header_menu_end();
    }
    if (u.open)
    {
        ui::header_gap();
        std::string file = u.path.empty() ? "Unsaved scene" : path_text(path_utf8(u.path).filename(), false);
        if (u.dirty && !u.path.empty())
            file += "  (changed)";
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", file.c_str());
        RSR_TUT_TARGET("redirect.header.file");
        tips::show(u.dirty ? Id::FileChipDirty : Id::FileChip);
    }
    const bool hasGame = !game_root(s).empty(), ready = u.open && u.registry && !u.exportQueued;
    ui::HeaderTail tail;
    tail.extra_label = "Add";
    tail.extra_enabled = u.open && u.registry;
    tail.extra_tooltip = tips::entry(Id::PanelAdd).text;
    tail.secondary_label = u.exportQueued && u.exportInstall ? "Installing" : "Install to game";
    tail.secondary_enabled = ready && hasGame;
    tail.secondary_tooltip = !hasGame ? "Save, then put this scene into the game's mods folder so it plays in game. "
                                        "Set the game folder in Settings first"
                                      : "Save, then put this scene into the game's mods folder so it plays in game";
    tail.primary_label = u.exportQueued && !u.exportInstall ? "Saving mod" : "Save as mod";
    tail.primary_icon = ui::Icon::Upload;
    tail.primary_enabled = ready;
    tail.primary_tooltip = tips::entry(Id::ExportRun).text;
    const int pressed = ui::area_header_end(tail);
    if (pressed & ui::HeaderExtraClicked)
        u.tab = PaneAdd;
    if (pressed & ui::HeaderSecondaryClicked)
        do_install(u, s);
    if (pressed & ui::HeaderPrimaryClicked)
        do_export(u, s, u.exportDir.empty());
    if (next != ui::Module::ReDirect)
        switch_module(s, next);
}
/* Moves technical details queued by the module into the shell log (the panel shows plain text only). */
void flush_log(Ui &u, State &s)
{
    if (!u.registryDetail.empty())
    {
        u.logQueue.push_back("ReDirect: " + u.registryError + "\n" + u.registryDetail);
        u.registryDetail.clear();
    }
    for (auto &line : u.logQueue)
        s.log += line + "\n";
    u.logQueue.clear();
}
void draw_page(Ui &u, State &s);
void draw(State &s)
{
    /* The asset index loads and builds its lookup tables in the background as soon as the module opens, so the first
       model, animation list or picker does not wait for it. */
    static const auto warm = std::async(std::launch::async, [] { (void)scene_locator()->find_guid(0); }).share();
    auto &u = view();
    tips::frame_begin();
    {
        const EditFrame editFrame{u};
        draw_page(u, s);
    }
    flush_log(u, s);
    tips::frame_end();
}
/* Messages that come and go. Drawn where no list sits below them, so showing or clearing one moves no row. */
void notices(Ui &u)
{
    if (!u.notice.empty())
    {
        ui::hint_box(u.notice.c_str(), Tone::Warn, ui::Icon::Warning);
        if (!u.noticeDetail.empty())
            tips::show("Details are in the log");
        if (ui::link_button("Dismiss##sequence-notice"))
            tell(u, {});
        tips::show(tips::Id::NoticeDismiss);
    }
}
/* The first characters of the game's own list whose models are in the game files, each model once; empty until they are
   looked up and when the game has none. */
std::vector<std::string> first_cast(Ui &u, std::size_t count)
{
    std::vector<std::string> out;
    for (const auto &e : catalog().entries)
    {
        if (e.advanced || e.model.empty() || std::find(out.begin(), out.end(), e.model) != out.end())
            continue;
        const auto source = u.modelSources.find(e.model);
        if (source == u.modelSources.end())
        {
            bench::portraits().unresolved.push_back(e.model); /* all in 1 lookup */
            bench::portraits().pending = true;
        }
        else if (!source->second.empty() && out.size() < count)
            out.push_back(e.model);
    }
    return out;
}
/* Nothing open: the clapperboard holds the 3 ways to start, and a reel shows the steps. */
void first_page(Ui &u, State &s)
{
    using namespace plate;
    const float k = sc();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild("first-page", {0, 0});
    ImGui::PopStyleVar();
    const ImVec2 view = ImGui::GetWindowPos(), viewEnd{view.x + ImGui::GetWindowWidth(), view.y + ImGui::GetWindowHeight()};
    bench::steel(view, viewEnd);
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const float full = ImGui::GetContentRegionAvail().x, side = std::min(96 * k, full / 20),
                boardW = std::min(624 * k, full - 2 * side), x = o.x + side;
    const bool beside = full - 2 * side - boardW >= 72 * k + 360 * k;
    ImGui::PushID("sequence-empty");
    // The clapperboard.
    const float top = o.y + 28 * k, sticksH = bench::sticks_height(boardW), board = top + sticksH;
    bench::sticks({x, top}, boardW, false);
    struct Way
    {
        const char *label;
        ui::Icon icon;
        const char *help;
    };
    const Way ways[]{{"New scene", ui::Icon::Plus, tips::entry(tips::Id::FileNew).text},
                     {"New scene on a map", ui::Icon::Locate,
                      "Pick a map file and start a scene whose actors stand on its real ground"},
                     {"Open scene", ui::Icon::Folder, tips::entry(tips::Id::FileOpen).text}};
    const ImVec2 paper{x, board + 92 * k}, paperEnd{x + boardW, board + (92 + 2 * 76) * k};
    bone({paper, {paperEnd.x, paper.y}, {paperEnd.x, paperEnd.y - 20 * k}, {paperEnd.x - 20 * k, paperEnd.y},
          {paper.x, paperEnd.y}}, paper, paperEnd);
    int clicked = -1;
    float y = board;
    for (int i = 0; i < 3; ++i)
    {
        const float h = (i ? 76 : 92) * k;
        const ImVec2 a{x, y}, b{x + boardW, y + h};
        if (bench::hit(ways[i].label, a, b))
            clicked = i;
        const bool over = ImGui::IsItemHovered();
        RSR_TUT_TARGET_N("kit.empty_state.", std::string("sequence-empty.") + ways[i].label);
        tips::show(ways[i].help);
        const ImU32 ink = i ? kInk : kWhite;
        if (!i)
            fill(a, b, over ? rgb(0x7d6be6) : bench::kViolet);
        else
        {
            if (over)
                fill(i == 2 ? Points{a, {b.x, a.y}, {b.x, b.y - 20 * k}, {b.x - 20 * k, b.y}, {a.x, b.y}}
                            : Points{a, {b.x, a.y}, b, {a.x, b.y}},
                     ui::with_alpha(kInk, .1f));
            fill(a, {b.x, a.y + 2 * k}, kInk);
        }
        ui::draw_icon(dl(), ways[i].icon, {a.x + 38 * k, (a.y + b.y) * .5f}, 28 * k, ink);
        text_within(type(Face::Saira, i ? 23.f : 28.f), {a.x + 70 * k, a.y}, h, b.x - 12 * k, ink, ways[i].label);
        y += h;
    }
    // What it is for.
    float below = y;
    const auto cast = first_cast(u, 2);
    {
        const float tx = beside ? x + boardW + 72 * k : x;
        float ty = beside ? top + 64 * k : y + 28 * k;
        const auto heading = type(Face::Saira, 44), body = type(Face::Body, 22);
        const float room = o.x + full - side - tx;
        text_within(heading, {tx, ty}, 52 * k, tx + room, kWhite, "Make in-game scenes");
        ty += 64 * k;
        for (auto &line : wrap(body, "For Apex Season 3 maps: soldiers that walk in, talk and play animations, camera "
                                     "moves, sounds and effects.",
                               std::min(room, 500 * k)))
        {
            text(body, {tx, ty}, 32 * k, rgb(0xf3f4f4), line);
            ty += 32 * k;
        }
        below = std::max(below, ty);
        /* the module's own mark where the page has room for it */
        const float mark = 320 * k, right = o.x + full - side;
        if (cast.size() > 1 && beside && right - tx > 540 * k + mark)
        {
            /* the game's own characters, the first in front */
            bench::figure(u, cast[1], {right - mark * .4f, y + 24 * k}, mark * 1.2f);
            bench::figure(u, cast[0], {right - mark * 1.05f, y + 44 * k}, mark * .9f);
        }
        else if (beside && right - mark > tx + 540 * k)
            ui::draw_module_icon(dl(), ui::Module::ReDirect, {right - mark * .5f, (top + y) * .5f + 20 * k}, mark, kWhite);
    }
    if (u.newJob.valid())
    {
        text(type(Face::Semi, 20), {x, below + 12 * k}, 28 * k, kWhite, "Starting a new scene");
    }
    // The reel: 4 steps, on as many strips as the width needs.
    const char *const steps[]{"Start a new scene.", "Add actors and props in the 3D view.",
                              "Give them animations and other clips on the timeline, then play it back.",
                              "Install it to the game."};
    const int columns = full >= 4 * 300 * k ? 4 : full >= 2 * 300 * k ? 2 : 1, strips = 4 / columns;
    const float reelH = 348 * k, gap = 12 * k, reels = reelH * float(strips);
    float ry = std::max(below + 52 * k, viewEnd.y - 48 * k - reels);
    const float frameW = (full - gap * float(columns + 1)) / float(columns);
    for (int r = 0; r < strips; ++r, ry += reelH)
    {
        const ImVec2 a{o.x, ry}, b{o.x + full, ry + reelH};
        bone({a, {b.x, a.y}, b, {a.x, b.y}}, a, b);
        bench::holes(a, b.x, 12);
        bench::holes(a, b.x, 318);
        for (int c = 0; c < columns; ++c)
        {
            const int n = r * columns + c;
            const ImVec2 f{a.x + gap + (frameW + gap) * float(c), a.y + 42 * k}, e{f.x + frameW, f.y + 264 * k};
            const ImVec2 cap{f.x, e.y - 88 * k}, pic{(f.x + e.x) * .5f, (f.y + cap.y) * .5f};
            bench::steel(f, {e.x, cap.y});
            dl()->PushClipRect(f, {e.x, cap.y}, true);
            if (n == 0)
            {
                const float w = 200 * k;
                const ImVec2 q{pic.x - w * .5f, f.y + 24 * k};
                bench::sticks(q, w, false);
                const float by = q.y + bench::sticks_height(w);
                bone({{q.x, by}, {q.x + w, by}, {q.x + w, e.y}, {q.x, e.y}}, {q.x, by}, {q.x + w, e.y});
                ui::draw_icon(dl(), ui::Icon::Plus, {pic.x, (by + cap.y) * .5f}, 36 * k, bench::kViolet);
            }
            else if (n == 1 && cast.size() > 1)
            {
                const float tall = cap.y - f.y;
                for (int q = 1; q >= 0; --q)
                    bench::figure(u, cast[std::size_t(q)], {pic.x + (q ? .4f : -.4f) * tall, cap.y}, tall);
            }
            else if (n == 1)
            {
                const ui::Icon icons[]{ui::Icon::Person, ui::Icon::Cube, ui::Icon::Image};
                for (int q = 0; q < 3; ++q)
                    ui::draw_icon(dl(), icons[q], {pic.x + float(q - 1) * std::min(112 * k, frameW * .28f), pic.y}, 72 * k,
                                  kWhite);
            }
            else if (n == 2)
            {
                /* clip kinds the game lists, in their colours */
                const float begins[]{0, .23f, .09f}, lengths[]{.5f, .59f, .54f};
                for (int q = 0; q < 3; ++q)
                {
                    const ImVec2 l{f.x + 24 * k, f.y + (16 + 56 * float(q)) * k}, le{e.x, l.y + 48 * k};
                    fill(l, le, rgb(0xe6e1d3));
                    for (float hx = l.x + 6 * k; hx < le.x; hx += 20 * k)
                        for (const float hy : {4.f, 38.f})
                            fill({hx, l.y + hy * k}, {hx + 9 * k, l.y + (hy + 6) * k}, rgb(0x3a4044));
                    if (std::size_t(q) >= u.groups.size())
                        continue;
                    const auto &group = u.groups[std::size_t(q)];
                    const ImU32 paint = bench::group_color(u, group), ink = bench::text_on(paint);
                    const float lane = le.x - l.x;
                    const ImVec2 ca{l.x + lane * begins[q], l.y + 12 * k}, cb{ca.x + lane * lengths[q], l.y + 36 * k};
                    fill(ca, cb, paint);
                    float tx = ca.x + 12 * k;
                    if (const auto icon = bench::group_icon(u, group); icon != ui::Icon::None)
                    {
                        ui::draw_icon(dl(), icon, {tx + 8 * k, (ca.y + cb.y) * .5f}, 16 * k, ink);
                        tx += 24 * k;
                    }
                    text_within(type(Face::Semi, 16), {tx, ca.y}, cb.y - ca.y, cb.x - 6 * k, ink,
                                registry_label(u, "groups", group));
                }
            }
            else
                ui::draw_icon(dl(), ui::Icon::Download, pic, 88 * k, kWhite);
            dl()->PopClipRect();
            // The numbered caption.
            fill(cap, e, rgb(0x1b1c20));
            fill({cap, {cap.x + 76 * k, cap.y}, {cap.x + 60 * k, e.y}, {cap.x, e.y}}, bench::kViolet);
            const auto number = type(Face::Stencil, 52), words = type(Face::Body, 20);
            const std::string digit = std::to_string(n + 1);
            text(number, {cap.x + 33 * k - width(number, digit) * .5f, cap.y}, 88 * k, kWhite, digit);
            const auto lines = wrap(words, steps[n], std::max(1.f, frameW - 104 * k));
            const float lineH = std::min(28 * k, 84 * k / float(std::max<std::size_t>(1, lines.size())));
            float ly = cap.y + (88 * k - lineH * float(lines.size())) * .5f;
            for (auto &line : lines)
            {
                text(words, {cap.x + 92 * k, ly}, lineH, rgb(0xf3f4f4), line);
                ly += lineH;
            }
        }
    }
    RSR_TUT_TARGET_RECT_N("kit.empty_state.", "sequence-empty", ImVec2(x, top), ImVec2(x + boardW, y));
    ImGui::SetCursorScreenPos(o);
    ImGui::Dummy({full, ry - o.y});
    ImGui::PopID();
    ImGui::EndChild();
    if (clicked == 0)
        new_project(u, s);
    else if (clicked == 1)
    {
        if (auto p = seq_map_pick_file(); !p.empty())
        {
            u.pendingMap = p; /* written into the new scene by set_doc */
            new_project(u, s);
        }
    }
    else if (clicked == 2)
        if (auto p = file_dialog(false); !p.empty())
            open_file(u, p);
}
void draw_page(Ui &u, State &s)
{
    const auto &m = ui::met();
    if (!u.registry && !u.registryJob.valid() && u.registryError.empty())
        start_registry(u, s);
    poll(u, s);
    tut::frame(u);
    const auto list = problems(u);
    ImGui::BeginChild("sequence-page", {0, 0}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    keys(u);
    delete_prompt(u);
    leave_prompt(u, s);
    header(u, s);
    if (!u.registry || !u.open)
        notices(u);
    if (!u.registry)
    {
        if (!u.registryError.empty())
        {
            ui::hint_box((u.registryError + ". Details are in the log.").c_str(), Tone::Err, ui::Icon::Error);
            if (ui::secondary_button("Retry", ui::Icon::Refresh))
            {
                u.registryError.clear();
                start_registry(u, s);
            }
            tips::show(tips::Id::RegistryRetry);
        }
        else
            ImGui::TextDisabled("Loading the game's actor and clip lists");
        ImGui::EndChild();
        return;
    }
    if (!u.open)
    {
        first_page(u, s);
        bench::portraits_flush(u);
        ImGui::EndChild();
        return;
    }
    /* 2 columns: the 3D view with the timeline under it, and the side panel (the selection, Add, Problems, the mod)
       at full height on the right, over the status line. The timeline is as tall as its tracks until dragged. */
    std::optional<bench::PageStyle> style; /* ends inside the page's window */
    style.emplace();
    const float px = bench::sc(), statusH = std::round(30 * px);
    ImVec2 avail = ImGui::GetContentRegionAvail();
    avail.y = std::max(1.f, avail.y - statusH);
    const ImVec2 corner = ImGui::GetCursorScreenPos();
    const float minRow = m.row_h * 3, th = m.space_xs;
    const float sideMin = m.label_w * 2.5f, viewMin = m.label_w * 3;
    const auto columns = ui::pane_fit(
        avail, {}, {"redirect.side", std::min(440 * px, avail.x / 3), sideMin}, viewMin, th);
    const float leftW = columns.rest;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {m.space_s, m.space_xs});
    ImGui::BeginChild("sequence-main", {leftW, avail.y}, ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    {
        const float h = ImGui::GetContentRegionAvail().y;
        const auto *tracks = rows(u, "tracks");
        /* the buttons, the ruler and every track */
        const float fitted = (kControlRow + kRuler + kTrackRow * float(std::max(1u, tracks ? tracks->Size() : 0u)) + 24) * px;
        const auto split = ui::pane_fit({leftW, h}, {}, {"redirect.timeline", std::min(fitted, h * 2 / 5), (kControlRow + kRuler + kTrackRow + 24) * px}, minRow,
                                        th + 2 * ImGui::GetStyle().ItemSpacing.y, true);
        const float viewH = split.rest;
        ImGui::BeginChild("sequence-viewport", {0, viewH}, ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        notices(u);
        viewport(u, s);
        ImGui::EndChild();
        splitter("redirect.timeline", ui::PaneSide::Bottom, ImGui::GetContentRegionAvail().x);
        ImGui::BeginChild("sequence-timeline", {0, 0}, ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        timeline(u, list);
        ImGui::EndChild();
    }
    ImGui::EndChild();
    ImGui::SameLine(0, 0);
    splitter("redirect.side", ui::PaneSide::Right, avail.y);
    ImGui::SameLine(0, 0);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, bench::aside());
    ImGui::BeginChild("sequence-side", {0, avail.y}, ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    RSR_TUT_TARGET_WINDOW("redirect.side");
    if (!(u.sel == u.shownSel))
    {
        u.shownSel = u.sel;
        if (!(u.tab == PaneAdd && !add_state().armed.label.empty())) /* placing several keeps the picker */
            u.tab = PaneProperties;
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24 * px, 20 * px));
    ImGui::BeginChild("sequence-side-body", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {m.space_s, 10 * px});
    if (u.tab == PaneAdd)
        add_pane(u);
    else if (u.tab == PaneProblems)
    {
        pane_head(u, "Problems", ui::Icon::Warning, "In this scene and its game files");
        problems_pane(u, list);
    }
    else if (u.tab == PaneExport)
    {
        pane_head(u, "Mod", ui::Icon::Upload, "Save as mod or install to the game");
        export_pane(u, s);
    }
    else
        inspector(u, list);
    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    ImGui::SetCursorScreenPos({corner.x, corner.y + avail.y});
    status_line(u, list, statusH);
    style.reset();
    bench::portraits_flush(u);
    ImGui::EndChild();
}
/* --ui-capture only: a sample sequence built from the live registry (the first category, classes and
   clip types it lists), checked by the real worker so the capture shows real validation and preview. */
/* RUT_CAPTURE_ADD: an Add card (its name or characters, props, positions, zones, clips; case-insensitive start) opens
   the Add panel on it for the capture. */
void capture_add_tab(Ui &u)
{
    std::array<wchar_t, 64> b{};
    const auto n = rsr::env_setting_w(L"RUT_CAPTURE_ADD", b.data(), DWORD(b.size()));
    const auto want = n && n < b.size() ? lower(path_text(fs::path(std::wstring(b.data(), n)), false)) : std::string();
    if (want.empty())
        return;
    const char *names[] = {"characters", "props", "positions", "zones", "clips"};
    for (int k = 0; k < int(std::size(names)); ++k)
        if (std::string_view(names[k]).starts_with(want))
            add_state().category = k;
    for (const auto &c : add_cards(u))
        if (lower(c.label).starts_with(want))
            add_state().category = c.category;
    add_state().capture = true;
    u.tab = PaneAdd;
    u.shownSel = u.sel;
}
void capture_sample(State &s)
{
    auto &u = view();
    Registry r;
    r.inspect = run(s.python, inspect_args(s));
    r.schema = run(s.python, {"sequence", "schema"});
    load_registry(u, std::move(r));
    if (!u.registry)
        return;
    bench::portraits().capture = true;
    // RUT_CAPTURE_OPEN (first entry of a ';' list) or RSR_GUI_CAPTURE_SEQUENCE_INPUT names a sequence project to
    // capture instead of the sample.
    const auto env = [](const wchar_t *name) {
        std::array<wchar_t, 32768> b{};
        const auto n = rsr::env_setting_w(name, b.data(), DWORD(b.size()));
        return n && n < b.size() ? std::wstring(b.data(), n) : std::wstring();
    };
    auto input = env(L"RUT_CAPTURE_OPEN");
    input = input.substr(0, input.find(L';'));
    if (input.empty())
        input = env(L"RSR_GUI_CAPTURE_SEQUENCE_INPUT");
    if (!input.empty())
    {
        open_file(u, path_text(fs::path(input), false));
        if (!u.open)
            return;
        u.time = duration(u) * .5;
        // RUT_CAPTURE_SELECT: the first actor, node, trigger, marker, track or clip whose shown name or id contains it
        // (case-insensitive) is selected as a click in the outline or timeline would; a clip or marker moves the
        // playhead to its start.
        bool picked = false;
        if (const auto want = lower(path_text(fs::path(env(L"RUT_CAPTURE_SELECT")), false)); !want.empty())
        {
            const auto hit = [&](const std::string &name, const V &row) {
                return lower(name + "\n" + text_of(member(row, "id"))).find(want) != std::string::npos;
            };
            for (Kind k : {Kind::Actor, Kind::Node, Kind::Trigger, Kind::Marker})
                if (auto *r = rows(u, kind_key(k)); r && !picked)
                    for (unsigned i = 0; i < r->Size() && !picked; ++i)
                        if (hit(row_name(u, k, int(i)), (*r)[i]))
                        {
                            select_pointer(u, sel_pointer({k, int(i), -1}));
                            picked = true;
                        }
            if (auto *t = rows(u, "tracks"))
                for (unsigned i = 0; i < t->Size() && !picked; ++i)
                {
                    if (hit(track_title(u, int(i)), (*t)[i]))
                    {
                        select_pointer(u, sel_pointer({Kind::Track, int(i), -1}));
                        picked = true;
                    }
                    if (auto *c = clips(u, int(i)))
                        for (unsigned j = 0; j < c->Size() && !picked; ++j)
                            if (hit(clip_title(u, (*c)[j]), (*c)[j]))
                            {
                                select_pointer(u, sel_pointer({Kind::Clip, int(i), int(j)}));
                                picked = true;
                            }
                }
        }
        // RSR_GUI_CAPTURE_SEQUENCE_TIME: the playhead in seconds for that capture (default: half the duration).
        {
            std::array<wchar_t, 64> at{};
            if (const auto n = rsr::env_setting_w(L"RSR_GUI_CAPTURE_SEQUENCE_TIME", at.data(), DWORD(at.size()));
                n && n < at.size())
                try
                {
                    u.time = std::clamp(std::stod(std::wstring(at.data())), 0., duration(u));
                }
                catch (const std::exception &)
                {
                }
        }

        try
        {
            apply_check(u, run_check(s.python, path_text(write_scratch(u), false), u.rev, false, u.entityMode,
                                     sources_of(u, s)));
            if (auto root = game_root(s); !root.empty() && root != u.indexedRoot)
                apply_index(u, root, run_index());
            u.pkgKey = package_key(u);
            apply_package_preview(u, run_package_preview(s.python,
                                                         path_text(write_scratch(u, "packages.rutseq.json"), false),
                                                         sources_of(u, s)));
        }
        catch (const std::exception &e)
        {
            u.checkError = e.what();
        }
        u.tab = picked ? PaneProperties : PaneProblems; /* a picked item shows its inspector */
        capture_add_tab(u);
        u.vp.framed = false;
        return;
    }
    Run n = run(s.python, {"sequence", "new", "--name", "capture_sample"});
    J d;
    if (!parse_object(d, n.out))
        return;
    set_doc(u, std::move(d), "", false);
    std::string category;
    for (auto &t : u.types)
        if (!t.anyCategory && !t.categories.empty())
        {
            category = t.categories[0];
            break;
        }
    std::string actorClass, triggerClass;
    for (auto &c : u.classes)
    {
        if (actorClass.empty() && (category.empty() || c.category == category))
            actorClass = c.classname;
        if (triggerClass.empty() && c.category.find("rigger") != std::string::npos)
            triggerClass = c.classname;
    }
    const double spots[][3] = {{0, 0, 0}, {320, 160, 0}, {160, -200, 0}, {-200, 120, 0}};
    for (int i = 0; i < 2; ++i)
    {
        std::copy(spots[i], spots[i] + 3, u.target);
        /* The first character the Add picker offers (derived from the game data), as a user would pick it. */
        const CatalogEntry *character = nullptr;
        if (i == 0)
            for (auto &e : catalog().entries)
                if (!e.advanced && !e.aisettings.empty())
                {
                    character = &e;
                    break;
                }
        if (character)
            add_catalog_actor(u, *character);
        else
            add_actor(u, actorClass);
        const double ang[3] = {0, i ? 200. : 20., 0};
        set_member((*rows(u, "actors"))[unsigned(i)], "angles", vec3(ang, u.doc.GetAllocator()), u.doc.GetAllocator());
    }
    std::copy(spots[2], spots[2] + 3, u.target);
    add_placed(u, Kind::Node, "");
    if (!triggerClass.empty())
    {
        std::copy(spots[3], spots[3] + 3, u.target);
        add_placed(u, Kind::Trigger, triggerClass);
    }
    const double dur = duration(u);
    for (int i = 0; i < 2; ++i)
    {
        const int track = i;
        double at = i * dur * .1;
        std::set<std::string> used;
        for (auto &t : u.types)
        {
            if (t.status != "supported" || used.contains(t.group) || !compatible(u, t, track, nullptr))
                continue;
            if (at >= dur * .8)
                break;
            const auto *had = clips(u, track);
            const unsigned count = had ? had->Size() : 0;
            add_clip(u, track, t, at);
            used.insert(t.group);
            // Only the clip just added is shaped (add_clip adds none when the time is taken).
            if (auto *c = clips(u, track); c && c->Size() > count)
            {
                auto &clip = (*c)[c->Size() - 1];
                clip["length"].SetDouble(dur * .2);
                for (auto &p : t.params)
                    if (text_of(member(*p.spec, "type")) == "vector" && clip["params"].HasMember(p.name.c_str()))
                    {
                        const double q[3] = {spots[i][0] + (i ? -256. : 256.), spots[i][1] + (i ? -64. : 192.), 0};
                        clip["params"][p.name.c_str()] = vec3(q, u.doc.GetAllocator());
                    }
            }
            at += dur * .24;
        }
    }
    const int world = add_track(u, "");
    double at = dur * .15;
    int added = 0;
    for (auto &t : u.types)
        if (t.receiver != "actor" && compatible(u, t, world, nullptr) &&
            (added == 0 ? t.status == "unsupported" : t.status == "supported"))
        {
            const auto *had = clips(u, world);
            const unsigned count = had ? had->Size() : 0;
            add_clip(u, world, t, at);
            if (auto *c = clips(u, world); c && c->Size() > count)
                (*c)[c->Size() - 1]["length"].SetDouble(dur * .25);
            at += dur * .35;
            if (++added == 2)
                break;
        }
    u.time = dur * .45;
    add_marker(u);
    u.time = dur * .38;
    u.undo.clear();
    u.redo.clear();
    u.dirty = false;
    /* The first character selected: the move gizmo and its Add animation list show, as after a user picks it. */
    u.sel = {Kind::Actor, 0, -1};
    clamp_selection(u);
    if (auto *a = rows(u, "actors"); a && !a->Empty())
        animpicker_open(u, text_of(member((*a)[0], "id")));
    try
    {
        apply_check(
            u, run_check(s.python, path_text(write_scratch(u), false), u.rev, false, u.entityMode, sources_of(u, s)));
        if (auto root = game_root(s); !root.empty() && root != u.indexedRoot)
            apply_index(u, root, run_index());
        u.pkgKey = package_key(u);
        apply_package_preview(u,
                              run_package_preview(s.python, path_text(write_scratch(u, "packages.rutseq.json"), false),
                                                  sources_of(u, s)));
    }
    catch (const std::exception &e)
    {
        u.checkError = e.what();
    }
    u.tab = PaneProperties;
    capture_add_tab(u);
    u.vp.framed = false;
}
} // namespace skit

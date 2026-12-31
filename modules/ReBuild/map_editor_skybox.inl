// Included by map_editor.cpp before map_editor_right.inl. Skybox workflow: the 3D-skybox content is found
// from the map's own data (saved sky region, BSP sky cells, or the props connected to the sky_camera);
// the panel frames, selects, isolates, previews (projected sky pass) and places miniatures, and applies or
// captures data-only presets (modules/ReBuild/res/rebuild/presets/skybox.json).
namespace skybox_wf
{
std::uint32_t le32(const Bytes &b, std::size_t p)
{
    return p <= b.size() && b.size() - p >= 4 ? std::uint32_t(b[p]) | std::uint32_t(b[p + 1]) << 8 |
                                                    std::uint32_t(b[p + 2]) << 16 | std::uint32_t(b[p + 3]) << 24
                                              : 0;
}
std::uint32_t le16(const Bytes &b, std::size_t p)
{
    return p <= b.size() && b.size() - p >= 2 ? std::uint32_t(b[p]) | std::uint32_t(b[p + 1]) << 8 : 0;
}
bool read_file(const std::filesystem::path &p, Bytes &out)
{
    // The shared sized bulk reader (BSPs with inline lumps are large), not a per-byte stream iterator copy.
    try
    {
        out = rsr::read_file(p);
        return true;
    }
    catch (const std::exception &)
    {
        return false;
    }
}
// Header rows 16+id*16 {offset, size, ...} up to lump `last`: only those bytes are read, never the inline lump data.
bool read_bsp_header(const std::filesystem::path &bsp, unsigned last, Bytes &header, std::uint64_t &file_size)
{
    std::error_code ec;
    file_size = std::filesystem::file_size(bsp, ec);
    if (ec)
        return false;
    try
    {
        header = rsr::read_range(bsp, 0, std::min<std::uint64_t>(file_size, 16 + (std::uint64_t(last) + 1) * 16));
        return true;
    }
    catch (const std::exception &)
    {
        return false;
    }
}
// Lump <id> by the shared read-side rule (rsr/map_bsp_lump_read.hpp): shipped maps keep it in
// <map>.bsp.<id>.bsp_lump, compiled maps inside the .bsp (header row 16+id*16); the lump file replaces the .bsp data
// and the header length bounds both.
Bytes bsp_lump(const std::filesystem::path &bsp, const Bytes &header, unsigned id)
{
    return rsr::map::bsp::read_lump(bsp, header, id).bytes;
}
// Sky cells of the open BSP through the shared scanner (scan_sky_cells, also used for the installed-map presets).
void read_cells(SkyboxWorkflow &w, const std::filesystem::path &bsp)
{
    w.cells_path = bsp;
    w.cells_read = true;
    w.bsp_cells = w.bsp_sky_cells = w.bsp_sky_meshes = 0;
    w.sky_ordinals.clear();
    w.sprp_row_base = 0;
    w.cells_note.clear();
    constexpr unsigned cells_id = 0x6b, nodes_id = 0x77, refs_id = 0x78, level_id = 0x7b, game_id = 0x23;
    Bytes header;
    std::uint64_t file_size = 0;
    if (bsp.empty() ||
        !read_bsp_header(bsp, std::max({cells_id, nodes_id, refs_id, level_id, game_id}), header, file_size) ||
        le32(header, 0) != 0x50534272)
        return;
    auto scan = scan_sky_cells([&](unsigned id) { return bsp_lump(bsp, header, id); });
    w.bsp_cells = scan.cells;
    w.bsp_sky_cells = scan.sky_cells;
    w.bsp_sky_meshes = scan.sky_meshes;
    w.sky_ordinals = std::move(scan.prop_ordinals);
    w.sprp_row_base = scan.sprp_row_base;
    w.cells_note = std::move(scan.note);
}
bool contains(const MoveSnapBounds &b, Vec3 p)
{
    return p.x >= b.minimum.x && p.y >= b.minimum.y && p.z >= b.minimum.z && p.x <= b.maximum.x && p.y <= b.maximum.y &&
           p.z <= b.maximum.z;
}
bool overlaps(const MoveSnapBounds &a, Vec3 low, Vec3 high)
{
    return a.minimum.x <= high.x && a.maximum.x >= low.x && a.minimum.y <= high.y && a.maximum.y >= low.y &&
           a.minimum.z <= high.z && a.maximum.z >= low.z;
}
void extend(Vec3 &low, Vec3 &high, bool &any, const MoveSnapBounds &b)
{
    if (!any)
    {
        low = b.minimum;
        high = b.maximum;
        any = true;
        return;
    }
    low = {std::min(low.x, b.minimum.x), std::min(low.y, b.minimum.y), std::min(low.z, b.minimum.z)};
    high = {std::max(high.x, b.maximum.x), std::max(high.y, b.maximum.y), std::max(high.z, b.maximum.z)};
}
void refresh(State &s)
{
    auto &w = s.skybox_wf;
    const auto &d = s.editor.document();
    const auto &g = s.geometry();
    if (!w.cells_read || w.cells_path != s.import_source)
    {
        read_cells(w, s.import_source);
        w.revision = ~std::uint64_t{0};
    }
    if (w.revision == s.editor.revision() && w.prop_serial == g.prop_serial)
        return;
    w.revision = s.editor.revision();
    w.prop_serial = g.prop_serial;
    w.camera = {};
    w.cameras = 0;
    w.scale = 0;
    w.members.clear();
    w.source = SkyContentSource::None;
    w.has_bounds = false;
    for (const auto &e : d.entities)
        if (rb_class_is_s3("sky_camera", e.property("classname")) && !w.cameras++)
        {
            w.camera = e.id;
            w.origin = e.origin();
            auto text = e.property("skyscale");
            if (text.empty())
                text = e.property("scale");
            w.scale = std::uint32_t(std::strtoul(text.c_str(), nullptr, 10));
        }
    std::unordered_map<ObjectId, const MoveSnapBounds *> bounds;
    bounds.reserve(g.object_bounds.size());
    for (const auto &b : g.object_bounds)
        bounds.emplace(b.id, &b);
    if (!d.projected_sky.objects.empty())
    {
        w.members = d.projected_sky.objects;
        w.source = SkyContentSource::Region;
    }
    else if (!w.sky_ordinals.empty() && w.sprp_row_base)
    {
        std::unordered_set<std::uint64_t> rows;
        for (auto n : w.sky_ordinals)
            rows.insert(w.sprp_row_base + std::uint64_t(n) * 64);
        for (const auto &e : d.entities)
        {
            const auto at = e.property("_resource_source_sprp_file_offset");
            if (!at.empty() && rows.contains(std::strtoull(at.c_str(), nullptr, 10)))
                w.members.push_back(e.id);
        }
        if (!w.members.empty())
            w.source = SkyContentSource::Cells;
    }
    if (w.source == SkyContentSource::None && w.cameras)
    {
        // Props whose bounds hold the sky_camera, grown by every prop touching the region they span.
        std::vector<const MoveSnapBounds *> candidates;
        candidates.reserve(g.props.size());
        for (const auto &p : g.props)
            if (auto f = bounds.find(p.id); f != bounds.end())
                candidates.push_back(f->second);
        std::vector<char> in(candidates.size(), 0);
        Vec3 low{}, high{};
        bool any = false;
        for (std::size_t i = 0; i < candidates.size(); ++i)
            if (contains(*candidates[i], w.origin))
            {
                in[i] = 1;
                extend(low, high, any, *candidates[i]);
            }
        for (bool grew = any; grew;)
        {
            grew = false;
            for (std::size_t i = 0; i < candidates.size(); ++i)
                if (!in[i] && overlaps(*candidates[i], low, high))
                {
                    in[i] = 1;
                    extend(low, high, any, *candidates[i]);
                    grew = true;
                }
        }
        for (std::size_t i = 0; i < candidates.size(); ++i)
            if (in[i])
                w.members.push_back(candidates[i]->id);
        if (!w.members.empty())
            w.source = SkyContentSource::Connected;
    }
    for (auto id : w.members)
    {
        auto f = bounds.find(id);
        if (f != bounds.end())
            extend(w.low, w.high, w.has_bounds, *f->second);
        else if (const auto *e = find_entity(s, id))
            for (const auto &b : e->brushes)
                if (auto fb = bounds.find(b.id); fb != bounds.end())
                    extend(w.low, w.high, w.has_bounds, *fb->second);
    }
}
std::string number(double n)
{
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o.precision(9);
    o << n;
    return o.str();
}
std::string vec_text(Vec3 p)
{
    return number(p.x) + " " + number(p.y) + " " + number(p.z);
}
Vec3 vec_value(const std::string &text)
{
    std::istringstream in(text);
    in.imbue(std::locale::classic());
    Vec3 p{};
    if (!(in >> p.x >> p.y >> p.z))
        p = {};
    return p;
}
void go_to(State &s)
{
    auto &w = s.skybox_wf;
    if (w.has_bounds)
        frame_bounds(s, w.low, w.high);
    else if (w.cameras)
        frame_bounds(s, w.origin - Vec3{256, 256, 256}, w.origin + Vec3{256, 256, 256});
}
void select(State &s)
{
    auto &w = s.skybox_wf;
    std::string error;
    if (w.members.empty())
    {
        w.status = "No skybox content";
        return;
    }
    if (!s.editor.select_many(w.members, error))
    {
        w.status = error;
        return;
    }
    selection_changed(s);
}
void isolate(State &s, bool on)
{
    auto &w = s.skybox_wf;
    const auto &d = s.editor.document();
    if (on)
    {
        if (!w.isolated)
            w.hidden_before.assign(s.hidden_objects.begin(), s.hidden_objects.end());
        s.hidden_objects.clear();
        std::unordered_set<ObjectId> keep(w.members.begin(), w.members.end());
        keep.insert(w.camera);
        for (const auto &e : d.entities)
        {
            const bool kept = keep.contains(e.id);
            if (!kept && !rb_is_world_class_s3(e.property("classname")))
                s.hidden_objects.insert(e.id);
            for (const auto &b : e.brushes)
                if (!kept && !keep.contains(b.id))
                    s.hidden_objects.insert(b.id);
        }
        for (const auto &t : d.terrains)
            if (!keep.contains(t.id))
                s.hidden_objects.insert(t.id);
    }
    else
    {
        s.hidden_objects.clear();
        s.hidden_objects.insert(w.hidden_before.begin(), w.hidden_before.end());
        w.hidden_before.clear();
    }
    w.isolated = on;
    ++s.visibility_generation;
    s.rebuild = true;
}
// Place in skybox: a world point P is seen through the sky camera at origin+P/scale, and a prop there appears
// scale times larger. Points already inside the skybox content keep their position. modelscale comes in as the
// model's own scale (empty = 1, a scale the user set is kept) and goes out multiplied by the sky mapping.
bool placement(State &s, Vec3 &position, std::string &modelscale)
{
    double own = 1;
    if (!modelscale.empty())
    {
        const auto r = std::from_chars(modelscale.data(), modelscale.data() + modelscale.size(), own);
        if (r.ec != std::errc{} || !std::isfinite(own) || own <= 0)
            own = 1;
    }
    auto &w = s.skybox_wf;
    if (!w.place_in_sky || !w.cameras || !w.scale)
        return false;
    const bool inside = w.has_bounds && position.x >= w.low.x && position.y >= w.low.y && position.z >= w.low.z &&
                        position.x <= w.high.x && position.y <= w.high.y && position.z <= w.high.z;
    if (!inside)
        position = w.origin + position * (1.0 / w.scale);
    modelscale = number(own * double(w.world_scale) / w.scale);
    return true;
}
std::filesystem::path presets_file()
{
    wchar_t p[32768];
    const auto n = GetModuleFileNameW(nullptr, p, 32768);
    if (!n || n == 32768)
        return {};
    return std::filesystem::path(p).parent_path().parent_path() / "modules/ReBuild/res/rebuild/presets/skybox.json";
}
void load_saved_presets(SkyboxWorkflow &w)
{
    Bytes bytes;
    if (!read_file(presets_file(), bytes))
        return;
    rapidjson::Document j;
    j.Parse(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    if (j.HasParseError() || !j.IsObject() || !j.HasMember("presets") || !j["presets"].IsArray())
        return;
    auto text = [](const rapidjson::Value &v, const char *key) {
        return v.HasMember(key) && v[key].IsString() ? std::string(v[key].GetString()) : std::string();
    };
    auto pairs = [](const rapidjson::Value &v, const char *key, std::vector<std::pair<std::string, std::string>> &out) {
        if (!v.HasMember(key) || !v[key].IsObject())
            return;
        for (auto m = v[key].MemberBegin(); m != v[key].MemberEnd(); ++m)
            if (m->value.IsString())
                out.emplace_back(m->name.GetString(), m->value.GetString());
    };
    for (const auto &v : j["presets"].GetArray())
    {
        if (!v.IsObject())
            continue;
        SkyPreset p;
        p.name = text(v, "name");
        p.source = text(v, "source");
        p.description = text(v, "description");
        if (p.name.empty())
            continue;
        pairs(v, "sky_camera", p.sky_camera);
        pairs(v, "light_environment", p.light_environment);
        if (v.HasMember("sky_props") && v["sky_props"].IsArray())
            for (const auto &q : v["sky_props"].GetArray())
                if (q.IsObject())
                {
                    SkyPresetProp prop{text(q, "model"), text(q, "offset"), text(q, "angles"), text(q, "modelscale")};
                    if (!prop.model.empty())
                        p.sky_props.push_back(std::move(prop));
                }
        w.presets.push_back(std::move(p));
    }
}
// Saved skies (skybox.json) first, then one sky per installed map read in the background (map_sky_presets.hpp),
// minus maps a saved sky already comes from. Reloads when the background reader finds more.
void load_presets(SkyboxWorkflow &w)
{
    map_sky_presets_request();
    const auto revision = map_sky_presets_revision();
    if (w.presets_loaded && w.generated_revision == revision)
        return;
    w.presets_loaded = true;
    w.generated_revision = revision;
    w.presets.clear();
    load_saved_presets(w);
    std::vector<std::string> sources;
    for (const auto &p : w.presets)
        sources.push_back(p.source);
    for (auto &p : map_sky_presets(sources))
        w.presets.push_back(std::move(p));
}
bool save_presets(SkyboxWorkflow &w, std::string &error)
{
    rapidjson::StringBuffer buffer;
    rapidjson::PrettyWriter<rapidjson::StringBuffer> out(buffer);
    out.SetIndent(' ', 1);
    out.StartObject();
    out.Key("kind");
    out.String("skybox");
    out.Key("format");
    out.Int(1);
    out.Key("presets");
    out.StartArray();
    for (const auto &p : w.presets)
    {
        if (p.generated)
            continue;
        out.StartObject();
        out.Key("name");
        out.String(p.name.c_str());
        out.Key("source");
        out.String(p.source.c_str());
        out.Key("description");
        out.String(p.description.c_str());
        out.Key("sky_props");
        out.StartArray();
        for (const auto &q : p.sky_props)
        {
            out.StartObject();
            out.Key("model");
            out.String(q.model.c_str());
            out.Key("offset");
            out.String(q.offset.c_str());
            out.Key("angles");
            out.String(q.angles.c_str());
            out.Key("modelscale");
            out.String(q.modelscale.c_str());
            out.EndObject();
        }
        out.EndArray();
        for (auto [key, list] :
             {std::pair{"sky_camera", &p.sky_camera}, std::pair{"light_environment", &p.light_environment}})
        {
            out.Key(key);
            out.StartObject();
            for (const auto &[k, v] : *list)
            {
                out.Key(k.c_str());
                out.String(v.c_str());
            }
            out.EndObject();
        }
        out.EndObject();
    }
    out.EndArray();
    out.EndObject();
    const auto path = presets_file();
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    auto tmp = path;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f << buffer.GetString();
        if (!f)
        {
            error = "Cannot write " + path_text(path, false);
            return false;
        }
    }
    std::filesystem::rename(tmp, path, ec);
    if (ec)
    {
        error = "Cannot replace " + path_text(path, false);
        return false;
    }
    return true;
}
// Capture rule (shared with the shipped seed data): every key except origin, classname and RUT's _resource_
// bookkeeping.
std::vector<std::pair<std::string, std::string>> captured_keys(const Entity &e)
{
    return sky_preset_keys(e);
}
void capture(State &s)
{
    auto &w = s.skybox_wf;
    const auto &d = s.editor.document();
    const Entity *camera = find_entity(s, w.camera);
    if (!camera)
    {
        w.status = "This map has no sky to save. Click a sky above or Add empty sky first";
        return;
    }
    SkyPreset p;
    // UTF-8 throughout: path::string() throws on names outside the ANSI code page.
    const auto &source = s.import_source.empty() ? s.path : s.import_source;
    p.source = path_text(source.filename(), false);
    p.name = w.capture_name.empty() ? path_text(source.stem(), false) : w.capture_name;
    if (p.name.empty())
        p.name = "Captured skybox";
    p.sky_camera = captured_keys(*camera);
    for (const auto &e : d.entities)
        if (rb_class_is_s3("sun_light", e.property("classname")))
        {
            p.light_environment = captured_keys(e);
            break;
        }
    for (auto id : w.members)
        if (const auto *e = find_entity(s, id))
        {
            const auto model = e->property("model");
            if (model.empty() || !e->brushes.empty())
                continue;
            const auto scale = e->property("modelscale");
            p.sky_props.push_back(
                {model, vec_text(e->origin() - w.origin), e->property("angles"), scale.empty() ? "1" : scale});
        }
    load_presets(w);
    p.description = "Sky captured from " + p.source + ". Applying it sets the sky camera";
    if (!p.light_environment.empty())
        p.description += " and sun light";
    if (!p.sky_props.empty())
        p.description += ", then adds its sky props";
    // Saved skies stay ahead of the installed-map ones.
    const auto at = std::find_if(w.presets.begin(), w.presets.end(), [](const SkyPreset &q) { return q.generated; });
    const int index = int(at - w.presets.begin());
    const auto name = p.name;
    w.presets.insert(at, std::move(p));
    std::string error;
    if (!save_presets(w, error))
    {
        w.status = error;
        w.presets.erase(w.presets.begin() + index);
        return;
    }
    // Reload: the installed-map sky of the same map now comes from the saved one.
    w.presets_loaded = false;
    load_presets(w);
    w.preset = index;
    w.capture_name.clear();
    w.status = "Captured " + name;
}
// Sky-pick ownership, persisted in the map as RUT bookkeeping keys (excluded from captures, hidden from the
// entity I/O panel). Each mark carries a token "<pick serial>.<n>" that is unique when written and saved with the
// entity, so it survives every load path (classic .map loading renumbers ObjectIds). A copy or duplicate carries
// the same token; the holder with the lowest ObjectId is the original (copies get later ids, and loading keeps
// file order), the others are copies and never count as pick-owned. Hand-placed objects carry neither key.
// Marks written before tokens hold the entity's own ObjectId instead and stay valid while that id matches.
//  - pick_owner_key = "<token>": the entity was created by a sky pick; the next pick removes it (props) or
//    resets it to its bare classname/origin (sky_camera, sun_light) before applying.
//  - pick_prior_key = "<token>|<hexkey>=<hexvalue or ->;...": a pre-existing entity whose keys a pick set; holds
//    the values those keys had before the first pick ('-' = absent) so the next pick restores them first.
//    Hex keeps the value free of characters the map text format cannot carry.
constexpr const char *pick_owner_key = "_resource_sky_pick_owner";
constexpr const char *pick_prior_key = "_resource_sky_pick_prior";
std::string hex_text(std::string_view text)
{
    static constexpr char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(text.size() * 2);
    for (unsigned char c : text)
    {
        out += digits[c >> 4];
        out += digits[c & 15];
    }
    return out;
}
bool unhex_text(std::string_view hex, std::string &out)
{
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return c - 'a' + 10;
        return -1;
    };
    if (hex.size() % 2)
        return false;
    out.clear();
    for (std::size_t i = 0; i < hex.size(); i += 2)
    {
        const int hi = nibble(hex[i]), lo = nibble(hex[i + 1]);
        if (hi < 0 || lo < 0)
            return false;
        out += char(hi << 4 | lo);
    }
    return true;
}
void erase_property(Entity &e, std::string_view key)
{
    std::erase_if(e.properties, [&](const auto &kv) { return kv.first == key; });
}
// The entities whose owner / prior marks are authoritative, and the highest pick serial any mark uses.
struct PickMarks
{
    std::unordered_set<ObjectId> owned, prior;
    std::uint64_t serial = 0;
};
PickMarks pick_marks(const Document &d)
{
    PickMarks m;
    std::unordered_map<std::string, ObjectId> first_owner, first_prior;
    for (const auto &e : d.entities)
        for (const auto &[key, held, first] :
             {std::tuple{pick_owner_key, &m.owned, &first_owner}, std::tuple{pick_prior_key, &m.prior, &first_prior}})
        {
            const auto value = e.property(key);
            const auto token = std::string_view(value).substr(0, std::string_view(value).find('|'));
            if (token.empty())
                continue;
            const auto dot = token.find('.');
            if (dot == std::string_view::npos)
            {
                if (token == std::to_string(e.id))
                    held->insert(e.id);
                continue;
            }
            std::uint64_t serial = 0;
            if (const auto r = std::from_chars(token.data(), token.data() + dot, serial); r.ec == std::errc{})
                m.serial = std::max(m.serial, serial);
            const auto [at, fresh] = first->try_emplace(std::string(token), e.id);
            if (!fresh)
                at->second = std::min(at->second, e.id);
        }
    for (const auto &[token, id] : first_owner)
        m.owned.insert(id);
    for (const auto &[token, id] : first_prior)
        m.prior.insert(id);
    return m;
}
// Undo the previous pick on a pre-existing entity whose prior record is authoritative: restore the values.
void restore_prior(Entity &e)
{
    const auto record = e.property(pick_prior_key);
    if (record.find('|') == std::string::npos)
        return;
    erase_property(e, pick_prior_key);
    std::string_view rest = std::string_view(record).substr(record.find('|') + 1);
    while (!rest.empty())
    {
        const auto end = std::min(rest.find(';'), rest.size());
        const auto item = rest.substr(0, end);
        rest.remove_prefix(std::min(end + 1, rest.size()));
        const auto eq = item.find('=');
        std::string key, value;
        if (eq == std::string_view::npos || !unhex_text(item.substr(0, eq), key) || key.empty())
            continue;
        if (item.substr(eq + 1) == "-")
            erase_property(e, key);
        else if (unhex_text(item.substr(eq + 1), value))
            e.set_property(key, value);
    }
}
// Apply: replaces the previous sky pick, then sets the sky_camera (created ahead of the view when missing) and
// sun keys and adds the preset's sky models around the sky_camera. Only objects recorded as pick-owned are
// removed or reset; one document edit, so one undo step.
// Document part of a sky pick, free of GUI state. sky_camera_at / sun_at place a sky_camera / sun_light created
// when the map has none; note receives the sky-region remark on success.
bool apply_map_sky_document(Editor &editor, const SkyPreset &p, std::string &error, Vec3 sky_camera_at, Vec3 sun_at,
                            std::string &note)
{
    note.clear();
    Document next = editor.document();
    // Replace the previous pick: drop owned props, reset owned sky_camera/sun_light (kept so their placement and
    // id survive), restore pre-existing entities the previous pick modified.
    const auto keeps_owned = [&](const Entity &e) {
        const auto cls = e.property("classname");
        return rb_class_is_s3("sky_camera", cls) || (!p.light_environment.empty() && rb_class_is_s3("sun_light", cls));
    };
    const auto marks = pick_marks(next);
    // Tokens of this pick: one serial above every mark in the map, so no earlier mark or copy can collide.
    std::uint64_t mark_count = 0;
    const auto token = [&, serial = marks.serial + 1] { return std::to_string(serial) + '.' + std::to_string(mark_count++); };
    std::unordered_set<ObjectId> owned_now;
    std::vector<ObjectId> dropped;
    std::erase_if(next.entities, [&](const Entity &e) {
        if (!marks.owned.contains(e.id) || keeps_owned(e))
            return false;
        dropped.push_back(e.id);
        return true;
    });
    // The saved sky region must not keep ids of removed objects.
    std::erase_if(next.projected_sky.objects, [&](ObjectId id) {
        return std::find(dropped.begin(), dropped.end(), id) != dropped.end();
    });
    for (auto &e : next.entities)
    {
        if (marks.owned.contains(e.id))
        {
            const auto cls = e.property("classname"), at = e.property("origin");
            e.properties.clear();
            e.set_property("classname", cls);
            if (!at.empty())
                e.set_property("origin", at);
            e.set_property(pick_owner_key, token());
            owned_now.insert(e.id);
        }
        else
        {
            if (marks.prior.contains(e.id))
                restore_prior(e);
            // Stale markers copied onto a duplicate (other id) are not ownership: drop them.
            erase_property(e, pick_prior_key);
            erase_property(e, pick_owner_key);
        }
    }
    const std::size_t added = 2 + p.sky_props.size();
    if (next.next_id > max_object_id || added > max_next_id - next.next_id)
    {
        error = "The map has no free object numbers left";
        return false;
    }
    auto find = [&](const char *kind) -> std::size_t {
        for (std::size_t i = 0; i < next.entities.size(); ++i)
            if (rb_class_is_s3(kind, next.entities[i].property("classname")))
                return i;
        return next.entities.size();
    };
    auto ensure = [&](const char *kind, Vec3 at) {
        auto i = find(kind);
        if (i == next.entities.size())
        {
            Entity e;
            e.id = next.next_id++;
            e.set_property("classname", std::string(rb_class_of_kind_s3(kind)));
            e.set_property("origin", vec_text(at));
            e.set_property(pick_owner_key, token());
            owned_now.insert(e.id);
            next.entities.push_back(std::move(e));
        }
        return i;
    };
    // Pick-owned entities take the keys as they are; a pre-existing one first records what it had.
    auto set_keys = [&](std::size_t i, const std::vector<std::pair<std::string, std::string>> &keys) {
        auto &e = next.entities[i];
        if (!owned_now.contains(e.id))
        {
            std::string record = token() + '|';
            for (const auto &[k, v] : keys)
            {
                const auto had = std::find_if(e.properties.begin(), e.properties.end(),
                                              [&](const auto &kv) { return kv.first == k; });
                record += hex_text(k) + '=' + (had == e.properties.end() ? std::string("-") : hex_text(had->second)) + ';';
            }
            e.set_property(pick_prior_key, std::move(record));
        }
        for (const auto &[k, v] : keys)
            e.set_property(k, v);
    };
    set_keys(ensure("sky_camera", sky_camera_at), p.sky_camera);
    if (!p.light_environment.empty())
        set_keys(ensure("sun_light", sun_at), p.light_environment);
    const Vec3 origin = next.entities[find("sky_camera")].origin();
    const ObjectId camera_id = next.entities[find("sky_camera")].id;
    std::vector<ObjectId> placed;
    placed.reserve(p.sky_props.size());
    for (const auto &q : p.sky_props)
    {
        Entity e;
        e.id = next.next_id++;
        placed.push_back(e.id);
        e.set_property("classname", std::string(rb_class_of_kind_s3("static_prop")));
        apply_placement_keys(e);
        e.set_property("model", q.model);
        e.set_property("origin", vec_text(origin + vec_value(q.offset)));
        if (!q.angles.empty())
            e.set_property("angles", q.angles);
        if (!q.modelscale.empty())
            e.set_property("modelscale", q.modelscale);
        e.set_property("solid", "0");
        e.set_property(pick_owner_key, token());
        next.entities.push_back(std::move(e));
    }
    // The preset's models are this map's sky scene: register them in the projected-sky region (the contract of
    // Sky scene > Use selection), so the viewport draws them through the sky camera with its fog, in the sky pass,
    // and the compile places them in the sky cell. Members of the region on this camera stay (dropped ids were
    // removed above); a region the strict sky checks refuse is left as it was and reported.
    std::string &region_note = note;
    if (!placed.empty())
    {
        const auto before = next.projected_sky;
        auto members = before.camera == camera_id ? before.objects : std::vector<ObjectId>{};
        members.insert(members.end(), placed.begin(), placed.end());
        std::sort(members.begin(), members.end());
        members.erase(std::unique(members.begin(), members.end()), members.end());
        next.projected_sky = {camera_id, std::move(members)};
        if (std::string why; !validate_projected_sky_region(next, why))
        {
            next.projected_sky = before;
            region_note = "; not set as the sky scene: " + why;
        }
    }
    return editor.apply_document(std::move(next), error);
}
void apply(State &s, const SkyPreset &p)
{
    auto &w = s.skybox_wf;
    std::string error, note;
    if (!apply_map_sky_document(s.editor, p, error, s.camera.eye + s.camera.forward() * 256, s.camera.eye, note))
    {
        w.status = error;
        return;
    }
    changed(s);
    w.status = "Applied " + p.name + note;
}
void create_camera(State &s)
{
    auto &w = s.skybox_wf;
    if (w.preset >= 0 && w.preset < int(w.presets.size()))
    {
        apply(s, w.presets[std::size_t(w.preset)]);
        return;
    }
    SkyCameraDraft draft;
    draft.origin = s.camera.eye + s.camera.forward() * 256;
    ObjectId id{};
    std::string error;
    if (!place_sky_camera(s.editor, draft, s.editor.revision(), id, error))
    {
        w.status = error;
        return;
    }
    changed(s);
    w.status = "Empty sky added";
}
const char *source_text(const SkyboxWorkflow &w)
{
    switch (w.source)
    {
    case SkyContentSource::Region:
        return "Saved sky region of this map";
    case SkyContentSource::Cells:
        return "Sky of the imported map";
    case SkyContentSource::Connected:
        return "Props around the sky camera";
    default:
        return "No sky scene found";
    }
}
void tip(const char *text)
{
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", text);
}
void panel(State &s, ID3D11Device *device)
{
    namespace pu = panel_ui;
    auto &w = s.skybox_wf;
    refresh(s);
    load_presets(w);
    pu::Accent accent(pu::view);
    const ImVec4 warn{1.f, .72f, .30f, 1};
    const auto shown = s.geometry().sky_props.size();
    const float gap = ImGui::GetStyle().ItemSpacing.x,
                half = std::max(1.f, (ImGui::GetContentRegionAvail().x - gap) / 2);
    const auto frame = std::uint64_t(ImGui::GetFrameCount());
    // Large live view of the hovered (else the selected, else the last shown) sky: drag to look around from the
    // sky_camera.
    static int looked = -1, hovered = -1;
    static double yaw = 0, pitch = 0;
    if (const int shown_preset = hovered >= 0 ? hovered : w.preset >= 0 ? w.preset : looked;
        shown_preset >= 0 && shown_preset < int(w.presets.size()))
    {
        if (looked != shown_preset)
            looked = shown_preset, yaw = 0, pitch = 0;
        const float width = std::max(1.f, ImGui::GetContentRegionAvail().x);
        // A 3:5 band out of the middle of the square view.
        constexpr float band = 3.f / 5;
        const ImVec2 size{width, width * band};
        ImGui::InvisibleButton("sky look", size);
        const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
        if (ImGui::IsItemActive())
        {
            // The scene follows the pointer: 1 pixel turns the view by the field of view over the view width.
            const auto delta = ImGui::GetIO().MouseDelta;
            const double per_pixel = scene_thumbnail_field_of_view / double(width);
            yaw = std::remainder(yaw + delta.x * per_pixel, 360.);
            pitch = std::clamp(pitch + delta.y * per_pixel, -90., 90.);
        }
        const auto pixels = unsigned(std::lround(double(width) * ImGui::GetIO().DisplayFramebufferScale.x));
        auto *view = sky_preset_view(device, w.presets[std::size_t(shown_preset)], yaw, pitch, pixels, frame);
        auto *draw = ImGui::GetWindowDrawList();
        if (view)
            draw->AddImage(ImTextureRef(reinterpret_cast<ImTextureID>(view)), lo, hi, {0, (1 - band) / 2},
                           {1, (1 + band) / 2});
        else
            draw->AddRectFilled(lo, hi, ImGui::GetColorU32(ImGuiCol_FrameBg));
        // Chamfered corner, then the name and scale over a dark foot.
        const auto &m = rsr::ui::met();
        const float cut = m.space_m, foot = ImGui::GetTextLineHeight() + 2 * m.space_s;
        draw->AddTriangleFilled({hi.x - cut, lo.y}, {hi.x, lo.y}, {hi.x, lo.y + cut},
                                ImGui::GetColorU32(ImGuiCol_WindowBg));
        const ImU32 shade = IM_COL32(0, 0, 0, 190), clear = IM_COL32(0, 0, 0, 0);
        draw->AddRectFilledMultiColor({lo.x, std::max(lo.y, hi.y - 2 * foot)}, hi, clear, clear, shade, shade);
        const auto &preset = w.presets[std::size_t(shown_preset)];
        std::string scale;
        for (const auto &[k, v] : preset.sky_camera)
            if (k == "skyscale")
                scale = "Scale 1:" + v;
        const float text = hi.y - m.space_s - ImGui::GetTextLineHeight(),
                    scale_x = hi.x - m.space_s - ImGui::CalcTextSize(scale.c_str()).x;
        rsr::ui::push_font_semibold();
        rsr::ui::text_fit(draw, {lo.x + m.space_s, text}, scale_x - m.space_s, IM_COL32_WHITE, preset.name.c_str());
        rsr::ui::pop_font();
        draw->AddText({scale_x, text}, IM_COL32(255, 255, 255, 205), scale.c_str());
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Drag to look around");
    }
    ImGui::Spacing();
    ImGui::BeginDisabled(!w.cameras);
    // Toggles as checkboxes.
    ImGui::Checkbox("Show as in game", &s.effects.projected_sky);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Draw the sky scene %u times larger behind the map, as in game (%zu props drawn)", w.scale,
                          shown);
    ImGui::BeginDisabled(w.members.empty());
    bool isolated = w.isolated;
    if (ImGui::Checkbox("Show only the sky", &isolated))
        isolate(s, isolated);
    tip("Hide everything except the sky scene");
    ImGui::EndDisabled();
    ImGui::Checkbox("Place new models in sky", &w.place_in_sky);
    tip("Models you place go into the sky scene at miniature size");
    if (w.place_in_sky)
    {
        ImGui::SetNextItemWidth(-1);
        ImGui::DragFloat("##world-size", &w.world_scale, .01f, .001f, 1000.f, "Size %.3gx",
                         ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_Logarithmic);
        tip("How large the model looks from the map");
    }
    ImGui::EndDisabled();
    if (!w.presets.empty())
        ImGui::TextDisabled("Click a sky to use it on this map.");
    ImGui::Spacing();
    if (w.cameras)
    {
        ImGui::Text("%zu %s", w.members.size(), w.members.size() == 1 ? "object" : "objects");
        if (ImGui::IsItemHovered())
        {
            std::string t = source_text(w);
            if (w.bsp_cells)
                t += "\nBSP: " + std::to_string(w.bsp_cells) + " cells, " + std::to_string(w.bsp_sky_cells) + " sky, " +
                     std::to_string(w.sky_ordinals.size()) + " sky props, " + std::to_string(w.bsp_sky_meshes) +
                     " sky meshes";
            if (!w.cells_note.empty())
                t += "\n" + w.cells_note;
            ImGui::SetTooltip("%s", t.c_str());
        }
        if (w.scale)
        {
            ImGui::SameLine();
            ImGui::TextDisabled("Scale 1:%u", w.scale);
            tip("The game draws the sky scene this many times larger");
        }
        if (w.cameras > 1)
        {
            ImGui::SameLine();
            ImGui::TextColored(warn, "%zu sky cameras", w.cameras);
            tip("The game uses 1; remove the extras");
        }
    }
    // Actions side by side; a narrow pane stacks them so their text never spills.
    float widest = 0;
    for (const char *label : {"Add empty sky", "Go to sky", "Select sky"})
        widest = std::max(widest, ImGui::CalcTextSize(label).x);
    const bool pair = widest + 2 * ImGui::GetStyle().FramePadding.x <= half;
    const float wide = pair ? half : -1;
    if (!w.cameras)
    {
        if (pu::action("Add empty sky", pu::view, false, wide))
            create_camera(s);
        tip("Add a sky camera ahead of the view");
    }
    else
    {
        if (pu::action("Go to sky", pu::view, false, wide))
            go_to(s);
        tip("Frame the view on the sky scene");
    }
    if (pair)
        ImGui::SameLine();
    ImGui::BeginDisabled(!w.cameras || w.members.empty());
    if (ImGui::Button("Select sky", {wide, 0}))
        select(s);
    tip("Select the sky scene");
    ImGui::EndDisabled();
    ImGui::Spacing();
    rsr::ui::section_title("Skies from the installed maps", int(w.presets.size()));
    if (std::size_t done = 0, total = 0; map_sky_presets_progress(done, total))
        ImGui::TextDisabled("Reading the skies of installed maps, %zu of %zu", done, total);
    else if (w.presets.empty())
        ImGui::TextDisabled("No skies found");
    static std::string search;
    if (!w.presets.empty())
    {
        tool_kit::search("##sky-search", search, "Search skies");
        tool_kit::tile_size_control();
    }
    const float edge = tool_kit::tile_edge();
    const int columns = tool_kit::tile_columns(edge);
    // One caption band for the whole grid: every tile keeps the same image size.
    std::vector<std::string> captions;
    captions.reserve(w.presets.size());
    for (const auto &p : w.presets)
        captions.push_back(p.name);
    const int caption_lines = tool_kit::grid_caption_lines(captions, edge);
    hovered = -1;
    int column = 0;
    for (int i = 0; i < int(w.presets.size()); ++i)
    {
        const auto &p = w.presets[std::size_t(i)];
        if (!tool_kit::contains_ci(p.name, search))
            continue;
        ImGui::PushID(i);
        if (column++ % columns)
            ImGui::SameLine();
        // Thumbnail: the whole sky seen from its sky_camera toward the horizon, with its game materials. Only tiles
        // on screen ask for theirs, so visible skies load first and scrolled-away ones cost nothing.
        std::string problem;
        auto *thumb = ImGui::IsRectVisible({edge, tool_kit::tile_height(edge, caption_lines)})
                          ? sky_preset_thumbnail(device, p, frame, &problem)
                          : nullptr;
        if (tool_kit::image_tile("sky", ImTextureRef(reinterpret_cast<ImTextureID>(thumb)), thumb != nullptr,
                                 p.name.c_str(), w.preset == i, edge, rsr::ui::Icon::Image, false, caption_lines,
                                 !problem.empty()))
        {
            w.preset = i;
            apply(s, p);
        }
        if (ImGui::IsItemHovered())
        {
            hovered = i;
            std::string scale;
            for (const auto &[k, v] : p.sky_camera)
                if (k == "skyscale")
                    scale = v;
            // Appends under the tile's large hover preview (tool_kit::image_tile).
            ImGui::BeginTooltip();
            ImGui::Text("%zu sky models\nScale 1:%s\nSun %s\nFrom %s", p.sky_props.size(),
                        scale.empty() ? "?" : scale.c_str(), p.light_environment.empty() ? "unchanged" : "included",
                        p.source.c_str());
            if (!problem.empty())
                ImGui::Text("No preview: %s", problem.c_str());
            ImGui::EndTooltip();
        }
        ImGui::PopID();
    }
    if (!w.presets.empty() && !column)
        ImGui::TextDisabled("No sky has that name");
    if (pu::section("Save as sky", pu::view, false))
    {
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##capture-name", "Name", &w.capture_name);
        ImGui::BeginDisabled(!w.cameras);
        if (ImGui::Button("Save", {-1, 0}))
            capture(s);
        tip(w.cameras ? "Save this map's sky scene, sky camera and sun to the sky list"
                      : "This map has no sky camera. Click a sky above or Add empty sky first");
        ImGui::EndDisabled();
    }
    if (pu::section("Sky scene", pu::view, false))
    {
        ImGui::BeginDisabled(s.editor.selection().empty());
        if (ImGui::Button("Use selection", {half, 0}))
        {
            std::string error;
            if (assign_projected_sky_selection(s.editor, s.editor.selection(), s.editor.revision(), error))
                changed(s);
            else if (!error.empty())
                w.status = error;
        }
        ImGui::EndDisabled();
        tip(s.editor.selection().empty() ? "Select the objects of the sky first"
                                         : "Make the selected objects this map's sky scene");
        ImGui::SameLine();
        ImGui::BeginDisabled(s.editor.document().projected_sky.objects.empty());
        if (ImGui::Button("Reset", {half, 0}))
        {
            std::string error;
            if (clear_projected_sky_selection(s.editor, s.editor.revision(), error))
                changed(s);
            else if (!error.empty())
                w.status = error;
        }
        ImGui::EndDisabled();
        tip("Detect the sky scene again");
    }
    if (!w.status.empty())
        ImGui::TextColored(warn, "%s", w.status.c_str());
}
}
} // namespace map_editor_detail
bool map::apply_map_sky(map::Editor &editor, const map::SkyPreset &preset, std::string &error, map::Vec3 sky_camera_at,
                        map::Vec3 sun_at, std::string &note)
{
    return map_editor_detail::skybox_wf::apply_map_sky_document(editor, preset, error, sky_camera_at, sun_at, note);
}
namespace map_editor_detail
{

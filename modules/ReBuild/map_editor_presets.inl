// Brush templates are built in local space, with the origin at the base centre.
namespace brush_presets
{
const char *tier_role(size_t i, size_t n)
{
    return n > 1 && i == 0 ? "Base" : n > 2 && i + 1 == n ? "Crown" : "Floors";
}
Options defaults(Kind kind)
{
    Options o;
    o.kind = kind;
    switch (kind)
    {
    case Wall:
    case Door:
    case Window:
        o.width = 384;
        o.depth = 16;
        o.height = 192;
        break;
    case Platform:
        o.width = o.depth = 512;
        o.height = 16;
        break;
    case Column:
        o.width = o.depth = 48;
        o.height = 256;
        break;
    case Steps:
        o.width = 256;
        o.depth = 128;
        o.height = 144;
        break;
    case Room:
        o.width = 640;
        o.depth = 480;
        o.height = 192;
        break;
    case Building: {
        // A plain high-rise: one base section, a repeated floor section and a crown.
        o.width = o.depth = 512;
        Tier floors;
        floors.repeat = 20;
        o.building.tiers = {Tier{}, floors, Tier{}};
        break;
    }
    default:
        break;
    }
    return o;
}
// Plain-text parameter set shared by saved .rbuilding presets and the remembered editor settings.
std::string serialize_building(const Options &o)
{
    std::ostringstream out;
    out.imbue(std::locale::classic());
    const auto &b = o.building;
    out << "rbuilding 1\nfootprint " << o.width << ' ' << o.depth << "\nband " << b.band << "\nledge " << b.ledge
        << "\nroof " << b.roof << '\n';
    out << "facade " << b.facade << "\nband_material " << b.band_material << "\nroof_material " << b.roof_material
        << '\n';
    for (auto &t : b.tiers)
        out << "tier " << (t.model ? "model " : "brush ") << t.repeat << ' ' << t.yaw << ' ' << t.inset << ' '
            << t.height << ' ' << t.asset << '\n';
    return out.str();
}
bool parse_building(std::string_view text, Options &result, std::string &error)
{
    Options o = defaults(Building);
    o.building.tiers.clear();
    std::istringstream in{std::string(text)};
    in.imbue(std::locale::classic());
    std::string line;
    bool header = false;
    auto rest = [](std::istringstream &ls) {
        std::string v;
        std::getline(ls >> std::ws, v);
        while (!v.empty() && (v.back() == '\r' || v.back() == ' '))
            v.pop_back();
        return v;
    };
    while (std::getline(in, line))
    {
        std::istringstream ls(line);
        ls.imbue(std::locale::classic());
        std::string key;
        if (!(ls >> key))
            continue;
        bool ok = true;
        if (key == "rbuilding")
        {
            int v = 0;
            ok = bool(ls >> v) && v == 1;
            header = ok;
        }
        else if (key == "footprint")
            ok = bool(ls >> o.width >> o.depth);
        else if (key == "band")
            ok = bool(ls >> o.building.band);
        else if (key == "ledge")
            ok = bool(ls >> o.building.ledge);
        else if (key == "roof")
            ok = bool(ls >> o.building.roof);
        else if (key == "facade")
            o.building.facade = rest(ls);
        else if (key == "band_material")
            o.building.band_material = rest(ls);
        else if (key == "roof_material")
            o.building.roof_material = rest(ls);
        else if (key == "tier")
        {
            Tier t;
            std::string type;
            ok = bool(ls >> type >> t.repeat >> t.yaw >> t.inset >> t.height) && (type == "model" || type == "brush");
            t.model = type == "model";
            t.asset = rest(ls);
            if (ok)
                o.building.tiers.push_back(std::move(t));
        }
        if (!ok)
        {
            error = "Invalid building preset line: " + line;
            return false;
        }
    }
    if (!header || o.building.tiers.empty())
    {
        error = "Not a building preset.";
        return false;
    }
    result = std::move(o);
    return true;
}
void shift(Brush &b, Vec3 delta)
{
    for (auto &face : b.faces)
        for (auto &point : face.points)
            point = point + delta;
}
Vec3 rotate_z(Vec3 v, int yaw)
{
    const double a = yaw * 3.14159265358979323846 / 180, c = std::cos(a), s = std::sin(a);
    return {v.x * c - v.y * s, v.x * s + v.y * c, v.z};
}
std::array<Vec3, 8> prop_corners(const Prop &p)
{
    std::array<Vec3, 8> out;
    for (int k = 0; k < 8; ++k)
        out[k] = p.position +
                 rotate_z({k & 1 ? p.high.x : p.low.x, k & 2 ? p.high.y : p.low.y, k & 4 ? p.high.z : p.low.z}, p.yaw);
    return out;
}
bool measure(Geometry &g, std::string &error)
{
    if (g.brushes.empty() && g.props.empty())
    {
        error = "Choose world brushes.";
        return false;
    }
    bool first = true;
    auto extend = [&](Vec3 a) {
        if (first)
        {
            g.low = g.high = a;
            first = false;
        }
        g.low = {std::min(g.low.x, a.x), std::min(g.low.y, a.y), std::min(g.low.z, a.z)};
        g.high = {std::max(g.high.x, a.x), std::max(g.high.y, a.y), std::max(g.high.z, a.z)};
    };
    std::vector<FacePolygon> faces;
    g.edges.clear();
    for (auto &brush : g.brushes)
    {
        faces.clear();
        if (!polygons(brush, faces, error))
            return false;
        for (auto &face : faces)
        {
            auto &v = face.vertices;
            if (g.edges.size() + v.size() > 262144)
            {
                error = "Simplify the preset geometry before previewing.";
                return false;
            }
            for (size_t i = 0; i < v.size(); ++i)
            {
                Vec3 a = v[i], b = v[(i + 1) % v.size()];
                extend(a);
                if (a.x < b.x || (a.x == b.x && (a.y < b.y || (a.y == b.y && a.z < b.z))))
                    g.edges.push_back({a, b});
            }
        }
    }
    for (auto &prop : g.props)
    {
        if (g.edges.size() + 12 > 262144)
        {
            error = "Simplify the preset geometry before previewing.";
            return false;
        }
        auto c = prop_corners(prop);
        for (int k = 0; k < 8; ++k)
        {
            extend(c[k]);
            for (int bit : {1, 2, 4})
                if (!(k & bit))
                    g.edges.push_back({c[k], c[k | bit]});
        }
    }
    return !first;
}
// Same axis choice as the map compiler's planar projection, so the fit matches in game.
void fit_uv(Brush &b, const Fit &f)
{
    if (f.mode == Fit::None || f.width <= 0 || f.height <= 0)
        return;
    for (auto &face : b.faces)
    {
        const Vec3 n = cross(face.points[2] - face.points[0], face.points[1] - face.points[0]);
        const double x = std::abs(n.x), y = std::abs(n.y), z = std::abs(n.z);
        Vec3 u, v;
        const bool side = !(z >= x && z >= y);
        if (!side)
        {
            u = {1, 0, 0};
            v = {0, -1, 0};
        }
        else if (x >= y)
        {
            u = {0, 1, 0};
            v = {0, 0, -1};
        }
        else
        {
            u = {1, 0, 0};
            v = {0, 0, -1};
        }
        double ul = 1e300, uh = -1e300, vl = 1e300, vh = -1e300;
        for (int k = 0; k < 8; ++k)
        {
            Vec3 c{k & 1 ? f.high.x : f.low.x, k & 2 ? f.high.y : f.low.y, k & 4 ? f.high.z : f.low.z};
            ul = std::min(ul, dot(c, u));
            uh = std::max(uh, dot(c, u));
            vl = std::min(vl, dot(c, v));
            vh = std::max(vh, dot(c, v));
        }
        double su, sv;
        if (f.mode == Fit::Facade && side && vh > vl && uh > ul)
        {
            // One window row per floor block; whole texture repeats across the face width.
            sv = (vh - vl) / f.height;
            const double repeats = std::max(1., std::round((uh - ul) / (f.width * sv)));
            su = (uh - ul) / (repeats * f.width);
        }
        else
        {
            const double unit = f.unit > 0 ? f.unit : std::max(uh - ul, vh - vl);
            su = sv = unit / f.height;
        }
        if (!(su > 0) || !(sv > 0) || !std::isfinite(su) || !std::isfinite(sv))
            continue;
        face.uv = {-ul / su, -vl / sv, 0, su, sv};
    }
}
Vec3 base(const Geometry &g)
{
    return {(g.low.x + g.high.x) / 2, (g.low.y + g.high.y) / 2, g.low.z};
}
bool capture(Panel &p, std::vector<Brush> source, bool stack, std::string &error)
{
    Geometry g;
    g.brushes = std::move(source);
    if (!measure(g, error))
        return false;
    auto pivot = base(g);
    for (auto &b : g.brushes)
    {
        shift(b, pivot * -1);
        b.id = 0;
    }
    p.custom = std::move(g.brushes);
    p.options = defaults(Custom);
    if (stack)
        p.origin = {pivot.x, pivot.y, g.high.z};
    p.visible = p.dirty = true;
    return true;
}
// Stacks the building tiers bottom to top. Returns false with p.pending set while assets load.
bool generate_building(Panel &p, const Assets *assets)
{
    auto &o = p.options;
    auto &b = o.building;
    auto &g = p.preview;
    auto fail = [&](std::string msg) {
        p.error = std::move(msg);
        return false;
    };
    if (!assets || !assets->model || !assets->material)
        return fail("Asset catalog unavailable.");
    if (b.tiers.empty())
        return fail("Add at least one tier.");
    if (o.width <= 0 || o.depth <= 0 || b.band < 0 || b.ledge < 0 || b.roof < 0)
        return fail("Check footprint, band, ledge and roof sizes.");
    struct Mat
    {
        double w = 0, h = 0;
    };
    auto material = [&](const std::string &name, const char *role, Mat &out) -> bool {
        if (name.empty())
            return fail(std::string("Pick a ") + role + " material.");
        auto r = assets->material(name);
        if (r.state == Resolved::Pending)
        {
            p.pending = true;
            return fail("Loading " + name + "...");
        }
        if (r.state != Resolved::Ready || r.high.x <= 0 || r.high.y <= 0)
            return fail(name + ": " + (r.why.empty() ? "not a visible game material." : r.why));
        out = {r.high.x, r.high.y};
        return true;
    };
    auto box = [&](Vec3 lo, Vec3 hi, const std::string &mat, Fit fit) {
        g.brushes.push_back(make_box(0, lo, hi, mat));
        fit.low = lo;
        fit.high = hi;
        g.fits.push_back(fit);
    };
    bool floors = false;
    for (auto &t : b.tiers)
        floors |= !t.model;
    Mat facade, band, roof;
    if (floors && !material(b.facade, "facade", facade))
        return false;
    if (floors && b.band > 0 && !material(b.band_material, "band", band))
        return false;
    if (b.roof > 0 && !material(b.roof_material, "roof", roof))
        return false;
    double z = 0, w = o.width, d = o.depth, pitch = 0;
    for (size_t i = 0; i < b.tiers.size(); ++i)
    {
        auto &t = b.tiers[i];
        const std::string label = std::string(tier_role(i, b.tiers.size())) + " tier " + std::to_string(i + 1);
        if (t.repeat < 1)
            return fail(label + ": use at least 1 copy.");
        if (t.model)
        {
            if (t.asset.empty())
                return fail("Pick a model for the " + label + ".");
            auto r = assets->model(t.asset);
            if (r.state == Resolved::Pending)
            {
                p.pending = true;
                return fail("Loading " + t.asset + "...");
            }
            if (r.state != Resolved::Ready)
                return fail(t.asset + ": " + (r.why.empty() ? "model unavailable." : r.why));
            const double span = r.high.z - r.low.z;
            if (!(span > 0))
                return fail(t.asset + ": model bounds have no height.");
            const Vec3 centre = rotate_z({(r.low.x + r.high.x) / 2, (r.low.y + r.high.y) / 2, 0}, t.yaw);
            for (int k = 0; k < t.repeat; ++k)
            {
                g.props.push_back({t.asset, {-centre.x, -centre.y, z - r.low.z}, r.low, r.high, t.yaw});
                z += span;
            }
            w = r.high.x - r.low.x;
            d = r.high.y - r.low.y;
            if (t.yaw % 180)
                std::swap(w, d);
        }
        else
        {
            const double iw = o.width - 2. * t.inset, id = o.depth - 2. * t.inset, floor = t.height - double(b.band);
            if (iw <= 0 || id <= 0)
                return fail(label + ": setback leaves no footprint.");
            if (floor <= 0)
                return fail(label + ": floor height must exceed the band height.");
            for (int k = 0; k < t.repeat; ++k)
            {
                box({-iw / 2, -id / 2, z}, {iw / 2, id / 2, z + floor}, b.facade,
                    {Fit::Facade, facade.w, facade.h, double(t.height)});
                if (b.band > 0)
                    box({-iw / 2 - b.ledge, -id / 2 - b.ledge, z + floor},
                        {iw / 2 + b.ledge, id / 2 + b.ledge, z + t.height}, b.band_material,
                        {Fit::Uniform, band.w, band.h, double(t.height)});
                z += t.height;
            }
            w = iw + 2. * b.ledge;
            d = id + 2. * b.ledge;
            pitch = t.height;
        }
    }
    if (b.roof > 0)
    {
        box({-w / 2, -d / 2, z}, {w / 2, d / 2, z + b.roof}, b.roof_material, {Fit::Uniform, roof.w, roof.h, pitch});
    }
    return true;
}
bool generate(Panel &p, const std::string &material, const Assets *assets /* = nullptr */)
{
    auto &o = p.options;
    auto &g = p.preview;
    p.error.clear();
    p.material = material;
    p.dirty = false;
    p.pending = false;
    g = {};
    auto fail = [&](const char *msg) {
        p.error = msg;
        return false;
    };
    double w = o.width, d = o.depth, h = o.height, t = o.thickness;
    if (o.count < 1 || o.count > 128 || o.axis < 0 || o.axis > 2 || o.pitch < 0 || o.steps < 1 || o.steps > 128 ||
        w <= 0 || d <= 0 || h <= 0 || t <= 0)
        return fail("Check dimensions and repeat counts.");
    auto box = [&](double x, double y, double z, double X, double Y, double Z) {
        g.brushes.push_back(make_box(0, {x - w / 2, y - d / 2, z}, {X - w / 2, Y - d / 2, Z}, material));
    };
    if (o.kind == Custom)
    {
        if (p.custom.empty())
            return fail("Capture selected world brushes or load a preset.");
        g.brushes = p.custom;
    }
    else if (o.kind == Building)
    {
        if (!generate_building(p, assets))
            return false;
    }
    else if (o.kind == Door || o.kind == Window)
    {
        if (w <= 2 * t || h <= 2 * t)
            return fail("Frame thickness leaves no opening.");
        box(0, 0, 0, t, d, h);
        box(w - t, 0, 0, w, d, h);
        box(t, 0, h - t, w - t, d, h);
        if (o.kind == Window)
            box(t, 0, 0, w - t, d, t);
    }
    else if (o.kind == Steps)
    {
        for (int i = 0; i < o.steps; ++i)
            box(w * i / o.steps, 0, 0, w * (i + 1) / o.steps, d, h * (i + 1) / o.steps);
    }
    else if (o.kind == Wedge)
    {
        // A box whose top and low end give way to 1 slope, low at -x.
        box(0, 0, 0, w, d, h);
        auto &wedge = g.brushes.back();
        wedge.faces.pop_back();
        wedge.faces.erase(wedge.faces.begin());
        Face ramp;
        ramp.material = material;
        ramp.points = {Vec3{w / 2, d / 2, h}, Vec3{w / 2, -d / 2, h}, Vec3{-w / 2, -d / 2, 0}};
        wedge.faces.push_back(std::move(ramp));
    }
    else if (o.kind == Room)
    {
        if (w <= 2 * t + 96 || d <= 2 * t || h <= 2 * t + 96)
            return fail("Increase the footprint or height, or reduce thickness.");
        box(0, 0, 0, w, d, t);
        box(0, 0, t, t, d, h);
        box(w - t, 0, t, w, d, h);
        box(t, 0, t, w / 2 - 48, t, h);
        box(w / 2 + 48, 0, t, w - t, t, h);
        box(w / 2 - 48, 0, t + 96, w / 2 + 48, t, h);
        box(t, d - t, t, w - t, d, h);
        if (o.roof)
            box(0, 0, h, w, d, h + t);
    }
    else
        box(0, 0, 0, w, d, h);
    if (!measure(g, p.error))
        return false;
    if (o.kind == Steps && o.ramp)
    {
        // Added after measuring, so the ramp's start on the floor does not move the stairs or their spacing.
        std::vector<CompileBounds> steps;
        for (const auto &brush : g.brushes)
        {
            CompileBounds b{brush.faces.front().points.front(), brush.faces.front().points.front()};
            for (const auto &face : brush.faces)
                for (const auto &v : face.points)
                {
                    b.minimum = {std::min(b.minimum.x, v.x), std::min(b.minimum.y, v.y), std::min(b.minimum.z, v.z)};
                    b.maximum = {std::max(b.maximum.x, v.x), std::max(b.maximum.y, v.y), std::max(b.maximum.z, v.z)};
                }
            steps.push_back(b);
        }
        for (auto &ramp : stair_ramps(steps))
            g.brushes.push_back(std::move(ramp));
    }
    if (o.count > 1)
    {
        const auto n = g.brushes.size(), lines = g.edges.size(), props = g.props.size();
        Vec3 span = g.high - g.low;
        double step = o.pitch ? double(o.pitch) : o.axis == 0 ? span.x : o.axis == 1 ? span.y : span.z;
        Vec3 delta = o.axis == 0 ? Vec3{step, 0, 0} : o.axis == 1 ? Vec3{0, step, 0} : Vec3{0, 0, step};
        const bool fits = g.fits.size() == n;
        g.brushes.reserve(n * o.count);
        g.edges.reserve(lines * o.count);
        g.props.reserve(props * o.count);
        for (int i = 1; i < o.count; ++i)
        {
            for (size_t j = 0; j < n; ++j)
            {
                g.brushes.push_back(g.brushes[j]);
                shift(g.brushes.back(), delta * i);
                if (fits)
                {
                    auto f = g.fits[j];
                    f.low = f.low + delta * i;
                    f.high = f.high + delta * i;
                    g.fits.push_back(f);
                }
            }
            for (size_t j = 0; j < props; ++j)
            {
                g.props.push_back(g.props[j]);
                g.props.back().position = g.props.back().position + delta * i;
            }
            for (size_t j = 0; j < lines; ++j)
                g.edges.push_back({g.edges[j][0] + delta * i, g.edges[j][1] + delta * i});
        }
        g.high = g.high + delta * (o.count - 1);
    }
    return true;
}
std::string coordinates(Vec3 v)
{
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out.precision(17);
    out << v.x << ' ' << v.y << ' ' << v.z;
    return out.str();
}
// Brushes and stacked models are added in one document change, so 1 undo removes the whole template.
// A preset prop as a model entity of this class (the Models pane type; empty: the static prop class) at a position.
Entity prop_entity(const Prop &prop, Vec3 at, std::string_view classname)
{
    Entity e;
    e.set_property("classname", std::string(classname.empty() ? rb_class_of_kind_s3("static_prop") : classname));
    apply_placement_keys(e);
    e.set_property("model", prop.model);
    e.set_property("origin", coordinates(prop.position + at));
    e.set_property("angles", coordinates({0, double(prop.yaw), 0}));
    return e;
}
// The preset as a placement payload, local to its base centre.
void payload(const Panel &p, std::string_view classname, std::vector<Brush> &brushes, std::vector<Entity> &entities)
{
    brushes = p.preview.brushes;
    entities.clear();
    for (auto &prop : p.preview.props)
        entities.push_back(prop_entity(prop, {}, classname));
}
// Refits facade and uniform UVs once the brushes are turned and placed: each fit box goes through the same mapping.
void refit(const std::vector<Fit> &fits, std::vector<Brush> &world, const std::function<Vec3(Vec3)> &to_world)
{
    if (fits.size() != world.size())
        return;
    for (size_t i = 0; i < world.size(); ++i)
    {
        auto f = fits[i];
        Vec3 lo{}, hi{};
        for (int c = 0; c < 8; ++c)
        {
            const Vec3 q =
                to_world({c & 1 ? f.high.x : f.low.x, c & 2 ? f.high.y : f.low.y, c & 4 ? f.high.z : f.low.z});
            lo = c ? Vec3{std::min(lo.x, q.x), std::min(lo.y, q.y), std::min(lo.z, q.z)} : q;
            hi = c ? Vec3{std::max(hi.x, q.x), std::max(hi.y, q.y), std::max(hi.z, q.z)} : q;
        }
        f.low = lo;
        f.high = hi;
        fit_uv(world[i], f);
    }
}
bool insert(Editor &editor, const Panel &p, std::string &error, std::string_view classname /* = {} */)
{
    auto &g = p.preview;
    auto &original = editor.document();
    const size_t total = g.brushes.size() + g.props.size();
    if (p.dirty || !p.error.empty() || total == 0 || original.entities.empty() || original.next_id > max_next_id ||
        total > max_next_id - original.next_id)
    {
        error = "Preset unavailable or object IDs exhausted.";
        return false;
    }
    Document doc = original;
    std::vector<ObjectId> ids;
    const bool fits = g.fits.size() == g.brushes.size();
    for (size_t i = 0; i < g.brushes.size(); ++i)
    {
        auto b = g.brushes[i];
        shift(b, p.origin);
        if (fits)
        {
            auto f = g.fits[i];
            f.low = f.low + p.origin;
            f.high = f.high + p.origin;
            fit_uv(b, f);
        }
        b.id = doc.next_id++;
        ids.push_back(b.id);
        doc.entities.front().brushes.push_back(std::move(b));
    }
    for (auto &prop : g.props)
    {
        auto e = prop_entity(prop, p.origin, classname);
        e.id = doc.next_id++;
        ids.push_back(e.id);
        doc.entities.push_back(std::move(e));
    }
    if (!editor.apply_document(std::move(doc), error))
        return false;
    return editor.select_many(ids, error);
}
std::string raw_object(const char *key, const rapidjson::Value &value)
{
    rapidjson::Document o;
    o.SetObject();
    rapidjson::Value copy(value, o.GetAllocator());
    o.AddMember(rapidjson::StringRef(key), copy, o.GetAllocator());
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> w(buffer);
    o.Accept(w);
    return buffer.GetString();
}
std::string raw_text(const char *key, std::string_view text)
{
    rapidjson::Document v;
    v.SetString(text.data(), rapidjson::SizeType(text.size()), v.GetAllocator());
    return raw_object(key, v);
}
// The text member of a preset object; empty when it has none.
std::string raw_member_text(const std::string &raw, const char *key)
{
    rapidjson::Document d;
    d.Parse(raw.c_str(), raw.size());
    if (d.HasParseError() || !d.IsObject())
        return {};
    auto it = d.FindMember(key);
    return it != d.MemberEnd() && it->value.IsString()
               ? std::string(it->value.GetString(), it->value.GetStringLength())
               : std::string();
}
bool group_from_project(std::string_view project, std::string &raw, std::string &error)
{
    rapidjson::Document d;
    d.Parse(project.data(), project.size());
    if (d.HasParseError() || !d.IsObject())
    {
        error = "Not a project document.";
        return false;
    }
    raw = raw_object("document", d);
    return true;
}
// Brushes (world) and entities (point or brush entities) as a group preset object, moved to their base centre.
bool group_raw(std::vector<Brush> brushes, std::vector<Entity> entities, std::string &raw, std::string &error)
{
    Geometry g;
    g.brushes = brushes;
    for (const auto &e : entities)
    {
        g.brushes.insert(g.brushes.end(), e.brushes.begin(), e.brushes.end());
        if (!e.property("origin").empty())
        {
            Prop at;
            at.position = e.origin();
            g.props.push_back(at);
        }
    }
    if (!measure(g, error))
    {
        if (error.empty())
            error = "Nothing to save.";
        return false;
    }
    const Vec3 anchor = base(g);
    Document doc = Editor{}.document();
    auto world = std::find_if(doc.entities.begin(), doc.entities.end(),
                              [](const Entity &e) { return e.property("classname") == "worldspawn"; });
    if (world == doc.entities.end())
    {
        error = "No worldspawn for the preset brushes.";
        return false;
    }
    for (auto &b : brushes)
    {
        shift(b, anchor * -1);
        b.id = doc.next_id++;
        world->brushes.push_back(std::move(b));
    }
    for (auto &e : entities)
    {
        e.id = doc.next_id++;
        for (auto &b : e.brushes)
        {
            shift(b, anchor * -1);
            b.id = doc.next_id++;
        }
        if (!e.property("origin").empty())
            e.move([&](Vec3 q) { return q - anchor; });
        doc.entities.push_back(std::move(e));
    }
    std::string bytes;
    return serialize_project(doc, bytes, error) && group_from_project(bytes, raw, error);
}
// A group preset object back to a placement payload (world brushes, then every other entity).
bool group_payload(const std::string &raw, std::vector<Brush> &brushes, std::vector<Entity> &entities,
                   std::string &error)
{
    rapidjson::Document d;
    d.Parse(raw.c_str(), raw.size());
    auto it = !d.HasParseError() && d.IsObject() ? d.FindMember("document") : d.MemberEnd();
    if (d.HasParseError() || !d.IsObject() || it == d.MemberEnd() || !it->value.IsObject())
    {
        error = "Preset has no document.";
        return false;
    }
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> w(buffer);
    it->value.Accept(w);
    Document doc;
    if (!parse_project(std::string_view(buffer.GetString(), buffer.GetSize()), doc, error))
        return false;
    brushes.clear();
    entities.clear();
    for (auto &e : doc.entities)
    {
        for (auto &b : e.brushes)
            b.id = 0;
        if (e.property("classname") == "worldspawn")
        {
            brushes.insert(brushes.end(), e.brushes.begin(), e.brushes.end());
            continue;
        }
        e.id = 0;
        entities.push_back(std::move(e));
    }
    if (brushes.empty() && entities.empty())
    {
        error = "Preset is empty.";
        return false;
    }
    return true;
}
}

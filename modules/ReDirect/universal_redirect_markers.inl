/* ReDirect: placed things shown the way ReBuild shows entities.
   Every placed row without a model of its own (skit nodes, zones, characters whose model is not set or not loaded)
   gets ReBuild's point-entity marker (rsr/map_entity_marker.hpp: the same schema-derived extent, colour, outline,
   facing arrow and label ReBuild's viewport builds), drawn in the 3D view as a scene actor and picked by its box.
   Characters and props with a model are their model; the model's bounds are their pick box. Included inside namespace
   skit, after struct Handle is declared and before viewport(). */
namespace rm = ::rsr::map;

/* The class the game data gives a role (registry entities.<role>.classname from `sequence inspect`). */
inline std::string role_class(Ui &u, const char *role)
{
    const V *reg = member(u.inspect, "registry");
    const V *ents = reg ? member(*reg, "entities") : nullptr;
    const V *r = ents ? member(*ents, role) : nullptr;
    return r ? text_of(member(*r, "classname")) : std::string();
}
inline const char *kind_role(Kind k)
{
    return k == Kind::Node ? "skit_node" : k == Kind::Trigger ? "trigger" : "actor";
}
inline std::string vec_text(const double v[3])
{
    std::ostringstream out;
    out << v[0] << ' ' << v[1] << ' ' << v[2];
    return out.str();
}
/* The entity keys of a row as the game gets them: its keyvalues, then the row's own extent and facing. angles: the
   facing to show (nullptr: the row's own). */
inline std::vector<std::pair<std::string, std::string>> row_entity_keys(const V &row, const double *angles)
{
    std::vector<std::pair<std::string, std::string>> keys;
    if (const V *kv = member(row, "keyvalues"); kv && kv->IsObject())
        for (auto &m : members(*kv))
        {
            std::string value;
            if (m.value.IsString())
                value = text_of(&m.value);
            else if (double v[3]; read3(&m.value, v))
                value = vec_text(v);
            else if (m.value.IsNumber())
            {
                std::ostringstream out;
                out << m.value.GetDouble();
                value = out.str();
            }
            else
                continue;
            keys.emplace_back(m.name.GetString(), std::move(value));
        }
    auto set = [&](const char *key, const double v[3]) {
        auto it = std::find_if(keys.begin(), keys.end(), [&](auto &k) { return k.first == key; });
        if (it != keys.end())
            it->second = vec_text(v);
        else
            keys.emplace_back(key, vec_text(v));
    };
    for (const char *key : {"mins", "maxs"})
        if (double v[3]; read3(member(row, key), v))
            set(key, v);
    if (angles)
        set("angles", angles);
    else if (double v[3]; read3(member(row, "angles"), v))
        set("angles", v);
    return keys;
}
/* The class a row is shown as: its own classname, else the class the game data gives its role. */
inline std::string row_entity_class(Ui &u, Kind kind, const V &row)
{
    auto cls = text_of(member(row, "classname"));
    return cls.empty() ? role_class(u, kind_role(kind)) : cls;
}
/* Pitch and yaw (degrees, Source order) of a world matrix's forward axis. */
inline void forward_angles(const PreviewMatrix &w, double out[3])
{
    const double fx = w[0], fy = w[4], fz = w[8], flat = std::hypot(fx, fy);
    out[0] = -std::atan2(fz, flat) * 57.29577951308232;
    out[1] = std::atan2(fy, fx) * 57.29577951308232;
    out[2] = 0;
}
inline PreviewMatrix translation_world(const double at[3])
{
    return {1, 0, 0, float(at[0]), 0, 1, 0, float(at[1]), 0, 0, 1, float(at[2])};
}
/* A marker shown in the view this frame. */
struct Marked
{
    Kind kind = Kind::Node;
    unsigned row = 0;
    std::string id;
    rm::EntityMarker marker;
    PreviewMatrix world{}; /* translation only, like ReBuild's markers */
    bool visible = true;
};
/* Nearest box a Source-space ray enters: world (3x4) maps the box's local lo..hi. Returns the ray distance or < 0. */
inline double ray_box(const std::array<float, 3> &origin, const std::array<float, 3> &direction, const PreviewMatrix &w,
                      const std::array<double, 3> &lo, const std::array<double, 3> &hi)
{
    /* Local ray: the inverse of the 3x3 part (general, so scaled transforms pick right). */
    const double a = w[0], b = w[1], c = w[2], d = w[4], e = w[5], f = w[6], g = w[8], h = w[9], i = w[10];
    const double det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (std::abs(det) < 1e-12)
        return -1;
    const double inv[9]{(e * i - f * h) / det, (c * h - b * i) / det, (b * f - c * e) / det,
                        (f * g - d * i) / det, (a * i - c * g) / det, (c * d - a * f) / det,
                        (d * h - e * g) / det, (b * g - a * h) / det, (a * e - b * d) / det};
    const double p[3]{origin[0] - w[3], origin[1] - w[7], origin[2] - w[11]};
    double o[3], v[3];
    for (int r = 0; r < 3; ++r)
    {
        o[r] = inv[r * 3] * p[0] + inv[r * 3 + 1] * p[1] + inv[r * 3 + 2] * p[2];
        v[r] = inv[r * 3] * direction[0] + inv[r * 3 + 1] * direction[1] + inv[r * 3 + 2] * direction[2];
    }
    double enter = 0, leave = std::numeric_limits<double>::max();
    for (int k = 0; k < 3; ++k)
    {
        if (std::abs(v[k]) < 1e-12)
        {
            if (o[k] < lo[k] || o[k] > hi[k])
                return -1;
            continue;
        }
        double t0 = (lo[k] - o[k]) / v[k], t1 = (hi[k] - o[k]) / v[k];
        if (t0 > t1)
            std::swap(t0, t1);
        enter = std::max(enter, t0);
        leave = std::min(leave, t1);
        if (enter > leave)
            return -1;
    }
    return enter;
}
inline ImU32 marker_color(const std::array<double, 3> &c, float alpha)
{
    auto ch = [](double v) {
        return int(std::clamp(v, 0., 1.) * 255);
    };
    return IM_COL32(ch(c[0]), ch(c[1]), ch(c[2]), int(alpha * 255));
}

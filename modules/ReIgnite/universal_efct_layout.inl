// The main settings of every operator and where they are shown: Amount, Look or Motion (operator_layout.json).
// The file names places in the operator's own data; an operator it does not have is shown under its real name.

struct DrivenAttribute
{
    int id = 0;
    std::string name, group;
    bool vector = false;
};
struct LayoutRow
{
    std::string name; // {offset} stands for the attribute held at that place
    std::vector<std::uint32_t> at;
    std::string unit, unitOff;
    int unitBy = -1;              // a switch in the data picks unit or unitOff
    std::optional<double> unused; // at[0] holding this means that only at[1] counts
    bool curve = false;
    int drives = -1; // the attribute the values are for, when no field says it
};
struct CurvePlace
{
    std::uint32_t points = 0, stride = 0, life = 0, value = 0, parts = 1;
    int by = -1, how = -1, length = -1, inLives = -1, loop = -1;
    std::vector<std::uint32_t> range;
};
struct OperatorLayout
{
    std::string group;
    int by = -1;
    std::vector<LayoutRow> rows;
    std::map<std::uint32_t, std::string> values;
    std::map<std::uint32_t, std::vector<std::string>> choices;
    std::optional<CurvePlace> curve;
};
struct SettingsLayout
{
    std::vector<DrivenAttribute> attributes;
    std::map<std::string, OperatorLayout> operators;
    std::string weaponPlace; // where the game's weapons play their fire effects
    std::string error;
};
inline constexpr const char *kSettingGroups[3] = {"Amount", "Look", "Motion"};

std::string layout_key(int group, std::string_view name)
{
    return lower(std::string(ee::kGroupNames[group]) + "/" + std::string(name));
}
const SettingsLayout &settings_layout()
{
    static const SettingsLayout layout = [] {
        SettingsLayout l;
        try
        {
            J j;
            const auto text = read(root() / "modules/ReIgnite/operator_layout.json");
            j.Parse(text.c_str());
            if (j.HasParseError() || !j.IsObject() || !j.HasMember("attributes") || !j["attributes"].IsArray() ||
                !j.HasMember("operators") || !j["operators"].IsObject())
                throw std::runtime_error("The settings layout file is damaged.");
            const auto place = [](const V &v, const char *key) {
                return v.HasMember(key) && v[key].IsInt() ? v[key].GetInt() : -1;
            };
            const auto places = [](const V &v, const char *key) {
                std::vector<std::uint32_t> out;
                if (v.HasMember(key) && v[key].IsArray())
                    for (const auto &x : v[key].GetArray())
                        out.push_back(x.GetUint());
                return out;
            };
            for (const auto &a : j["attributes"].GetArray())
                l.attributes.push_back({a["id"].GetInt(), str(a, "name"), str(a, "group"),
                                        a.HasMember("vector") && a["vector"].GetBool()});
            l.weaponPlace = str(j, "weapon_place");
            const auto &ops = j["operators"];
            for (auto it = ops.MemberBegin(); it != ops.MemberEnd(); ++it)
            {
                const V &v = it->value;
                auto &o = l.operators[lower(it->name.GetString())];
                o.group = str(v, "group");
                o.by = place(v, "by");
                if (v.HasMember("rows"))
                    for (const auto &r : v["rows"].GetArray())
                    {
                        LayoutRow row;
                        row.name = str(r, "name");
                        row.at = places(r, "at");
                        row.curve = r.HasMember("curve") && r["curve"].IsBool() && r["curve"].GetBool();
                        row.drives = place(r, "drives");
                        if (r.HasMember("off"))
                            row.unused = r["off"].GetDouble();
                        if (r.HasMember("unit") && r["unit"].IsObject())
                        {
                            row.unitBy = place(r["unit"], "by");
                            row.unit = str(r["unit"], "on");
                            row.unitOff = str(r["unit"], "off");
                        }
                        else
                            row.unit = str(r, "unit");
                        o.rows.push_back(std::move(row));
                    }
                if (v.HasMember("values"))
                    for (auto x = v["values"].MemberBegin(); x != v["values"].MemberEnd(); ++x)
                        o.values[std::uint32_t(std::stoul(x->name.GetString()))] = x->value.GetString();
                if (v.HasMember("choices"))
                    for (auto x = v["choices"].MemberBegin(); x != v["choices"].MemberEnd(); ++x)
                        for (const auto &name : x->value.GetArray())
                            o.choices[std::uint32_t(std::stoul(x->name.GetString()))].push_back(name.GetString());
                if (v.HasMember("curve"))
                {
                    const V &c = v["curve"];
                    CurvePlace p;
                    p.points = c["points"].GetUint();
                    p.stride = c["stride"].GetUint();
                    p.life = c["life"].GetUint();
                    p.value = c["value"].GetUint();
                    p.parts = std::clamp(c["parts"].GetUint(), 1u, 3u);
                    p.by = place(c, "by");
                    p.how = place(c, "how");
                    p.length = place(c, "length");
                    p.inLives = place(c, "in_lives");
                    p.loop = place(c, "loop");
                    p.range = places(c, "range");
                    o.curve = p;
                }
            }
        }
        catch (const std::exception &e)
        {
            l.error = e.what();
        }
        return l;
    }();
    return layout;
}
const OperatorLayout *layout_of(const EfctOperator &op, int group)
{
    const auto &all = settings_layout().operators;
    const auto it = all.find(layout_key(group, op.name));
    return it == all.end() ? nullptr : &it->second;
}
template <class T> T payload_at(const EfctOperator &op, int at)
{
    T v{};
    if (at >= 0 && std::size_t(at) + sizeof(T) <= op.payload.size())
        std::memcpy(&v, op.payload.data() + at, sizeof(T));
    return v;
}
template <class T> void payload_set(EfctOperator &op, int at, T v)
{
    if (at >= 0 && std::size_t(at) + sizeof(T) <= op.payload.size())
        std::memcpy(op.payload.data() + at, &v, sizeof(T));
}
const DrivenAttribute *attribute_at(const EfctOperator &op, int at)
{
    if (at < 0 || std::size_t(at) + 4 > op.payload.size())
        return nullptr;
    const int id = payload_at<std::int32_t>(op, at);
    for (const auto &a : settings_layout().attributes)
        if (a.id == id)
            return &a;
    return nullptr;
}
// Index in kSettingGroups; -1 when the operator is only in All operators.
int setting_group(const EfctOperator &op, const OperatorLayout &l)
{
    const auto *a = l.by >= 0 ? attribute_at(op, l.by) : nullptr;
    const std::string &name = a ? a->group : l.group;
    for (int i = 0; i < int(std::size(kSettingGroups)); ++i)
        if (name == kSettingGroups[i])
            return i;
    return -1;
}
std::string row_name(const LayoutRow &row, const EfctOperator &op)
{
    std::string out;
    for (std::size_t i = 0; i < row.name.size(); ++i)
    {
        const auto end = row.name[i] == '{' ? row.name.find('}', i) : std::string::npos;
        if (end == std::string::npos)
        {
            out += row.name[i];
            continue;
        }
        const auto *a = attribute_at(op, std::atoi(row.name.c_str() + i + 1));
        out += a ? a->name : "Value";
        i = end;
    }
    return out;
}
std::string row_unit(const LayoutRow &row, const EfctOperator &op)
{
    return row.unitBy < 0 || payload_at<std::uint8_t>(op, row.unitBy) ? row.unit : row.unitOff;
}
const ee::FieldSchema *field_at(const ee::OperatorSchema &s, std::uint32_t offset)
{
    for (const auto &f : s.fields)
        if (!f.in_prefix && f.offset == offset)
            return &f;
    return nullptr;
}
// A name from the format in words: "min_radius" becomes "Min radius".
std::string plain_name(std::string name)
{
    std::replace(name.begin(), name.end(), '_', ' ');
    if (!name.empty())
        name[0] = char(std::toupper(static_cast<unsigned char>(name[0])));
    return name;
}

// ---- curves -------------------------------------------------------------------------------
// Points are kept in a fixed table: the last one with a life above 0 ends the curve, the rest are 0.
struct CurvePoint
{
    float life = 0;
    float value[3]{};
};
bool curve_fits(const EfctOperator &op, const CurvePlace &c)
{
    return c.points && std::size_t(c.points) * c.stride <= op.payload.size() && c.value + c.parts * 4 <= c.stride;
}
std::vector<CurvePoint> curve_points(const EfctOperator &op, const CurvePlace &c)
{
    std::vector<CurvePoint> out;
    if (!curve_fits(op, c))
        return out;
    std::size_t used = 1;
    for (std::uint32_t i = 0; i < c.points; ++i)
    {
        CurvePoint p;
        p.life = payload_at<float>(op, int(i * c.stride + c.life));
        for (std::uint32_t k = 0; k < c.parts; ++k)
            p.value[k] = payload_at<float>(op, int(i * c.stride + c.value + k * 4));
        if (p.life != 0)
            used = i + 1;
        out.push_back(p);
    }
    out.resize(used);
    return out;
}
void set_curve_points(EfctOperator &op, const CurvePlace &c, const std::vector<CurvePoint> &points)
{
    if (!curve_fits(op, c))
        return;
    for (std::uint32_t i = 0; i < c.points; ++i)
    {
        const CurvePoint p = i < points.size() ? points[i] : CurvePoint{};
        payload_set(op, int(i * c.stride + c.life), p.life);
        for (std::uint32_t k = 0; k < c.parts; ++k)
            payload_set(op, int(i * c.stride + c.value + k * 4), p.value[k]);
    }
}
float curve_value(const std::vector<CurvePoint> &points, float life, std::uint32_t part)
{
    if (points.empty())
        return 0;
    if (life <= points.front().life)
        return points.front().value[part];
    for (std::size_t i = 1; i < points.size(); ++i)
        if (life <= points[i].life)
        {
            const auto &a = points[i - 1], &b = points[i];
            const float span = b.life - a.life;
            return span > 0 ? a.value[part] + (b.value[part] - a.value[part]) * (life - a.life) / span : b.value[part];
        }
    return points.back().value[part];
}
// What tells 2 operators of the same type apart: "Opacity over life". Empty when it drives nothing it names.
std::string driven_name(const EfctOperator &op, int group)
{
    const auto *l = layout_of(op, group);
    if (!l)
        return {};
    if (l->curve)
        for (const auto &r : l->rows)
            if (r.curve)
                return row_name(r, op);
    const auto *a = l->by >= 0 ? attribute_at(op, l->by) : nullptr;
    return a ? a->name : std::string();
}

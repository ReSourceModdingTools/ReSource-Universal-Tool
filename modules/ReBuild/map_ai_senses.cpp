#include "map_ai_senses.hpp"
#include "foundation/rb_profile.hpp"
#include "map_ai_settings.hpp"

namespace rsr::map_editor_detail
{
namespace
{
namespace kit = rsr::ui;
namespace profile = rsr::map::rb_profile;

struct StateKeys
{
    std::string name, look, near_h, near_v, far_h, far_v;
};
struct SenseKeys
{
    std::vector<StateKeys> states;
    std::string near_distance, far_distance, vertical_offset, eye_offset, eye_enabled;
    std::vector<std::string> select;                       // entity keys that name the settings, best first
    std::unordered_map<std::string, std::string> defaults; // lower-case settings key -> engine default
    std::string error;
};
const SenseKeys &sense_keys()
{
    static const SenseKeys keys = [] {
        SenseKeys out;
        const auto *senses = rsr::map::rb_profile_json("ai/senses.json");
        const auto *schema = rsr::map::rb_profile_json("ai/schema.json");
        const auto *game = rsr::map::rb_profile_json("rebuild/npc-game-data.json");
        const auto member = [](const rapidjson::Value *v, const char *key) -> const rapidjson::Value * {
            if (!v || !v->IsObject())
                return nullptr;
            const auto it = v->FindMember(key);
            return it == v->MemberEnd() ? nullptr : &it->value;
        };
        const auto *states = member(senses, "states"), *settings = member(schema, "settings");
        const auto *select = member(member(game, "aisettings"), "select_keys");
        if (!states || !states->IsArray() || !settings || !settings->IsArray() || !select || !select->IsArray())
        {
            out.error = "The NPC sense data in foundation/profiles is missing.";
            return out;
        }
        const auto get = [](const rapidjson::Value &v, const char *key) { return std::string(profile::text(v, key)); };
        for (const auto &v : states->GetArray())
            out.states.push_back({get(v, "name"), get(v, "look"), get(v, "near_horizontal"), get(v, "near_vertical"),
                                  get(v, "far_horizontal"), get(v, "far_vertical")});
        out.near_distance = get(*senses, "near_distance");
        out.far_distance = get(*senses, "far_distance");
        out.vertical_offset = get(*senses, "vertical_offset");
        out.eye_offset = get(*senses, "eye_offset");
        out.eye_enabled = get(*senses, "eye_offset_enabled");
        for (const auto &v : select->GetArray())
            out.select.emplace_back(profile::text(v));
        for (const auto &v : settings->GetArray())
            out.defaults.emplace(rsr::lower(get(v, "name")), get(v, "default"));
        return out;
    }();
    return keys;
}

struct SenseView
{
    bool show = true;
    int state = 0;
    double sound_radius = 0, sensitivity = 1;
};
SenseView &view()
{
    static SenseView v;
    return v;
}

// This map's settings changes, for every NPC type at once: the game holds 1 record per type, so a change on 1 NPC
// applies to all NPCs of its type.
struct MapChanges
{
    const Editor *owner = nullptr;
    std::uint64_t revision = ~std::uint64_t{0};
    rsr::map::AiSettingsRequests requests;
    std::string error;
};
const MapChanges &map_changes(const State &s)
{
    static MapChanges c;
    if (c.owner == &s.editor && c.revision == s.editor.revision())
        return c;
    c = {};
    c.owner = &s.editor;
    c.revision = s.editor.revision();
    for (const auto &e : s.editor.document().entities)
        try
        {
            c.requests.collect(e);
        }
        catch (const std::exception &error)
        {
            if (c.error.empty())
                c.error = error.what();
        }
    return c;
}

struct Sight
{
    std::string profile;
    double look = 0, near_h = 0, near_v = 0, far_h = 0, far_v = 0, near_distance = 0, far_distance = 0, pitch = 0;
    std::optional<Vec3> eye; // model space
    bool map_change = false; // 1 or more values come from this map
};
double number_or(const std::string &text, double fallback)
{
    double v = fallback;
    const auto first = text.find_first_not_of(" \t");
    if (first == std::string::npos)
        return fallback;
    const auto r = std::from_chars(text.data() + first, text.data() + text.size(), v);
    return r.ec == std::errc{} && std::isfinite(v) ? v : fallback;
}
// The settings an NPC entity uses: the name its keys give, else its class. Empty when the game has none for it.
std::string settings_name(const rsr::map::NpcGameData &data, const Entity &e)
{
    const auto known = [&](const std::string &name) -> std::string {
        for (const auto &row : data.settings)
            if (rsr::lower(row.name) == rsr::lower(name))
                return row.name;
        return {};
    };
    for (const auto &key : sense_keys().select)
        if (const std::string value(e.property(key)); !value.empty())
            return known(value);
    const std::string classname(e.property("classname"));
    if (classname.empty())
        return {};
    if (auto own = known(classname); !own.empty())
        return own;
    for (const auto &row : data.settings)
        if (rsr::lower(row.classname) == rsr::lower(classname))
            return row.name;
    return {};
}
std::optional<Sight> sight_of(const State &s, const Entity &e)
{
    const auto &keys = sense_keys();
    const auto data = rsr::map::npc_game_data();
    if (!data || !data->value || !keys.error.empty() || keys.states.empty())
        return std::nullopt;
    Sight out;
    out.profile = settings_name(*data, e);
    if (out.profile.empty())
        return std::nullopt;
    const auto &changes = map_changes(s).requests.profiles();
    const auto change = changes.find(rsr::lower(out.profile));
    const auto &preview = ai_settings_preview();
    const bool previewed = !preview.profile.empty() && rsr::lower(preview.profile) == rsr::lower(out.profile);
    const auto value = [&](const std::string &key) -> std::string {
        const auto low = rsr::lower(key);
        if (previewed)
            if (const auto it = preview.edits.find(low); it != preview.edits.end())
                return it->second;
        if (change != changes.end())
            if (const auto it = change->second.keys.find(low); it != change->second.keys.end())
            {
                out.map_change = true;
                return it->second.value;
            }
        if (previewed)
            if (const auto it = preview.mod.find(low); it != preview.mod.end())
                return it->second;
        if (auto text = data->value(out.profile, key); !text.empty())
            return text;
        const auto it = keys.defaults.find(low);
        return it == keys.defaults.end() ? std::string{} : it->second;
    };
    const auto &names = keys.states[std::size_t(std::clamp(view().state, 0, int(keys.states.size()) - 1))];
    out.look = number_or(value(names.look), 0);
    out.near_h = number_or(value(names.near_h), 0);
    out.near_v = number_or(value(names.near_v), 0);
    out.far_h = number_or(value(names.far_h), 0);
    out.far_v = number_or(value(names.far_v), 0);
    out.near_distance = number_or(value(keys.near_distance), 0);
    out.far_distance = number_or(value(keys.far_distance), 0);
    out.pitch = number_or(value(keys.vertical_offset), 0);
    if (number_or(value(keys.eye_enabled), 0) != 0)
    {
        Vec3 offset{};
        if (placement::read3(value(keys.eye_offset), offset))
            out.eye = offset;
    }
    if (!out.eye)
        if (const auto model = placement::entity_model(e); model && model->eye_position)
            out.eye = Vec3{(*model->eye_position)[0], (*model->eye_position)[1], (*model->eye_position)[2]};
    return out;
}

constexpr double radians = 3.14159265358979323846 / 180;
struct Painter
{
    const State &s;
    ImDrawList *draw;
    ImVec2 origin, size;
    void line(Vec3 a, Vec3 b, ImU32 color, float width) const
    {
        const double za = dot(a - s.camera.eye, s.camera.forward()), zb = dot(b - s.camera.eye, s.camera.forward());
        ImVec2 x, y;
        if (clip_to_near(a, b, za, zb, s.camera.near_plane) && project(s.camera, a, origin, size, x) &&
            project(s.camera, b, origin, size, y))
            draw->AddLine(x, y, color, width);
    }
    template <class Point> void curve(int steps, ImU32 color, float width, Point &&point) const
    {
        Vec3 last = point(0.);
        for (int i = 1; i <= steps; ++i)
        {
            const Vec3 next = point(double(i) / steps);
            line(last, next, color, width);
            last = next;
        }
    }
};
constexpr int curve_steps = 48; // smoothness of a drawn curve only

void draw_sight(const Painter &p, const placement::ModelFrame &frame, const Sight &sight)
{
    const Vec3 eye =
        sight.eye ? frame({float(sight.eye->x), float(sight.eye->y), float(sight.eye->z)}) : frame.origin;
    // Horizontal and vertical angles from straight ahead, in degrees.
    const auto direction = [&](double yaw, double pitch) {
        yaw *= radians;
        pitch *= radians;
        return frame.axes[0] * (std::cos(pitch) * std::cos(yaw)) + frame.axes[1] * (std::cos(pitch) * std::sin(yaw)) +
               frame.axes[2] * std::sin(pitch);
    };
    // Near values up to the near distance, far values from the far distance; the width blends between them, the
    // height changes at the near distance (the comments of the game's own settings files).
    const auto half_width = [&](double distance) {
        const double span = sight.far_distance - sight.near_distance;
        const double t = span > 0 ? std::clamp((distance - sight.near_distance) / span, 0., 1.)
                                  : double(distance > sight.near_distance);
        return (sight.near_h + (sight.far_h - sight.near_h) * t) / 2;
    };
    const auto half_height = [&](double distance) {
        return (distance <= sight.near_distance ? sight.near_v : sight.far_v) / 2;
    };
    const ImU32 strong = kit::tone_color(kit::Tone::Accent), soft = kit::with_alpha(strong, .45f);
    for (const double side : {-1., 1.})
    {
        p.curve(curve_steps, strong, 2, [&](double t) {
            const double d = sight.look * t;
            return eye + direction(side * half_width(d), sight.pitch) * d;
        });
        p.curve(curve_steps, soft, 1, [&](double t) {
            const double d = sight.look * t;
            return eye + direction(0, sight.pitch + side * half_height(d)) * d;
        });
    }
    const auto arc = [&](double d, ImU32 color, float width) {
        if (d <= 0 || d > sight.look)
            return;
        p.curve(curve_steps, color, width, [&](double t) {
            return eye + direction((t * 2 - 1) * half_width(d), sight.pitch) * d;
        });
    };
    arc(sight.near_distance, soft, 1);
    arc(sight.far_distance, soft, 1);
    arc(sight.look, strong, 2);
    p.curve(curve_steps, soft, 1, [&](double t) {
        return eye + direction(0, sight.pitch + (t * 2 - 1) * half_height(sight.look)) * sight.look;
    });
}
void draw_hearing(const Painter &p, Vec3 center, double radius)
{
    const ImU32 color = kit::with_alpha(kit::tone_color(kit::Tone::Ok), .8f);
    p.curve(curve_steps * 2, color, 1.5f, [&](double t) {
        const double a = t * 360 * radians;
        return center + Vec3{std::cos(a) * radius, std::sin(a) * radius, 0};
    });
}
} // namespace

std::string ai_settings_name(const Entity &e)
{
    const auto data = rsr::map::npc_game_data();
    return data && sense_keys().error.empty() ? settings_name(*data, e) : std::string{};
}
AiSettingsPreview &ai_settings_preview()
{
    static AiSettingsPreview preview;
    return preview;
}

void draw_ai_senses_overlay(const State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    if (!view().show)
        return;
    const Painter painter{s, draw, origin, size};
    for (const auto id : s.editor.selection())
    {
        const auto &entities = s.editor.document().entities;
        const auto e = std::find_if(entities.begin(), entities.end(), [&](const auto &row) { return row.id == id; });
        if (e == entities.end())
            continue;
        const auto sight = sight_of(s, *e);
        if (!sight)
            continue;
        const auto frame = placement::model_frame(*e);
        draw_sight(painter, frame, *sight);
        if (view().sound_radius > 0)
            draw_hearing(painter, frame.origin, view().sound_radius * view().sensitivity);
    }
}

void draw_ai_senses_panel(const State &s, ObjectId id)
{
    namespace tk = tool_kit;
    const auto &entities = s.editor.document().entities;
    const auto e = std::find_if(entities.begin(), entities.end(), [&](const auto &row) { return row.id == id; });
    if (e == entities.end())
        return;
    const auto &keys = sense_keys();
    const auto sight = sight_of(s, *e);
    if (!sight)
    {
        if (!keys.error.empty())
            tk::hint(keys.error.c_str());
        return;
    }
    auto &v = view();
    ImGui::PushID("ai-senses");
    if (kit::section_header("Sight and hearing"))
    {
        tk::toggle("Show in the viewport", v.show);
        std::vector<const char *> labels;
        for (const auto &row : keys.states)
            labels.push_back(row.name.c_str());
        kit::segmented("##state", &v.state, labels.data(), int(labels.size()));
        const auto row = [](const char *label, const char *format, auto... values) {
            kit::prop_label(label);
            ImGui::Text(format, values...);
        };
        row("Settings", "%s%s", sight->profile.c_str(), sight->map_change ? " with changes for this map" : "");
        row("Sees up to", "%.0f units", sight->look);
        row("Width", "%.0f to %.0f degrees", sight->near_h, sight->far_h);
        row("Height", "%.0f to %.0f degrees", sight->near_v, sight->far_v);
        row("Narrows from", "%.0f to %.0f units", sight->near_distance, sight->far_distance);
        if (!sight->eye)
            tk::hint("The eye height of this model is not known, so the cone starts at the NPC's origin.");
        if (const auto &error = map_changes(s).error; !error.empty())
            tk::hint(error.c_str());
        tk::value("Sound radius", "##sound", v.sound_radius, 8, 0, std::numeric_limits<double>::max(), "%.0f u",
                  "Radius of the AI sound a script or weapon makes. 0 hides the ring.");
        if (v.sound_radius > 0)
        {
            tk::value("Sensitivity", "##sensitivity", v.sensitivity, .01, 0, std::numeric_limits<double>::max(), "%.2f",
                      "Only a script can change it, with SetHearingSensitivity. Type the value your script sets.");
            tk::hint("An NPC has no hearing range of its own. It hears a sound when it is closer than the sound's "
                     "radius times its sensitivity.");
        }
    }
    ImGui::PopID();
}
} // namespace rsr::map_editor_detail

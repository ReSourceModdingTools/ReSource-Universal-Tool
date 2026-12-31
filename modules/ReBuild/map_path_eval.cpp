#include "formats/map_path_eval.hpp"
#include "formats/map_annotations.hpp"
#include "foundation/rb_profile.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <numbers>
#include <set>
#include <tuple>

namespace rsr::map::path
{
namespace
{
constexpr double radians = std::numbers::pi / 180.0;

using Matrix = std::array<Vec3, 3>; // columns: forward, left, up

Matrix matrix(Vec3 angles)
{
    Vec3 f, r, u;
    angle_vectors(angles, f, r, u);
    return {f, r * -1.0, u};
}
Vec3 turn(const Matrix &m, Vec3 v) { return m[0] * v.x + m[1] * v.y + m[2] * v.z; }
Vec3 turn_back(const Matrix &m, Vec3 v) { return {dot(m[0], v), dot(m[1], v), dot(m[2], v)}; }
Matrix combine(const Matrix &a, const Matrix &b) { return {turn(a, b[0]), turn(a, b[1]), turn(a, b[2])}; }
// a * inverse(b)
Matrix difference(const Matrix &a, const Matrix &b)
{
    Matrix out;
    const std::array<Vec3, 3> axes{Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}};
    for (std::size_t i = 0; i < 3; ++i)
        out[i] = turn(a, turn_back(b, axes[i]));
    return out;
}
Vec3 matrix_angles(const Matrix &m)
{
    const double flat = std::hypot(m[0].x, m[0].y);
    const double pitch = std::atan2(-m[0].z, flat) / radians;
    if (flat > 0.001)
        return {pitch, std::atan2(m[0].y, m[0].x) / radians, std::atan2(m[1].z, m[2].z) / radians};
    return {pitch, std::atan2(-m[1].x, m[1].y) / radians, 0};
}
double short_way(double degrees)
{
    const double d = std::remainder(degrees, 360.0);
    return d;
}
Vec3 turned(Vec3 a, Vec3 b, double f)
{
    return {a.x + short_way(b.x - a.x) * f, a.y + short_way(b.y - a.y) * f, a.z + short_way(b.z - a.z) * f};
}
bool finite(Vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

Vec3 read_vector(std::string_view text)
{
    double v[3]{};
    const char *p = text.data(), *end = p + text.size();
    for (double &x : v)
    {
        while (p != end && (*p == ' ' || *p == '\t'))
            ++p;
        const auto [next, error] = std::from_chars(p, end, x);
        if (error != std::errc{} || !std::isfinite(x))
            return {};
        p = next;
    }
    return {v[0], v[1], v[2]};
}
std::string lower(std::string text)
{
    for (char &c : text)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}
// Values of link_to_guid_<n> in the order of n.
std::vector<std::string> guid_links(const Properties &properties)
{
    constexpr std::string_view prefix = "link_to_guid_";
    std::vector<std::pair<unsigned long long, std::string>> found;
    for (const auto &[k, v] : properties)
        if (k.starts_with(prefix) && !v.empty())
        {
            unsigned long long n = 0;
            const auto [end, error] = std::from_chars(k.data() + prefix.size(), k.data() + k.size(), n);
            if (error == std::errc{} && end == k.data() + k.size())
                found.emplace_back(n, lower(v));
        }
    std::stable_sort(found.begin(), found.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    std::vector<std::string> out;
    for (auto &x : found)
        out.push_back(std::move(x.second));
    return out;
}
Properties read_pairs(const rapidjson::Value *v)
{
    Properties out;
    if (v && v->IsObject())
        for (const auto &m : v->GetObject())
            if (m.value.IsString())
                out.emplace_back(m.name.GetString(), m.value.GetString());
    return out;
}
bool flag(const rapidjson::Value &v, const char *key)
{
    const auto *m = rb_profile::member(&v, key);
    return m && m->IsBool() && m->GetBool();
}
Catalog read_catalog()
{
    Catalog c;
    const auto *root = rb_profile_json("rebuild/path-followers.json");
    if (!root || rb_profile::text(*root, "schema") != "resource-path-followers-v1")
        return c;
    if (const auto *l = rb_profile::member(root, "limits"))
    {
        const auto get = [&](const char *key) { return rb_profile::real(*l, key, 0); };
        c.limits = {get("position"),        get("train_sample_spacing"), get("train_samples"),
                    get("roll_scale"),      get("train_stop_speed"),     get("train_stop_time"),
                    get("physics_think"),   get("physics_blend"),        get("arc_least_length"),
                    get("arc_least_dot"),   get("path_ease"),            get("rotate_ease"),
                    get("server_tick"),     get("seesaw_sink"),          get("seesaw_reach")};
    }
    if (const auto *keys = rb_profile::member(root, "keys"); keys && keys->IsObject())
        for (const auto &m : keys->GetObject())
        {
            KeyInfo k;
            k.id = m.name.GetString();
            k.key = rb_profile::text(m.value, "key", k.id);
            k.label = rb_profile::text(m.value, "label", k.key);
            k.tip = rb_profile::text(m.value, "tip");
            k.unit = rb_profile::text(m.value, "unit");
            k.type = rb_profile::text(m.value, "type", "text");
            k.fallback = rb_profile::text(m.value, "default");
            k.on = rb_profile::text(m.value, "on", "1");
            k.more = flag(m.value, "more");
            if (rb_profile::member(&m.value, "above"))
                k.above = rb_profile::real(m.value, "above", 0);
            if (rb_profile::member(&m.value, "from"))
                k.from = rb_profile::real(m.value, "from", 0);
            if (const auto *choices = rb_profile::member(&m.value, "choices"); choices && choices->IsArray())
                for (const auto &row : choices->GetArray())
                    if (row.IsArray() && row.Size() == 2)
                        k.choices.emplace_back(std::string(rb_profile::text(row[0])),
                                               std::string(rb_profile::text(row[1])));
            c.keys.push_back(std::move(k));
        }
    if (const auto *nodes = rb_profile::member(root, "nodes"); nodes && nodes->IsArray())
        for (const auto &v : nodes->GetArray())
        {
            NodeType n;
            n.id = rb_profile::text(v, "id");
            n.label = rb_profile::text(v, "label");
            n.classname = rb_profile::text(v, "classname");
            n.editorclass = rb_profile::text(v, "editorclass");
            n.by_target = rb_profile::text(v, "link") == "target";
            n.first_link_only = flag(v, "first_link_only");
            n.write = read_pairs(rb_profile::member(&v, "write"));
            c.nodes.push_back(std::move(n));
        }
    const std::pair<std::string_view, Motion> motions[]{{"mover", Motion::Mover},   {"physics", Motion::Physics},
                                                        {"train", Motion::Train},   {"air", Motion::Air},
                                                        {"rotate", Motion::Rotate}, {"seesaw", Motion::Seesaw},
                                                        {"camera", Motion::Camera}};
    c.carrier = read_pairs(rb_profile::member(root, "carrier"));
    if (const auto *followers = rb_profile::member(root, "followers"); followers && followers->IsArray())
        for (const auto &v : followers->GetArray())
        {
            FollowerType f;
            f.id = rb_profile::text(v, "id");
            f.label = rb_profile::text(v, "label");
            f.about = rb_profile::text(v, "about");
            if (const auto *picture = rb_profile::member(&v, "picture"); picture && picture->IsArray())
                for (const auto &row : picture->GetArray())
                {
                    if (!row.IsArray() || row.Empty())
                        continue;
                    PictureStroke stroke{std::string(rb_profile::text(row[0])), {}};
                    for (rapidjson::SizeType i = 1; i < row.Size(); ++i)
                        if (row[i].IsNumber())
                            stroke.points.push_back(row[i].GetFloat());
                    f.picture.push_back(std::move(stroke));
                }
            f.editorclass = rb_profile::text(v, "editorclass");
            f.untested = rb_profile::text(v, "untested");
            f.runtime = rb_profile::text(v, "runtime");
            f.children = rb_profile::text(v, "children");
            f.children_key = rb_profile::text(v, "children_key");
            const auto list = [&](const char *key) { return rb_profile::strings(rb_profile::member(&v, key)); };
            f.classes = list("classes");
            f.child_classes = list("child_classes");
            f.car_classes = list("car_classes");
            f.keys = list("keys");
            f.node_keys = list("node_keys");
            f.car_keys = list("car_keys");
            f.when = read_pairs(rb_profile::member(&v, "when"));
            f.write = read_pairs(rb_profile::member(&v, "write"));
            f.without_editorclass = flag(v, "without_editorclass");
            f.fallback_node = flag(v, "fallback_node");
            f.needs_model = flag(v, "needs_model");
            f.trigger = flag(v, "trigger");
            f.attach_children = flag(v, "attach_children");
            f.bodiless = flag(v, "bodiless");
            f.path_optional = flag(v, "path_optional");
            f.node = c.node(rb_profile::text(v, "node"));
            const auto motion = rb_profile::text(v, "motion");
            const auto it = std::find_if(std::begin(motions), std::end(motions),
                                         [&](const auto &m) { return m.first == motion; });
            if (it == std::end(motions))
                continue;
            f.motion = it->second;
            c.followers.push_back(std::move(f));
        }
    return c;
}
bool holds(const std::vector<std::string> &list, std::string_view text)
{
    return std::find(list.begin(), list.end(), text) != list.end();
}
bool matches(const Properties &when, const Properties &properties)
{
    return std::all_of(when.begin(), when.end(),
                       [&](const auto &kv) { return value(properties, kv.first) == kv.second; });
}

// The point halfway along the shortest line between two segments, as GetClosestPointToLineSegments.
Vec3 between_segments(Vec3 p1, Vec3 q1, Vec3 p2, Vec3 q2)
{
    const Vec3 d1 = q1 - p1, d2 = q2 - p2, r = p1 - p2;
    const double a = dot(d1, d1), e = dot(d2, d2), f = dot(d2, r);
    double s = 0, t = 0;
    if (a > 0 && e > 0)
    {
        const double b = dot(d1, d2), c = dot(d1, r), denominator = a * e - b * b;
        if (denominator > 1e-12 * a * e)
            s = std::clamp((b * f - c * e) / denominator, 0.0, 1.0);
        t = (b * s + f) / e;
        if (t < 0)
        {
            t = 0;
            s = std::clamp(-c / a, 0.0, 1.0);
        }
        else if (t > 1)
        {
            t = 1;
            s = std::clamp((b - c) / a, 0.0, 1.0);
        }
    }
    return ((p1 + d1 * s) + (p2 + d2 * t)) * 0.5;
}
double angle_change(Vec3 a, Vec3 b)
{
    Vec3 fa, fb, r, u;
    angle_vectors(a, fa, r, u);
    angle_vectors(b, fb, r, u);
    return std::acos(std::clamp(dot(fa, fb), -1.0, 1.0)) / radians;
}
Vec3 turn_anchor(const Node &from, const Node &to)
{
    Vec3 f, r1, u1, r2, u2;
    angle_vectors(from.angles, f, r1, u1);
    angle_vectors(to.angles, f, r2, u2);
    const bool vertical = from.origin.z != to.origin.z;
    // The stock script measures the turn with acos, which is never negative, so the side is always this one.
    const Vec3 s1 = (vertical ? u1 : r1) * -1.0, s2 = (vertical ? u2 : r2) * -1.0;
    const double d = length(to.origin - from.origin);
    return between_segments(from.origin, from.origin + s1 * d, to.origin, to.origin + s2 * d);
}
Vec3 arc_point(const Leg &leg, double f)
{
    const auto spin = difference(matrix(turned(leg.from_angles, leg.b_angles, f)), matrix(leg.from_angles));
    return leg.anchor + turn(spin, leg.a - leg.anchor);
}
// a_angles are the angles of the mover, from_angles those of the node it leaves; the two differ after a turn that
// did not end on its node.
Vec3 arc_angles(const Leg &leg, double f)
{
    const auto spin = difference(matrix(turned(leg.from_angles, leg.b_angles, f)), matrix(leg.from_angles));
    return matrix_angles(combine(spin, matrix(leg.a_angles)));
}
double polyline(const std::vector<Vec3> &points)
{
    double sum = 0;
    for (std::size_t i = 1; i < points.size(); ++i)
        sum += length(points[i] - points[i - 1]);
    return sum;
}
std::string whole(double v) { return std::to_string(static_cast<long long>(std::llround(v))); }

int choose(const PathGraph &graph, const std::vector<int> &options, ObjectId at, const Follower &follower,
           const Choices &choices)
{
    if (options.empty())
        return -1;
    if (const auto it = choices.find(at); it != choices.end())
        for (const int n : options)
            if (graph.nodes[std::size_t(n)].id == it->second)
                return n;
    // The stock script keeps the last node that names the mover. The first node is always random.
    const auto name = value(follower.properties, "targetname");
    int named = -1;
    if (at && !name.empty())
        for (const int n : options)
            if (value(graph.nodes[std::size_t(n)].properties, "script_noteworthy") == name)
                named = n;
    return named >= 0 ? named : options.front();
}

struct Planner
{
    const PathGraph &graph;
    const Follower &me;
    const FollowerType &type;
    const Choices &choices;
    PathPlan &plan;
    double time{}, travelled{};

    void issue(ObjectId id, bool error, std::string text)
    {
        for (const auto &x : plan.issues)
            if (x.entity == id && x.text == text)
                return;
        plan.issues.push_back({id, error, std::move(text)});
    }
    void push(Leg leg)
    {
        leg.start = time;
        leg.distance = travelled;
        time += leg.duration;
        travelled += leg.length;
        plan.legs.push_back(std::move(leg));
    }
    void wait(double seconds, int node, Vec3 at, Vec3 angles)
    {
        if (seconds <= 0)
            return;
        Leg w;
        w.kind = LegKind::Wait;
        w.from = w.to = node;
        w.duration = seconds;
        w.a = w.b = at;
        w.a_angles = w.b_angles = angles;
        push(std::move(w));
    }
    void arrived(int node)
    {
        for (const auto &a : plan.arrivals)
            if (a.node == node)
                return;
        plan.arrivals.push_back({node, time});
    }
    std::vector<int> reachable() const
    {
        std::vector<int> found = me.first;
        std::set<int> seen(found.begin(), found.end());
        for (std::size_t i = 0; i < found.size(); ++i)
            for (const int n : graph.nodes[std::size_t(found[i])].next)
                if (seen.insert(n).second)
                    found.push_back(n);
        return found;
    }
    // Values outside what the engine or the script accepts, for every key this kind of follower reads.
    void check_keys(ObjectId id, const Properties &properties, const std::vector<std::string> &keys)
    {
        for (const auto &key : keys)
        {
            const auto *info = catalog().key(key);
            if (!info || info->type != "number" || value(properties, info->key).empty())
                continue;
            const auto v = number(properties, info->key);
            if (!v)
                issue(id, true, info->label + " is not a number");
            else if (info->above && *v <= *info->above)
                issue(id, true, info->label + " must be more than " + whole(*info->above));
            else if (info->from && *v < *info->from)
                issue(id, true, info->label + " must be " + whole(*info->from) + " or more");
        }
    }
    void check()
    {
        const auto &limits = catalog().limits;
        check_keys(me.id, me.properties, type.keys);
        const auto nodes = reachable();
        bool ends = false, branches = false;
        for (const int i : nodes)
        {
            const auto &n = graph.nodes[std::size_t(i)];
            check_keys(n.id, n.properties, type.node_keys);
            if (!finite(n.origin) || std::max({std::abs(n.origin.x), std::abs(n.origin.y), std::abs(n.origin.z)}) >
                                         limits.position)
                issue(n.id, true, "Outside the world. The game refuses to move here.");
            ends |= n.next.empty();
            branches |= n.next.size() > 1;
            if (graph.nodes[std::size_t(i)].next.size() > 1 && catalog().nodes[std::size_t(n.type)].first_link_only)
                issue(n.id, false, "Only the first link is used here");
        }
        if (type.motion == Motion::Mover)
            for (const int i : nodes)
            {
                const auto &n = graph.nodes[std::size_t(i)];
                const auto ease = value(n.properties, "ease_to_node");
                if (enabled(n.properties, "teleport_to_node") && !ease.empty() && ease != "0")
                    issue(n.id, true, "Jumps here at once, so it cannot also slow down on arrival");
            }
        if (branches && ends && !catalog().nodes[std::size_t(type.node)].first_link_only)
        {
            // A branch that ends while another goes on for ever: the mover stops there one day.
            for (const int i : nodes)
                if (graph.nodes[std::size_t(i)].next.empty())
                    issue(graph.nodes[std::size_t(i)].id, false, "Path ends here. A mover that takes this branch stays.");
        }
        if (value(type.write, "SpawnAsPhysicsMover") == "0")
        {
            const auto physics = value(me.properties, "SpawnAsPhysicsMover");
            if (physics.empty() || physics != "0")
                issue(me.id, false, "Still set up as a physics mover. Set SpawnAsPhysicsMover to 0 or it may not move.");
        }
    }

    void mover()
    {
        const auto &limits = catalog().limits;
        Vec3 at = me.origin, angles = me.angles;
        double speed = setting(me.properties, "path_speed");
        if (speed <= 0)
        {
            issue(me.id, true, "Needs a speed");
            return;
        }
        wait(setting(me.properties, "start_delay"), -1, at, angles);
        int node = choose(graph, me.first, 0, me, choices), last = -1;
        if (node < 0)
            return;
        bool ease_out = enabled(graph.nodes[std::size_t(node)].properties, "ease_from_node"), ease_in = false;
        // After an arrival everything that follows depends on the node, the speed and the place. The same three
        // again means the path repeats.
        std::map<std::tuple<int, double, double, double, double>, double> seen;
        while (node >= 0)
        {
            const auto &to = graph.nodes[std::size_t(node)];
            const Node *from = last < 0 ? nullptr : &graph.nodes[std::size_t(last)];
            const double distance = length(to.origin - at);
            const bool jump = enabled(to.properties, "teleport_to_node");
            const double turn_time = from ? number(from->properties, "circular_rotation_time").value_or(0) : 0;
            Leg leg;
            leg.from = last;
            leg.to = node;
            leg.a = at;
            leg.a_angles = angles;
            leg.b = to.origin;
            leg.b_angles = to.angles;
            constexpr double same_place = 1e-6;
            if (distance > same_place && !jump)
            {
                ease_in = enabled(to.properties, "ease_to_node");
                const double change = from ? angle_change(from->angles, to.angles) : 0;
                if (from && enabled(from->properties, "perfect_circular_rotation") && change != 0)
                {
                    leg.kind = LegKind::Arc;
                    leg.from_angles = from->angles;
                    leg.anchor = turn_anchor(*from, to);
                    leg.length = 2 * std::numbers::pi * length(leg.anchor - from->origin) * change / 360.0;
                    leg.duration = leg.length / speed;
                    leg.b = arc_point(leg, 1);
                    if (length(leg.b - to.origin) > std::max(1.0, distance * 0.01))
                        issue(from->id, true,
                              "The round turn ends " + whole(length(leg.b - to.origin)) +
                                  " units away from the next node. The game only makes left turns, or turns "
                                  "downwards; both arrows must point along the turn.");
                }
                else
                {
                    leg.length = distance;
                    leg.duration = distance / speed;
                    leg.ease_in = ease_out ? leg.duration * limits.path_ease : 0;
                    leg.ease_out = ease_in ? leg.duration * limits.path_ease : 0;
                }
            }
            else if (distance <= same_place && !jump && turn_time > 0)
            {
                leg.kind = LegKind::Turn;
                leg.duration = turn_time;
                leg.ease_in = ease_out ? turn_time * limits.path_ease : 0;
                leg.ease_out = ease_in ? turn_time * limits.path_ease : 0;
            }
            else
                leg.kind = LegKind::Teleport;
            at = leg.b;
            angles = leg.kind == LegKind::Arc ? arc_angles(leg, 1) : to.angles;
            push(std::move(leg));
            arrived(node);
            const auto key = std::tuple(node, speed, at.x, at.y, at.z);
            if (const auto it = seen.find(key); it != seen.end())
            {
                plan.loop_start = it->second;
                break;
            }
            seen.emplace(key, time);
            wait(number(to.properties, "path_wait").value_or(0), node, at, angles);
            ease_out = enabled(to.properties, "ease_from_node");
            const int next = choose(graph, to.next, to.id, me, choices);
            if (next >= 0)
                if (const auto s = number(to.properties, "path_speed"))
                {
                    if (*s <= 0)
                        break; // reported by check()
                    speed = *s;
                }
            last = node;
            node = next;
        }
        if (plan.loop_start && time - *plan.loop_start <= 0)
        {
            issue(me.id, true, "The loop takes no time, which would freeze the server. Add a wait or a real move.");
            plan.loop_start.reset();
        }
        plan.playable = true;
    }

    // A camera on rails, played by the map script on each client. It passes its nodes in a smooth curve and only stands
    // still where it waits, jumps or ends.
    void camera()
    {
        struct Stop
        {
            int node{-1};
            Vec3 at{}, angles{};
            double way{}, wait{}; // seconds to get here from the stop before, seconds to stand here
            bool cut{};           // appears here
        };
        std::vector<Stop> stops{{-1, me.origin, me.angles, 0, std::max(setting(me.properties, "start_delay"), 0.0), true}};
        double speed = setting(me.properties, "path_speed");
        plan.face_motion = enabled(me.properties, "rb_path_face");
        if (!me.first.empty() && speed <= 0)
        {
            issue(me.id, true, "Needs a speed");
            return;
        }
        std::optional<std::size_t> loop;
        std::map<std::pair<int, double>, std::size_t> seen; // node and speed on arrival decide everything after it
        for (int node = choose(graph, me.first, 0, me, choices); node >= 0 && !loop;)
        {
            const auto &to = graph.nodes[std::size_t(node)];
            const auto &before = stops.back();
            const double distance = length(to.origin - before.at);
            Stop stop{node, to.origin, to.angles};
            stop.wait = std::max(number(to.properties, "path_wait").value_or(0), 0.0);
            if (!enabled(to.properties, "teleport_to_node"))
                stop.way = distance > 0 ? distance / speed
                           : before.node >= 0
                               ? number(graph.nodes[std::size_t(before.node)].properties, "circular_rotation_time").value_or(0)
                               : 0;
            stop.cut = !(stop.way > 0);
            stops.push_back(stop);
            if (const auto [it, added] = seen.emplace(std::pair(node, speed), stops.size() - 1); !added)
                loop = it->second;
            if (const auto s = number(to.properties, "path_speed"))
            {
                if (*s <= 0)
                    return; // reported by check()
                speed = *s;
            }
            node = choose(graph, to.next, to.id, me, choices);
        }
        const std::size_t last = stops.size() - 1;
        // Angles count on over a full turn, so each leg turns the short way.
        const auto turned_by = [&](std::size_t i) {
            const auto from = stops[i - 1].angles, to = stops[i].angles;
            return Vec3{short_way(to.x - from.x), short_way(to.y - from.y), short_way(to.z - from.z)};
        };
        // Speed while passing a stop: from the stop before it to the one after it. In a loop the stop where it closes
        // has the same speed both times.
        const auto passing = [&](std::size_t i, Vec3 &moves, Vec3 &turns) {
            const bool joint = loop && (i == *loop || i == last);
            const std::size_t in = joint ? last : i, out = joint ? *loop + 1 : i + 1;
            if (in == 0 || out > last || stops[i].wait > 0 || stops[in].cut || stops[out].cut)
                return;
            const double span = 1 / (stops[in].way + stops[out].way);
            const Vec3 came = stops[in].at - stops[in - 1].at, leaves = stops[out].at - stops[out - 1].at;
            if (length(came) > 0 && length(leaves) > 0) // otherwise it turns in place here
                moves = (came + leaves) * span;
            turns = (turned_by(in) + turned_by(out)) * span;
        };
        for (std::size_t i = 0; i <= last; ++i)
        {
            const auto &stop = stops[i];
            if (i > 0)
            {
                const auto &before = stops[i - 1];
                Leg leg;
                leg.kind = stop.cut ? LegKind::Teleport : LegKind::Spline;
                leg.from = before.node;
                leg.to = stop.node;
                leg.duration = stop.cut ? 0 : stop.way;
                leg.a = before.at;
                leg.b = stop.at;
                leg.a_angles = before.angles;
                leg.b_angles = stop.cut ? stop.angles : before.angles + turned_by(i);
                if (!stop.cut)
                {
                    passing(i - 1, leg.a_speed, leg.a_turn);
                    passing(i, leg.b_speed, leg.b_turn);
                    leg.length = length(stop.at - before.at) > 0 ? polyline(leg_points(leg)) : 0;
                }
                push(std::move(leg));
                arrived(stop.node);
                if (loop && i == *loop)
                    plan.loop_start = time;
            }
            if (i < last || !loop)
                wait(stop.wait, stop.node, stop.at, stop.angles);
        }
        if (plan.loop_start && time - *plan.loop_start <= 0)
            plan.loop_start.reset(); // nothing but jumps: it stays where they end
        if (plan.face_motion)
            face_ways();
        plan.playable = time > 0;
        if (value(me.properties, "rb_camera_play") == "spawn" && time <= 0)
            issue(me.id, true, "Stands still, so players see it for 0 seconds. Set Start after, or give it a path.");
        // A blur range needs both ends in order; the engine divides by their distance.
        std::set<ObjectId> checked;
        for (const auto &stop : stops)
        {
            const auto &properties = stop.node < 0 ? me.properties : graph.nodes[std::size_t(stop.node)].properties;
            const auto id = stop.node < 0 ? me.id : graph.nodes[std::size_t(stop.node)].id;
            if (!checked.insert(id).second)
                continue;
            for (const auto &[from, to, name] : {std::tuple{"rb_camera_near_start", "rb_camera_near_end", "Close blur"},
                                                 std::tuple{"rb_camera_far_start", "rb_camera_far_end", "Far blur"}})
            {
                const auto a = number(properties, from), b = number(properties, to);
                if (a.has_value() != b.has_value())
                    issue(id, true, std::string(name) + " needs both distances");
                else if (a && *b <= *a)
                    issue(id, true, std::string(name) + " must end further away than it starts");
            }
        }
    }
    // Angles of a camera that looks where it goes: while it stands still it turns from the way it came to the way it
    // leaves.
    void face_ways()
    {
        const auto way = [](const Leg &leg, double f) {
            return direction_angles(spline_speed(leg.a, leg.b, leg.a_speed, leg.b_speed, leg.duration, f));
        };
        const auto moves = [](const Leg &leg) { return leg.kind == LegKind::Spline && leg.length > 0; };
        for (std::size_t i = 0; i < plan.legs.size(); ++i)
        {
            auto &leg = plan.legs[i];
            if (moves(leg))
                continue;
            std::optional<Vec3> came, leaves;
            for (std::size_t k = i; k-- > 0 && plan.legs[k].kind != LegKind::Teleport && !came;)
                if (moves(plan.legs[k]))
                    came = way(plan.legs[k], 1 - spline_edge);
            for (std::size_t k = i + 1; k < plan.legs.size() && plan.legs[k].kind != LegKind::Teleport && !leaves; ++k)
                if (moves(plan.legs[k]))
                    leaves = way(plan.legs[k], spline_edge);
            if (!came && !leaves)
                continue; // nothing to look along: the angles of the node
            const Vec3 a = came ? *came : *leaves, b = leaves ? *leaves : *came;
            leg.a_angles = a;
            leg.b_angles = leg.kind == LegKind::Teleport ? b : a + Vec3{short_way(b.x - a.x), short_way(b.y - a.y), short_way(b.z - a.z)};
            leg.a_turn = leg.b_turn = {};
            if (leg.kind == LegKind::Wait)
                leg.kind = LegKind::Spline;
        }
    }

    void physics()
    {
        const auto &limits = catalog().limits;
        const double step = limits.physics_think, blend = limits.physics_blend;
        double speed = setting(me.properties, "path_speed");
        const double pull = setting(me.properties, "rb_path_pull"), bob = setting(me.properties, "rb_path_bob");
        plan.estimate = true;
        plan.face_motion = enabled(me.properties, "rb_path_face");
        if (speed <= 0 || pull <= 0)
        {
            issue(me.id, true, speed <= 0 ? "Needs a speed" : "Pull must be more than 0");
            return;
        }
        // Each think moves the velocity a fixed share towards pull * distance. That recurrence only settles below
        // this pull; above it the mover swings past the node for ever.
        const double settles = 2 * (2 - blend) / (blend * step);
        if (pull >= settles)
        {
            issue(me.id, true, "Pull must be less than " + whole(settles) + " or it never settles on a node");
            return;
        }
        Vec3 at = me.origin, velocity{};
        wait(setting(me.properties, "start_delay"), -1, at, me.angles);
        int node = choose(graph, me.first, 0, me, choices), last = -1;
        Vec3 angles = me.angles;
        std::map<std::pair<int, double>, double> seen;
        while (node >= 0)
        {
            const auto &to = graph.nodes[std::size_t(node)];
            const double radius = std::max(speed * step, bob);
            Leg leg;
            leg.kind = LegKind::Drift;
            leg.from = last;
            leg.to = node;
            leg.a = at;
            leg.a_angles = angles;
            leg.b_angles = to.angles;
            leg.points.push_back(at);
            leg.times.push_back(0);
            const double distance = length(to.origin - at);
            // Steps for the way itself plus the ones the swing needs to die down to the arrival radius.
            const double settle = std::log(std::max(distance / radius, 1.0) + 1) / -std::log(std::sqrt(1 - blend));
            const double enough = 8 * (distance / (speed * step) + settle + 1 / (pull * step) + 1);
            double steps = 0;
            while (length(to.origin - at) > radius && steps < enough)
            {
                Vec3 wanted = (to.origin - at) * pull;
                if (const double l = length(wanted); l > speed)
                    wanted = wanted * (speed / l);
                velocity = velocity + (wanted - velocity) * blend;
                at = at + velocity * step;
                steps += 1;
                leg.points.push_back(at);
                leg.times.push_back(steps * step);
            }
            if (length(to.origin - at) > radius)
            {
                issue(to.id, true, "The floating mover circles this node without arriving. Lower its speed or pull.");
                return;
            }
            leg.b = at;
            leg.duration = steps * step;
            leg.length = polyline(leg.points);
            push(std::move(leg));
            arrived(node);
            angles = to.angles;
            const auto key = std::pair(node, speed);
            if (const auto it = seen.find(key); it != seen.end())
            {
                plan.loop_start = it->second;
                break;
            }
            seen.emplace(key, time);
            if (const double w = number(to.properties, "path_wait").value_or(0); w > 0)
            {
                wait(w, node, at, angles);
                velocity = {};
            }
            if (const auto s = number(to.properties, "path_speed"))
            {
                if (*s <= 0)
                    break;
                speed = *s;
            }
            last = node;
            node = choose(graph, to.next, to.id, me, choices);
        }
        if (plan.loop_start && time - *plan.loop_start <= 0)
            plan.loop_start.reset();
        plan.playable = true;
    }

    // Piece of constant acceleration; returns the speed at its end.
    double phase(double duration, double &distance, double speed, double accel)
    {
        if (duration <= 0)
            return speed;
        plan.phases.push_back({time, duration, distance, speed, accel});
        distance += speed * duration + 0.5 * accel * duration * duration;
        time += duration;
        return speed + accel * duration;
    }
    void train()
    {
        const auto &limits = catalog().limits;
        const double top = setting(me.properties, "path_speed"), accel = setting(me.properties, "rb_path_accel");
        plan.roll_strength = setting(me.properties, "rb_path_roll");
        plan.roll_max = setting(me.properties, "rb_path_roll_max");
        plan.roll_ahead = setting(me.properties, "rb_path_roll_ahead");
        if (me.first.empty())
            return;
        // The track: from the first node along the first links until it ends or meets itself.
        std::map<int, double> at_distance;
        std::vector<int> order;
        int node = me.first.front();
        double length_so_far = 0;
        while (node >= 0 && !at_distance.contains(node))
        {
            at_distance[node] = length_so_far;
            order.push_back(node);
            const auto &n = graph.nodes[std::size_t(node)];
            if (n.next.empty())
            {
                node = -1;
                break;
            }
            const auto curve = train_curve(graph, node);
            Leg leg;
            leg.kind = LegKind::Curve;
            leg.from = node;
            leg.to = n.next.front();
            leg.a = n.origin;
            leg.b = graph.nodes[std::size_t(leg.to)].origin;
            leg.points = curve.samples;
            leg.length = curve.length;
            leg.distance = length_so_far;
            if (curve.length <= 0)
                issue(n.id, true, "The next node stands on the same spot");
            else if (top > 0 && curve.length < top * limits.server_tick)
                issue(n.id, false,
                      "Shorter than the train travels in one step. The train passes 1 node per step and slows down here.");
            const double spacing = curve.length / std::max<double>(1, double(curve.samples.size()) - 1);
            if (curve.shape != TrainCurve::Shape::Straight && spacing > limits.train_sample_spacing * 1.05 &&
                double(curve.samples.size()) >= limits.train_samples)
                issue(n.id, false,
                      "Long curve: the game keeps " + whole(limits.train_samples) + " points, 1 every " +
                          whole(spacing) + " units. Add a node for a rounder curve.");
            length_so_far += curve.length;
            node = leg.to;
            plan.legs.push_back(std::move(leg));
        }
        plan.track_length = length_so_far;
        if (node >= 0)
            plan.track_loop = at_distance[node];
        if (length_so_far <= 0)
        {
            issue(me.id, true, "The track needs 2 nodes");
            return;
        }
        if (top <= 0 || accel <= 0)
        {
            issue(me.id, true, top <= 0 ? "Needs a speed" : "Acceleration must be more than 0");
            return;
        }
        if (top <= limits.train_stop_speed)
        {
            issue(me.id, true, "Speed must be more than " + whole(limits.train_stop_speed));
            return;
        }
        time = setting(me.properties, "start_delay");
        if (time > 0)
            plan.phases.push_back({0, time, 0, 0, 0});
        // Stops as unrolled distances. An open track always stops at its end.
        struct Stop
        {
            int node;
            double distance, wait;
        };
        std::vector<Stop> stops;
        for (const int n : order)
        {
            const double w = number(graph.nodes[std::size_t(n)].properties, "path_wait").value_or(0);
            const bool end = !plan.track_loop && n == order.back();
            if (w > 0 || end)
                stops.push_back({n, at_distance[n], end ? 0 : w});
        }
        const double loop_length = plan.track_loop ? length_so_far - *plan.track_loop : 0;
        double distance = 0;
        std::map<int, double> resumed;
        for (;;)
        {
            // The next stop in front of the train.
            const Stop *next = nullptr;
            double gap = 0;
            for (const auto &s : stops)
            {
                double d = s.distance - distance;
                if (d <= 0 && plan.track_loop && s.distance >= *plan.track_loop)
                    d += loop_length * (std::floor(-d / loop_length + 1e-9) + 1);
                if (d > 1e-6 && (!next || d < gap))
                    next = &s, gap = d;
            }
            if (!next)
            {
                if (!plan.track_loop)
                    break;
                phase(top / accel, distance, 0, accel);
                if (distance < *plan.track_loop)
                    phase((*plan.track_loop - distance) / top, distance, top, 0);
                plan.loop_start = time;
                phase(loop_length / top, distance, top, 0);
                break;
            }
            // Speed up, hold, brake to the stopping speed, then roll in at that speed.
            const double v1 = limits.train_stop_speed, roll = v1 * limits.train_stop_time;
            const double room = std::max(gap - roll, 0.0), target = distance + gap;
            const double peak = std::min(top, std::sqrt(std::max(accel * room + v1 * v1 * 0.5, 0.0)));
            double speed = phase(peak / accel, distance, 0, accel);
            const double brake = std::max(peak * peak - v1 * v1, 0.0) / (2 * accel);
            speed = phase((target - roll - brake - distance) / speed, distance, speed, 0);
            speed = phase(std::max(speed - v1, 0.0) / accel, distance, speed, -accel);
            phase((target - distance) / std::max(speed, v1), distance, std::max(speed, v1), 0);
            distance = target;
            if (next->wait <= 0)
                break;
            phase(next->wait, distance, 0, 0);
            distance = target;
            if (const auto it = resumed.find(next->node); it != resumed.end())
            {
                plan.loop_start = it->second;
                break;
            }
            resumed.emplace(next->node, time);
        }
        for (const int n : order)
        {
            // First time the train is this far along.
            const double d = at_distance[n];
            for (const auto &p : plan.phases)
            {
                const double end = p.distance + p.speed * p.duration + 0.5 * p.accel * p.duration * p.duration;
                if (end + 1e-6 < d || (p.speed == 0 && p.accel == 0))
                    continue;
                const double ahead = std::max(d - p.distance, 0.0);
                const double root = std::sqrt(std::max(p.speed * p.speed + 2 * p.accel * ahead, 0.0));
                const double t = ahead <= 0 ? 0 : 2 * ahead / (p.speed + root);
                plan.arrivals.push_back({n, p.start + std::min(t, p.duration)});
                break;
            }
        }
        plan.playable = true;
    }

    void air()
    {
        plan.estimate = true;
        int node = choose(graph, me.first, 0, me, {}), last = -1;
        Vec3 at = me.origin;
        // The first speed on the way counts until a node says otherwise.
        double speed = 0;
        std::set<int> passed;
        for (int n = node; n >= 0 && speed <= 0 && passed.insert(n).second;)
        {
            const auto &on = graph.nodes[std::size_t(n)];
            speed = number(on.properties, "speed").value_or(0);
            n = on.next.empty() ? -1 : on.next.front();
        }
        const bool timed = speed > 0;
        if (!timed)
            issue(me.id, false, "Give the first node a speed to see the flight. The ship flies as its AI settings say.");
        else
            wait(setting(me.properties, "start_delay"), -1, at, me.angles);
        std::map<std::pair<int, double>, double> seen;
        while (node >= 0)
        {
            const auto &to = graph.nodes[std::size_t(node)];
            if (const double s = number(to.properties, "speed").value_or(0); s > 0)
                speed = s;
            Leg leg;
            leg.from = last;
            leg.to = node;
            leg.a = at;
            leg.b = to.origin;
            leg.length = length(leg.b - leg.a);
            leg.a_angles = leg.b_angles = leg.length > 0 ? direction_angles(leg.b - leg.a) : me.angles;
            leg.duration = timed ? leg.length / speed : 0;
            at = leg.b;
            push(std::move(leg));
            arrived(node);
            const auto key = std::pair(node, speed);
            if (const auto it = seen.find(key); it != seen.end())
            {
                if (time > it->second)
                    plan.loop_start = it->second;
                break;
            }
            seen.emplace(key, time);
            last = node;
            node = to.next.empty() ? -1 : to.next.front();
        }
        plan.playable = timed;
    }

    void rotate()
    {
        const auto &p = me.properties;
        const auto axis = value(p, "rotation_axis");
        const double delay = setting(p, "start_delay");
        wait(delay, -1, me.origin, me.angles);
        if (const double speed = setting(p, "rotate_forever_speed"); speed != 0)
        {
            Vec3 f, r, u;
            angle_vectors(me.angles, f, r, u);
            plan.spin_axis = axis == "pitch" ? r : axis == "yaw" ? u : f;
            plan.spin_speed = speed;
            plan.loop_start = time;
            time += 360.0 / std::abs(speed);
            plan.playable = true;
            return;
        }
        const auto degrees = number(p, "rotate_to_degrees"), seconds = number(p, "rotate_to_time");
        if (!degrees || !seconds || *seconds <= 0)
        {
            issue(me.id, true, "Needs a speed, or an angle and a time");
            return;
        }
        const Vec3 local = axis == "pitch" ? Vec3{*degrees, 0, 0}
                           : axis == "yaw" ? Vec3{0, *degrees, 0}
                                           : Vec3{0, 0, *degrees};
        const Vec3 goal = matrix_angles(combine(matrix(me.angles), matrix(local)));
        const double ease = enabled(p, "rotate_to_ease") ? *seconds * catalog().limits.rotate_ease : 0;
        const auto step = [&](Vec3 a, Vec3 b) {
            Leg leg;
            leg.kind = LegKind::Turn;
            leg.a = leg.b = me.origin;
            leg.a_angles = a;
            leg.b_angles = b;
            leg.duration = *seconds;
            leg.ease_in = leg.ease_out = ease;
            push(std::move(leg));
        };
        const double begin = time;
        step(me.angles, goal);
        const double back = setting(p, "rotate_to_return_delay"), again = setting(p, "rotate_to_loop_time");
        if (back >= 0)
        {
            wait(back, -1, me.origin, goal);
            step(goal, me.angles);
            if (again >= 0)
            {
                wait(again, -1, me.origin, me.angles);
                plan.loop_start = begin;
            }
        }
        else if (again >= 0)
            issue(me.id, false, "Repeat does nothing without a turn back");
        plan.playable = true;
    }
};
} // namespace

const KeyInfo *Catalog::key(std::string_view id) const
{
    const auto it = std::find_if(keys.begin(), keys.end(), [&](const auto &k) { return k.id == id; });
    return it == keys.end() ? nullptr : &*it;
}
const FollowerType *Catalog::follower(std::string_view id) const
{
    const auto it = std::find_if(followers.begin(), followers.end(), [&](const auto &f) { return f.id == id; });
    return it == followers.end() ? nullptr : &*it;
}
int Catalog::node(std::string_view id) const
{
    for (std::size_t i = 0; i < nodes.size(); ++i)
        if (nodes[i].id == id)
            return int(i);
    return -1;
}
const Catalog &catalog()
{
    static const Catalog parsed = read_catalog();
    return parsed;
}

std::string value(const Properties &properties, std::string_view key)
{
    for (const auto &[k, v] : properties)
        if (k == key)
            return v;
    return {};
}
std::optional<double> number(const Properties &properties, std::string_view key)
{
    const auto text = value(properties, key);
    double v = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), v);
    if (text.empty() || error != std::errc{} || end != text.data() + text.size() || !std::isfinite(v))
        return std::nullopt;
    return v;
}
double setting(const Properties &properties, std::string_view key_id)
{
    const auto *info = catalog().key(key_id);
    if (const auto v = number(properties, info ? std::string_view(info->key) : key_id))
        return *v;
    return info ? number(Properties{{"v", info->fallback}}, "v").value_or(0) : 0;
}
bool enabled(const Properties &properties, std::string_view key) { return value(properties, key) == "1"; }

int node_type_of(const Entity &entity)
{
    const auto classname = entity.property("classname");
    const auto &types = catalog().nodes;
    for (std::size_t i = 0; i < types.size(); ++i)
        if (types[i].classname == classname &&
            (types[i].editorclass.empty() || types[i].editorclass == entity.property("editorclass")))
            return int(i);
    return -1;
}

int PathGraph::node(ObjectId id) const
{
    const auto it = node_index.find(id);
    return it == node_index.end() ? -1 : it->second;
}
int PathGraph::follower(ObjectId id) const
{
    const auto it = follower_index.find(id);
    return it == follower_index.end() ? -1 : it->second;
}

std::optional<double> hinge_height(const std::vector<const Entity *> &planks)
{
    std::optional<double> top;
    double below = 0, above = 0; // the script starts both at 0
    for (const auto *e : planks)
    {
        Vec3 anchor{};
        if (!object_anchor(*e, anchor))
            continue;
        for (const auto &b : e->brushes)
        {
            std::vector<FacePolygon> faces;
            std::string error;
            if (!polygons(b, faces, error))
                continue;
            for (const auto &face : faces)
                for (const auto &v : face.vertices)
                {
                    top = std::max(top.value_or(v.z), v.z);
                    below = std::min(below, v.z - anchor.z);
                    above = std::max(above, v.z - anchor.z);
                }
        }
    }
    if (top)
        *top -= above - below;
    return top;
}
PathGraph build_path_graph(const Document &document)
{
    PathGraph g;
    const auto &c = catalog();
    if (!c.ready())
        return g;
    // Candidates by class first, so a map with very many props costs 1 class lookup each.
    std::set<std::string, std::less<>> classes, carried;
    for (const auto &f : c.followers)
    {
        classes.insert(f.classes.begin(), f.classes.end());
        classes.insert(f.car_classes.begin(), f.car_classes.end());
        if (f.children == "parents")
            carried.insert(f.child_classes.begin(), f.child_classes.end());
    }
    std::vector<const Entity *> movers;
    std::unordered_map<std::string, std::vector<const Entity *>> by_guid, by_name;
    for (const auto &e : document.entities)
    {
        if (const int type = node_type_of(e); type >= 0)
        {
            g.node_index[e.id] = int(g.nodes.size());
            g.nodes.push_back({e.id, type, e.origin(), read_vector(e.property("angles")), e.properties, {}, {}});
        }
        else if (classes.contains(e.property("classname")))
            movers.push_back(&e);
    }
    if (g.nodes.empty() && movers.empty())
        return g;
    std::vector<const Entity *> linkers; // things that may link to a follower that carries its parents
    for (const auto &e : document.entities)
    {
        if (auto guid = e.property("link_guid"); !guid.empty())
            by_guid[lower(std::move(guid))].push_back(&e);
        if (node_type_of(e) >= 0)
            if (auto name = e.property("targetname"); !name.empty())
                by_name[std::move(name)].push_back(&e);
        if (carried.contains(e.property("classname")))
            linkers.push_back(&e);
    }
    const auto linked = [&](const Properties &properties) {
        std::vector<const Entity *> out;
        for (const auto &guid : guid_links(properties))
            if (const auto it = by_guid.find(guid); it != by_guid.end())
                out.insert(out.end(), it->second.begin(), it->second.end());
        return out;
    };
    for (std::size_t i = 0; i < g.nodes.size(); ++i)
    {
        std::vector<const Entity *> targets;
        const auto &type = c.nodes[std::size_t(g.nodes[i].type)];
        if (!type.by_target)
            targets = linked(g.nodes[i].properties);
        else if (const auto it = by_name.find(value(g.nodes[i].properties, "target")); it != by_name.end())
            targets = it->second;
        for (const auto *e : targets)
            if (const int to = g.node(e->id); to >= 0 && g.nodes[std::size_t(to)].type == g.nodes[i].type)
            {
                g.nodes[i].next.push_back(to);
                g.nodes[std::size_t(to)].previous.push_back(int(i));
            }
    }
    std::vector<const Entity *> loose;
    for (const auto *e : movers)
    {
        const auto classname = e->property("classname"), editorclass = e->property("editorclass");
        const auto links = linked(e->properties);
        int found = -1;
        std::vector<int> first;
        for (std::size_t t = 0; t < c.followers.size() && found < 0; ++t)
        {
            const auto &f = c.followers[t];
            if (!holds(f.classes, classname) || !matches(f.when, e->properties) ||
                (f.without_editorclass ? !editorclass.empty() : editorclass != f.editorclass))
                continue;
            first.clear();
            if (f.node >= 0)
                for (const auto *l : links)
                    if (const int n = g.node(l->id); n >= 0 && g.nodes[std::size_t(n)].type == f.node)
                        first.push_back(n);
            if (f.node < 0 || !first.empty() || f.path_optional ||
                (f.fallback_node && value(e->properties, "leveledplaced") == "1"))
                found = int(t);
        }
        if (found < 0)
        {
            loose.push_back(e);
            continue;
        }
        const auto &f = c.followers[std::size_t(found)];
        Follower me{e->id, found, e->origin(), read_vector(e->property("angles")), e->properties, first, {}, -1};
        if (f.children == "links" && (f.children_key.empty() || enabled(e->properties, f.children_key)))
        {
            for (const auto *l : links)
                if (g.node(l->id) < 0 && l->property("no_parent").empty())
                    me.children.push_back(l->id);
        }
        else if (f.children == "parents")
        {
            std::vector<const Entity *> parents;
            if (const auto guid = lower(e->property("link_guid")); !guid.empty())
                for (const auto *l : linkers)
                    if (const auto to = guid_links(l->properties);
                        holds(to, guid) && holds(f.child_classes, l->property("classname")))
                    {
                        me.children.push_back(l->id);
                        parents.push_back(l);
                    }
            if (f.motion == Motion::Seesaw)
                me.hinge = hinge_height(parents);
        }
        me.trigger = !links.empty() && links.front()->property("classname").starts_with("trigger_");
        g.follower_index[e->id] = int(g.followers.size());
        g.followers.push_back(std::move(me));
    }
    // Cars: each links to the one in front, the first one to the train itself.
    for (bool more = true; more;)
    {
        more = false;
        for (auto &e : loose)
        {
            if (!e)
                continue;
            for (const auto *l : linked(e->properties))
            {
                const int lead = g.follower(l->id);
                if (lead < 0)
                    continue;
                const int type = g.followers[std::size_t(lead)].type;
                const auto &f = c.followers[std::size_t(type)];
                if (f.children != "cars" || !holds(f.car_classes, e->property("classname")) ||
                    !matches(f.when, e->properties))
                    continue;
                g.follower_index[e->id] = int(g.followers.size());
                g.followers.push_back(
                    {e->id, type, e->origin(), read_vector(e->property("angles")), e->properties, {}, {}, lead});
                g.followers[std::size_t(lead)].children.push_back(e->id);
                e = nullptr;
                more = true;
                break;
            }
        }
    }
    return g;
}

Eased eased(double t, double duration, double ease_in, double ease_out)
{
    if (t <= 0.001)
        return {0, 0};
    if (t >= duration - 0.001)
        return {1, 0};
    const double flat = std::max(duration - (ease_in + ease_out), 0.0);
    const double k = 1.0 / (ease_in * 0.5 + flat + ease_out * 0.5);
    if (t < ease_in)
        return {k / ease_in * 0.5 * t * t, t / ease_in * k};
    if (t < ease_in + flat)
        return {k * ease_in * 0.5 + (t - ease_in) * k, k};
    if (ease_out <= 0)
        return {1, 0};
    const double u = t - (ease_in + flat);
    return {k * ease_in * 0.5 + k * flat + u * k - k / ease_out * 0.5 * u * u, (1 - u / ease_out) * k};
}
bool valid_move(double duration, double ease_in, double ease_out, Vec3 to)
{
    const double limit = catalog().limits.position;
    return std::isfinite(duration) && duration > 0 && ease_in >= 0 && ease_out >= 0 &&
           duration >= ease_in + ease_out && finite(to) && std::abs(to.x) <= limit && std::abs(to.y) <= limit &&
           std::abs(to.z) <= limit;
}

TrainCurve train_curve(const PathGraph &graph, int index)
{
    TrainCurve out;
    const auto &limits = catalog().limits;
    const auto &node = graph.nodes[std::size_t(index)];
    if (node.next.empty())
        return out;
    const auto previous = [&](const Node &n) { return n.previous.empty() ? nullptr : &graph.nodes[std::size_t(n.previous.front())]; };
    const auto following = [&](const Node &n) { return n.next.empty() ? nullptr : &graph.nodes[std::size_t(n.next.front())]; };
    const auto &next = graph.nodes[std::size_t(node.next.front())];
    const Vec3 a = node.origin, b = next.origin;
    const Vec3 chord = b - a;
    out.straight = length(chord);
    const bool round = enabled(node.properties, "perfect_circular_rotation");
    const auto tangent = [&](const Node &n, int forced) {
        const auto *p = previous(n), *q = following(n);
        const Vec3 before = p ? p->origin : n.origin, after = q ? q->origin : n.origin;
        const int kind = forced ? forced : int(number(n.properties, "tangent_type").value_or(0));
        return kind == 1 ? n.origin - before : kind == 2 ? after - n.origin : after - before;
    };
    Vec3 t0 = tangent(node, round ? 2 : 0), t1 = tangent(next, round ? 1 : 0);
    if (length(t0) <= 0)
        t0 = chord;
    if (length(t1) <= 0)
        t1 = chord;
    t0 = normalized(t0) * out.straight;
    t1 = normalized(t1) * out.straight;
    int extra = 0;
    if (number(node.properties, "num_smooth_points").value_or(0) < 0 && limits.train_sample_spacing > 0)
        extra = int(std::min(out.straight / limits.train_sample_spacing, limits.train_samples));
    const int count = std::min(extra + 2, int(limits.train_samples));

    // Round turn: the circle that leaves this node in the direction the track arrives with and passes through the
    // next node. Derived from the inputs and refusals of the engine's fit; its inner steps are not documented.
    Vec3 centre{}, axis{};
    double angle = 0;
    bool arc = false;
    if (const auto *p = round ? previous(node) : nullptr)
    {
        const Vec3 incoming = a - p->origin;
        if (length(incoming) >= limits.arc_least_length && out.straight >= limits.arc_least_length)
        {
            const Vec3 d = normalized(incoming), c = chord * (1 / out.straight);
            const double along = std::clamp(dot(d, c), -1.0, 1.0);
            const Vec3 side = c - d * along;
            if (along >= limits.arc_least_dot && length(side) > 1e-6)
            {
                const Vec3 toward = normalized(side);
                const double radius = out.straight * 0.5 / length(side);
                centre = a + toward * radius;
                axis = normalized(cross(d, toward));
                angle = 2 * std::acos(along);
                arc = true;
            }
        }
    }
    out.shape = count <= 2 ? TrainCurve::Shape::Straight : arc ? TrainCurve::Shape::Arc : TrainCurve::Shape::Hermite;
    for (int i = 0; i < count; ++i)
    {
        const double t = double(i) / (count - 1);
        if (i == 0)
            out.samples.push_back(a);
        else if (i == count - 1)
            out.samples.push_back(b);
        else if (arc)
        {
            const Vec3 r = a - centre;
            out.samples.push_back(centre + r * std::cos(angle * t) + cross(axis, r) * std::sin(angle * t));
        }
        else
        {
            const double t2 = t * t, t3 = t2 * t;
            out.samples.push_back(a * (2 * t3 - 3 * t2 + 1) + t0 * (t3 - 2 * t2 + t) + b * (-2 * t3 + 3 * t2) +
                                  t1 * (t3 - t2));
        }
    }
    out.length = polyline(out.samples);
    return out;
}

PathPlan plan_path(const PathGraph &graph, int index, const Choices &choices)
{
    PathPlan plan;
    const auto &c = catalog();
    if (index < 0 || std::size_t(index) >= graph.followers.size())
        return plan;
    // A car travels the track of the train it belongs to.
    std::size_t at = std::size_t(index);
    while (graph.followers[at].lead >= 0)
        at = std::size_t(graph.followers[at].lead);
    const auto &me = graph.followers[at];
    const auto &type = c.followers[std::size_t(me.type)];
    plan.motion = type.motion;
    plan.rest = me.origin;
    plan.rest_angles = me.angles;
    Planner p{graph, me, type, choices, plan};
    p.check();
    if (type.node >= 0 && me.first.empty() && !type.path_optional)
    {
        p.issue(me.id, true, "Not linked to a path node");
        return plan;
    }
    switch (type.motion)
    {
    case Motion::Mover: p.mover(); break;
    case Motion::Physics: p.physics(); break;
    case Motion::Train: p.train(); break;
    case Motion::Air: p.air(); break;
    case Motion::Rotate: p.rotate(); break;
    case Motion::Camera: p.camera(); break;
    case Motion::Seesaw: break; // moved by whoever stands on it
    }
    plan.duration = p.time;
    // The stock seesaw script asks its first link for players and stops the server without one.
    if (type.trigger && !me.trigger)
        p.issue(me.id, true, "Link it to the trigger players stand in");
    // The script measures along the up direction of the hinge, which is the world's only while it stands level.
    if (me.hinge && me.angles.x == 0 && me.angles.z == 0)
        if (const double feet = *me.hinge - me.origin.z + c.limits.seesaw_sink; feet < 0 || feet > c.limits.seesaw_reach)
            p.issue(me.id, true, "It does not notice players on the plank. Move it to height " + whole(*me.hinge) +
                                     ", the underside of the plank");
    if (type.needs_model && value(me.properties, "model").empty())
        p.issue(me.id, true, "Needs a model with collision");
    return plan;
}

Pose pose_at_distance(const PathPlan &plan, double distance)
{
    Pose pose{plan.rest, plan.rest_angles};
    if (plan.legs.empty())
        return pose;
    double d = std::max(distance, 0.0);
    double total = 0;
    for (const auto &l : plan.legs)
        total = std::max(total, l.distance + l.length);
    if (plan.track_loop && d > total && total > *plan.track_loop)
        d = *plan.track_loop + std::fmod(d - *plan.track_loop, total - *plan.track_loop);
    d = std::min(d, total);
    auto it = std::upper_bound(plan.legs.begin(), plan.legs.end(), d,
                               [](double x, const Leg &l) { return x < l.distance; });
    if (it != plan.legs.begin())
        --it;
    while (it != plan.legs.begin() && it->length <= 0)
        --it;
    pose.leg = int(it - plan.legs.begin());
    const auto points = leg_points(*it);
    double left = d - it->distance;
    pose.distance = d;
    if (points.empty())
        return pose;
    pose.position = points.back();
    for (std::size_t i = 1; i < points.size(); ++i)
    {
        const Vec3 step = points[i] - points[i - 1];
        const double l = length(step);
        if (l <= 0)
            continue;
        pose.direction = step * (1 / l);
        if (left <= l || i + 1 == points.size())
        {
            pose.position = points[i - 1] + pose.direction * std::min(left, l);
            break;
        }
        left -= l;
    }
    pose.angles = direction_angles(pose.direction);
    return pose;
}

Pose pose_at_time(const PathPlan &plan, double seconds)
{
    double t = std::max(seconds, 0.0);
    if (plan.loop_start && t > plan.duration && plan.duration > *plan.loop_start)
        t = *plan.loop_start + std::fmod(t - *plan.loop_start, plan.duration - *plan.loop_start);
    t = std::min(t, plan.duration);
    Pose pose{plan.rest, plan.rest_angles};
    if (plan.motion == Motion::Train)
    {
        double distance = 0;
        for (const auto &p : plan.phases)
        {
            if (p.start > t)
                break;
            const double u = std::min(t - p.start, p.duration);
            distance = p.distance + p.speed * u + 0.5 * p.accel * u * u;
            pose.speed = p.speed + p.accel * u;
            pose.waiting = p.speed == 0 && p.accel == 0;
        }
        const double speed = pose.speed;
        const bool waiting = pose.waiting;
        pose = pose_at_distance(plan, distance);
        pose.distance = distance;
        pose.speed = speed;
        pose.waiting = waiting;
        if (plan.roll_strength > 0 && plan.roll_ahead > 0)
        {
            const Pose ahead = pose_at_distance(plan, distance + plan.roll_ahead);
            Vec3 f, r, u;
            angle_vectors(pose.angles, f, r, u);
            const double side = dot(r, ahead.direction);
            const double roll = (1 - std::abs(dot(pose.direction, ahead.direction))) * plan.roll_strength *
                                catalog().limits.roll_scale;
            pose.angles.z = std::clamp(side < 0 ? -roll : roll, -plan.roll_max, plan.roll_max);
        }
        return pose;
    }
    if (plan.spin_speed != 0 && plan.loop_start && t >= *plan.loop_start)
    {
        const double a = (t - *plan.loop_start) * plan.spin_speed * radians, c = std::cos(a), s = std::sin(a);
        auto m = matrix(plan.rest_angles);
        for (auto &v : m)
            v = v * c + cross(plan.spin_axis, v) * s + plan.spin_axis * (dot(plan.spin_axis, v) * (1 - c));
        pose.angles = matrix_angles(m);
        return pose;
    }
    if (plan.legs.empty())
        return pose;
    auto it = std::upper_bound(plan.legs.begin(), plan.legs.end(), t,
                               [](double x, const Leg &l) { return x < l.start; });
    if (it != plan.legs.begin())
        --it;
    const Leg &leg = *it;
    const double u = std::min(t - leg.start, leg.duration);
    pose.leg = int(it - plan.legs.begin());
    pose.position = leg.b;
    pose.angles = leg.b_angles;
    pose.distance = leg.distance + leg.length;
    switch (leg.kind)
    {
    case LegKind::Wait: pose.waiting = true; break;
    case LegKind::Teleport:
    case LegKind::Curve: break;
    case LegKind::Arc: {
        const auto e = eased(u, leg.duration, 0, 0);
        pose.position = arc_point(leg, e.fraction);
        pose.angles = arc_angles(leg, e.fraction);
        pose.distance = leg.distance + leg.length * e.fraction;
        pose.speed = leg.length * e.rate;
        const double nudge = 0.001;
        const Vec3 step = arc_point(leg, std::min(e.fraction + nudge, 1.0)) - arc_point(leg, std::max(e.fraction - nudge, 0.0));
        if (length(step) > 0)
            pose.direction = normalized(step);
        break;
    }
    case LegKind::Line:
    case LegKind::Turn: {
        const auto e = eased(u, leg.duration, leg.ease_in, leg.ease_out);
        pose.position = leg.a + (leg.b - leg.a) * e.fraction;
        pose.angles = turned(leg.a_angles, leg.b_angles, e.fraction);
        pose.distance = leg.distance + leg.length * e.fraction;
        pose.speed = leg.length * e.rate;
        if (leg.length > 0)
            pose.direction = normalized(leg.b - leg.a);
        break;
    }
    case LegKind::Spline: {
        const double f = leg.duration > 0 ? u / leg.duration : 1;
        const Vec3 speed = spline_speed(leg.a, leg.b, leg.a_speed, leg.b_speed, leg.duration, f);
        pose.position = spline_point(leg.a, leg.b, leg.a_speed, leg.b_speed, leg.duration, f);
        pose.angles = spline_point(leg.a_angles, leg.b_angles, leg.a_turn, leg.b_turn, leg.duration, f);
        pose.speed = length(speed);
        pose.distance = leg.distance + leg.length * f;
        pose.waiting = leg.length <= 0;
        const Vec3 way = spline_speed(leg.a, leg.b, leg.a_speed, leg.b_speed, leg.duration,
                                      std::clamp(f, spline_edge, 1 - spline_edge));
        if (length(way) > 0)
        {
            pose.direction = normalized(way);
            if (plan.face_motion)
                pose.angles = direction_angles(pose.direction);
        }
        break;
    }
    case LegKind::Drift: {
        const auto next = std::upper_bound(leg.times.begin(), leg.times.end(), u);
        const std::size_t i = std::size_t(next - leg.times.begin());
        if (i == 0 || i >= leg.times.size())
            break;
        const double span = leg.times[i] - leg.times[i - 1], f = span > 0 ? (u - leg.times[i - 1]) / span : 0;
        const Vec3 step = leg.points[i] - leg.points[i - 1];
        pose.position = leg.points[i - 1] + step * f;
        pose.speed = span > 0 ? length(step) / span : 0;
        pose.distance = leg.distance + leg.length * (leg.duration > 0 ? u / leg.duration : 1);
        if (length(step) > 0)
            pose.direction = normalized(step);
        pose.angles = turned(leg.a_angles, leg.b_angles, leg.duration > 0 ? u / leg.duration : 1);
        if (plan.face_motion && length(step) > 0)
            pose.angles = {0, direction_angles(step).y, 0};
        break;
    }
    }
    return pose;
}

Vec3 spline_point(Vec3 a, Vec3 b, Vec3 a_speed, Vec3 b_speed, double duration, double f)
{
    const double g = 1 - f, s = f * f * (3 - 2 * f);
    return a + (b - a) * s + a_speed * (duration * f * g * g) - b_speed * (duration * f * f * g);
}
Vec3 spline_speed(Vec3 a, Vec3 b, Vec3 a_speed, Vec3 b_speed, double duration, double f)
{
    if (duration <= 0)
        return {};
    const double g = 1 - f;
    return (b - a) * (6 * f * g / duration) + a_speed * (g * (1 - 3 * f)) + b_speed * (f * (3 * f - 2));
}
std::vector<Vec3> leg_points(const Leg &leg)
{
    if (leg.kind == LegKind::Spline)
    {
        std::vector<Vec3> out{leg.a};
        const auto at = [&](double f) { return spline_point(leg.a, leg.b, leg.a_speed, leg.b_speed, leg.duration, f); };
        // Halved until each piece is straight to 1 part in 100 of its length, or to a tenth of a unit.
        const auto split = [&](const auto &self, double f0, Vec3 p0, double f1, Vec3 p1) -> void {
            double off = 0;
            for (const double part : {0.25, 0.5, 0.75})
            {
                const Vec3 p = at(f0 + (f1 - f0) * part), chord = p1 - p0;
                const double square = dot(chord, chord);
                const double along = square > 0 ? std::clamp(dot(p - p0, chord) / square, 0.0, 1.0) : 0;
                off = std::max(off, length(p - (p0 + chord * along)));
            }
            if (off <= std::max(0.1, length(p1 - p0) * 0.01))
            {
                out.push_back(p1);
                return;
            }
            const double middle = (f0 + f1) / 2;
            const Vec3 p = at(middle);
            self(self, f0, p0, middle, p);
            self(self, middle, p, f1, p1);
        };
        split(split, 0, leg.a, 1, leg.b);
        return out;
    }
    if (leg.kind == LegKind::Curve || leg.kind == LegKind::Drift)
        return leg.points;
    if (leg.kind == LegKind::Wait || leg.kind == LegKind::Turn)
        return {leg.a};
    if (leg.kind != LegKind::Arc)
        return {leg.a, leg.b};
    const double degrees = angle_change(leg.from_angles, leg.b_angles);
    const int pieces = std::max(2, int(std::ceil(degrees / 5.0)));
    std::vector<Vec3> out;
    for (int i = 0; i <= pieces; ++i)
        out.push_back(arc_point(leg, double(i) / pieces));
    return out;
}
std::vector<Vec3> link_points(const PathGraph &graph, int from, int to)
{
    const auto &a = graph.nodes[std::size_t(from)], &b = graph.nodes[std::size_t(to)];
    const auto train = catalog().follower("train");
    if (train && a.type == train->node && !a.next.empty() && a.next.front() == to)
        return train_curve(graph, from).samples;
    const auto mover = catalog().follower("mover");
    if (mover && a.type == mover->node && enabled(a.properties, "perfect_circular_rotation") &&
        !enabled(b.properties, "teleport_to_node") && length(b.origin - a.origin) > 0 &&
        angle_change(a.angles, b.angles) != 0)
    {
        Leg leg;
        leg.kind = LegKind::Arc;
        leg.a = a.origin;
        leg.a_angles = leg.from_angles = a.angles;
        leg.b_angles = b.angles;
        leg.anchor = turn_anchor(a, b);
        return leg_points(leg);
    }
    return {a.origin, b.origin};
}
Pose carried(const Pose &pose, Vec3 rest, Vec3 rest_angles, Vec3 origin, Vec3 angles)
{
    Pose out = pose;
    const auto spin = difference(matrix(pose.angles), matrix(rest_angles));
    out.position = pose.position + turn(spin, origin - rest);
    out.angles = matrix_angles(combine(spin, matrix(angles)));
    return out;
}

void angle_vectors(Vec3 angles, Vec3 &forward, Vec3 &right, Vec3 &up)
{
    const double sp = std::sin(angles.x * radians), cp = std::cos(angles.x * radians);
    const double sy = std::sin(angles.y * radians), cy = std::cos(angles.y * radians);
    const double sr = std::sin(angles.z * radians), cr = std::cos(angles.z * radians);
    forward = {cp * cy, cp * sy, -sp};
    right = {-sr * sp * cy + cr * sy, -sr * sp * sy - cr * cy, -sr * cp};
    up = {cr * sp * cy + sr * sy, cr * sp * sy - sr * cy, cr * cp};
}
Vec3 direction_angles(Vec3 d)
{
    const double flat = std::hypot(d.x, d.y);
    if (flat <= 0)
        return {d.z > 0 ? -90.0 : d.z < 0 ? 90.0 : 0.0, 0, 0};
    return {std::atan2(-d.z, flat) / radians, std::atan2(d.y, d.x) / radians, 0};
}

std::string test_map_path_eval()
{
    if (!catalog().ready())
        return "path-followers.json is missing or damaged";
    const auto same = [](double a, double b, double slack = 1e-6) { return std::abs(a - b) <= slack; };
    const auto close = [](Vec3 a, Vec3 b, double slack) { return length(a - b) <= slack; };
    for (const auto &f : catalog().followers)
        for (const auto *list : {&f.keys, &f.node_keys, &f.car_keys})
            for (const auto &k : *list)
                if (!catalog().key(k))
                    return "Unknown key " + k + " in follower " + f.id;

    // Trapezoid: 4 s with 1 s easing on both sides has k = 1/3.
    if (!same(eased(1, 4, 1, 1).fraction, 1.0 / 6) || !same(eased(2, 4, 1, 1).fraction, 0.5) ||
        !same(eased(3, 4, 1, 1).fraction, 5.0 / 6) || !same(eased(2, 4, 1, 1).rate, 1.0 / 3))
        return "Easing differs from the engine";
    if (eased(0.0005, 4, 1, 1).fraction != 0 || eased(3.9995, 4, 1, 1).fraction != 1)
        return "Easing does not snap at the ends";
    if (!valid_move(1, 0.5, 0.5, {}) || valid_move(1, 0.6, 0.5, {}) || valid_move(0, 0, 0, {}) ||
        valid_move(1, 0, 0, {catalog().limits.position + 1, 0, 0}))
        return "Move limits differ from the engine";

    Document d;
    const auto add = [&](const Properties &properties) {
        Entity e;
        e.id = d.next_id++;
        e.properties = properties;
        e.set_property("link_guid", "guid" + std::to_string(e.id));
        d.entities.push_back(std::move(e));
        return d.entities.back().id;
    };
    const auto link = [&](ObjectId from, ObjectId to) {
        for (auto &e : d.entities)
            if (e.id == from)
            {
                int n = 0;
                while (!e.property("link_to_guid_" + std::to_string(n)).empty())
                    ++n;
                e.set_property("link_to_guid_" + std::to_string(n), "guid" + std::to_string(to));
            }
    };
    const auto node = [&](const char *origin, const char *angles, Properties more = {}) {
        Properties p{{"classname", "info_target"}, {"editorclass", "script_mover_path"}, {"origin", origin}, {"angles", angles}};
        p.insert(p.end(), more.begin(), more.end());
        return add(p);
    };
    const Properties mover{{"classname", "script_mover"}, {"origin", "0 0 0"},       {"angles", "0 0 0"},
                           {"leveledplaced", "1"},        {"path_speed", "100"}, {"SpawnAsPhysicsMover", "0"}};

    // Straight line with a wait, there and back again.
    {
        const auto m = add(mover), a = node("400 0 0", "0 0 0", {{"path_wait", "2"}}), b = node("0 0 0", "0 0 0");
        link(m, a), link(a, b), link(b, a);
        const auto g = build_path_graph(d);
        const auto plan = plan_path(g, g.follower(m));
        if (!plan.loop_start || !same(*plan.loop_start, 4) || !same(plan.duration - *plan.loop_start, 10))
            return "Loop time of a simple mover is wrong";
        if (!close(pose_at_time(plan, 2).position, {200, 0, 0}, 1e-6) ||
            !close(pose_at_time(plan, 5).position, {400, 0, 0}, 1e-6) ||
            !close(pose_at_time(plan, 18).position, {200, 0, 0}, 1e-6))
            return "Position of a simple mover is wrong";
    }
    // Left quarter turn with radius 100: circle around 0 100, length pi * 50.
    {
        d = {};
        const auto m = add(mover), a = node("0 0 0", "0 0 0", {{"perfect_circular_rotation", "1"}}), b = node("100 100 0", "0 90 0");
        link(m, a), link(a, b);
        const auto g = build_path_graph(d);
        const auto plan = plan_path(g, g.follower(m));
        if (plan.legs.size() != 2 || plan.legs[1].kind != LegKind::Arc ||
            !same(plan.legs[1].length, std::numbers::pi * 50, 1e-3))
            return "Round turn has the wrong length";
        const double h = std::sqrt(0.5) * 100;
        if (!close(pose_at_time(plan, plan.duration * 0.5).position, {h, 100 - h, 0}, 1e-3) ||
            !close(plan.legs[1].b, {100, 100, 0}, 1e-3))
            return "Round turn leaves the circle";
    }
    // Curved track: samples, round fit, braking and the stop.
    {
        d = {};
        const auto track = [&](const char *origin, Properties more = {}) {
            Properties p{{"classname", "script_mover_train_node"}, {"origin", origin}, {"num_smooth_points", "-1"}};
            p.insert(p.end(), more.begin(), more.end());
            return add(p);
        };
        const auto t = add({{"classname", "script_mover"}, {"origin", "0 0 0"}, {"leveledplaced", "0"}, {"SpawnAsPhysicsMover", "0"},
                            {"path_speed", "200"}, {"rb_path_accel", "100"}});
        const auto a = track("0 0 0"), b = track("1000 0 0", {{"perfect_circular_rotation", "1"}}),
                   c = track("1500 500 0"), e = track("1500 1500 0");
        link(t, a), link(a, b), link(b, c), link(c, e);
        const auto g = build_path_graph(d);
        const auto first = train_curve(g, g.node(a)), bend = train_curve(g, g.node(b));
        if (first.samples.size() != 12 || bend.samples.size() != 9 || train_curve(g, g.node(e)).length != 0)
            return "Track has the wrong number of points";
        if (bend.shape != TrainCurve::Shape::Arc)
            return "Round track was not fitted";
        for (const auto &p : bend.samples)
            if (!same(length(p - Vec3{1000, 500, 0}), 500, 1e-3))
                return "Round track leaves the circle";
        const auto plan = plan_path(g, g.follower(t));
        if (!plan.playable || !close(pose_at_time(plan, plan.duration).position, {1500, 1500, 0}, 1e-3))
            return "Train does not stop at the end of the track";
        // 2 s to 200 u/s, braking to 1 u/s, 1 s roll-in, the rest at full speed.
        const double brake = (200.0 * 200 - 1) / 200;
        if (!same(plan.duration, 2 + (plan.track_length - 200 - brake - 1) / 200 + 1.99 + 1, 1e-3))
            return "Train timing is wrong";
        if (!same(pose_at_time(plan, 1).distance, 50, 1e-6))
            return "Train acceleration is wrong";
    }
    // Every kind on a track that is not a train of cars carries what it links to, nose along the track.
    for (const auto &f : catalog().followers)
    {
        if (f.motion != Motion::Train || f.children != "links")
            continue;
        d = {};
        Properties p{{"classname", f.classes.front()}, {"editorclass", f.editorclass}, {"origin", "0 0 0"}, {"angles", "0 0 0"}};
        for (const auto *list : {&f.when, &f.write})
            p.insert(p.end(), list->begin(), list->end());
        const auto ship = add(p), body = add({{"classname", "prop_dynamic"}, {"origin", "10 0 0"}});
        const auto &on = catalog().nodes[std::size_t(f.node)];
        const auto a = add({{"classname", on.classname}, {"origin", "0 0 0"}}),
                   b = add({{"classname", on.classname}, {"origin", "0 2000 0"}});
        link(ship, a), link(ship, body), link(a, b);
        const auto g = build_path_graph(d);
        const int at = g.follower(ship);
        if (at < 0 || &catalog().followers[std::size_t(g.followers[std::size_t(at)].type)] != &f || !f.attach_children ||
            g.followers[std::size_t(at)].children != std::vector<ObjectId>{body})
            return f.label + " does not carry what it links to";
        const auto plan = plan_path(g, at);
        if (!plan.playable || !close(pose_at_time(plan, plan.duration).position, {0, 2000, 0}, 1e-3))
            return f.label + " does not stop at the end of its path";
        const auto pose = pose_at_time(plan, plan.duration * 0.5);
        if (!close(carried(pose, {}, {}, {10, 0, 0}, {}).position, pose.position + Vec3{0, 10, 0}, 1e-3))
            return f.label + " does not point along its path";
    }
    // Cameras: every kind stands still without a path, passes its nodes without a jolt and joins its loop smoothly.
    for (const auto &f : catalog().followers)
    {
        if (f.motion != Motion::Camera)
            continue;
        const auto &on = catalog().nodes[std::size_t(f.node)];
        const auto place = [&](const char *origin, const char *angles, Properties more = {}) {
            Properties p{{"classname", on.classname}, {"editorclass", on.editorclass}, {"origin", origin}, {"angles", angles}};
            p.insert(p.end(), more.begin(), more.end());
            return add(p);
        };
        const auto camera = [&](Properties more = {}) {
            Properties p{{"classname", f.classes.front()}, {"editorclass", f.editorclass}, {"origin", "0 0 0"},
                         {"angles", "0 350 0"}, {"path_speed", "100"}};
            p.insert(p.end(), more.begin(), more.end());
            return add(p);
        };
        d = {};
        const auto still = camera({{"start_delay", "3"}});
        auto g = build_path_graph(d);
        if (g.follower(still) < 0 || !same(plan_path(g, g.follower(still)).duration, 3))
            return f.label + " does not stand still without a path";
        d = {};
        const auto m = camera(), a = place("400 0 0", "0 10 0"), b = place("400 400 0", "0 90 0"),
                   c = place("0 400 0", "0 180 0", {{"path_wait", "1"}}), e = place("0 800 0", "0 0 0", {{"teleport_to_node", "1"}});
        link(m, a), link(a, b), link(b, c), link(c, e);
        g = build_path_graph(d);
        auto plan = plan_path(g, g.follower(m));
        if (!plan.playable || plan.loop_start || !same(plan.duration, 13) ||
            !close(pose_at_time(plan, 4).position, {400, 0, 0}, 1e-6) ||
            !close(pose_at_time(plan, 12.5).position, {0, 400, 0}, 1e-6) ||
            !close(pose_at_time(plan, 13).position, {0, 800, 0}, 1e-6))
            return f.label + " misses its nodes";
        if (!same(plan.legs[0].b_angles.y, 370, 1e-6))
            return f.label + " turns the long way round";
        const auto jolt = [&](double t) {
            const double h = 1e-4;
            const auto before = pose_at_time(plan, t - h).position, at = pose_at_time(plan, t).position,
                       after = pose_at_time(plan, t + h).position;
            return length((after - at) - (at - before)) / h;
        };
        if (jolt(4) > 0.1 || jolt(8) > 0.1 || pose_at_time(plan, 0).speed != 0 || pose_at_time(plan, 4).speed < 50)
            return f.label + " jolts at a node";
        const auto drawn = leg_points(plan.legs[1]);
        if (drawn.size() < 3 || !close(drawn.front(), {400, 0, 0}, 1e-6) || !close(drawn.back(), {400, 400, 0}, 1e-6))
            return f.label + " is not drawn as a curve";
        d = {};
        const auto r = camera({{"rb_path_face", "1"}}), p = place("400 0 0", "0 0 0"), q = place("400 400 0", "0 0 0"),
                   s = place("0 400 0", "0 0 0");
        link(r, p), link(p, q), link(q, s), link(s, p);
        g = build_path_graph(d);
        plan = plan_path(g, g.follower(r));
        if (!plan.loop_start || !same(*plan.loop_start, 4) || jolt(4) > 0.1 || jolt(plan.duration) > 0.1)
            return f.label + " jolts where its loop closes";
        const auto pose = pose_at_time(plan, 6);
        if (!close(pose.angles, direction_angles(pose.direction), 1e-6))
            return f.label + " does not look where it goes";
    }
    // Rotator: 90 degrees in 2 s, back after 1 s, again after 1 s.
    {
        d = {};
        const auto r = add({{"classname", "script_mover_lightweight"}, {"editorclass", "script_rotator"}, {"origin", "0 0 0"},
                            {"angles", "0 0 0"}, {"rotation_axis", "yaw"}, {"rotate_to_degrees", "90"}, {"rotate_to_time", "2"},
                            {"rotate_to_return_delay", "1"}, {"rotate_to_loop_time", "1"}});
        const auto g = build_path_graph(d);
        const auto plan = plan_path(g, g.follower(r));
        if (!same(plan.duration, 6) || !same(pose_at_time(plan, 1).angles.y, 45, 1e-6) ||
            !same(pose_at_time(plan, 7).angles.y, 45, 1e-6))
            return "Rotator timing is wrong";
        const auto child = carried(pose_at_time(plan, 2.5), {}, {}, {100, 0, 0}, {});
        if (!close(child.position, {0, 100, 0}, 1e-6))
            return "Carried object is in the wrong place";
    }
    // Whatever can carry players does so from the start, or they slide off while it moves.
    for (const auto &f : catalog().followers)
        if (!f.children.empty() && holds(f.keys, "player_collides") && !enabled(f.write, "player_collides"))
            return f.label + " leaves players behind";
    // Seesaw: the stock script notices players only with the hinge at the underside of the plank, wherever the
    // plank has its own origin.
    for (const char *origin : {"0 0 42", "0 0 48", ""})
        for (const double height : {42.0, 48.0})
        {
            d = {};
            const auto plank = add({{"classname", "func_brush"}}), trigger = add({{"classname", "trigger_multiple"}});
            auto &e = d.entities.front();
            if (*origin)
                e.set_property("origin", origin);
            e.brushes.push_back(make_box(d.next_id++, {-224, -48, 42}, {224, 48, 54}));
            const auto s = add({{"classname", "script_mover_lightweight"}, {"editorclass", "script_seesaw"},
                                {"origin", "0 0 " + std::to_string(height)}});
            link(plank, s), link(s, trigger);
            const auto g = build_path_graph(d);
            const int at = g.follower(s);
            if (at < 0 || g.followers[std::size_t(at)].children.size() != 1 ||
                !catalog().followers[std::size_t(g.followers[std::size_t(at)].type)].attach_children)
                return "Seesaw does not carry its plank";
            const auto plan = plan_path(g, at);
            const bool refused = std::any_of(plan.issues.begin(), plan.issues.end(), [](const Issue &i) { return i.error; });
            if (refused != (height != 42))
                return "Seesaw hinge height is checked wrong";
        }
    return {};
}
} // namespace rsr::map::path

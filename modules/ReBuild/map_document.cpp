#include "formats/rb_triggers_io.hpp"
#include "foundation/job_log.hpp"
#include "formats/map_entity_io.hpp"
#include "formats/map_entity_output.hpp"
#include "formats/map_entity_io.hpp"
#include "formats/map_document.hpp"
#include "formats/map_annotations.hpp"
#include "formats/map_guard_duty.hpp"
#include "formats/map_scripts.hpp"
#include "modules/ReBuild/map_skybox.hpp"
#include "map_empty_map.hpp"
#include "map_reference_map.hpp"
#include <algorithm>
#include <iterator>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <optional>
#include <thread>

namespace rsr::map
{
Vec3 Vec3::operator+(Vec3 b) const
{
    return {x + b.x, y + b.y, z + b.z};
}
Vec3 Vec3::operator-(Vec3 b) const
{
    return {x - b.x, y - b.y, z - b.z};
}
Vec3 Vec3::operator*(double s) const
{
    return {x * s, y * s, z * s};
}
double dot(Vec3 a, Vec3 b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
Vec3 cross(Vec3 a, Vec3 b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
double length(Vec3 a)
{
    return std::sqrt(dot(a, a));
}
Vec3 normalized(Vec3 a)
{
    double l = length(a);
    return l > 1e-12 ? a * (1 / l) : Vec3{};
}
namespace
{
bool finite(Vec3 p)
{
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) && std::abs(p.x) <= 1e7 &&
           std::abs(p.y) <= 1e7 && std::abs(p.z) <= 1e7;
}
bool valid_property_text(std::string_view text)
{
    if (text.size() > 4096)
        return false;
    for (unsigned char c : text)
        if (c < 32)
            return false;
    return true;
}
struct Plane
{
    Vec3 n;
    double d;
};
Plane plane(const Face &f)
{
    auto n = normalized(cross(f.points[2] - f.points[0], f.points[1] - f.points[0]));
    return {n, dot(n, f.points[0])};
}
std::string number(double v)
{
    std::array<char, 64> buffer;
    const auto encoded = std::to_chars(buffer.data(), buffer.data() + buffer.size(), v, std::chars_format::general, 17);
    if (encoded.ec == std::errc{})
        return {buffer.data(), encoded.ptr};
    // The buffer admits every finite double at this precision. Retain the
    // established formatter as a defensive fallback rather than truncating.
    std::ostringstream stream;
    stream.imbue(std::locale::classic());
    stream << std::setprecision(17) << v;
    return stream.str();
}
std::string position(Vec3 v)
{
    return number(v.x) + " " + number(v.y) + " " + number(v.z);
}
// Locale-free fast path for the common "x y z" form (std::from_chars); anything else takes the stream path.
static bool read_position_fast(std::string_view text, Vec3 &p)
{
    const char *at = text.data();
    const char *end = at + text.size();
    double v[3];
    for (auto &value : v)
    {
        while (at < end && (*at == ' ' || *at == '\t'))
            ++at;
        if (at < end && *at == '+')
            ++at;
        if (at == end)
            return false;
        const auto r = std::from_chars(at, end, value);
        if (r.ec != std::errc{} || (r.ptr < end && *r.ptr != ' ' && *r.ptr != '\t'))
            return false;
        at = r.ptr;
    }
    while (at < end && (*at == ' ' || *at == '\t'))
        ++at;
    if (at != end)
        return false;
    p = {v[0], v[1], v[2]};
    return true;
}
bool read_position(std::string_view text, Vec3 &p)
{
    if (read_position_fast(text, p))
        return finite(p);
    std::istringstream s{std::string(text)};
    s.imbue(std::locale::classic());
    std::string extra;
    return bool(s >> p.x >> p.y >> p.z) && !(s >> extra) && finite(p);
}
std::size_t entity_bytes(const Entity &e)
{
    std::size_t bytes = sizeof(Entity) + e.properties.capacity() * sizeof(std::pair<std::string, std::string>) +
                        e.brushes.capacity() * sizeof(Brush) + 128;
    for (auto &p : e.properties)
        bytes += p.first.capacity() + p.second.capacity() + 128;
    for (auto &b : e.brushes)
    {
        bytes += b.faces.capacity() * sizeof(Face) + 64;
        for (auto &f : b.faces)
            bytes += f.material.capacity() + 64;
    }
    return bytes;
}
std::size_t terrain_bytes(const TerrainMesh &t)
{
    std::size_t bytes = sizeof(TerrainMesh) + t.vertices.capacity() * sizeof(TerrainVertex) +
                        t.triangles.capacity() * sizeof(TerrainTriangle) +
                        t.materials.capacity() * sizeof(std::string) + 192;
    for (auto &m : t.materials)
        bytes += m.capacity() + 64;
    bytes += t.material_layers.capacity() * sizeof(std::string);
    for (const auto &m : t.material_layers)
        bytes += m.capacity() + 64;
    return bytes;
}
template <class T, class F> std::size_t patch_bytes(const detail::HistoryPatch<T> &p, F size)
{
    std::size_t bytes = p.remove.capacity() * sizeof(std::size_t) +
                        (p.modify.capacity() + p.insert.capacity()) * sizeof(std::pair<std::size_t, T>);
    for (const auto &item : p.modify)
        bytes += size(item.second);
    for (const auto &item : p.insert)
        bytes += size(item.second);
    return bytes;
}
template <class S> std::size_t step_bytes(const S &s)
{
    return sizeof(S) + patch_bytes(s.entities, entity_bytes) + patch_bytes(s.terrains, terrain_bytes) +
           s.sky.objects.capacity() * sizeof(ObjectId) + annotation_bytes(s.notes) +
           map_scripts::bytes(s.scripts);
}
bool same_point(const TerrainPoint &a, const TerrainPoint &b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}
bool same_decal_source(const TerrainDecalSource &a, const TerrainDecalSource &b)
{
    return a.valid == b.valid && (!a.valid || (same_point(a.hit, b.hit) && same_point(a.normal, b.normal) &&
                                               same_point(a.axis, b.axis) && a.width == b.width &&
                                               a.height == b.height && a.surface_offset == b.surface_offset &&
                                               a.stretch_limit == b.stretch_limit && a.texture == b.texture &&
                                               a.tile == b.tile));
}
bool same_terrain(const TerrainMesh &a, const TerrainMesh &b)
{
    if (a.id != b.id || a.kind != b.kind || a.receives_decals != b.receives_decals || a.materials != b.materials ||
        !same_decal_source(a.decal_source, b.decal_source) || a.uv_projection != b.uv_projection ||
        a.material_layers != b.material_layers || a.vertices.size() != b.vertices.size() ||
        a.triangles.size() != b.triangles.size())
        return false;
    for (std::size_t i = 0; i < a.triangles.size(); ++i)
    {
        const auto &x = a.triangles[i];
        const auto &y = b.triangles[i];
        if (x.indices != y.indices || x.material != y.material || x.gameplay_contents != y.gameplay_contents)
            return false;
    }
    for (std::size_t i = 0; i < a.vertices.size(); ++i)
    {
        const auto &x = a.vertices[i];
        const auto &y = b.vertices[i];
        if (!same_point(x.position, y.position) || x.uv != y.uv || !same_point(x.normal, y.normal) ||
            x.color != y.color || x.material_weights != y.material_weights)
            return false;
    }
    return true;
}
// Applies a reversible patch in place and returns its inverse.
template <class T> detail::HistoryPatch<T> apply_patch(std::vector<T> &v, detail::HistoryPatch<T> &p)
{
    detail::HistoryPatch<T> inverse;
    if (!p.remove.empty())
    {
        inverse.insert.reserve(p.remove.size());
        if (p.remove.front() + p.remove.size() == v.size())
        {
            for (auto i : p.remove)
                inverse.insert.emplace_back(i, std::move(v[i]));
            v.erase(v.begin() + std::ptrdiff_t(p.remove.front()), v.end());
        }
        else
        {
            // Compacted in place from the first removal: nothing before it moves, no second vector is allocated.
            std::size_t r = 0, w = p.remove.front();
            for (std::size_t i = w; i < v.size(); ++i)
            {
                if (r < p.remove.size() && p.remove[r] == i)
                {
                    inverse.insert.emplace_back(i, std::move(v[i]));
                    ++r;
                }
                else
                    v[w++] = std::move(v[i]);
            }
            v.erase(v.begin() + std::ptrdiff_t(w), v.end());
        }
    }
    for (auto &item : p.modify)
    {
        using std::swap;
        swap(v[item.first], item.second);
    }
    inverse.modify = std::move(p.modify);
    if (!p.insert.empty())
    {
        inverse.remove.reserve(p.insert.size());
        if (p.insert.front().first >= v.size())
        {
            for (auto &item : p.insert)
            {
                inverse.remove.push_back(v.size());
                v.push_back(std::move(item.second));
            }
        }
        else
        {
            // Opened in place from the back: only elements after the first insert position move. Item j lands at
            // its position, after the previous item, and at most after every old element (positions past the end
            // append in order).
            const std::size_t old = v.size(), count = p.insert.size();
            inverse.remove.resize(count);
            for (std::size_t j = 0; j < count; ++j)
                inverse.remove[j] = std::max(j ? inverse.remove[j - 1] + 1 : 0, std::min(p.insert[j].first, old + j));
            v.resize(old + count);
            std::size_t source = old;
            for (std::size_t j = count; j-- > 0;)
            {
                const std::size_t at = inverse.remove[j];
                while (source > at - j)
                {
                    --source;
                    v[source + j + 1] = std::move(v[source]);
                }
                v[at] = std::move(p.insert[j].second);
            }
        }
    }
    p = detail::HistoryPatch<T>{};
    return inverse;
}
// Forward patch a->b keyed by object ID; b's changed elements are moved out.
template <class T, class Eq> detail::HistoryPatch<T> diff_patch(const std::vector<T> &a, std::vector<T> &b, Eq eq)
{
    detail::HistoryPatch<T> p;
    std::unordered_map<std::uint64_t, std::size_t> where;
    where.reserve(b.size());
    for (std::size_t j = 0; j < b.size(); ++j)
        where.emplace(b[j].id, j);
    std::vector<std::uint8_t> matched(b.size());
    std::size_t next = 0, common = 0;
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        auto found = where.find(a[i].id);
        if (found == where.end() || found->second < next)
        {
            p.remove.push_back(i);
            continue;
        }
        const auto j = found->second;
        matched[j] = 1;
        next = j + 1;
        if (!eq(a[i], b[j]))
            p.modify.emplace_back(common, std::move(b[j]));
        ++common;
    }
    for (std::size_t j = 0; j < b.size(); ++j)
        if (!matched[j])
            p.insert.emplace_back(j, std::move(b[j]));
    return p;
}
bool safe_material(std::string_view s)
{
    if (s.empty() || s.size() > 4096)
        return false;
    for (unsigned char c : s)
        if (c <= 32 || c == '"' || c == '{' || c == '}' || c == '(' || c == ')' || c == '[' || c == ']')
            return false;
    return s.find("//") == s.npos && s.find("/*") == s.npos;
}
std::string quote(std::string_view v)
{
    std::string r = "\"";
    for (char c : v)
    {
        if (c == '\\' || c == '"')
            r += '\\';
        r += c;
    }
    return r + '"';
}
struct Token
{
    std::string text;
    bool quoted{};
    std::size_t line{1};
};
class Reader
{
    std::string_view src;
    std::size_t pos{}, line{1};
    Limits lim;

  public:
    Token current;
    Reader(std::string_view s, Limits l) : src(s), lim(l) { next(); }
    [[noreturn]] void fail(const std::string &msg) const
    {
        throw std::runtime_error("Line " + std::to_string(current.line) + ": " + msg);
    }
    void next()
    {
        while (pos < src.size())
        {
            unsigned char c = src[pos];
            if (c <= 32)
            {
                if (c == '\n')
                    ++line;
                ++pos;
                continue;
            }
            if (src.substr(pos, 2) == "//")
            {
                while (pos < src.size() && src[pos] != '\n')
                    ++pos;
                continue;
            }
            if (src.substr(pos, 2) == "/*")
            {
                auto end = src.find("*/", pos + 2);
                if (end == src.npos)
                    fail("unterminated comment");
                while (pos < end + 2)
                {
                    if (src[pos++] == '\n')
                        ++line;
                }
                continue;
            }
            break;
        }
        current = {"", false, line};
        if (pos == src.size())
            return;
        char c = src[pos++];
        if (c == '"')
        {
            current.quoted = true;
            bool closed = false;
            while (pos < src.size())
            {
                c = src[pos++];
                if (c == '"')
                {
                    closed = true;
                    break;
                }
                if (c == '\n' || c == '\r' || c == '\0')
                    fail("control character in quoted string");
                if (c == '\\')
                {
                    if (pos == src.size())
                        fail("unterminated escape");
                    c = src[pos++];
                    if (c != '\\' && c != '"')
                        fail("unsupported string escape");
                }
                current.text += c;
                if (current.text.size() > lim.token_bytes)
                    fail("token exceeds limit");
            }
            if (!closed)
                fail("unterminated string");
            return;
        }
        if (c == '{' || c == '}' || c == '(' || c == ')' || c == '[' || c == ']')
        {
            current.text = c;
            return;
        }
        current.text = c;
        while (pos < src.size())
        {
            c = src[pos];
            if (static_cast<unsigned char>(c) <= 32 || c == '{' || c == '}' || c == '(' || c == ')' || c == '[' ||
                c == ']' || c == '"')
                break;
            current.text += c;
            ++pos;
            if (current.text.size() > lim.token_bytes)
                fail("token exceeds limit");
        }
    }
    bool is(std::string_view s) const { return !current.quoted && current.text == s; }
    void expect(std::string_view s)
    {
        if (!is(s))
            fail("expected '" + std::string(s) + "', got '" + current.text + "'");
        next();
    }
    double numeric()
    {
        if (current.quoted || current.text.empty())
            fail("expected number");
        const char *first = current.text.data();
        const char *last = first + current.text.size();
        // Floating from_chars deliberately excludes a leading plus. Classic
        // map numbers accepted it, so admit exactly that existing spelling.
        if (*first == '+')
        {
            ++first;
            if (first == last || *first == '+' || *first == '-')
                fail("invalid number");
        }
        const char *significant = first;
        if (significant != last && *significant == '-')
            ++significant;
        const bool legacy_hex =
            last - significant >= 2 && significant[0] == '0' && (significant[1] == 'x' || significant[1] == 'X');
        double value{};
        const auto parsed = std::from_chars(first, last, value, std::chars_format::general);
        if (legacy_hex || parsed.ec == std::errc::result_out_of_range ||
            (parsed.ec == std::errc{} && std::fpclassify(value) == FP_SUBNORMAL))
        {
            // Preserve the established standard-library underflow/range policy
            // and hexadecimal spellings without a stream per normal
            // coordinate or UV scalar. Conversion never weakens finite checks.
            std::istringstream legacy(current.text);
            legacy.imbue(std::locale::classic());
            char extra;
            if (!(legacy >> value) || (legacy >> extra) || !std::isfinite(value))
                fail("invalid number");
        }
        else if (parsed.ec != std::errc{} || parsed.ptr != last || !std::isfinite(value))
            fail("invalid number");
        next();
        return value;
    }
    int integer()
    {
        double v = numeric();
        if (v < std::numeric_limits<int>::min() || v > std::numeric_limits<int>::max() || v != std::trunc(v))
            fail("expected 32-bit integer flag");
        return static_cast<int>(v);
    }
    Vec3 point()
    {
        expect("(");
        Vec3 v{numeric(), numeric(), numeric()};
        expect(")");
        if (!finite(v))
            fail("point outside supported coordinate range");
        return v;
    }
};
}
std::string Entity::property(std::string_view key) const
{
    for (auto &p : properties)
        if (p.first == key)
            return p.second;
    return {};
}
void Entity::set_property(std::string key, std::string value)
{
    for (auto &p : properties)
        if (p.first == key)
        {
            p.second = std::move(value);
            return;
        }
    properties.emplace_back(std::move(key), std::move(value));
}
Vec3 Entity::origin() const
{
    Vec3 p{};
    for (const auto &kv : properties)
        if (kv.first == "origin")
        {
            read_position(kv.second, p);
            break;
        }
    return p;
}

void Entity::move(const std::function<Vec3(Vec3)> &to)
{
    // A brush entity without an origin key is placed by its brushes alone.
    if (brushes.empty() || !property("origin").empty())
        set_property("origin", position(to(origin())));
    if (Vec3 probe{}; read_position(property("lightingorigin_position"), probe))
        set_property("lightingorigin_position", position(to(probe)));
}

bool polygons(const Brush &b, std::vector<FacePolygon> &result, std::string &error)
{
    result.clear();
    error.clear();
    if (b.faces.size() < brush_min_planes)
    {
        error = "Brush needs at least " + std::to_string(brush_min_planes) + " planes";
        return false;
    }
    std::vector<Plane> planes;
    for (const auto &f : b.faces)
    {
        if (!valid_gameplay_contents(f.gameplay_contents))
        {
            error = "Unsupported authored gameplay contents";
            return false;
        }
        for (auto p : f.points)
            if (!finite(p))
            {
                error = "Invalid brush coordinate";
                return false;
            }
        auto p = plane(f);
        if (length(p.n) < 0.5)
        {
            error = "Degenerate brush plane";
            return false;
        }
        for (auto prev : planes)
            if (dot(prev.n, p.n) > 1 - 1e-9 && std::abs(prev.d - p.d) < 1e-5)
            {
                error = "Duplicate brush plane";
                return false;
            }
        planes.push_back(p);
    }
    std::vector<Vec3> vertices;
    for (std::size_t i = 0; i < planes.size(); ++i)
        for (std::size_t j = i + 1; j < planes.size(); ++j)
            for (std::size_t k = j + 1; k < planes.size(); ++k)
            {
                auto a = planes[i], c = planes[j], d = planes[k];
                auto cd = cross(c.n, d.n);
                double det = dot(a.n, cd);
                if (std::abs(det) < 1e-9)
                    continue;
                auto p = (cd * a.d + cross(d.n, a.n) * c.d + cross(a.n, c.n) * d.d) * (1 / det);
                if (!finite(p))
                    continue;
                bool inside = true;
                for (auto q : planes)
                    if (dot(q.n, p) > q.d + 1e-5)
                    {
                        inside = false;
                        break;
                    }
                if (inside &&
                    std::none_of(vertices.begin(), vertices.end(), [&](Vec3 v) { return length(v - p) < 1e-5; }))
                    vertices.push_back(p);
            }
    if (vertices.size() < 4)
    {
        error = "Empty or unbounded brush; check plane winding";
        return false;
    }
    for (std::size_t i = 0; i < planes.size(); ++i)
    {
        FacePolygon polygon;
        polygon.face_index = i;
        auto p = planes[i];
        Vec3 center{};
        for (auto v : vertices)
            if (std::abs(dot(p.n, v) - p.d) < 1e-4)
            {
                polygon.vertices.push_back(v);
                center = center + v;
            }
        if (polygon.vertices.size() < 3)
        {
            error = "Redundant or unbounded brush plane";
            result.clear();
            return false;
        }
        center = center * (1.0 / polygon.vertices.size());
        auto u = normalized(polygon.vertices.front() - center), v = cross(p.n, u);
        std::sort(polygon.vertices.begin(), polygon.vertices.end(), [&](Vec3 left, Vec3 right) {
            return std::atan2(dot(left - center, v), dot(left - center, u)) <
                   std::atan2(dot(right - center, v), dot(right - center, u));
        });
        result.push_back(std::move(polygon));
    }
    // Every convex-polyhedron edge must belong to exactly two faces. This also
    // rejects unbounded halfspaces whose finite intersections resemble a solid.
    for (auto &face : result)
        for (std::size_t i = 0; i < face.vertices.size(); ++i)
        {
            auto edge_a = face.vertices[i], edge_b = face.vertices[(i + 1) % face.vertices.size()];
            int sharing = 0;
            for (auto &other : result)
            {
                bool has_a = false, has_b = false;
                for (auto v : other.vertices)
                {
                    has_a |= length(v - edge_a) < 1e-5;
                    has_b |= length(v - edge_b) < 1e-5;
                }
                if (has_a && has_b)
                    ++sharing;
            }
            if (sharing != 2)
            {
                error = "Brush is not a closed convex solid";
                result.clear();
                return false;
            }
        }
    double volume = 0;
    for (auto &f : result)
        for (std::size_t i = 1; i + 1 < f.vertices.size(); ++i)
            volume += dot(f.vertices[0], cross(f.vertices[i], f.vertices[i + 1])) / 6;
    if (std::abs(volume) < 1e-7)
    {
        error = "Brush has zero volume";
        result.clear();
        return false;
    }
    return true;
}

Brush make_box(ObjectId id, Vec3 lo, Vec3 hi, std::string material)
{
    Brush b;
    b.id = id;
    if (!finite(lo) || !finite(hi) || lo.x >= hi.x || lo.y >= hi.y || lo.z >= hi.z)
        return b;
    Vec3 a{lo.x, lo.y, lo.z}, c{hi.x, hi.y, hi.z};
    auto add = [&](Vec3 p, Vec3 q, Vec3 r) {
        Face f;
        f.points = {p, q, r};
        f.material = material;
        b.faces.push_back(std::move(f));
    };
    add(a, {lo.x, hi.y, lo.z}, {lo.x, hi.y, hi.z});
    add(c, {hi.x, hi.y, lo.z}, {hi.x, lo.y, lo.z});
    add(a, {lo.x, lo.y, hi.z}, {hi.x, lo.y, hi.z});
    add(c, {lo.x, hi.y, lo.z}, {hi.x, hi.y, lo.z});
    add(a, {hi.x, lo.y, lo.z}, {hi.x, hi.y, lo.z});
    add(c, {hi.x, lo.y, hi.z}, {lo.x, lo.y, hi.z});
    return b;
}

// Classic .map carries projected sky membership as one RUT bookkeeping key per entity, written on save and
// consumed on load (never kept in the document): "e" marks the entity itself, a number marks its brush at that
// position. Positions and file order are what a .map preserves, so membership survives id renumbering.
constexpr const char *sky_member_key = "_resource_sky_member";
bool read_sky_members(std::string_view value, const Entity &e, std::vector<ObjectId> &members)
{
    while (!value.empty())
    {
        const auto end = std::min(value.find(','), value.size());
        const auto item = value.substr(0, end);
        value.remove_prefix(std::min(end + 1, value.size()));
        if (item == "e")
        {
            members.push_back(e.id);
            continue;
        }
        std::size_t at = 0;
        const auto r = std::from_chars(item.data(), item.data() + item.size(), at);
        if (r.ec != std::errc{} || r.ptr != item.data() + item.size() || at >= e.brushes.size())
            return false;
        members.push_back(e.brushes[at].id);
    }
    return true;
}
std::string sky_member_marks(const Document &d, const Entity &e)
{
    const auto &objects = d.projected_sky.objects;
    const auto member = [&](ObjectId id) { return std::binary_search(objects.begin(), objects.end(), id); };
    std::string marks;
    if (member(e.id))
        marks = "e";
    for (std::size_t i = 0; i < e.brushes.size(); ++i)
        if (member(e.brushes[i].id))
            marks += (marks.empty() ? "" : ",") + std::to_string(i);
    return marks;
}
bool parse(std::string_view src, Document &out, std::string &error, Limits limits)
{
    error.clear();
    try
    {
        if (src.size() > limits.bytes)
            throw std::runtime_error("Map exceeds byte limit");
        if (src.find('\0') != src.npos)
            throw std::runtime_error("Binary NUL is not valid map text");
        Reader r(src, limits);
        Document d;
        std::size_t count = 0;
        std::vector<ObjectId> sky_members;
        while (!r.current.text.empty() || r.current.quoted)
        {
            if (d.entities.size() >= limits.entities)
                r.fail("entity limit exceeded");
            r.expect("{");
            Entity e;
            e.id = d.next_id++;
            std::unordered_set<std::string> property_keys;
            std::vector<std::string> repeated;
            while (!r.is("}"))
            {
                if (r.current.quoted)
                {
                    auto key = r.current.text;
                    r.next();
                    if (!r.current.quoted)
                        r.fail("entity values must be quoted");
                    if (!property_keys.insert(key).second &&
                        (!(entity_output::event_key(key, e.property("classname")) || rb_triggers::extra_output(key)) ||
                         d.entities.empty()))
                        repeated.push_back(key);
                    e.properties.emplace_back(std::move(key), r.current.text);
                    r.next();
                    continue;
                }
                if (!r.is("{"))
                    r.fail("unsupported entity construct");
                r.next();
                if (!r.is("("))
                    r.fail("unsupported brush format (only classic plane-triplet brushes are supported)");
                Brush b;
                b.id = d.next_id++;
                if (++count > limits.brushes)
                    r.fail("brush limit exceeded");
                while (r.is("("))
                {
                    if (b.faces.size() >= limits.faces_per_brush)
                        r.fail("face limit exceeded");
                    Face f;
                    f.points = {r.point(), r.point(), r.point()};
                    if (r.current.quoted || !safe_material(r.current.text))
                        r.fail("invalid material name");
                    f.material = r.current.text;
                    r.next();
                    f.uv = {r.numeric(), r.numeric(), r.numeric(), r.numeric(), r.numeric()};
                    if (f.uv.scale_u == 0 || f.uv.scale_v == 0)
                        r.fail("zero texture scale");
                    if (!r.is("(") && !r.is("}"))
                    {
                        f.has_flags = true;
                        f.flags = {r.integer(), r.integer(), r.integer()};
                    }
                    b.faces.push_back(std::move(f));
                }
                r.expect("}");
                std::vector<FacePolygon> mesh;
                std::string why;
                if (!polygons(b, mesh, why))
                    r.fail(why);
                e.brushes.push_back(std::move(b));
            }
            r.expect("}");
            if (!rb_triggers::valid_extra_repeats(e))
                r.fail("duplicate entity key");
            // Output declarations can precede classname in the source.
            if (!repeated.empty())
            {
                const auto type = e.property("classname");
                for (const auto &key : repeated)
                    if (!rb_is_output_s3(type, key))
                        r.fail("duplicate entity key");
            }
            if (e.property("classname").empty())
                r.fail("entity requires classname");
            if (const auto marks = e.property(sky_member_key); !marks.empty())
            {
                if (!read_sky_members(marks, e, sky_members))
                    r.fail("invalid projected sky membership");
                std::erase_if(e.properties, [](const auto &kv) { return kv.first == sky_member_key; });
            }
            if (e.property("classname") == "worldspawn" && !d.entities.empty())
                r.fail("worldspawn must be the first and only world entity");
            if (!e.property("origin").empty())
            {
                Vec3 p;
                if (!read_position(e.property("origin"), p))
                    r.fail("invalid entity origin");
            }
            d.entities.push_back(std::move(e));
        }
        if (d.entities.empty() || d.entities.front().property("classname") != "worldspawn")
            throw std::runtime_error("First entity must be worldspawn");
        if (!sky_members.empty())
        { // The region's camera is the map's sky camera; the strict region checks of the native project apply.
            SkyCameraInspection camera;
            std::string why;
            if (!inspect_sky_camera(d, camera, why))
                throw std::runtime_error("Projected sky membership: " + why);
            std::sort(sky_members.begin(), sky_members.end());
            d.projected_sky = {camera.entity_id, std::move(sky_members)};
            if (!validate_projected_sky_region(d, why))
                throw std::runtime_error(why);
        }
        out = std::move(d);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}

namespace
{
bool entity_text_ok(const std::string &s)
{
    if (s.size() > 4096)
        return false;
    for (char c : s)
        if (c == '\n' || c == '\r' || c == '\0')
            return false;
    return true;
}
bool quick_origin(std::string_view text)
{
    Vec3 p{};
    const char *at = text.data();
    const char *end = at + text.size();
    double *out[] = {&p.x, &p.y, &p.z};
    for (int i = 0; i < 3; ++i)
    {
        if (i)
        {
            if (at == end || *at != ' ')
                return false;
            ++at;
        }
        auto r = std::from_chars(at, end, *out[i], std::chars_format::general);
        if (r.ec != std::errc{} || std::fpclassify(*out[i]) == FP_SUBNORMAL)
            return false;
        at = r.ptr;
    }
    return at == end && finite(p);
}
bool origin_ok(std::string_view text)
{
    if (quick_origin(text))
        return true;
    Vec3 p;
    return read_position(text, p);
}
bool validate_entity(const Entity &e, std::size_t index, std::size_t &brushes, std::vector<FacePolygon> &mesh,
                     std::unordered_set<std::string_view> &keys, std::string &error);
bool validate_brush(const Brush &b, std::vector<FacePolygon> &mesh, std::string &error);
// Same acceptance as a serialize->parse round trip, without producing text.
bool validate_entities(const Document &d, std::string &error)
{
    const Limits limits{};
    if (d.entities.size() > limits.entities)
    {
        error = "Entity limit exceeded";
        return false;
    }
    if (d.entities.empty() || d.entities.front().property("classname") != "worldspawn")
    {
        error = "First entity must be worldspawn";
        return false;
    }
    std::size_t brushes = 0;
    std::vector<FacePolygon> mesh;
    std::unordered_set<std::string_view> keys;
    for (std::size_t index = 0; index < d.entities.size(); ++index)
        if (!validate_entity(d.entities[index], index, brushes, mesh, keys, error))
            return false;
    return true;
}
// One brush: materials, texture projection and a closed convex solid (same acceptance as a round trip).
bool validate_brush(const Brush &b, std::vector<FacePolygon> &mesh, std::string &error)
{
    for (const auto &f : b.faces)
    {
        if (!safe_material(f.material))
        {
            error = "Invalid material name";
            return false;
        }
        const auto &uv = f.uv;
        if (!std::isfinite(uv.shift_u) || !std::isfinite(uv.shift_v) || !std::isfinite(uv.rotation) ||
            !std::isfinite(uv.scale_u) || !std::isfinite(uv.scale_v) || uv.scale_u == 0 || uv.scale_v == 0)
        {
            error = "Invalid texture projection";
            return false;
        }
    }
    std::string why;
    if (!polygons(b, mesh, why))
    {
        error = why;
        return false;
    }
    return true;
}
// One entity at document position `index` (0 is the worldspawn slot); `brushes` counts brushes across calls.
bool validate_entity(const Entity &e, std::size_t index, std::size_t &brushes, std::vector<FacePolygon> &mesh,
                     std::unordered_set<std::string_view> &keys, std::string &error)
{
    const Limits limits{};
    {
        const std::string *classname = nullptr;
        const std::string *origin = nullptr;
        const bool few_properties = e.properties.size() <= 16;
        if (!few_properties)
            keys.clear();
        for (std::size_t i = 0; i < e.properties.size(); ++i)
        {
            const auto &key = e.properties[i].first;
            const auto &value = e.properties[i].second;
            if (!entity_text_ok(key) || !entity_text_ok(value))
            {
                error = "Entity property text cannot be represented";
                return false;
            }
            bool duplicate = false;
            if (few_properties)
            {
                for (std::size_t j = 0; j < i; ++j)
                    if (e.properties[j].first == key)
                    {
                        duplicate = true;
                        break;
                    }
            }
            else
                duplicate = !keys.insert(key).second;
            if (duplicate && (!(entity_output::event_key(key, e.property("classname")) ||
                                rb_triggers::extra_output(key) || rb_is_output_s3(e.property("classname"), key)) ||
                              index == 0))
            {
                error = "Duplicate entity key";
                return false;
            }
            else if (key == "classname")
                classname = &value;
            else if (key == "origin")
                origin = &value;
        }
        if (!classname || classname->empty())
        {
            error = "Entity requires classname";
            return false;
        }
        if (!rb_triggers::valid_extra_repeats(e))
        {
            error = "Duplicate entity key";
            return false;
        }
        if (index && *classname == "worldspawn")
        {
            error = "worldspawn must be the first and only world entity";
            return false;
        }
        if (origin && !origin->empty() && !origin_ok(*origin))
        {
            error = "Invalid entity origin";
            return false;
        }
        for (const auto &b : e.brushes)
        {
            if (++brushes > limits.brushes)
            {
                error = "Brush limit exceeded";
                return false;
            }
            if (!validate_brush(b, mesh, error))
                return false;
        }
    }
    return true;
}
void write_entities(const Document &d, std::string &s, bool sky_members = false)
{
    for (auto &e : d.entities)
    {
        s += "{\n";
        for (auto &p : e.properties)
        {
            if (p.first == sky_member_key)
                continue;
            s += quote(p.first);
            s += ' ';
            s += quote(p.second);
            s += '\n';
        }
        if (sky_members)
            if (const auto marks = sky_member_marks(d, e); !marks.empty())
            {
                s += quote(sky_member_key);
                s += ' ';
                s += quote(marks);
                s += '\n';
            }
        for (auto &b : e.brushes)
        {
            s += "{\n";
            for (auto &f : b.faces)
            {
                for (auto p : f.points)
                {
                    s += "( ";
                    s += position(p);
                    s += " ) ";
                }
                s += f.material;
                for (double v : {f.uv.shift_u, f.uv.shift_v, f.uv.rotation, f.uv.scale_u, f.uv.scale_v})
                {
                    s += ' ';
                    s += number(v);
                }
                if (f.has_flags)
                    for (int flag : f.flags)
                    {
                        s += ' ';
                        s += std::to_string(flag);
                    }
                s += '\n';
            }
            s += "}\n";
        }
        s += "}\n";
    }
}
}
bool serialize_project_brushes(const Document &d, std::string &out, std::string &error)
{
    try
    {
        std::string text;
        write_entities(d, text);
        out = std::move(text);
        error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool serialize(const Document &d, std::string &out, std::string &error, bool allow_gameplay_projection)
{
    if (!validate_projected_sky_region(d, error))
        return false;
    if (!d.terrains.empty())
    {
        error = "Classic .map cannot represent terrain; save the native .rmap project";
        return false;
    }
    if (!allow_gameplay_projection)
        for (const auto &e : d.entities)
            for (const auto &b : e.brushes)
                for (const auto &f : b.faces)
                    if (f.gameplay_contents != GameplayContents::None)
                    {
                        error = "Classic .map cannot retain gameplay restrictions; save the native .rmap project";
                        return false;
                    }
    if (!d.next_id || d.next_id > max_next_id)
    {
        error = "Invalid next object ID";
        return false;
    }
    std::unordered_set<ObjectId> ids;
    auto valid_id = [&](ObjectId id) {
        return id && id <= max_object_id && id < d.next_id && ids.insert(id).second;
    };
    for (auto &e : d.entities)
    {
        if (!valid_id(e.id))
        {
            error = "Invalid, duplicate or unreserved entity ID";
            return false;
        }
        for (auto &b : e.brushes)
        {
            if (!valid_id(b.id))
            {
                error = "Invalid, duplicate or unreserved brush ID";
                return false;
            }
            for (const auto &f : b.faces)
                if (!valid_gameplay_contents(f.gameplay_contents))
                {
                    error = "Unsupported authored gameplay contents";
                    return false;
                }
        }
    }
    if (!validate_entities(d, error))
        return false;
    std::string text;
    write_entities(d, text, true);
    out = std::move(text);
    error.clear();
    return true;
}

Editor::Editor()
{
    reset();
}
bool Editor::reset()
{
    if (id_clock_ >= max_object_id)
        return false;
    before_write();
    mirror_reset();
    locate_reset();
    document_ = {};
    document_.next_id = ++id_clock_;
    Entity e;
    e.id = document_.next_id++;
    e.set_property("classname", "worldspawn");
    document_.entities.push_back(e);
    id_clock_ = document_.next_id - 1;
    clear_selection();
    clear_history();
    sculpt_cache_.clear();
    load_generation_ = revision_ = saved_revision_ = ++clock_;
    return true;
}
bool Editor::start_map(StartMap which, std::string &error)
{
    if (which == StartMap::File)
    {
        error = "A map file is opened, not started";
        return false;
    }
    if (!reset())
    {
        error = "Cannot create map: object identity space exhausted";
        return false;
    }
    // Contents come from foundation/profiles/rebuild (empty-map.json, reference-map.json): data-free items now; items
    // read from the installed game are added by empty_map_poll and reference_map_poll, so the UI never waits here.
    ReferenceMapReport report;
    if (!(which == StartMap::Reference ? author_reference_map(*this, report, error) : author_empty_map(*this, error)))
        return false;
    clear_selection();
    clear_history();
    saved_revision_ = revision_;
    return true;
}
void Editor::select(ObjectId id, bool additive)
{
    sculpt_cache_.clear();
    const bool found = id && known_ids(std::span<const ObjectId>(&id, 1));
    if (!additive)
    {
        if (found && selection_.size() == 1 && selection_.front() == id)
            return;
        if (selection_.empty() && !found)
            return;
        selection_.clear();
        if (found)
            selection_.push_back(id);
        ++selection_revision_;
    }
    else if (found && std::find(selection_.begin(), selection_.end(), id) == selection_.end())
    {
        selection_.push_back(id);
        ++selection_revision_;
    }
}
bool Editor::known_ids(std::span<const ObjectId> ids)
{
    std::size_t unresolved = 0;
    locate_entities(ids, &unresolved);
    return unresolved == 0;
}
void Editor::clear_history()
{
    undo_.clear();
    redo_.clear();
    undo_bytes_ = redo_bytes_ = 0;
    merge_entities_.clear();
    merge_terrains_.clear();
    transaction_ = transaction_committed_ = false;
}
bool Editor::select_many(std::span<const ObjectId> ids, std::string &error)
{
    error.clear();
    try
    {
        std::unordered_set<ObjectId> seen;
        seen.reserve(ids.size());
        for (auto id : ids)
            if (!id || !seen.insert(id).second)
            {
                error = "Selection batch contains zero or duplicate object IDs";
                return false;
            }
        if (!known_ids(ids))
        {
            error = "Selection batch refers to missing objects";
            return false;
        }
        if (ids.size() == selection_.size() && std::equal(ids.begin(), ids.end(), selection_.begin()))
            return true;
        std::vector<ObjectId> next(ids.begin(), ids.end());
        selection_.swap(next);
        ++selection_revision_;
        sculpt_cache_.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool Editor::load(std::string_view s, std::string &error)
{
    Document d;
    if (!parse(s, d, error))
        return false;
    if (id_clock_ > max_object_id || d.next_id - 1 > max_object_id - id_clock_)
    {
        error = "Object ID range exhausted";
        return false;
    }
    std::unordered_map<ObjectId, ObjectId> renumbered;
    const auto renumber = [&](ObjectId &id) {
        renumbered.emplace(id, ++id_clock_);
        id = id_clock_;
    };
    for (auto &e : d.entities)
    {
        renumber(e.id);
        for (auto &b : e.brushes)
            renumber(b.id);
    }
    if (d.projected_sky.camera)
    { // parse keeps file order, so the renumbered region stays sorted; ids are remapped, never re-derived
        d.projected_sky.camera = renumbered.at(d.projected_sky.camera);
        for (auto &id : d.projected_sky.objects)
            id = renumbered.at(id);
    }
    d.next_id = id_clock_ + 1;
    before_write();
    // The reader mirror belongs to the old document: copying the new one into it element by element would keep the
    // old map's per-object capacity alive, so the next snapshot starts from an empty mirror.
    mirror_.reset();
    mirror_reset();
    locate_reset();
    document_ = std::move(d);
    clear_selection();
    clear_history();
    sculpt_cache_.clear();
    revision_ = saved_revision_ = ++clock_;
    return true;
}
namespace
{
// deep = false: ids, id allocator and projected sky only (plus the worldspawn slot); the caller validates entity and
// terrain content itself (apply_document: only what differs from the already-validated document).
bool validate_native_ids(const Document &d, std::unordered_set<ObjectId> &ids, std::string &error, bool deep = true,
                         ObjectId *offending = nullptr)
{
    if (deep ? !validate_entities(d, error)
             : (d.entities.empty() || d.entities.front().property("classname") != "worldspawn"))
    {
        if (!deep)
            error = "First entity must be worldspawn";
        return false;
    }
    ids.reserve(d.entities.size() + d.terrains.size() + 64);
    ObjectId maximum = 0;
    auto admit = [&](ObjectId id) {
        maximum = std::max(maximum, id);
        if (id != 0 && ids.insert(id).second)
            return true;
        if (offending)
            *offending = id;
        return false;
    };
    for (auto &e : d.entities)
    {
        if (!admit(e.id))
        {
            error = "Duplicate or zero object ID";
            return false;
        }
        for (auto &b : e.brushes)
            if (!admit(b.id))
            {
                error = "Duplicate or zero brush ID";
                return false;
            }
    }
    for (auto &t : d.terrains)
    {
        if (!admit(t.id))
        {
            error = "Duplicate or zero terrain ID";
            return false;
        }
        if (deep && !validate_terrain(t, error))
            return false;
    }
    if (d.next_id <= maximum || d.next_id > max_next_id || maximum > max_object_id)
    {
        error = "Invalid or exhausted next object ID";
        return false;
    }
    if (!validate_projected_sky_region(d, error))
        return false;
    error.clear();
    return true;
}
}
bool validate_native_document(const Document &d, std::string &error, ObjectId *offending)
{
    if (offending)
        *offending = 0;
    std::unordered_set<ObjectId> ids;
    return validate_native_ids(d, ids, error, true, offending);
}
bool Editor::load_document(Document d, std::string &error)
{
    std::unordered_set<ObjectId> ids;
    if (!validate_native_ids(d, ids, error) || !map_scripts::validate(d.scripts, error))
        return false;
    id_clock_ = std::max(id_clock_, d.next_id - 1);
    d.next_id = id_clock_ + 1;
    before_write();
    // The reader mirror belongs to the old document: copying the new one into it element by element would keep the
    // old map's per-object capacity alive, so the next snapshot starts from an empty mirror.
    mirror_.reset();
    mirror_reset();
    locate_reset();
    document_ = std::move(d);
    locate_build(); // with the load, so the first selection or edit does not pay the whole-map pass
    clear_selection();
    clear_history();
    sculpt_cache_.clear();
    load_generation_ = import_revision_ = revision_ = saved_revision_ = ++clock_;
    error.clear();
    return true;
}
bool Editor::apply_document(Document d, std::string &error)
{
    std::unordered_set<ObjectId> ids;
    if (!validate_native_ids(d, ids, error, false) || !map_scripts::validate(d.scripts, error))
        return false;
    // Same acceptance as a full validation: document_ content was validated when it entered, so only the entities
    // and terrains that differ from it are checked (the diff is the commit's own; nothing is written on failure).
    const ObjectId world = d.entities.front().id;
    Step change;
    change.entities =
        diff_patch(document_.entities, d.entities, [](const Entity &a, const Entity &b) { return a == b; });
    change.terrains = diff_patch(document_.terrains, d.terrains, same_terrain);
    {
        std::size_t brushes = 0;
        std::vector<FacePolygon> mesh;
        std::unordered_set<std::string_view> keys;
        const auto check = [&](const Entity &e) {
            return validate_entity(e, e.id == world ? 0 : 1, brushes, mesh, keys, error);
        };
        for (const auto &item : change.entities.modify)
            if (!check(item.second))
                return false;
        for (const auto &item : change.entities.insert)
            if (!check(item.second))
                return false;
        for (const auto &item : change.terrains.modify)
            if (!validate_terrain(item.second, error))
                return false;
        for (const auto &item : change.terrains.insert)
            if (!validate_terrain(item.second, error))
                return false;
    }
    error.clear();
    end_transaction();
    id_clock_ = std::max(id_clock_, d.next_id - 1);
    d.next_id = id_clock_ + 1;
    change.has_sky = true;
    change.sky = std::move(d.projected_sky);
    if (d.annotations != document_.annotations)
    {
        change.has_notes = true;
        change.notes = std::move(d.annotations);
    }
    if (d.scripts != document_.scripts)
    {
        change.has_scripts = true;
        change.scripts = std::move(d.scripts);
    }
    commit(std::move(change));
    if (std::erase_if(selection_, [&](ObjectId id) { return !ids.contains(id); }))
        ++selection_revision_;
    return true;
}
bool Editor::replace_objects(std::vector<Entity> entities, std::vector<TerrainMesh> terrains, std::string &error)
{
    error.clear();
    std::unordered_map<ObjectId, std::size_t> wanted_entities, wanted_terrains; // id -> position in the inputs
    for (std::size_t i = 0; i < entities.size(); ++i)
        if (!wanted_entities.emplace(entities[i].id, i).second)
        {
            error = "Replacement lists an entity twice";
            return false;
        }
    for (std::size_t i = 0; i < terrains.size(); ++i)
        if (!wanted_terrains.emplace(terrains[i].id, i).second)
        {
            error = "Replacement lists a mesh twice";
            return false;
        }
    Step change;
    std::size_t found = 0;
    {
        std::size_t brushes = 0;
        std::vector<FacePolygon> mesh;
        std::unordered_set<std::string_view> keys;
        auto brush_ids = [](const Entity &e) {
            std::vector<ObjectId> v;
            v.reserve(e.brushes.size());
            for (const auto &b : e.brushes)
                v.push_back(b.id);
            std::sort(v.begin(), v.end());
            return v;
        };
        for (std::size_t ei = 0; ei < document_.entities.size() && found < entities.size(); ++ei)
        {
            const auto w = wanted_entities.find(document_.entities[ei].id);
            if (w == wanted_entities.end())
                continue;
            ++found;
            const auto &current = document_.entities[ei];
            auto &e = entities[w->second];
            if (e == current)
                continue;
            if (brush_ids(e) != brush_ids(current))
            {
                error = "Replacement changes an entity's brushes";
                return false;
            }
            if (!validate_entity(e, ei == 0 ? 0 : 1, brushes, mesh, keys, error))
                return false;
            change.entities.modify.emplace_back(ei, std::move(e));
        }
        if (found != entities.size())
        {
            error = "Replacement lists a missing entity";
            return false;
        }
    }
    found = 0;
    for (std::size_t ti = 0; ti < document_.terrains.size() && found < terrains.size(); ++ti)
    {
        const auto w = wanted_terrains.find(document_.terrains[ti].id);
        if (w == wanted_terrains.end())
            continue;
        ++found;
        auto &t = terrains[w->second];
        if (same_terrain(t, document_.terrains[ti]))
            continue;
        if (!validate_terrain(t, error))
            return false;
        change.terrains.modify.emplace_back(ti, std::move(t));
    }
    if (found != terrains.size())
    {
        error = "Replacement lists a missing mesh";
        return false;
    }
    if (change.entities.empty() && change.terrains.empty())
        return false;
    end_transaction();
    commit(std::move(change));
    return true;
}
bool Editor::insert_entities(std::vector<Brush> world_brushes, std::vector<Entity> entities,
                             std::vector<ObjectId> &ids, std::string &error, std::vector<TerrainMesh> terrains)
{
    error.clear();
    if (world_brushes.empty() && entities.empty() && terrains.empty())
        return true;
    if (document_.entities.empty() || document_.entities.front().property("classname") != "worldspawn")
    {
        error = "The map has no worldspawn for new brushes.";
        return false;
    }
    std::size_t need = world_brushes.size() + entities.size() + terrains.size();
    for (const auto &e : entities)
        need += e.brushes.size();
    if (id_clock_ >= max_object_id || need > max_object_id - id_clock_)
    {
        error = "Object ID limit reached.";
        return false;
    }
    // Existing content was validated when it entered; only the new objects are checked (entity slot >= 1, so a
    // second worldspawn is refused as in validate_entities).
    {
        std::size_t brushes = 0;
        std::vector<FacePolygon> mesh;
        std::unordered_set<std::string_view> keys;
        for (const auto &b : world_brushes)
            if (!validate_brush(b, mesh, error))
                return false;
        for (std::size_t i = 0; i < entities.size(); ++i)
            if (!validate_entity(entities[i], i + 1, brushes, mesh, keys, error))
                return false;
        for (const auto &t : terrains)
            if (!validate_terrain(t, error))
                return false;
    }
    end_transaction();
    auto next = id_clock_;
    Step change;
    if (!world_brushes.empty())
    {
        Entity world = document_.entities.front();
        world.brushes.reserve(world.brushes.size() + world_brushes.size());
        for (auto &b : world_brushes)
        {
            b.id = ++next;
            ids.push_back(b.id);
            world.brushes.push_back(std::move(b));
        }
        change.entities.modify.emplace_back(0, std::move(world));
    }
    const auto base = document_.entities.size();
    for (std::size_t i = 0; i < entities.size(); ++i)
    {
        auto &e = entities[i];
        e.id = ++next;
        for (auto &b : e.brushes)
            b.id = ++next;
        ids.push_back(e.id);
        change.entities.insert.emplace_back(base + i, std::move(e));
    }
    for (std::size_t i = 0; i < terrains.size(); ++i)
    {
        auto &t = terrains[i];
        t.id = ++next;
        ids.push_back(t.id);
        change.terrains.insert.emplace_back(document_.terrains.size() + i, std::move(t));
    }
    id_clock_ = next;
    commit(std::move(change));
    return true;
}
bool Editor::copy_selection(MapClipboard &clipboard) const
{
    if (selection_.empty())
        return false;
    const std::unordered_set<ObjectId> wanted(selection_.begin(), selection_.end());
    MapClipboard out;
    for (const auto &source : document_.entities)
    {
        const bool all = wanted.contains(source.id);
        const bool world = source.property("classname") == "worldspawn";
        std::vector<Brush> picked;
        for (const auto &b : source.brushes)
            if (all || wanted.contains(b.id))
                picked.push_back(b);
        if (world)
            std::move(picked.begin(), picked.end(), std::back_inserter(out.world_brushes));
        else if (all || !picked.empty())
        {
            Entity e = source;
            e.brushes = std::move(picked);
            out.entities.push_back(std::move(e));
        }
    }
    for (const auto &t : document_.terrains)
        if (wanted.contains(t.id))
            out.terrains.push_back(t);
    if (out.empty())
        return false;
    clipboard = std::move(out);
    return true;
}
bool Editor::paste(MapClipboard clipboard, Vec3 offset, std::vector<ObjectId> &ids, std::string &error)
{
    error.clear();
    ids.clear();
    if (clipboard.empty())
        return false;
    if (!finite(offset))
    {
        error = "Invalid paste offset.";
        return false;
    }
    auto shift = [&](Brush &b) {
        for (auto &f : b.faces)
            for (auto &p : f.points)
                p = p + offset;
    };
    for (auto &b : clipboard.world_brushes)
        shift(b);
    for (auto &e : clipboard.entities)
    {
        for (auto &b : e.brushes)
            shift(b);
        e.move([&](Vec3 q) { return q + offset; });
    }
    for (auto &t : clipboard.terrains)
    {
        for (auto &v : t.vertices)
        {
            v.position.x += offset.x;
            v.position.y += offset.y;
            v.position.z += offset.z;
        }
        t.decal_source.hit.x += offset.x;
        t.decal_source.hit.y += offset.y;
        t.decal_source.hit.z += offset.z;
    }
    if (!insert_entities(std::move(clipboard.world_brushes), std::move(clipboard.entities), ids, error,
                         std::move(clipboard.terrains)))
        return false;
    return select_many(ids, error);
}
ObjectId Editor::add_terrain(TerrainMesh mesh, std::string &error)
{
    if (id_clock_ >= max_object_id)
    {
        error = "Object ID range exhausted";
        return 0;
    }
    if (!validate_terrain(mesh, error))
        return 0;
    mesh.id = ++id_clock_;
    auto id = mesh.id;
    Step change;
    change.terrains.insert.emplace_back(document_.terrains.size(), std::move(mesh));
    commit(std::move(change));
    select(id);
    return id;
}
bool Editor::replace_terrain(TerrainMesh mesh, std::string &error)
{
    error.clear();
    auto found = std::find_if(document_.terrains.begin(), document_.terrains.end(),
                              [&](const auto &layer) { return layer.id == mesh.id; });
    if (found == document_.terrains.end() || found->kind != mesh.kind)
    {
        error = "Terrain replacement target is missing or changed classification";
        return false;
    }
    if (!validate_terrain(mesh, error))
        return false;
    for (const auto &material : mesh.materials)
        if (!safe_material(material))
        {
            error = "Invalid terrain replacement material";
            return false;
        }
    const auto index = static_cast<std::size_t>(found - document_.terrains.begin());
    if (merging_terrain(index))
    {
        before_write();
        mirror_terrain_written(index);
        *found = std::move(mesh);
        touch_revision();
        sculpt_cache_.clear();
    }
    else
    {
        Step change;
        change.terrains.modify.emplace_back(index, std::move(mesh));
        commit(std::move(change));
    }
    return true;
}
bool Editor::sculpt_selection(Vec3 center, double radius, Vec3 displacement, std::string &error)
{
    error.clear();
    if (!finite(center) || !finite(displacement) || !std::isfinite(radius) || radius <= 0)
    {
        error = "Invalid sculpt sphere or displacement";
        return false;
    }
    if (sculpt_cache_revision_ != revision_)
    {
        sculpt_cache_.clear();
        sculpt_cache_revision_ = revision_;
    }
    std::vector<std::size_t> changed_terrains;
    const std::unordered_set<ObjectId> wanted(selection_.begin(), selection_.end());
    for (std::size_t ti = 0; ti < document_.terrains.size(); ++ti)
    {
        const auto &terrain = document_.terrains[ti];
        if (!wanted.contains(terrain.id))
            continue;
        auto cached = std::find_if(sculpt_cache_.begin(), sculpt_cache_.end(),
                                   [&](const auto &entry) { return entry.id == terrain.id; });
        if (cached == sculpt_cache_.end())
        {
            SculptCache entry;
            entry.id = terrain.id;
            if (!entry.surface.reset(terrain, error))
            {
                sculpt_cache_.clear();
                return false;
            }
            sculpt_cache_.push_back(std::move(entry));
            cached = sculpt_cache_.end() - 1;
        }
        TerrainEdit edit;
        if (!cached->surface.sculpt({center.x, center.y, center.z}, radius,
                                    {displacement.x, displacement.y, displacement.z}, edit, error))
        {
            sculpt_cache_.clear();
            return false;
        }
        if (!edit.vertices.empty())
            changed_terrains.push_back(ti);
    }
    if (!changed_terrains.empty())
    {
        Step change;
        for (auto ti : changed_terrains)
        {
            const auto id = document_.terrains[ti].id;
            auto cached = std::find_if(sculpt_cache_.begin(), sculpt_cache_.end(),
                                       [&](const auto &entry) { return entry.id == id; });
            if (merging_terrain(ti))
            {
                before_write();
                mirror_terrain_written(ti);
                document_.terrains[ti] = cached->surface.mesh();
            }
            else
                change.terrains.modify.emplace_back(ti, cached->surface.mesh());
        }
        if (!change.terrains.empty())
            commit(std::move(change));
        else
            touch_revision();
        sculpt_cache_revision_ = revision_;
    }
    if (!transaction_)
        sculpt_cache_.clear();
    return !changed_terrains.empty();
}
bool Editor::terrain_brush(ObjectId target, const TerrainBrushOptions &options, std::string &error)
{
    error.clear();
    auto terrain = std::find_if(document_.terrains.begin(), document_.terrains.end(), [&](const auto &item) {
        return item.id == target && item.kind == TerrainMeshKind::Surface;
    });
    if (terrain == document_.terrains.end())
    {
        error = "Brush target is not an editable terrain surface";
        return false;
    }
    if (sculpt_cache_revision_ != revision_)
    {
        sculpt_cache_.clear();
        sculpt_cache_revision_ = revision_;
    }
    auto cached =
        std::find_if(sculpt_cache_.begin(), sculpt_cache_.end(), [&](const auto &entry) { return entry.id == target; });
    if (cached == sculpt_cache_.end())
    {
        SculptCache entry;
        entry.id = target;
        if (!entry.surface.reset(*terrain, error))
            return false;
        sculpt_cache_.push_back(std::move(entry));
        cached = sculpt_cache_.end() - 1;
    }
    TerrainEdit edit;
    if (!cached->surface.brush(options, edit, error))
        return false;
    if (edit.vertices.empty())
        return false;
    const auto index = static_cast<std::size_t>(terrain - document_.terrains.begin());
    if (merging_terrain(index))
    {
        before_write();
        mirror_terrain_written(index);
        terrain->vertices = cached->surface.mesh().vertices;
        touch_revision();
    }
    else
    {
        TerrainMesh next = *terrain;
        next.vertices = cached->surface.mesh().vertices;
        Step change;
        change.terrains.modify.emplace_back(index, std::move(next));
        commit(std::move(change));
    }
    sculpt_cache_revision_ = revision_;
    if (!transaction_)
        sculpt_cache_.clear();
    return true;
}
bool Editor::terrain_material_brush(ObjectId target, const TerrainMaterialPaintOptions &options, std::string &error)
{
    error.clear();
    auto terrain = std::find_if(document_.terrains.begin(), document_.terrains.end(),
                                [&](const auto &t) { return t.id == target && t.kind == TerrainMeshKind::Surface; });
    if (terrain == document_.terrains.end())
    {
        error = "Material brush target is not an editable terrain surface";
        return false;
    }
    if (material_painter_revision_ != revision_ || material_painter_target_ != target)
    {
        if (!material_painter_.reset(*terrain, error))
            return false;
        material_painter_target_ = target;
        material_painter_revision_ = revision_;
    }
    TerrainMaterialPaintEdit edit;
    if (!material_painter_.paint(*terrain, options, edit, error))
        return false;
    if (edit.vertices.empty())
        return false;
    const auto index = std::size_t(terrain - document_.terrains.begin());
    if (merging_terrain(index))
    {
        before_write();
        mirror_terrain_written(index);
        for (const auto &change : edit.vertices)
            terrain->vertices[change.index].material_weights = change.after;
        touch_revision();
    }
    else
    {
        TerrainMesh mesh = *terrain;
        for (const auto &c : edit.vertices)
            mesh.vertices[c.index].material_weights = c.after;
        Step change;
        change.terrains.modify.emplace_back(index, std::move(mesh));
        commit(std::move(change));
    }
    material_painter_revision_ = revision_;
    sculpt_cache_.clear();
    return true;
}
bool Editor::set_terrain_material_layers(ObjectId target, std::vector<std::string> layers, std::string &error)
{
    error.clear();
    for (std::size_t i = 0; i < layers.size(); ++i)
    {
        if (!safe_material(layers[i]))
        {
            error = "Invalid terrain blend material name";
            return false;
        }
        for (std::size_t j = 0; j < i; ++j)
            if (layers[i] == layers[j])
            {
                error = "Terrain blend materials must be distinct";
                return false;
            }
    }
    auto terrain = std::find_if(document_.terrains.begin(), document_.terrains.end(),
                                [&](const auto &t) { return t.id == target && t.kind == TerrainMeshKind::Surface; });
    if (terrain == document_.terrains.end())
    {
        error = "Blend target is not an editable terrain surface";
        return false;
    }
    if (terrain->material_layers == layers)
        return false;
    auto mesh = *terrain;
    if (!layers.empty())
        make_terrain_layers(mesh); // the triangles keep the materials they show
    const auto previous = mesh.material_layers;
    mesh.material_layers = std::move(layers);
    std::vector<std::size_t> moved(previous.size()); // where each layer goes; a removed one shows the base
    for (std::size_t old = 0; old < previous.size(); ++old)
        if (auto found = std::find(mesh.material_layers.begin(), mesh.material_layers.end(), previous[old]);
            found != mesh.material_layers.end())
            moved[old] = std::size_t(found - mesh.material_layers.begin());
    std::vector<float> weights(mesh.material_layers.size());
    for (auto &vertex : mesh.vertices)
    {
        if (weights.empty())
        {
            vertex.material_weights = {};
            continue;
        }
        std::ranges::fill(weights, 0.f);
        double sum = 0;
        for (const auto &share : vertex.material_weights.shares())
            if (share.weight != 0)
            {
                weights[moved[share.layer]] += share.weight;
                sum += share.weight;
            }
        for (auto &weight : weights)
            weight = float(weight / sum);
        vertex.material_weights = TerrainLayerWeights::of(weights);
    }
    if (!replace_terrain(std::move(mesh), error))
        return false;
    material_painter_revision_ = 0;
    return true;
}
// Oldest steps go first; the most recent undo (and redo) step is always kept.
// Each stack is shifted once (one ranged erase), not once per dropped step.
void Editor::trim_history()
{
    std::size_t undo_drop = 0, redo_drop = 0;
    while (undo_bytes_ + redo_bytes_ > history_budget)
    {
        if (undo_.size() - undo_drop > 1)
            undo_bytes_ -= undo_[undo_drop++].bytes;
        else if (redo_.size() - redo_drop > 1)
            redo_bytes_ -= redo_[redo_drop++].bytes;
        else
            break;
    }
    undo_.erase(undo_.begin(), undo_.begin() + std::ptrdiff_t(undo_drop));
    redo_.erase(redo_.begin(), redo_.begin() + std::ptrdiff_t(redo_drop));
}
void Editor::begin_transaction()
{
    if (!transaction_)
    {
        transaction_ = true;
        transaction_committed_ = false;
    }
}
void Editor::end_transaction()
{
    transaction_ = transaction_committed_ = false;
    sculpt_cache_.clear();
    merge_entities_.clear();
    merge_terrains_.clear();
}
namespace
{
// Maps a current-vector index to the newest step's post-removal index; empty
// when the element was inserted by that step (its undo simply removes it).
std::optional<std::size_t> common_index(const std::vector<std::size_t> &removed, std::size_t index)
{
    auto at = std::lower_bound(removed.begin(), removed.end(), index);
    if (at != removed.end() && *at == index)
        return std::nullopt;
    return index - std::size_t(at - removed.begin());
}
}
bool Editor::merging_terrain(std::size_t index) const
{
    if (!transaction_ || !transaction_committed_ || undo_.empty())
        return false;
    const auto common = common_index(undo_.back().terrains.remove, index);
    return !common || merge_terrains_.contains(*common);
}
// Replays one logged write on a mirror vector: removed slots go, inserted slots become placeholders, and every
// inserted or modified slot is marked for copying from the live vector. False when the log does not fit the mirror.
template <class T>
static bool mirror_replay(std::vector<T> &m, std::vector<char> &dirty, const std::vector<std::size_t> &remove,
                          const std::vector<std::size_t> &modify, const std::vector<std::size_t> &insert)
{
    if (!remove.empty())
    {
        std::size_t r = 0, out = 0;
        for (std::size_t i = 0; i < m.size(); ++i)
            if (r < remove.size() && remove[r] == i)
                ++r;
            else
            {
                if (out != i)
                {
                    m[out] = std::move(m[i]);
                    dirty[out] = dirty[i];
                }
                ++out;
            }
        if (r != remove.size())
            return false;
        m.resize(out);
        dirty.resize(out);
    }
    for (auto i : modify)
    {
        if (i >= m.size())
            return false;
        dirty[i] = 1;
    }
    if (!insert.empty())
    {
        const std::size_t size = m.size() + insert.size();
        if (insert.back() >= size)
            return false;
        m.resize(size);
        dirty.resize(size);
        // Shift kept items up from the back so each lands at its final index between the inserted slots.
        std::size_t from = size - insert.size(), k = insert.size();
        for (std::size_t to = size; to-- > 0;)
            if (k && insert[k - 1] == to)
            {
                --k;
                m[to] = T{};
                dirty[to] = 1;
            }
            else
            {
                --from;
                if (from != to)
                {
                    m[to] = std::move(m[from]);
                    dirty[to] = dirty[from];
                }
            }
    }
    return true;
}
void Editor::mirror_terrain_written(std::size_t index)
{
    if (mirror_full_)
        return;
    MirrorWrite w;
    w.terrains = true;
    w.modify.push_back(index);
    ++mirror_log_items_;
    mirror_log_.push_back(std::move(w));
    if (mirror_log_items_ > document_.entities.size() + document_.terrains.size())
        mirror_reset();
}
std::shared_ptr<const Document> Editor::reader_snapshot()
{
    // A copy still held by a reader stays as it is; the next one starts over.
    if (mirror_ && mirror_.use_count() > 1)
    {
        mirror_.reset();
        mirror_reset();
    }
    auto copy_range = [](auto &to, const auto &from) {
        to.resize(from.size());
        const std::size_t n = from.size(),
                          parts = std::clamp<std::size_t>(n / 4096, 1, std::max(1u, std::thread::hardware_concurrency()));
        std::vector<std::thread> workers;
        for (std::size_t p = 1; p < parts; ++p)
            workers.emplace_back([&, p, place = rsr::job_log::here] {
                const rsr::job_log::Bind bound(place);
                for (std::size_t i = n * p / parts; i < n * (p + 1) / parts; ++i)
                    to[i] = from[i];
            });
        for (std::size_t i = 0; i < n / parts; ++i)
            to[i] = from[i];
        for (auto &w : workers)
            w.join();
    };
    bool full = mirror_full_ || !mirror_;
    if (!full)
    {
        std::vector<char> dirty_entities(mirror_->entities.size()), dirty_terrains(mirror_->terrains.size());
        for (const auto &w : mirror_log_)
            if (!(w.terrains ? mirror_replay(mirror_->terrains, dirty_terrains, w.remove, w.modify, w.insert)
                             : mirror_replay(mirror_->entities, dirty_entities, w.remove, w.modify, w.insert)))
            {
                full = true;
                break;
            }
        full = full || mirror_->entities.size() != document_.entities.size() ||
               mirror_->terrains.size() != document_.terrains.size();
        if (!full)
        {
            for (std::size_t i = 0; i < dirty_entities.size(); ++i)
                if (dirty_entities[i])
                    mirror_->entities[i] = document_.entities[i];
            for (std::size_t i = 0; i < dirty_terrains.size(); ++i)
                if (dirty_terrains[i])
                    mirror_->terrains[i] = document_.terrains[i];
        }
    }
    if (full)
    {
        if (!mirror_)
            mirror_ = std::make_shared<Document>();
        copy_range(mirror_->entities, document_.entities);
        copy_range(mirror_->terrains, document_.terrains);
    }
    mirror_->next_id = document_.next_id;
    mirror_->projected_sky = document_.projected_sky;
    mirror_->annotations = document_.annotations;
    mirror_->scripts = document_.scripts;
    mirror_->apex_sky = document_.apex_sky;
    mirror_->portal_data = document_.portal_data;
    mirror_full_ = false;
    mirror_log_.clear();
    mirror_log_items_ = 0;
    return mirror_;
}
void Editor::touch_revision()
{
    redo_.clear();
    redo_bytes_ = 0;
    revision_ = ++clock_;
}
Editor::Step Editor::apply_step(Step &change)
{
    before_write();
    auto log_write = [&](const auto &patch, bool terrains) {
        if (mirror_full_ || patch.empty())
            return;
        MirrorWrite w;
        w.terrains = terrains;
        w.remove = patch.remove;
        for (const auto &item : patch.modify)
            w.modify.push_back(item.first);
        for (const auto &item : patch.insert)
            w.insert.push_back(item.first);
        mirror_log_items_ += w.remove.size() + w.modify.size() + w.insert.size();
        mirror_log_.push_back(std::move(w));
    };
    log_write(change.entities, false);
    log_write(change.terrains, true);
    // A log larger than the document replays no cheaper than a full copy.
    if (mirror_log_items_ > document_.entities.size() + document_.terrains.size())
        mirror_reset();
    Step inverse;
    inverse.entities = apply_patch(document_.entities, change.entities);
    inverse.terrains = apply_patch(document_.terrains, change.terrains);
    locate_track(inverse);
    if (change.has_sky)
    {
        inverse.has_sky = true;
        inverse.sky = std::move(document_.projected_sky);
        document_.projected_sky = std::move(change.sky);
        change.has_sky = false;
    }
    if (change.has_notes)
    {
        inverse.has_notes = true;
        inverse.notes = std::move(document_.annotations);
        document_.annotations = std::move(change.notes);
        change.has_notes = false;
    }
    if (change.has_scripts)
    {
        inverse.has_scripts = true;
        inverse.scripts = std::move(document_.scripts);
        document_.scripts = std::move(change.scripts);
        change.has_scripts = false;
    }
    document_.next_id = id_clock_ + 1;
    inverse.bytes = step_bytes(inverse);
    record_view_change(inverse);
    return inverse;
}
// Journal record of the change just applied (`inverse` holds the previous values; `to` is set by the caller).
void Editor::record_view_change(const Step &inverse)
{
    ViewChange change;
    change.from = revision_;
    change.entities_only = !inverse.entities.structural() && inverse.terrains.empty() && !inverse.has_sky;
    auto find = [](const Entity &e, const std::string &key) -> const std::string * {
        for (const auto &p : e.properties)
            if (p.first == key)
                return &p.second;
        return nullptr;
    };
    if (change.entities_only)
        for (const auto &item : inverse.entities.modify)
        {
            if (item.first >= document_.entities.size())
            {
                change.entities_only = false;
                break;
            }
            const auto &old = item.second;
            const auto &now = document_.entities[item.first];
            if (old.id != now.id)
            {
                change.entities_only = false;
                break;
            }
            change.entities.push_back(now.id);
            if (old.brushes != now.brushes)
                change.brushes = true;
            for (const auto &p : now.properties)
            {
                const auto *before = find(old, p.first);
                if (!before || *before != p.second)
                    change.keys.push_back(p.first);
            }
            for (const auto &p : old.properties)
            {
                const auto *after = find(now, p.first);
                if (!after || *after != p.second)
                    change.keys.push_back(p.first);
            }
        }
    if (!change.entities_only)
    {
        change.entities.clear();
        change.keys.clear();
    }
    // Complete object delta (any step shape). The inverse patch indexes the current vectors: `remove` lists the
    // objects this change inserted, `modify` indexes the vector after those removals, `insert` holds removed objects.
    {
        auto current_index = [](const std::vector<std::size_t> &removed, std::size_t after) {
            std::size_t at = after; // after-th surviving index of the current vector (removed is ascending)
            for (const auto r : removed)
                if (r <= at)
                    ++at;
                else
                    break;
            return at;
        };
        auto whole = [&](const Entity &e) {
            change.objects.push_back(e.id);
            change.property_objects.push_back(e.id);
            for (const auto &b : e.brushes)
                change.brush_ids.push_back(b.id);
        };
        for (const auto index : inverse.entities.remove)
            if (index < document_.entities.size())
                whole(document_.entities[index]);
        for (const auto &item : inverse.entities.insert)
            whole(item.second);
        for (const auto &item : inverse.entities.modify)
        {
            const auto &old = item.second;
            const auto at = current_index(inverse.entities.remove, item.first);
            if (at >= document_.entities.size())
            {
                whole(old);
                continue;
            }
            const auto &now = document_.entities[at];
            change.objects.push_back(old.id);
            change.objects.push_back(now.id);
            if (old.id != now.id || old.properties != now.properties)
            {
                change.property_objects.push_back(old.id);
                change.property_objects.push_back(now.id);
            }
            std::unordered_map<ObjectId, const Brush *> before;
            before.reserve(old.brushes.size());
            for (const auto &b : old.brushes)
                before.emplace(b.id, &b);
            for (const auto &b : now.brushes)
            {
                const auto found = before.find(b.id);
                if (found == before.end() || !(*found->second == b))
                    change.brush_ids.push_back(b.id);
                if (found != before.end())
                    before.erase(found);
            }
            for (const auto &entry : before)
                change.brush_ids.push_back(entry.first);
        }
        for (const auto index : inverse.terrains.remove)
            if (index < document_.terrains.size())
                change.terrain_ids.push_back(document_.terrains[index].id);
        for (const auto &item : inverse.terrains.insert)
            change.terrain_ids.push_back(item.second.id);
        for (const auto &item : inverse.terrains.modify)
        {
            change.terrain_ids.push_back(item.second.id);
            const auto at = current_index(inverse.terrains.remove, item.first);
            if (at < document_.terrains.size())
                change.terrain_ids.push_back(document_.terrains[at].id);
        }
        change.sky = inverse.has_sky;
        auto unique = [](auto &v) {
            std::sort(v.begin(), v.end());
            v.erase(std::unique(v.begin(), v.end()), v.end());
        };
        unique(change.objects);
        unique(change.property_objects);
        unique(change.brush_ids);
        unique(change.terrain_ids);
    }
    std::sort(change.keys.begin(), change.keys.end());
    change.keys.erase(std::unique(change.keys.begin(), change.keys.end()), change.keys.end());
    // The view journal spans the retained history; older readers rebuild.
    if (view_changes_.size() > undo_.size() + redo_.size())
        view_changes_.erase(view_changes_.begin(), view_changes_.end() - std::ptrdiff_t(undo_.size() + redo_.size()));
    view_changes_.push_back(std::move(change));
}
// Applies a forward change; its inverse becomes (or extends, inside a live
// transaction) the newest undo step. Only changed objects are retained.
void Editor::detach_annotations(Step &inverse)
{
    if (document_.annotations.empty())
        return;
    auto notes = document_.annotations;
    if (!detach_lost_annotation_targets(notes, document_, inverse.entities, inverse.terrains))
        return;
    if (!inverse.has_notes)
    {
        inverse.has_notes = true;
        inverse.notes = std::move(document_.annotations);
    }
    document_.annotations = std::move(notes);
    inverse.bytes = step_bytes(inverse);
}
void Editor::commit(Step change)
{
    auto inverse = apply_step(change);
    detach_annotations(inverse);
    const bool flat = !inverse.entities.structural() && !inverse.terrains.structural();
    if (transaction_ && transaction_committed_ && !undo_.empty() && flat)
    {
        auto &top = undo_.back();
        undo_bytes_ -= top.bytes;
        for (auto &item : inverse.entities.modify)
        {
            const auto common = common_index(top.entities.remove, item.first);
            if (common && merge_entities_.insert(*common).second)
                top.entities.modify.emplace_back(*common, std::move(item.second));
        }
        for (auto &item : inverse.terrains.modify)
        {
            const auto common = common_index(top.terrains.remove, item.first);
            if (common && merge_terrains_.insert(*common).second)
                top.terrains.modify.emplace_back(*common, std::move(item.second));
        }
        if (inverse.has_sky && !top.has_sky)
        {
            top.has_sky = true;
            top.sky = std::move(inverse.sky);
        }
        if (inverse.has_notes && !top.has_notes)
        {
            top.has_notes = true;
            top.notes = std::move(inverse.notes);
        }
        if (inverse.has_scripts && !top.has_scripts)
        {
            top.has_scripts = true;
            top.scripts = std::move(inverse.scripts);
        }
        top.bytes = step_bytes(top);
        undo_bytes_ += top.bytes;
    }
    else
    {
        merge_entities_.clear();
        merge_terrains_.clear();
        for (const auto &item : inverse.entities.modify)
            merge_entities_.insert(item.first);
        for (const auto &item : inverse.terrains.modify)
            merge_terrains_.insert(item.first);
        inverse.revision = revision_;
        undo_bytes_ += inverse.bytes;
        undo_.push_back(std::move(inverse));
        transaction_committed_ = transaction_;
    }
    redo_.clear();
    redo_bytes_ = 0;
    revision_ = ++clock_;
    view_changes_.back().to = revision_;
    trim_history();
}
void Editor::commit(Document next)
{
    Step change;
    change.entities =
        diff_patch(document_.entities, next.entities, [](const Entity &a, const Entity &b) { return a == b; });
    change.terrains = diff_patch(document_.terrains, next.terrains, same_terrain);
    change.has_sky = true;
    change.sky = std::move(next.projected_sky);
    if (next.annotations != document_.annotations)
    {
        change.has_notes = true;
        change.notes = std::move(next.annotations);
    }
    if (next.scripts != document_.scripts)
    {
        change.has_scripts = true;
        change.scripts = std::move(next.scripts);
    }
    commit(std::move(change));
}
bool Editor::set_annotations(std::vector<Annotation> notes, std::string &error)
{
    if (!validate_annotations(notes, error))
        return false;
    error.clear();
    if (notes == document_.annotations)
        return false;
    Step change;
    change.has_notes = true;
    change.notes = std::move(notes);
    commit(std::move(change));
    return true;
}
bool Editor::set_scripts(std::vector<MapScript> scripts, std::string &error)
{
    if (!map_scripts::validate(scripts, error))
        return false;
    error.clear();
    if (scripts == document_.scripts)
        return false;
    Step change;
    change.has_scripts = true;
    change.scripts = std::move(scripts);
    commit(std::move(change));
    return true;
}
ObjectId Editor::add_box(Vec3 lo, Vec3 hi, std::string mat)
{
    if (id_clock_ >= max_object_id)
        return 0;
    if (!safe_material(mat))
        return 0;
    auto b = make_box(id_clock_ + 1, lo, hi, std::move(mat));
    std::vector<FacePolygon> p;
    std::string err;
    if (!polygons(b, p, err))
        return 0;
    auto id = ++id_clock_;
    Entity world = document_.entities.front();
    world.brushes.push_back(std::move(b));
    Step change;
    change.entities.modify.emplace_back(0, std::move(world));
    commit(std::move(change));
    select(id);
    return id;
}
ObjectId Editor::add_point_entity(std::string classname, Vec3 p)
{
    if (id_clock_ >= max_object_id)
        return 0;
    if (classname.empty() || classname == "worldspawn" || !valid_property_text(classname) || !finite(p))
        return 0;
    Entity e;
    e.id = ++id_clock_;
    auto id = e.id;
    e.set_property("classname", std::move(classname));
    e.set_property("origin", position(p));
    Step change;
    change.entities.insert.emplace_back(document_.entities.size(), std::move(e));
    commit(std::move(change));
    select(id);
    return id;
}
namespace
{
Vec3 move_packed(Vec3 p)
{
    return {double(float(p.x)), double(float(p.y)), double(float(p.z))};
}
Vec3 move_point(TerrainPoint p)
{
    return {p.x, p.y, p.z};
}
bool move_triangle_valid(Vec3 a, Vec3 b, Vec3 c, Vec3 reference)
{
    const auto area = cross(b - a, c - a),
               native = cross(move_packed(b) - move_packed(a), move_packed(c) - move_packed(a));
    return dot(area, area) > 0 && dot(area, reference) > 0 && dot(native, native) > 0 && dot(native, area) > 0;
}
bool move_brush_valid(const Brush &source, const Brush &moved)
{
    std::string error;
    std::vector<FacePolygon> original, faces, native_faces;
    if (!polygons(source, original, error) || !polygons(moved, faces, error))
        return false;
    Brush native = moved;
    for (auto &f : native.faces)
        for (auto &p : f.points)
            p = move_packed(p);
    if (!polygons(native, native_faces, error) || original.size() != faces.size() ||
        faces.size() != native_faces.size())
        return false;
    for (std::size_t index = 0; index < faces.size(); ++index)
    {
        const auto &f = faces[index];
        const auto &packed = native_faces[index];
        if (f.face_index != original[index].face_index || packed.face_index != f.face_index ||
            f.vertices.size() != original[index].vertices.size() || packed.vertices.size() != f.vertices.size())
            return false;
        const auto &before = source.faces[f.face_index];
        const auto reference = cross(before.points[2] - before.points[0], before.points[1] - before.points[0]);
        const auto &after = moved.faces[f.face_index];
        if (!move_triangle_valid(after.points[0], after.points[2], after.points[1], reference))
            return false;
        for (std::size_t i = 1; i + 1 < f.vertices.size(); ++i)
            if (!move_triangle_valid(f.vertices[0], f.vertices[i], f.vertices[i + 1], reference))
                return false;
        Vec3 native_area{};
        for (std::size_t i = 1; i + 1 < packed.vertices.size(); ++i)
            native_area = native_area +
                          cross(packed.vertices[i] - packed.vertices[0], packed.vertices[i + 1] - packed.vertices[0]);
        if (dot(native_area, native_area) <= 0 || dot(native_area, reference) <= 0)
            return false;
    }
    return true;
}
bool move_mesh_valid(const TerrainMesh &source, const TerrainMesh &moved)
{
    std::string error;
    if (!validate_terrain(source, error) || !validate_terrain(moved, error))
        return false;
    for (const auto &triangle : moved.triangles)
    {
        const auto &i = triangle.indices;
        const auto old_a = move_point(source.vertices[i[0]].position),
                   old_b = move_point(source.vertices[i[1]].position),
                   old_c = move_point(source.vertices[i[2]].position);
        if (!move_triangle_valid(move_point(moved.vertices[i[0]].position), move_point(moved.vertices[i[1]].position),
                                 move_point(moved.vertices[i[2]].position), cross(old_b - old_a, old_c - old_a)))
            return false;
    }
    return true;
}
}
void Editor::locate_build() const
{
    const auto &entities = document_.entities;
    locate_index_.clear();
    locate_index_.reserve(entities.size());
    for (std::size_t ei = 0; ei < entities.size(); ++ei)
    {
        locate_index_[entities[ei].id] = ei;
        for (const auto &b : entities[ei].brushes)
            locate_index_[b.id] = ei;
    }
    locate_complete_ = true;
}
std::size_t Editor::entity_holding(ObjectId id) const
{
    const auto &entities = document_.entities;
    const std::size_t n = entities.size();
    if (!id)
        return SIZE_MAX;
    if (!locate_complete_)
        locate_build();
    const auto known = locate_index_.find(id);
    if (known == locate_index_.end())
        return SIZE_MAX;
    auto holds = [&](std::size_t ei) {
        if (entities[ei].id == id)
            return true;
        for (const auto &b : entities[ei].brushes)
            if (b.id == id)
                return true;
        return false;
    };
    const std::size_t h = known->second;
    if (h < n && holds(h))
        return h;
    // Inserts or removals before it moved it by their count: search outward from the remembered position.
    for (std::size_t d = 1; h >= d || h + d < n; ++d)
    {
        if (h >= d && h - d < n && holds(h - d))
            return known->second = h - d;
        if (h + d < n && holds(h + d))
            return known->second = h + d;
    }
    locate_index_.erase(known);
    return SIZE_MAX;
}
void Editor::locate_track(const Step &inverse)
{
    if (!locate_complete_)
        return; // built on first use
    const auto &entities = document_.entities;
    auto forget = [&](const Entity &e) {
        locate_index_.erase(e.id);
        for (const auto &b : e.brushes)
            locate_index_.erase(b.id);
    };
    auto remember = [&](std::size_t at) {
        if (at >= entities.size())
            return;
        locate_index_[entities[at].id] = at;
        for (const auto &b : entities[at].brushes)
            locate_index_[b.id] = at;
    };
    // The inverse patch indexes the current vector: `remove` lists what this step inserted, `insert` holds what it
    // removed, `modify` (previous values) indexes the vector after those removals.
    for (const auto &item : inverse.entities.insert)
        forget(item.second);
    for (const auto &item : inverse.entities.modify)
        forget(item.second);
    for (const auto &item : inverse.entities.modify)
    {
        std::size_t at = item.first;
        for (const auto r : inverse.entities.remove)
            if (r <= at)
                ++at;
            else
                break;
        remember(at);
    }
    for (const auto at : inverse.entities.remove)
        remember(at);
}
std::vector<std::size_t> Editor::locate_entities(std::span<const ObjectId> ids, std::size_t *unresolved)
{
    std::vector<std::size_t> found;
    std::vector<ObjectId> missing;
    for (const auto id : ids)
        if (const auto at = entity_holding(id); at != SIZE_MAX)
            found.push_back(at);
        else
            missing.push_back(id);
    if (!missing.empty()) // terrain ids name no entity
    {
        std::sort(missing.begin(), missing.end());
        missing.erase(std::unique(missing.begin(), missing.end()), missing.end());
        std::size_t terrains = 0;
        for (const auto &t : document_.terrains)
            terrains += std::binary_search(missing.begin(), missing.end(), t.id);
        missing.resize(missing.size() - std::min(missing.size(), terrains));
    }
    if (unresolved)
        *unresolved = missing.size();
    std::sort(found.begin(), found.end());
    found.erase(std::unique(found.begin(), found.end()), found.end());
    return found;
}
bool Editor::translate_selection(Vec3 delta)
{
    if (!finite(delta) || length(delta) < 1e-12 || selection_.empty())
        return false;
    try
    {
        std::unordered_set<ObjectId> wanted(selection_.begin(), selection_.end());
        // Only the entities holding a selected entity or brush id are visited (located, not scanned).
        const auto touched = locate_entities(selection_);
        for (const auto ei : touched)
            for (const auto &e = document_.entities[ei]; const auto &b : e.brushes)
                if (wanted.contains(e.id) || wanted.contains(b.id))
                {
                    if (b.faces.size() < brush_min_planes)
                        return false;
                }
        Step change;
        for (const auto ei : touched)
        {
            const auto &source = document_.entities[ei];
            const bool all = wanted.contains(source.id);
            bool any = all;
            if (!any)
                for (const auto &b : source.brushes)
                    if (wanted.contains(b.id))
                    {
                        any = true;
                        break;
                    }
            if (!any)
                continue;
            Entity e = source;
            bool changed = false;
            if (all && e.property("classname") != "worldspawn")
            {
                auto p = e.origin() + delta;
                if (!finite(p))
                    return false;
                e.move([&](Vec3 q) { return q + delta; });
                changed = true;
            }
            for (std::size_t bi = 0; bi < e.brushes.size(); ++bi)
                if (all || wanted.contains(e.brushes[bi].id))
                {
                    auto &b = e.brushes[bi];
                    for (auto &f : b.faces)
                        for (auto &p : f.points)
                        {
                            p = p + delta;
                            if (!finite(p))
                                return false;
                        }
                    if (!move_brush_valid(source.brushes[bi], b))
                        return false;
                    changed = true;
                }
            if (changed)
                change.entities.modify.emplace_back(ei, std::move(e));
        }
        for (std::size_t ti = 0; ti < document_.terrains.size(); ++ti)
            if (wanted.contains(document_.terrains[ti].id))
            {
                auto t = document_.terrains[ti];
                for (auto &v : t.vertices)
                {
                    v.position.x += delta.x;
                    v.position.y += delta.y;
                    v.position.z += delta.z;
                    if (!finite(move_point(v.position)))
                        return false;
                }
                // The projector record moves with its mesh so a later resize re-projects in place.
                t.decal_source.hit.x += delta.x;
                t.decal_source.hit.y += delta.y;
                t.decal_source.hit.z += delta.z;
                if (!move_mesh_valid(document_.terrains[ti], t))
                    return false;
                change.terrains.modify.emplace_back(ti, std::move(t));
            }
        const bool changed = !change.entities.empty() || !change.terrains.empty();
        if (changed)
            commit(std::move(change));
        return changed;
    }
    catch (const std::exception &)
    {
        return false;
    }
}
bool Editor::replace_brushes(std::vector<Brush> brushes, std::string &error, std::vector<Brush> additions,
                             std::vector<ObjectId> *added_ids)
{
    error.clear();
    if (added_ids)
        added_ids->clear();
    if (brushes.empty() && additions.empty())
        return false;
    for (const auto &b : additions)
    {
        for (const auto &f : b.faces)
            if (!safe_material(f.material))
            {
                error = "Unsupported material name.";
                return false;
            }
        std::vector<FacePolygon> check;
        if (!polygons(b, check, error))
        {
            error = "New brush: " + error;
            return false;
        }
    }
    if (id_clock_ + additions.size() >= max_object_id)
    {
        error = "Object id space exhausted.";
        return false;
    }
    std::unordered_map<ObjectId, std::size_t> wanted;
    std::vector<FacePolygon> mesh;
    for (std::size_t i = 0; i < brushes.size(); ++i)
    {
        if (!wanted.emplace(brushes[i].id, i).second)
        {
            error = "The same brush was edited twice.";
            return false;
        }
        for (const auto &f : brushes[i].faces)
            if (!safe_material(f.material))
            {
                error = "Unsupported material name.";
                return false;
            }
        if (!polygons(brushes[i], mesh, error))
        {
            error = "Brush #" + std::to_string(brushes[i].id) + ": " + error;
            return false;
        }
    }
    Step change;
    std::size_t found = 0, placed = 0;
    std::vector<std::pair<std::size_t, std::size_t>> new_slots;
    std::unordered_set<ObjectId> anchors;
    for (const auto &add : additions)
        anchors.insert(add.id);
    for (std::size_t ei = 0; ei < document_.entities.size(); ++ei)
    {
        const auto &source = document_.entities[ei];
        if (std::none_of(source.brushes.begin(), source.brushes.end(),
                         [&](const Brush &b) { return wanted.contains(b.id) || anchors.contains(b.id); }))
            continue;
        Entity e = source;
        bool any = false;
        for (auto &b : e.brushes)
            if (auto it = wanted.find(b.id); it != wanted.end())
            {
                ++found;
                if (b != brushes[it->second])
                {
                    b = std::move(brushes[it->second]);
                    any = true;
                }
            }
        for (const auto &add : additions)
            if (std::any_of(source.brushes.begin(), source.brushes.end(),
                            [&](const Brush &x) { return x.id == add.id; }))
            {
                e.brushes.push_back(add);
                new_slots.emplace_back(change.entities.modify.size(), e.brushes.size() - 1);
                ++placed;
                any = true;
            }
        if (any)
            change.entities.modify.emplace_back(ei, std::move(e));
    }
    if (found != wanted.size() || placed != additions.size())
    {
        error = "A brush being edited no longer exists.";
        return false;
    }
    if (change.entities.empty())
        return false;
    for (auto [entity_slot, brush_slot] : new_slots)
    {
        const auto id = ++id_clock_;
        change.entities.modify[entity_slot].second.brushes[brush_slot].id = id;
        if (added_ids)
            added_ids->push_back(id);
    }
    commit(std::move(change));
    return true;
}
bool Editor::assign_mesh_triangle_materials(ObjectId mesh, const std::vector<std::uint32_t> &triangles,
                                            const std::string &material, std::string &error)
{
    error.clear();
    if (!safe_material(material))
    {
        error = "Unsupported material name.";
        return false;
    }
    auto found = std::find_if(document_.terrains.begin(), document_.terrains.end(),
                              [&](const TerrainMesh &t) { return t.id == mesh; });
    if (found == document_.terrains.end())
    {
        error = "The mesh no longer exists.";
        return false;
    }
    for (auto t : triangles)
        if (t >= found->triangles.size())
        {
            error = "The mesh changed.";
            return false;
        }
    if (!found->material_layers.empty())
    {
        // A painted surface draws its layers: the faces get all of the material's layer.
        TerrainMesh next = *found;
        const auto layer = std::size_t(std::find(next.material_layers.begin(), next.material_layers.end(), material) -
                                       next.material_layers.begin());
        if (layer == next.material_layers.size())
            next.material_layers.push_back(material);
        if (!fill_terrain_layer(next, triangles, layer))
            return false;
        if (!replace_terrain(std::move(next), error))
            return false;
        material_painter_revision_ = 0;
        return true;
    }
    const auto slot = std::find(found->materials.begin(), found->materials.end(), material);
    const auto wanted = std::uint32_t(slot - found->materials.begin());
    if (slot != found->materials.end() && std::all_of(triangles.begin(), triangles.end(), [&](std::uint32_t t) {
            return found->triangles[t].material == wanted;
        }))
        return false;
    auto apply = [&](TerrainMesh &target) {
        if (wanted == target.materials.size())
            target.materials.push_back(material);
        for (auto t : triangles)
            target.triangles[t].material = wanted;
    };
    const auto index = std::size_t(found - document_.terrains.begin());
    if (merging_terrain(index))
    {
        before_write();
        mirror_terrain_written(index);
        apply(*found);
        touch_revision();
        return true;
    }
    TerrainMesh next = *found;
    apply(next);
    Step change;
    change.terrains.modify.emplace_back(index, std::move(next));
    commit(std::move(change));
    return true;
}
bool Editor::snap_selection(double grid)
{
    if (!std::isfinite(grid) || grid <= 0 || selection_.empty())
        return false;
    const std::unordered_set<ObjectId> wanted(selection_.begin(), selection_.end());
    Step change;
    auto snap = [&](Vec3 p) {
        return Vec3{std::round(p.x / grid) * grid, std::round(p.y / grid) * grid, std::round(p.z / grid) * grid};
    };
    for (std::size_t ei = 0; ei < document_.entities.size(); ++ei)
    {
        const auto &source = document_.entities[ei];
        const bool all = wanted.contains(source.id);
        bool any = all;
        if (!any)
            for (const auto &b : source.brushes)
                if (wanted.contains(b.id))
                {
                    any = true;
                    break;
                }
        if (!any)
            continue;
        Entity e = source;
        bool changed = false;
        if (all && e.property("classname") != "worldspawn")
        {
            auto old = e.origin(), p = snap(old);
            if (!finite(p))
                return false;
            if (length(p - old) > 1e-10)
            {
                e.move([&](Vec3 q) { return q + (p - old); });
                changed = true;
            }
        }
        for (auto &b : e.brushes)
            if (all || wanted.contains(b.id))
            {
                for (auto &f : b.faces)
                    for (auto &p : f.points)
                    {
                        auto n = snap(p);
                        changed |= length(n - p) > 1e-10;
                        p = n;
                    }
                std::vector<FacePolygon> mesh;
                std::string err;
                if (!polygons(b, mesh, err))
                    return false;
            }
        if (changed)
            change.entities.modify.emplace_back(ei, std::move(e));
    }
    if (change.entities.empty())
        return false;
    commit(std::move(change));
    return true;
}
bool Editor::assign_material(std::string mat)
{
    if (!safe_material(mat) || selection_.empty())
        return false;
    const std::unordered_set<ObjectId> wanted(selection_.begin(), selection_.end());
    Step change;
    for (std::size_t ei = 0; ei < document_.entities.size(); ++ei)
    {
        const auto &source = document_.entities[ei];
        const bool all = wanted.contains(source.id);
        bool needed = false;
        for (const auto &b : source.brushes)
            if (all || wanted.contains(b.id))
                for (const auto &f : b.faces)
                    needed |= f.material != mat;
        if (!needed)
            continue;
        Entity e = source;
        for (auto &b : e.brushes)
            if (all || wanted.contains(b.id))
                for (auto &f : b.faces)
                    f.material = mat;
        change.entities.modify.emplace_back(ei, std::move(e));
    }
    if (change.entities.empty())
        return false;
    commit(std::move(change));
    return true;
}
bool Editor::assign_face_material(FaceRef face, std::string material, std::uint64_t expected_revision,
                                  std::string &error)
{
    return assign_face_materials({face}, std::move(material), expected_revision, error);
}
bool Editor::assign_face_materials(const std::vector<FaceRef> &faces, std::string material,
                                   std::uint64_t expected_revision, std::string &error)
{
    error.clear();
    if (expected_revision != revision_)
    {
        error = "Face selection is stale; pick the face again";
        return false;
    }
    if (!safe_material(material))
    {
        error = "Invalid material name (maximum 4096 bytes)";
        return false;
    }
    if (faces.empty())
        return false;
    // Resolve every target against the immutable current document first. This
    // avoids a document copy for invalid/no-op requests and prevents partial edits.
    struct Target
    {
        std::size_t entity, brush, face;
    };
    std::unordered_map<ObjectId, Target> brush_index;
    for (std::size_t ei = 0; ei < document_.entities.size(); ++ei)
    {
        const auto &brushes = document_.entities[ei].brushes;
        for (std::size_t bi = 0; bi < brushes.size(); ++bi)
            brush_index.emplace(brushes[bi].id, Target{ei, bi, 0});
    }
    std::vector<Target> targets;
    targets.reserve(faces.size());
    bool changed = false;
    for (auto face : faces)
    {
        const auto found = brush_index.find(face.brush_id);
        if (found == brush_index.end())
        {
            error = "Face brush ID is not present in the document";
            return false;
        }
        auto target = found->second;
        const auto &brush = document_.entities[target.entity].brushes[target.brush];
        if (face.face_index >= brush.faces.size())
        {
            error = "Face index is outside the brush";
            return false;
        }
        target.face = face.face_index;
        targets.push_back(target);
        changed |= brush.faces[target.face].material != material;
    }
    if (!changed)
        return false;
    Step change;
    std::unordered_map<std::size_t, std::size_t> slot;
    for (auto target : targets)
    {
        auto [at, fresh] = slot.emplace(target.entity, change.entities.modify.size());
        if (fresh)
            change.entities.modify.emplace_back(target.entity, document_.entities[target.entity]);
        change.entities.modify[at->second].second.brushes[target.brush].faces[target.face].material = material;
    }
    commit(std::move(change));
    return true;
}
#include "rb_entity_property_edit.inl"
#include "map_entity_io_history.inl"
bool Editor::set_entity_property(ObjectId id, std::string key, std::string value)
{
    if (key.empty() || !valid_property_text(key) || !valid_property_text(value))
        return false;
    if (key == "origin")
    {
        Vec3 p;
        if (!read_position(value, p))
            return false;
    }
    for (std::size_t ei = 0; ei < document_.entities.size(); ++ei)
    {
        const auto &source = document_.entities[ei];
        if (source.id != id)
            continue;
        if (source.property(key) == value)
            return false;
        if (key == "classname" &&
            (value.empty() || ((source.property("classname") == "worldspawn") != (value == "worldspawn"))))
            return false;
        Entity e = source;
        // Retyping the origin moves the entity: its other world points follow.
        if (Vec3 to; key == "origin" && !e.property("origin").empty() && read_position(value, to))
        {
            const Vec3 by = to - e.origin();
            e.move([&](Vec3 q) { return q + by; });
        }
        e.set_property(std::move(key), std::move(value));
        Step change;
        change.entities.modify.emplace_back(ei, std::move(e));
        commit(std::move(change));
        return true;
    }
    return false;
}
bool Editor::erase_selection()
{
    if (selection_.empty())
        return false;
    const std::unordered_set<ObjectId> wanted(selection_.begin(), selection_.end());
    Step change;
    std::unordered_set<ObjectId> erased;
    std::size_t removed = 0;
    std::unordered_map<ObjectId, Entity> relinked; // patrol points around a deleted one
    for (auto &e : duty::relinked(document_, [&](ObjectId id) { return wanted.contains(id); }))
        relinked.emplace(e.id, std::move(e));
    for (std::size_t ei = 0; ei < document_.entities.size(); ++ei)
    {
        const auto &source = document_.entities[ei];
        const bool all = wanted.contains(source.id);
        bool any = all;
        if (!any)
            for (const auto &b : source.brushes)
                if (wanted.contains(b.id))
                {
                    any = true;
                    break;
                }
        if (const auto next = relinked.find(source.id); !any && next != relinked.end())
            change.entities.modify.emplace_back(ei - removed, std::move(next->second));
        if (!any)
            continue;
        const bool world = source.property("classname") == "worldspawn";
        if (all && !world)
        {
            change.entities.remove.push_back(ei);
            ++removed;
            erased.insert(source.id);
            for (const auto &b : source.brushes)
                erased.insert(b.id);
            continue;
        }
        Entity e = source;
        const auto before = e.brushes.size();
        std::erase_if(e.brushes, [&](const Brush &b) {
            const bool gone = wanted.contains(b.id) || (world && all);
            if (gone)
                erased.insert(b.id);
            return gone;
        });
        if (e.brushes.size() != before)
            change.entities.modify.emplace_back(ei - removed, std::move(e));
    }
    for (std::size_t ti = 0; ti < document_.terrains.size(); ++ti)
        if (wanted.contains(document_.terrains[ti].id))
        {
            change.terrains.remove.push_back(ti);
            erased.insert(document_.terrains[ti].id);
        }
    if (change.entities.empty() && change.terrains.empty())
        return false;
    const auto &sky = document_.projected_sky;
    if (sky.camera)
    {
        ProjectedSkyRegion next = sky;
        if (erased.contains(next.camera))
            next = {};
        else
        {
            std::erase_if(next.objects, [&](ObjectId id) { return erased.contains(id); });
            if (next.objects.empty())
                next = {};
        }
        if (next.camera != sky.camera || next.objects != sky.objects)
        {
            change.has_sky = true;
            change.sky = std::move(next);
        }
    }
    commit(std::move(change)); // commit detaches annotations of the erased objects
    clear_selection();
    return true;
}
bool Editor::undo()
{
    end_transaction();
    if (undo_.empty())
        return false;
    auto step = std::move(undo_.back());
    undo_.pop_back();
    undo_bytes_ -= step.bytes;
    auto inverse = apply_step(step);
    inverse.revision = revision_;
    revision_ = step.revision;
    view_changes_.back().to = revision_;
    redo_bytes_ += inverse.bytes;
    redo_.push_back(std::move(inverse));
    clear_selection();
    trim_history();
    return true;
}
bool Editor::redo()
{
    end_transaction();
    if (redo_.empty())
        return false;
    auto step = std::move(redo_.back());
    redo_.pop_back();
    redo_bytes_ -= step.bytes;
    auto inverse = apply_step(step);
    inverse.revision = revision_;
    revision_ = step.revision;
    view_changes_.back().to = revision_;
    undo_bytes_ += inverse.bytes;
    undo_.push_back(std::move(inverse));
    clear_selection();
    trim_history();
    return true;
}
void test_map_numeric_parsing()
{
    auto need = [](bool pass, const char *why) {
        if (!pass)
            throw std::runtime_error(why);
    };
    for (double value : {0., -0., 1., -1., .1, 1e-7, 1e-4, 9.9999e-5, 1.2345678901234567, 1e16, 1e17, 1e20,
                         std::numeric_limits<double>::max(), std::numeric_limits<double>::min(),
                         std::numeric_limits<double>::denorm_min()})
    {
        std::ostringstream legacy;
        legacy.imbue(std::locale::classic());
        legacy << std::setprecision(17) << value;
        const auto fast = number(value);
        if (fast != legacy.str())
            throw std::runtime_error("Numeric formatting changed canonical output: expected [" + legacy.str() +
                                     "], got [" + fast + "]");
    }
    Editor source;
    need(source.add_box({0, 0, 0}, {16, 16, 16}, "numeric/fixture") != 0, "Numeric fixture construction failed");
    std::string base, error;
    need(serialize(source.document(), base, error), "Numeric fixture serialization failed");
    auto with_uv = [&](std::string_view fields) {
        auto text = base;
        auto at = text.find("numeric/fixture ");
        need(at != std::string::npos, "Numeric fixture material marker missing");
        at += std::string_view("numeric/fixture ").size();
        auto end = text.find('\n', at);
        need(end != std::string::npos, "Numeric fixture face terminator missing");
        text.replace(at, end - at, fields);
        return text;
    };
    auto positive = with_uv("+1.25e+2 -2.5e-1 +9e1 +.5 2e+0");
    auto coordinate = positive.find("( 0 0 0 )");
    need(coordinate != std::string::npos, "Numeric coordinate marker missing");
    positive.replace(coordinate, std::string_view("( 0 0 0 )").size(), "( +0 -0 0e0 )");
    Document parsed;
    need(parse(positive, parsed, error), "Leading-plus/scientific map coordinates or UVs were rejected");
    const auto &face = parsed.entities[0].brushes[0].faces[0];
    need(face.uv.shift_u == 125 && face.uv.shift_v == -.25 && face.uv.rotation == 90 && face.uv.scale_u == .5 &&
             face.uv.scale_v == 2,
         "Fast numeric parsing changed UV values");
    need(std::signbit(face.points[0].y), "Fast numeric parsing lost a negative-zero coordinate");
    std::string canonical;
    need(serialize(parsed, canonical, error), "Numeric map roundtrip serialization failed");
    Document round;
    need(parse(canonical, round, error), "Numeric map roundtrip parse failed");
    need(round.entities[0].brushes[0].faces[0].uv.shift_u == 125 &&
             round.entities[0].brushes[0].faces[0].uv.scale_u == .5,
         "Numeric roundtrip changed face projection");
    // Compare the public parser with its established classic-stream grammar.
    // Exceptional underflow policy varies between standard-library versions;
    // the fast path must retain the current platform's existing behavior.
    const char *tokens[] = {"+1.25e+2",   "-.5",
                            "1.",         "1e-2",
                            "-0",         "1e-9999",
                            "1e-324",     "4.9406564584124654e-324",
                            "1e-320",     "1.7976931348623157e308",
                            "1e309",      "nan",
                            "NaN",        "inf",
                            "infinity",   "1garbage",
                            "+",          "+-1",
                            "++1",        "1e",
                            "0x1",        "-0x1",
                            "+0x1",       "0x1.8p+2",
                            "0x1garbage", "\"1\""};
    for (auto token : tokens)
    {
        // Evaluate the old conversion at the Reader token boundary, including
        // quoted/delimiter classification, rather than raw external text alone.
        Reader token_reader(token, {});
        const auto &lexeme = token_reader.current;
        std::istringstream legacy(lexeme.text);
        legacy.imbue(std::locale::classic());
        double value{};
        char extra;
        bool accepted = !lexeme.quoted && !lexeme.text.empty() && bool(legacy >> value) && !(legacy >> extra) &&
                        std::isfinite(value);
        auto before = parsed.entities[0].brushes[0].faces[0].uv.shift_u;
        bool actual = parse(with_uv(std::string(token) + " 0 0 1 1"), parsed, error);
        if (actual != accepted)
            throw std::runtime_error(std::string("Numeric acceptance mismatch for token [") + token + "]: expected " +
                                     (accepted ? "accept" : "reject") + ", got " + (actual ? "accept" : "reject") +
                                     "; map error: " + error);
        if (actual)
        {
            auto observed = parsed.entities[0].brushes[0].faces[0].uv.shift_u;
            if (observed != value || std::signbit(observed) != std::signbit(value))
                throw std::runtime_error(std::string("Numeric value mismatch for token [") + token + "]");
        }
        else
            need(parsed.entities[0].brushes[0].faces[0].uv.shift_u == before && !error.empty(),
                 "Rejected numeric map changed previous output");
    }

    need(!parse(with_uv("+1 0 0 0 1"), parsed, error), "Fast parsing bypassed the zero texture-scale guard");
    Editor precision;
    need(precision.add_box({1e-5, -.001, -0.}, {16.123456789012345, 32.0000000001, 64.000001}, "numeric/precision") !=
             0,
         "Precision fixture construction failed");
    std::string precise, again;
    need(serialize(precision.document(), precise, error), "Precision map serialization failed");
    need(parse(precise, parsed, error) && serialize(parsed, again, error) && again == precise,
         "Fast formatting changed the canonical map roundtrip");
}

}

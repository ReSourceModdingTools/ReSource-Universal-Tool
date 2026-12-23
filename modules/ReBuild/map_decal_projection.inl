// Included inside rsr::map by map_decal_tool.cpp. S3 world path only.
bool decal_mapping_size(DecalOptions &o, unsigned width, unsigned height, float scale, float request_scale,
                        float variation, float signed_sample)
{
    if (!width || !height || !std::isfinite(scale) || !std::isfinite(request_scale) || !std::isfinite(variation) ||
        !std::isfinite(signed_sample) || std::abs(signed_sample) > 1)
        return false;
    scale += signed_sample * std::clamp(variation, 0.f, .99f) * scale;
    const float inverse = 1.f / ((scale > 0 ? scale : 1.f) * (request_scale > 0 ? request_scale : 1.f));
    const float w = float(width) / inverse, h = float(height) / inverse;
    if (!std::isfinite(w) || !std::isfinite(h) || w <= .001f || h <= .001f)
        return false;
    o.width = w;
    o.height = h;
    return true;
}

// The second axis points in the direction of increasing V.
std::array<Vec3, 2> decal_axes(Vec3 n, const DecalOptions &o)
{
    n = normalized(n);
    auto v = cross(o.s_axis, n);
    if (dot(v, v) <= 1e-6)
    {
        if (std::abs(n.z) <= .70710677)
            v = cross(cross(n, {0, 0, -1}), n);
        else
            v = cross({1, 0, 0}, n);
    }
    v = normalized(v);
    const auto u = normalized(cross(n, v));
    const double r = std::remainder(o.rotation_degrees, 360.) * .017453292519943295769;
    return {u * std::cos(r) - v * std::sin(r), v * std::cos(r) + u * std::sin(r)};
}

TerrainDecalSource decal_source(Vec3 hit, Vec3 normal, const DecalOptions &o)
{
    const auto n = normalized(normal);
    const auto axis = decal_axes(n, o)[0];
    TerrainDecalSource r;
    r.valid = true;
    r.hit = point(hit);
    r.normal = point(n);
    r.axis = point(axis);
    r.width = o.width;
    r.height = o.height;
    r.surface_offset = o.surface_offset;
    r.stretch_limit = o.stretch_limit;
    r.texture = o.texture_size;
    r.tile = o.tile;
    return r;
}
DecalOptions decal_options(const TerrainDecalSource &r, std::string material)
{
    DecalOptions o;
    o.material = std::move(material);
    o.width = r.width;
    o.height = r.height;
    o.surface_offset = r.surface_offset;
    o.stretch_limit = r.stretch_limit;
    o.texture_size = r.texture;
    o.tile = r.tile;
    // decal_axes turns its zero-rotation basis by r: axis(r) = u0 cos r - v0 sin r.
    const Vec3 n{r.normal.x, r.normal.y, r.normal.z}, axis{r.axis.x, r.axis.y, r.axis.z};
    const auto base = decal_axes(n, o);
    o.rotation_degrees = std::atan2(-dot(axis, base[1]), dot(axis, base[0])) * 57.295779513082320877;
    return o;
}
bool transform_decal_source(TerrainDecalSource &r, const std::function<Vec3(Vec3)> &position)
{
    if (!r.valid)
        return true;
    const Vec3 hit{r.hit.x, r.hit.y, r.hit.z}, n{r.normal.x, r.normal.y, r.normal.z}, u{r.axis.x, r.axis.y, r.axis.z};
    const auto v = cross(n, u);
    // Transform the projector's own frame (centre, width and height edges, normal tip) so translation, rotation,
    // scale and mirroring all carry over without special cases.
    const auto c = position(hit), right = position(hit + u * (r.width * .5)) - c,
               up = position(hit + v * (r.height * .5)) - c, tip = position(hit + n) - c;
    const double w = length(right) * 2, h = length(up) * 2;
    auto next_n = tip - right * (dot(tip, right) / std::max(1e-300, dot(right, right)));
    next_n = next_n - up * (dot(next_n, up) / std::max(1e-300, dot(up, up)));
    if (!bounded(c) || !std::isfinite(w) || !std::isfinite(h) || w <= .001 || h <= .001 || length(next_n) <= 1e-12)
        return false;
    const double sw = w / r.width, sh = h / r.height;
    r.hit = point(c);
    r.axis = point(normalized(right));
    r.normal = point(normalized(next_n));
    r.width = w;
    r.height = h;
    r.texture = {r.texture[0] * sw, r.texture[1] * sh};
    return true;
}

namespace
{
Vec3 decal_vector(TerrainPoint p)
{
    return {p.x, p.y, p.z};
}
struct ClipCorner
{
    Vec3 position, normal;
    std::array<double, 3> local;
    std::array<double, 2> light;
};
ClipCorner crossing(const ClipCorner &a, const ClipCorner &b, int axis, double plane)
{
    const double t = (plane - a.local[axis]) / (b.local[axis] - a.local[axis]);
    ClipCorner c{};
    c.position = a.position + (b.position - a.position) * t;
    c.normal = a.normal + (b.normal - a.normal) * t;
    for (int i = 0; i < 3; ++i)
        c.local[i] = std::lerp(a.local[i], b.local[i], t);
    c.local[axis] = plane;
    for (int i = 0; i < 2; ++i)
        c.light[i] = std::lerp(a.light[i], b.light[i], t);
    return c;
}
}

bool project_decal(Vec3 hit, Vec3 normal, const DecalOptions &o, const DecalQuery &query, TerrainMesh &output,
                   std::string &error)
{
    error.clear();
    if (!query || !bounded(hit) || !finite(normal) || !std::isfinite(length(normal)) || length(normal) <= 1e-12 ||
        !finite(o.s_axis) || !std::isfinite(o.rotation_degrees) || !material_name(o.material) ||
        !std::isfinite(o.width) || !std::isfinite(o.height) || o.width <= .001 || o.height <= .001 ||
        !std::isfinite(o.surface_offset) || o.surface_offset < 0 || o.surface_offset > 16 ||
        !std::isfinite(o.stretch_limit) || o.stretch_limit < 0 || o.stretch_limit > 1)
    {
        error = "Invalid decal material, projection frame, size or stretch limit";
        return false;
    }
    const auto n = normalized(normal);
    const auto [u, v] = decal_axes(n, o);
    const double w = o.width * .5, h = o.height * .5, d = (o.width + o.height) * .25;
    auto absolute = [](Vec3 a) {
        return Vec3{std::abs(a.x), std::abs(a.y), std::abs(a.z)};
    };
    constexpr double limit = 1.000001;
    const auto extent = (absolute(u) * w + absolute(v) * h + absolute(n) * d) * limit;
    if (!finite(extent) || length(u) == 0)
    {
        error = "Invalid projector bounds";
        return false;
    }
    // Repeats per side: the decal's size over the texture's natural size, centred on the projector. A decal at
    // the natural size shows the image once; larger ones repeat it, never stretch it. Atlas sub-rectangles span once.
    const bool whole = o.uv_origin == std::array<double, 2>{} && o.uv_extent == std::array<double, 2>{1, 1};
    std::array<double, 2> repeat{1, 1};
    const double sides[2] = {o.width, o.height};
    for (int k = 0; k < 2; ++k)
        if (o.tile && whole && std::isfinite(o.texture_size[k]) && o.texture_size[k] > 0)
            repeat[k] = sides[k] / o.texture_size[k];
    TerrainMesh result;
    result.kind = TerrainMeshKind::Decal;
    result.decal_source = decal_source(hit, n, o);
    result.materials = {o.material};
    query(hit - extent, hit + extent, [&](const DecalReceiver &tri) {
        // The engine takes the reversed cross product. The Apex importer
        // has already swapped indices 1 and 2 into editor winding.
        const auto p = decal_vector(tri[0].position);
        const auto face = normalized(cross(decal_vector(tri[1].position) - p, decal_vector(tri[2].position) - p));
        if (!(dot(face, n) > o.stretch_limit))
            return;
        std::array<ClipCorner, 10> buffers[2]{};
        auto *src = buffers[0].data();
        auto *dst = buffers[1].data();
        bool lit = true;
        for (int i = 0; i < 3; ++i)
        {
            const auto &vertex = tri[i];
            auto &a = src[i];
            a.position = decal_vector(vertex.position);
            a.normal = decal_vector(vertex.normal);
            const auto delta = a.position - hit;
            a.local = {dot(delta, u) / w, dot(delta, v) / h, dot(delta, n) / d};
            a.light = {vertex.lightmap_uv[0], vertex.lightmap_uv[1]};
            lit = lit && a.light[0] >= 0 && a.light[1] >= 0;
        }
        // The engine consumes the highest outcode bit first. Intersect
        // at the exact plane, using the tolerance only for classification.
        int count = 3;
        for (int bit = 5; bit >= 0; --bit)
        {
            const int axis = bit % 3;
            const double sign = bit >= 3 ? 1. : -1.;
            int next = 0;
            for (int i = 0; i < count; ++i)
            {
                const auto &a = src[i];
                const auto &b = src[(i + 1) % count];
                const double x = sign * a.local[axis], y = sign * b.local[axis];
                if (x <= limit)
                    dst[next++] = a;
                if ((x > limit && y < 1) || (y > limit && x < 1))
                    dst[next++] = crossing(a, b, axis, sign);
            }
            if (next < 3)
                return;
            count = next;
            std::swap(src, dst);
        }
        const auto base = static_cast<std::uint32_t>(result.vertices.size());
        for (int i = 0; i < count; ++i)
        {
            const auto &a = src[i];
            TerrainVertex vertex;
            vertex.position = point(a.position + n * o.surface_offset);
            vertex.normal = point(length(a.normal) > 1e-12 ? normalized(a.normal) : face);
            for (int k = 0; k < 2; ++k)
            {
                vertex.uv[k] = o.uv_origin[k] + (.5 + .5 * a.local[k] * repeat[k]) * o.uv_extent[k];
                if (lit)
                    vertex.lightmap_uv[k] = float(a.light[k]);
            }
            result.vertices.push_back(vertex);
        }
        const auto before = result.triangles.size();
        for (int i = 2; i < count; ++i)
        {
            if (length(cross(src[i - 1].position - src[0].position, src[i].position - src[0].position)) <= 1e-10)
                continue;
            result.triangles.push_back({{base, base + unsigned(i - 1), base + unsigned(i)}, 0});
        }
        if (result.triangles.size() == before)
            result.vertices.resize(base);
    });
    if (result.triangles.empty())
    {
        error = "No facing receiver in the decal volume";
        return false;
    }
    if (!validate_terrain(result, error))
        return false;
    output = std::move(result);
    return true;
}

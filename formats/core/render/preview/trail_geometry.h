// S3 CPU reference renderer; not a screen-facing billboard.
// Source/layout credits: r-ex/RSX, r-ex/rexx and rika.
#pragma once
#include <foundation/core/render/preview/particle_billboard.h>
#include <formats/core/render/preview/efct_sorted_alpha.h>
#include <xmmintrin.h>
namespace EfctTrailGeometry
{
using namespace EfctPreviewGeometry;
enum class Backend
{
    NativeCpuReference,
    NativeModernParameterReference
};
struct Config
{
    float rampSeconds = 0, maximumLength = 1000, minimumLength = 0;
    bool constrainWidth = false, inverseDtDisabled = false;
    bool flipU = false, flipV = false, unitLength = false, reverseDirection = false;
    Backend backend = Backend::NativeCpuReference;
    // Renderer payload +0x14..+0x1C. The modern packers
    // write the head colour clamp(|a23|*rgb,0,4) and the tail colour
    // clamp(|a23|*rgb*tailColorScale,0,4); the legacy CPU packer has one colour.
    std::array<float, 3> tailColorScale{1, 1, 1};
};
struct Particle
{
    Vec3 centerSource{}, previousSource{};
    float fullWidth = 1, trailLength = .1f, creationAge = 0, inverseDt = 120, colorScale23 = 1;
    Vec4 rgba{1, 1, 1, 1};
    std::array<float, 4> uv{0, 0, 1, 1};
    std::array<float, 3> frames{0, 0, 0};
    std::optional<float> insideBoundsAlpha;
};
inline void Need(bool value, const char *reason)
{
    if (!value)
        throw std::runtime_error(reason);
}
inline bool ModernParameters(const Config &c)
{
    return c.backend == Backend::NativeModernParameterReference || c.flipU || c.flipV || c.unitLength ||
           c.reverseDirection;
}
inline void Validate(const Config &c)
{
    Need(c.backend == Backend::NativeCpuReference || c.backend == Backend::NativeModernParameterReference,
         "Unsupported native trail geometry backend");
    Need(!ModernParameters(c) || c.backend == Backend::NativeModernParameterReference,
         "Modern trail parameters require their explicit reference backend");
    for (float v : {c.rampSeconds, c.minimumLength, c.maximumLength})
        Need(Finite(v) && v >= 0 && v <= 1000000, "Invalid native trail geometry setting");
    for (float v : c.tailColorScale)
        Need(Finite(v), "Invalid native trail tail colour scale");
    Need(c.minimumLength <= c.maximumLength, "Inverted native trail length range");
}
struct ModernSegment
{
    Vec3 delta{};
    float length = 0, width = 0;
    bool emitted = false;
};
// Default packer: quarter-independent SSE reciprocal sqrt,
// modern ramp epsilon, unit-length53 and direction54. No surrogate exponent.
inline ModernSegment Segment(const Particle &p, const Config &c)
{
    ModernSegment out;
    Vec3 d{};
    for (size_t a = 0; a < 3; ++a)
        d[a] = c.reverseDirection ? p.centerSource[a] - p.previousSource[a] : p.previousSource[a] - p.centerSource[a];
    const float square = d[1] * d[1] + d[0] * d[0] + d[2] * d[2];
    const float inverse = square >= 0x1p-23f ? _mm_cvtss_f32(_mm_rsqrt_ss(_mm_set_ss(square))) : 0.f;
    const float ramp = c.rampSeconds >= .00001f ? std::min(p.creationAge / c.rampSeconds, 1.f) : 1.f;
    const float raw =
        (((c.unitLength ? 1.f : inverse * square) * ramp) * (c.unitLength || c.inverseDtDisabled ? 1.f : p.inverseDt)) *
        p.trailLength;
    Need(Finite(raw), "Native modern trail length overflow");
    if (!(raw > 0))
        return out;
    out.length = std::max(c.minimumLength, std::min(raw, c.maximumLength));
    out.width = c.constrainWidth && out.length <= p.fullWidth ? out.length : p.fullWidth;
    for (size_t a = 0; a < 3; ++a)
        out.delta[a] = (d[a] * inverse) * out.length;
    out.emitted = true;
    return out;
}
inline Vec3 Preview(const Vec3 &source)
{
    return {source[0], source[2], source[1]};
}
inline Batch Build(std::span<const Particle> input, const Config &config, const Vec3 &previewEye,
                   bool nativeSorted = false, const EfctSortedAlpha::Bounds &bounds = {},
                   const Vec3 *previewForward = nullptr)
{
    Validate(config);
    Need(input.size() <= 65536, "Native trail geometry budget exceeded");
    for (float v : previewEye)
        Need(Finite(v), "Invalid native trail eye");
    const Vec3 eye = Preview(previewEye);
    bool inside = false;
    if (nativeSorted)
    {
        Need(previewForward, "Native sorted trail requires camera forward");
        for (float v : *previewForward)
            Need(Finite(v), "Invalid native trail forward");
        inside = EfctSortedAlpha::ContainsPreviewEye(bounds, previewEye);
    }
    struct Item
    {
        int32_t key;
        Particle particle;
    };
    std::vector<Item> ordered;
    ordered.reserve(input.size());
    for (const auto &p : input)
    {
        for (const auto &vec : {p.centerSource, p.previousSource})
            for (float v : vec)
                Need(Finite(v), "Invalid native trail position");
        for (float v : p.rgba)
            Need(Finite(v) && v >= 0, "Invalid native trail color");
        Need(p.rgba[3] <= 1, "Invalid native trail alpha");
        for (float v : p.uv)
            Need(Finite(v), "Invalid native trail UV");
        for (size_t i = 0; i < 2; ++i)
            Need(Finite(p.frames[i]) && p.frames[i] >= 0 && p.frames[i] <= 255 &&
                     std::floor(p.frames[i]) == p.frames[i],
                 "Invalid native trail frame");
        Need(p.frames[2] == 0, "Native trail reference requires discrete frame selection");
        Need(Finite(p.fullWidth) && p.fullWidth >= 0 && p.fullWidth <= 1000000 && Finite(p.trailLength) &&
                 p.trailLength >= 0 && p.trailLength <= 1000000 && Finite(p.creationAge) && p.creationAge >= 0 &&
                 p.creationAge <= 3600000 && Finite(p.inverseDt) && p.inverseDt > 0 && p.inverseDt <= 1000000 &&
                 Finite(p.colorScale23),
             "Invalid native trail particle scalar");
        auto copy = p;
        const float x = p.centerSource[0] - eye[0], y = p.centerSource[1] - eye[1], z = p.centerSource[2] - eye[2];
        const float key = z * z + y * y + x * x;
        Need(Finite(key), "Native trail distance overflow");
        if (nativeSorted)
        {
            Need(bool(copy.insideBoundsAlpha), "Native sorted trail requires independent alpha7");
            const float alpha = *copy.insideBoundsAlpha;
            Need(Finite(alpha) && alpha >= 0 && alpha <= 1, "Invalid native trail inside alpha");
            if (inside)
            {
                const float facing = (*previewForward)[1] * z + (*previewForward)[2] * y + (*previewForward)[0] * x;
                copy.rgba[3] = facing >= 0 ? alpha : 0;
            }
        }
        ordered.push_back({std::bit_cast<int32_t>(key), std::move(copy)});
    }
    if (nativeSorted)
        EfctSortedAlpha::NativeAscending(ordered);
    Batch out;
    out.vertices.reserve(input.size() * 4);
    out.indices.reserve(input.size() * 6);
    constexpr uint32_t triangles[] = {0, 1, 2, 0, 2, 3};
    // Native list is packed from end to beginning even when sorting is disabled.
    for (auto it = ordered.rbegin(); it != ordered.rend(); ++it)
    {
        const auto &p = it->particle;
        if (p.rgba[3] == 0)
            continue;
        const bool modern = config.backend == Backend::NativeModernParameterReference;
        const float ramp = p.creationAge < config.rampSeconds ? p.creationAge / config.rampSeconds : 1.f;
        Vec3 delta{};
        for (size_t a = 0; a < 3; ++a)
            delta[a] = p.previousSource[a] - p.centerSource[a];
        const float distance = std::sqrt(delta[1] * delta[1] + delta[0] * delta[0] + delta[2] * delta[2]);
        float width = p.fullWidth;
        if (modern)
        {
            const auto segment = Segment(p, config);
            if (!segment.emitted)
                continue;
            delta = segment.delta;
            width = segment.width;
        }
        else
        {
            const float rawLength =
                ((ramp * distance) * (config.inverseDtDisabled ? 1.f : p.inverseDt)) * p.trailLength;
            Need(Finite(rawLength), "Native trail length overflow");
            if (!(rawLength > .001f))
                continue;
            const float length = std::max(config.minimumLength, std::min(rawLength, config.maximumLength));
            const float reciprocal = 1.f / distance;
            for (float &d : delta)
                d = (reciprocal * d) * length;
            if (config.constrainWidth && length < width)
                width = length;
        }
        const Vec3 ray{p.centerSource[0] - eye[0], p.centerSource[1] - eye[1], p.centerSource[2] - eye[2]};
        Vec3 normal{delta[2] * ray[1] - delta[1] * ray[2], delta[0] * ray[2] - delta[2] * ray[0],
                    delta[1] * ray[0] - delta[0] * ray[1]};
        const float crossLength = std::sqrt(normal[1] * normal[1] + normal[0] * normal[0] + normal[2] * normal[2]);
        if (!(crossLength > .0001f))
            continue;
        const float inverseCross = 1.f / crossLength;
        Vec4 color = p.rgba, tail = p.rgba;
        for (size_t a = 0; a < 3; ++a)
        {
            const float c = p.rgba[a] * std::abs(p.colorScale23);
            Need(Finite(c), "Native trail color overflow");
            color[a] = std::clamp(c, 0.f, 4.f);
            tail[a] = c * config.tailColorScale[a];
            Need(Finite(tail[a]), "Native trail color overflow");
            tail[a] = std::clamp(tail[a], 0.f, 4.f);
        }
        auto bounds = p.uv;
        // The modern VS table has base U=1-side, V=longitudinal. Its U base
        // differs from the legacy CPU quad: preserve this explicitly on this path.
        if (modern && !config.flipU)
            std::swap(bounds[0], bounds[2]);
        if (modern && config.flipV)
            std::swap(bounds[1], bounds[3]);
        const uint32_t first = uint32_t(out.vertices.size());
        const std::array<std::array<float, 2>, 4> uv{
            {{bounds[0], bounds[3]}, {bounds[2], bounds[3]}, {bounds[2], bounds[1]}, {bounds[0], bounds[1]}}};
        for (size_t corner = 0; corner < 4; ++corner)
        {
            Vec3 point{};
            const float half = ((corner == 0 || corner == 3) ? width * .5f : width * -.5f) * (modern ? -1.f : 1.f);
            for (size_t a = 0; a < 3; ++a)
            {
                point[a] = (half * normal[a]) * inverseCross + p.centerSource[a];
                if (corner >= 2)
                    point[a] += delta[a];
                Need(Finite(point[a]), "Native trail corner overflow");
            }
            out.vertices.push_back({Preview(point), uv[corner], corner >= 2 ? tail : color, p.frames});
        } // corners 2,3: +delta (tail) end
        for (uint32_t i : triangles)
            out.indices.push_back(first + i);
    }
    return out;
}
}

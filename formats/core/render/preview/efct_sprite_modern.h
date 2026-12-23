// S3 Structured80 mode8 sprite CPU vertex reference, for identity CP0.
// Follows the native mode8 packer, list and complete PTCU VS.
// World/clip matrix uses DirectX row-vector convention: clip[j]=sum(v[i]*m[i][j]).
#pragma once
#include <foundation/core/render/preview/particle_billboard.h>
#include <bit>
namespace EfctSpriteModern
{
using namespace EfctPreviewGeometry;
using Matrix4 = std::array<std::array<float, 4>, 4>;
struct Params
{
    uint32_t orientation = 0;
    bool sizeFade = false;
    float sizeMin = 0, sizeMax = 0, sizeFadeStart = 0, sizeFadeEnd = 0, farStart = 0, farFactor = 0;
    // Native payload24=0 world axes are Source +Y and +Z, converted XZY.
    Vec3 rotateX{0, 0, 1}, rotateY{0, 1, 0};
};
struct ClipVertex
{
    Vec4 position;
    std::array<float, 2> uv;
    Vec4 rgba;
    std::array<float, 3> frames;
};
static_assert(sizeof(ClipVertex) == 52);
struct Mesh
{
    std::vector<ClipVertex> vertices;
    std::vector<uint32_t> indices;
};
inline void Need(bool value, const char *message)
{
    if (!value)
        throw std::runtime_error(message);
}
inline void SetAxes(Params &params, uint32_t axis)
{
    Need(axis <= 2, "Unsupported modern sprite world-axis enum");
    if (axis == 0)
    {
        params.rotateX = {0, 0, 1};
        params.rotateY = {0, 1, 0};
    }
    else if (axis == 1)
    {
        params.rotateX = {-1, 0, 0};
        params.rotateY = {0, 1, 0};
    }
    else
    {
        params.rotateX = {1, 0, 0};
        params.rotateY = {0, 0, 1};
    }
}
inline Vec4 Transform(const Vec3 &v, float w, const Matrix4 &m)
{
    Vec4 result{};
    for (size_t j = 0; j < 4; ++j)
        result[j] = ((v[0] * m[0][j] + v[1] * m[1][j]) + v[2] * m[2][j]) + w * m[3][j];
    return result;
}
inline uint8_t Quantize(float value)
{
    const float multiplied = value * 255.f;
    const float packed = multiplied + 8388608.f;
    return uint8_t(std::bit_cast<uint32_t>(packed) & 255u);
}
inline Vec4 NativeTint(const Vec4 &input)
{
    Vec4 result{};
    for (size_t i = 0; i < 4; ++i)
    {
        Need(Finite(input[i]) && input[i] >= 0 && (i < 3 || input[i] <= 1), "Invalid modern sprite color");
        const float encoded = i < 3 ? std::sqrt(std::min(input[i], 4.f)) * .5f : input[i];
        const float unpacked = float(Quantize(encoded)) * .003921569f;
        result[i] = i < 3 ? (unpacked * unpacked) * 4.f : unpacked;
    }
    return result;
}
inline void Validate(const Params &p)
{
    Need(p.orientation == 0 || p.orientation == 2, "Modern sprite mode8 supports screen or world2 only");
    for (float v : {p.sizeMin, p.sizeMax, p.sizeFadeStart, p.sizeFadeEnd, p.farStart, p.farFactor})
        Need(Finite(v) && v >= 0, "Invalid modern sprite material size/fade parameter");
    for (auto axis : {p.rotateX, p.rotateY})
        for (float v : axis)
            Need(Finite(v), "Invalid modern sprite world axes");
}
inline Mesh Build(std::span<const Sprite> sprites, const Matrix4 &matrix, const Vec3 &eye, const Params &params)
{
    Validate(params);
    Need(sprites.size() <= 65536, "Modern sprite geometry budget exceeded");
    for (auto row : matrix)
        for (float v : row)
            Need(Finite(v), "Invalid modern sprite clip matrix");
    for (float v : eye)
        Need(Finite(v), "Invalid modern sprite camera eye");
    // Rotation-free model instance under the fixed-identity CP0 preview policy.
    const float screenX =
        std::sqrt((matrix[0][0] * matrix[0][0] + matrix[1][0] * matrix[1][0]) + matrix[2][0] * matrix[2][0]);
    const float screenY =
        std::sqrt((matrix[0][1] * matrix[0][1] + matrix[1][1] * matrix[1][1]) + matrix[2][1] * matrix[2][1]);
    const float screenZ = (matrix[0][2] * matrix[0][3] + matrix[1][2] * matrix[1][3]) + matrix[2][2] * matrix[2][3];
    Mesh out;
    out.vertices.reserve(sprites.size() * 4);
    out.indices.reserve(sprites.size() * 6);
    constexpr uint32_t indices[] = {0, 1, 2, 0, 2, 3};
    // Native mode8 packer consumes the particle pointer list backwards.
    for (auto it = sprites.rbegin(); it != sprites.rend(); ++it)
    {
        const auto &sprite = *it;
        for (float v : sprite.center)
            Need(Finite(v), "Invalid modern sprite center");
        Need(Finite(sprite.halfWidth) && sprite.halfWidth >= 0 && sprite.halfWidth == sprite.halfHeight &&
                 Finite(sprite.angleRadians),
             "Modern mode8 requires equal finite radius extents");
        for (float v : sprite.uv)
            Need(Finite(v), "Invalid modern sprite UV");
        for (size_t i = 0; i < 2; ++i)
            Need(Finite(sprite.frames[i]) && sprite.frames[i] >= 0 && sprite.frames[i] <= 255 &&
                     std::floor(sprite.frames[i]) == sprite.frames[i],
                 "Invalid modern sprite array slice");
        Need(Finite(sprite.frames[2]) && sprite.frames[2] >= 0 && sprite.frames[2] <= 1,
             "Invalid modern sprite frame blend");
        auto tint = NativeTint(sprite.rgba);
        float radius = sprite.halfWidth;
        if (Quantize(sprite.rgba[3]) == 0)
            continue;
        Vec3 relative{};
        for (size_t a = 0; a < 3; ++a)
            relative[a] = sprite.center[a] - eye[a];
        const float distance =
            std::sqrt((relative[0] * relative[0] + relative[1] * relative[1]) + relative[2] * relative[2]);
        if (params.sizeFade)
        {
            float r = std::max(distance * params.sizeMin, radius);
            const float start = distance * params.sizeFadeStart, end = distance * params.sizeFadeEnd;
            if (start < r)
            {
                const float fade = end < r ? 0.f : 1.f - (r - start) / (end - start);
                for (float &channel : tint)
                    channel *= fade;
                if (end < r)
                    r = 0;
            }
            const float farVisibility = 1.f - std::clamp((distance - params.farStart) * params.farFactor, 0.f, 1.f);
            for (float &channel : tint)
                channel *= farVisibility;
            if (farVisibility <= 0)
                r = 0;
            radius = std::min(distance * params.sizeMax, r);
        }
        // Native VS collapses positions for effectively transparent packed alpha.
        if (tint[3] < .003921569f)
            radius = 0;
        const auto center = Transform(sprite.center, 1, matrix);
        const float c = std::cos(sprite.angleRadians), s = std::sin(sprite.angleRadians);
        Vec4 u{}, v{};
        Need(Finite(sprite.yawRadians) && std::abs(sprite.yawRadians) <= 1000000.f, "Invalid modern sprite yaw");
        if (params.orientation == 0)
        {
            if (sprite.yawRadians == 0)
            {
                u = {-radius * c * screenX, -radius * s * screenY, 0 * screenZ, 0};
                v = {-radius * s * screenX, radius * c * screenY, 0 * screenZ, 0};
            }
            else
            {
                // Complete original Structured80 VS: yaw is packet52/r3.y. In the
                // screen branch it tilts both clip Z and W; it is not a UV-only flip.
                // Native r11.xyzz/r10.xyzz intentionally duplicates Z into clip W.
                const float yawCos = std::cos(sprite.yawRadians), yawSin = std::sin(sprite.yawRadians);
                const float rc = radius * c, negativeRs = radius * (-s), positiveRs = radius * s;
                const float ux = yawCos * (-rc), uz = yawSin * rc, vx = yawCos * (-positiveRs),
                            vz = yawSin * positiveRs;
                u = {ux * screenX, negativeRs * screenY, uz * screenZ, uz};
                v = {vx * screenX, rc * screenY, vz * screenZ, vz};
            }
        }
        else
        {
            Vec3 a{}, b{};
            for (size_t i = 0; i < 3; ++i)
            {
                a[i] = (radius * c) * params.rotateX[i] + (-radius * s) * params.rotateY[i];
                b[i] = (radius * s) * params.rotateX[i] + (radius * c) * params.rotateY[i];
            }
            u = Transform(a, 0, matrix);
            v = Transform(b, 0, matrix);
        }
        const uint32_t first = uint32_t(out.vertices.size());
        for (uint32_t corner = 0; corner < 4; ++corner)
        {
            const uint32_t high = (corner >> 1) & 1, code = corner ^ high;
            const float x = float(int(high * 2) - 1), y = float(int((code & 1) * 2) - 1);
            ClipVertex vertex{};
            for (size_t j = 0; j < 4; ++j)
            {
                vertex.position[j] = (-u[j] * x) + (v[j] * y + center[j]);
                Need(Finite(vertex.position[j]), "Modern sprite clip vertex overflow");
            }
            vertex.uv = {sprite.uv[(code >> 1) ? 2 : 0], sprite.uv[(code & 1) ? 1 : 3]};
            vertex.rgba = tint;
            vertex.frames = sprite.frames;
            out.vertices.push_back(vertex);
        }
        for (auto index : indices)
            out.indices.push_back(first + index);
    }
    return out;
}
}

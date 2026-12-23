// RSX preview geometry; EFCT decoding and native contracts are separate helpers.
// This defines RSX preview geometry only. It is NOT an EFCT schema or simulator.
#pragma once
#include <array>
#include <vector>
#include <span>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <algorithm>
#include <optional>
namespace EfctPreviewGeometry
{
using Vec3 = std::array<float, 3>;
using Vec4 = std::array<float, 4>;
struct Basis
{
    Vec3 right, up;
}; // orthonormal axes in RSX render-world coordinates
struct Sprite
{
    Vec3 center;                            // already converted to RSX render-world axes
    float halfWidth, halfHeight;            // explicitly half extents in render-world units
    float angleRadians;                     // angle in camera-right/up plane, not authored EFCT units
    Vec4 rgba;                              // local shader convention: linear, unpremultiplied RGB; alpha[0,1]
    std::array<float, 4> uv;                // u0,v0,u1,v1
    std::array<float, 3> frames{0, 0, 0};   // two array slices, interpolation fraction
    std::optional<Basis> orientedBasis;     // absent keeps the existing camera-facing geometry
    float minimumCameraDistance = 0;        // CPU-reference whole-quad near-camera cull; zero disables
    std::optional<float> insideBoundsAlpha; // Separate alpha7 for native sorted camera-inside path.
    float yawRadians = 0;                   // native scalar12, consumed by verified modern screen geometry
};
struct Vertex
{
    Vec3 position;
    std::array<float, 2> uv;
    Vec4 rgba;
    std::array<float, 3> frames;
};
static_assert(sizeof(Vertex) == 48);
struct Batch
{
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
};
inline bool Finite(float x)
{
    return std::isfinite(x);
}
inline float Dot(const Vec3 &a, const Vec3 &b)
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
inline Batch Build(std::span<const Sprite> sprites, const Basis &camera, const Vec3 *cameraEye = nullptr)
{
    for (auto axis : {camera.right, camera.up})
        for (float v : axis)
            if (!Finite(v))
                throw std::runtime_error("Invalid camera basis");
    if (std::abs(Dot(camera.right, camera.right) - 1.f) > .001f || std::abs(Dot(camera.up, camera.up) - 1.f) > .001f ||
        std::abs(Dot(camera.right, camera.up)) > .001f)
        throw std::runtime_error("Camera basis must be orthonormal");
    Batch out;
    out.vertices.reserve(sprites.size() * 4);
    out.indices.reserve(sprites.size() * 6);
    constexpr int sx[] = {-1, 1, 1, -1}, sy[] = {-1, -1, 1, 1};
    constexpr uint32_t triangles[] = {0, 1, 2, 0, 2, 3};
    for (const auto &sprite : sprites)
    {
        for (float v : sprite.center)
            if (!Finite(v))
                throw std::runtime_error("Invalid particle center");
        for (float v : sprite.rgba)
            if (!Finite(v) || v < 0)
                throw std::runtime_error("Invalid particle color");
        if (sprite.rgba[3] > 1)
            throw std::runtime_error("Invalid particle alpha");
        for (float v : sprite.uv)
            if (!Finite(v))
                throw std::runtime_error("Invalid particle UV");
        if (!Finite(sprite.halfWidth) || !Finite(sprite.halfHeight) || !Finite(sprite.angleRadians) ||
            sprite.halfWidth < 0 || sprite.halfHeight < 0)
            throw std::runtime_error("Invalid particle extent/angle");
        for (size_t i = 0; i < 2; ++i)
            if (!Finite(sprite.frames[i]) || sprite.frames[i] < 0 || sprite.frames[i] > 255 ||
                std::floor(sprite.frames[i]) != sprite.frames[i])
                throw std::runtime_error("Invalid particle frame slice");
        if (!Finite(sprite.frames[2]) || sprite.frames[2] < 0 || sprite.frames[2] > 1)
            throw std::runtime_error("Invalid particle frame interpolation");
        const Basis &basis = sprite.orientedBasis ? *sprite.orientedBasis : camera;
        if (sprite.orientedBasis)
        {
            for (auto axis : {basis.right, basis.up})
                for (float value : axis)
                    if (!Finite(value))
                        throw std::runtime_error("Invalid oriented particle basis");
            if (std::abs(Dot(basis.right, basis.right) - 1.f) > .001f ||
                std::abs(Dot(basis.up, basis.up) - 1.f) > .001f || std::abs(Dot(basis.right, basis.up)) > .001f)
                throw std::runtime_error("Oriented particle basis must be orthonormal");
        }
        if (!Finite(sprite.minimumCameraDistance) || sprite.minimumCameraDistance < 0 ||
            sprite.minimumCameraDistance > 1000000.f)
            throw std::runtime_error("Invalid particle camera-cull distance");
        if (sprite.minimumCameraDistance > 0)
        {
            if (!cameraEye)
                throw std::runtime_error("Oriented particle camera culling requires a camera position");
            double distanceSquared = 0;
            for (size_t axis = 0; axis < 3; ++axis)
            {
                if (!Finite((*cameraEye)[axis]))
                    throw std::runtime_error("Invalid particle camera position");
                const double delta = double(sprite.center[axis]) - double((*cameraEye)[axis]);
                distanceSquared += delta * delta;
            }
            const double threshold = sprite.minimumCameraDistance;
            if (distanceSquared < threshold * threshold)
                continue;
        }
        const float c = std::cos(sprite.angleRadians), s = std::sin(sprite.angleRadians);
        Vec3 u{}, v{};
        for (int axis = 0; axis < 3; ++axis)
        {
            u[axis] = (basis.right[axis] * c + basis.up[axis] * s) * sprite.halfWidth;
            v[axis] = (-basis.right[axis] * s + basis.up[axis] * c) * sprite.halfHeight;
        }
        const uint32_t first = static_cast<uint32_t>(out.vertices.size());
        for (int corner = 0; corner < 4; ++corner)
        {
            Vertex vertex{};
            vertex.rgba = sprite.rgba;
            vertex.frames = sprite.frames;
            for (int axis = 0; axis < 3; ++axis)
            {
                vertex.position[axis] = sprite.center[axis] + float(sx[corner]) * u[axis] + float(sy[corner]) * v[axis];
                if (!Finite(vertex.position[axis]))
                    throw std::runtime_error("Particle vertex overflow");
            }
            vertex.uv = {sprite.uv[sx[corner] > 0 ? 2 : 0], sprite.uv[sy[corner] > 0 ? 3 : 1]};
            out.vertices.push_back(vertex);
        }
        for (uint32_t corner : triangles)
            out.indices.push_back(first + corner);
    }
    return out;
}
}

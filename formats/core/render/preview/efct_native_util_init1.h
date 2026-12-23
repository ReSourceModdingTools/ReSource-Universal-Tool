// Native EFCT helpers for family Init1 (owned by the Init1 implementation agent).
// Noise tables/core live in the shared efct_native_noise.h.
#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <emmintrin.h>
#include <foundation/core/render/preview/efct_native_noise.h>

// Native scalar math shared by the Init1 operators. Ported verbatim (math order kept)
// from the legacy efct_ring_initializer.h (ring callback, unit-ball helper
// ) and efct_creation_noise.h (noise core). Throwing budget
// checks of the legacy code are replaced by finite fallbacks.
namespace EfctNative::OpsInit1::Math
{
using V3 = std::array<float, 3>;
// SSE sin polynomial (cos(x) = NativeSin(x + pi/2)).
inline float NativeSin(float x)
{
    if (!std::isfinite(x) || std::abs(x) > 100000000.f)
        return 0.f;
    const int32_t q = _mm_cvtss_si32(_mm_set_ss(x * .63661975f));
    const float qf = float(q);
    float y = ((x - qf * 1.5708008f) - qf * -4.4535846e-6f) - qf * -8.705515e-10f;
    const float z = y * y;
    const float s = (((z * -.00019586462f + .0083326865f) * z + -.16666663f) * z) * y + y;
    const float c = (((z * .000024685989f + -.0013888816f) * z + .04166666f) * z + -.5f) * z + 1.f;
    return std::bit_cast<float>(std::bit_cast<uint32_t>((q & 1) ? c : s) ^ ((uint32_t(q) & 2u) << 30));
}
// Degree sin/cos of AngleMatrix.
inline std::array<float, 2> DegreeSinCos(float angle)
{
    if (!std::isfinite(angle))
        angle = 0.f;
    const float x = (angle * .0027777778f) * 4.f;
    const int32_t q = _mm_cvtss_si32(_mm_set_ss(x));
    const float t = x - float(q), z = t * t;
    const float s = (((z * -.004600245f + .07967898f) * z + -.64596325f) * z + .5707963f) * t + t;
    const float c = 1.f - (z - (((z * .00091595226f + -.020863468f) * z + .25366944f) * z + -.23370054f) * z);
    const float sn = (q & 1) ? c : s, cs = (q & 1) ? s : c;
    return {std::bit_cast<float>(std::bit_cast<uint32_t>(sn) ^ ((uint32_t(q) & 2u) << 30)),
            std::bit_cast<float>(std::bit_cast<uint32_t>(cs) ^ ((uint32_t(q + 1) & 2u) << 30))};
}
// AngleMatrix(pitch,yaw,roll) in degrees, row-major 3x3.
inline std::array<float, 9> AngleMatrix(float pitch, float yaw, float roll)
{
    const auto p = DegreeSinCos(pitch), y = DegreeSinCos(yaw), r = DegreeSinCos(roll);
    const float sp = p[0], cp = p[1], sy = y[0], cy = y[1], sr = r[0], cr = r[1];
    return {cy * cp * 1.f - sy * 0.f,
            cy * sp * sr - sy * cr,
            cy * sp * cr - sy * -sr,
            cy * 0.f + sy * cp * 1.f,
            cy * cr + sy * sp * sr,
            cy * -sr + sy * sp * cr,
            -(sp * 1.f),
            cp * sr,
            cp * cr};
}
// Shipped acosf branches for the bounded [-1,1] input.
inline float NativeAcos(float x)
{
    if (!std::isfinite(x))
        return 0.f;
    x = std::clamp(x, -1.f, 1.f);
    const auto bits = std::bit_cast<uint32_t>(x);
    const int exponent = int((bits >> 23) & 255) - 127;
    if (exponent < -26)
        return 1.5707964f;
    if (exponent >= 0)
        return x == 1 ? 0.f : 3.1415927f;
    float root = std::abs(x), z = root * root;
    if (exponent >= -1)
    {
        z = (1.f - root) * .5f;
        root = std::sqrt(z);
    }
    const float f =
        ((((-.013381929f - z * .0039613745f) * z - .05652987f) * z + .1841616f) * z) / (1.1049696f - z * .8364113f);
    if (exponent >= -1)
    {
        if (bits & 0x80000000u)
            return 3.1415927f - ((f * root - 6.123234e-17f) + root) * 2.f;
        const float hi = std::bit_cast<float>(std::bit_cast<uint32_t>(root) & 0xffff0000u);
        return ((z - hi * hi) / (hi + root)) * 2.f + root * 2.f * f + hi * 2.f;
    }
    return 1.5707964f - (x - (6.123234e-17f - f * x));
}
// RandomVectorInUnitSphere: randoms u0 (polar), u1 (azimuth), u2 (radial)
// taken from table indices base, base+1, base+2. Returns the length factor r.
inline float UnitBall(float u0, float u1, float u2, V3 &out)
{
    const float a = u0 * .9999f + .0001f, b = (u1 * .9999f + .0001f) * 6.2831855f,
                r = std::pow(u2 * .9999f + .0001f, std::bit_cast<float>(0x3eaaaaabu));
    const float polar = NativeAcos(1.f - (a + a)), ring = NativeSin(polar) * r;
    out = {ring * NativeSin(b + 1.5707964f), ring * NativeSin(b), NativeSin(polar + 1.5707964f) * r};
    return r;
}
// Scalar noise core (~[-1,1]): shared single copy in efct_native_noise.h.
using EfctNative::Noise::SseAdd;
using EfctNative::Noise::SseLerp;
using EfctNative::Noise::SseMul;
using EfctNative::Noise::SseSub;
inline float Noise(const V3 &p)
{
    return EfctNative::Noise::ScalarNoise(p);
}
}

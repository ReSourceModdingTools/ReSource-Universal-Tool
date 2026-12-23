// Preserve native float channel-clock subtraction on the shared runtime only.
#pragma once
namespace EfctParticleAge
{
template <class Particle> inline double At(double time, const Particle &particle)
{
    if constexpr (requires { particle.nativeFloatAge; })
        if (particle.nativeFloatAge)
            return double(float(time) - float(particle.birthTime));
    return time - particle.birthTime;
}
}

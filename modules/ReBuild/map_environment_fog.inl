// Sky and fog view transform.
// Keep the original world keys until the sky pass. Clamping the half distances
// before scaling gives a different result, especially on high scale cameras.
NativeFogParams native_fog_from_entity(const Entity &e, double z, double scale)
{
    NativeFogParams f;
    auto scalar = [&](const char *key, double fallback) {
        double value{};
        return numbers(e.property(key), &value, 1) ? value : fallback;
    };
    if (!scalar("fogenable", 0) || !(scale > 0))
        return f;
    const double hdr = scalar("fogcolorHDRscale", scalar("HDRColorScale", 1));
    auto color = [&](const char *key, const char *strength, float *out) {
        double rgb[3]{255, 255, 255};
        numbers(e.property(key), rgb, 3);
        const double gain = scalar(strength, 1);
        for (int i = 0; i < 3; ++i)
        {
            const double x = std::clamp(rgb[i], 0., 255.) * hdr / 255.;
            out[i] = float(gain * (x <= .04045 ? x / 12.92 : std::pow((x + .055) / 1.055, 2.4)));
        }
    };
    color("fogcolor", "fogcolorstrength", f.k[1]);
    color("fogdircolor", "fogdircolorstrength", f.k[2]);
    f.k[1][3] = float(-scale * scalar("fogdistoffset", 0));
    f.k[0][0] = float(1 / std::max(.001, scale * scalar("foghalfdistbottom", 10000)));
    f.k[0][1] = float(1 / std::max(.001, scale * scalar("foghalfdisttop", 10000)));
    f.k[0][2] = f.k[0][1] - f.k[0][0];
    f.k[0][3] = float(scalar("fogdensity", 1));
    auto &band = f.k[4];
    band[0] = float(z + scale * scalar("fogzbottom", -1e6));
    band[1] = float(z + scale * scalar("fogztop", 1e6));
    if (band[0] > band[1])
        std::swap(band[0], band[1]);
    // Finite editor guard for a zero-width band.
    band[2] = band[1] > band[0] ? 1.f / (band[1] - band[0]) : 0.f;
    double v[3]{};
    if (!numbers(e.property(scalar("use_angles", 0) ? "angles" : "fogangles"), v, 3))
        v[0] = v[1] = 0;
    constexpr double rad = 3.14159265358979323846 / 180.;
    // 637DE3-637E9F negates the controller vector. Retain the existing
    // sky convention pending evidence for the separately networked vector.
    const double sign = e.property("classname") == "env_fog_controller" ? -1. : 1.;
    const double cp = sign * std::cos(v[0] * rad);
    f.k[3][0] = float(cp * std::cos(v[1] * rad));
    f.k[3][1] = float(cp * std::sin(v[1] * rad));
    f.k[3][2] = float(-sign * std::sin(v[0] * rad));
    const float c = float(std::cos(scalar("fogdirhalfangle", 90) * rad));
    f.k[2][3] = c;
    f.k[3][3] = c < .9999f ? 1.f / (1.f - c) : 0.f;
    for (auto &row : f.k)
        for (float x : row)
            if (!std::isfinite(x))
                return {};
    f.valid = true;
    return f;
}

NativeFogParams environment_sky_fog(const Entity &camera, const Entity &world, double scale)
{
    auto enabled = [](const Entity &e, const char *key) {
        double n{};
        return numbers(e.property(key), &n, 1) && n != 0;
    };
    const bool inherit = enabled(camera, "useworldfog") || enabled(world, "forceontosky");
    return native_fog_from_entity(inherit ? world : camera, camera.origin().z, 1 / std::max(1., scale));
}

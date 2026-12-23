static_assert(environment_lights::default_half_fraction == map::worldlights::half_fraction_default &&
                  RSR_ENV_INVERSE_SQUARE_SCALE == map::worldlights::inverse_square_color_scale,
              "keep the constants of map_environment_lights.hpp in step with map_worldlight_rows.hpp");
// On-axis localLightWeight.
double environment_weight(const ViewportLight &light, double distance)
{
    map::worldlights::AuthoredLight authored;
    authored.radius = std::abs(light.shape[2]);
    authored.half_fraction = light.half_fraction;
    authored.inverse_square = light.shape[2] < 0;
    return map::worldlights::attenuation(authored, distance, 1, light.shape[3]);
}
// Distance at which the light falls to the threshold. The weight never rises with distance.
double environment_radius(const ViewportLight &light, double threshold, double peak)
{
    const double range = std::abs(light.shape[2]);
    if (range <= 0)
        return std::sqrt((peak / threshold - 1) / light.shape[3]);
    double low = 0, high = range;
    for (double d = high * .5; d > low && d < high; d = (low + high) * .5)
        (peak * environment_weight(light, d) > threshold ? low : high) = d;
    return high;
}

void draw_environment_guides(const State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    unsigned shown = 0;
    for (const auto &light : s.geometry().lights)
    {
        if (shown >= 8)
            break;
        if (s.light_guides_selected_only && !light.selected)
            continue;
        const double peak = std::max({light.color[0], light.color[1], light.color[2]}) * light.intensity / 300.;
        const double threshold = std::max(.01f, s.light_guide_threshold);
        if (!std::isfinite(peak) || peak * environment_weight(light, 0) <= threshold)
            continue;
        ++shown;
        const double radius = environment_radius(light, threshold, peak);
        const Vec3 center = light.position + (light.selected ? s.drag : Vec3{});
        const auto color = ImGui::GetColorU32(ImVec4{std::max(.25f, light.color[0]), std::max(.25f, light.color[1]),
                                                     std::max(.25f, light.color[2]), .65f});
        ImVec2 screen;
        const bool visible = project(s.camera, center, origin, size, screen);
        if (light.shape[0] > 0)
        {
            const auto &a = light.axis_outer;
            const Vec3 axis{a[0], a[1], a[2]}, end = center + axis * (a[3] * radius);
            const double width = radius * std::sqrt(std::max(0., 1. - double(a[3]) * a[3]));
            authoring_ring(s.camera, end, axis, width, draw, origin, size, color);
            const auto u = normalized(cross(std::abs(axis.z) < .9 ? Vec3{0, 0, 1} : Vec3{0, 1, 0}, axis)),
                       v = cross(axis, u);
            if (visible)
                for (Vec3 edge : {u, v, u * (-1), v * (-1)})
                {
                    ImVec2 tip;
                    if (project(s.camera, end + edge * width, origin, size, tip))
                        draw->AddLine(screen, tip, color);
                }
        }
        else
            for (Vec3 axis : {Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}})
                authoring_ring(s.camera, center, axis, radius, draw, origin, size, color);
        if (visible)
        {
            draw->AddCircleFilled(screen, 5, color);
            char text[120];
            std::snprintf(text, sizeof(text), "Preview %s  %.0f units at %.0f%%", light.shape[0] > 0 ? "spot" : "light",
                          radius, threshold * 100);
            draw->AddText({screen.x + 9, screen.y}, color, text);
        }
    }
}

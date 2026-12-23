// Draw only the explicit lift planning guide. No geometry enters BSP output.
if (const auto &lift = s.zipline_panel.gameplay;
    lift.guide && s.authoring_page == 8 && s.active_right_tab == legacy_right_tab(PropTab::Authoring))
{
    const auto segment = [&](Vec3 a, Vec3 b) {
        ImVec2 u, v;
        if (project(s.camera, a, origin, size, u) && project(s.camera, b, origin, size, v))
            draw->AddLine(u, v, IM_COL32(105, 206, 244, 190), 1.5f);
    };
    const Vec3 rise{0, 0, lift_guide_height};
    auto rim = [&](int i) {
        const double t = i * 6.283185307179586 / 48;
        return lift.origin + Vec3{lift_guide_radius * std::cos(t), lift_guide_radius * std::sin(t), 0};
    };
    for (int i = 0; i < 48; ++i)
    {
        auto a = rim(i), b = rim(i + 1);
        segment(a, b);
        segment(a + rise, b + rise);
        if (i % 6 == 0)
            segment(a, a + rise);
    }
}

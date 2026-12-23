// Included in the viewport self-test alongside the existing point-light probe.
{
    Entity emitter;
    emitter.properties = {{"classname", "light_spot"},
                          {"origin", "0 -128 0"},
                          {"_light", "255 0 0 300"},
                          {"_inner_cone", "15"},
                          {"_cone", "20"},
                          {"angles", "0 90 0"},
                          {"_exponent", "1"},
                          {"script_name", "unchanged"}};
    const auto original = emitter;
    auto spot_geometry = probe({0, -1, 0});
    spot_geometry.lights.emplace_back();
    auto spot_pixel = [&] {
        if (!map::environment_lights::read(emitter, true, spot_geometry.lights.front()))
            throw std::runtime_error("Spotlight keyvalue read failed");
        return read(spot_geometry);
    };
    if (spot_pixel() != red_point || !(emitter == original))
        throw std::runtime_error("Spotlight axis or keyvalue preservation failed");
    emitter.set_property("angles", "0 -90 0");
    if (spot_pixel() != no_point)
        throw std::runtime_error("Spotlight lit its back hemisphere");
    emitter.set_property("angles", "0 90 0");
    emitter.set_property("_zero_percent_distance", "64");
    if (spot_pixel() != no_point)
        throw std::runtime_error("Spotlight exceeded its finite range");
    emitter.set_property("_inner_cone", "25");
    if (map::environment_lights::read(emitter, true, spot_geometry.lights.front()))
        throw std::runtime_error("Inverted spotlight cone accepted");

    emitter.set_property("classname", "light");
    emitter.set_property("spawnclass", "reLight");
    emitter.set_property("_light", "306 306 255 229");
    emitter.set_property("_zero_percent_distance", "300");
    emitter.set_property("_fifty_percent_distance", "90");
    auto &local = spot_geometry.lights.front();
    if (!map::environment_lights::read(emitter, false, local) ||
        std::abs(local.color[0] * local.intensity / 300. - 1.36218) > .0001 ||
        std::abs(.7 * (1 - .3 * local.shape[3]) - .5) > .0001)
        throw std::runtime_error("S3 extended RGB or half-distance mapping failed");
    emitter.set_property("_pbr_falloff", "1");
    emitter.set_property("_fifty_percent_distance", "210");
    if (!map::environment_lights::read(emitter, false, local) || local.shape[2] != -300 ||
        std::abs(local.shape[3] + .9523814f) > 1e-6f)
        throw std::runtime_error("S3 PBR range or normalized polynomial failed");
    // The writer's bounds: finite and non-negative, HDR above 255 valid for every light, and a range whose
    // 1 / range^2 is no normal float32 is no range. Only a value the float32 field cannot hold is refused.
    emitter.properties = {{"classname", "light"},
                          {"origin", "0 0 0"},
                          {"_light", "600 300 255 4e9"},
                          {"_zero_percent_distance", "1e30"}};
    if (!map::environment_lights::read(emitter, false, local) || std::abs(local.color[0] - 600.f / 255.f) > 1e-6f ||
        local.shape[2] != 0)
        throw std::runtime_error("HDR light color, large brightness or unusable range was refused");
    emitter.set_property("_light", "255 255 255 1e39");
    if (map::environment_lights::read(emitter, false, local))
        throw std::runtime_error("Light brightness beyond float32 accepted");
    emitter.set_property("_light", "-1 255 255 100");
    if (map::environment_lights::read(emitter, false, local))
        throw std::runtime_error("Negative light color accepted");
}
{
    Entity world, camera;
    world.properties = {{"classname", "env_fog_controller"},
                        {"fogenable", "1"},
                        {"forceontosky", "1"},
                        {"fogcolor", "128 0 0"},
                        {"HDRColorScale", "2"},
                        {"fogdirhalfangle", "0"},
                        {"fogdensity", "2"},
                        {"fogzbottom", "200"},
                        {"fogztop", "-100"},
                        {"fogdistoffset", "20"},
                        {"foghalfdistbottom", "0"},
                        {"foghalfdisttop", "1000"},
                        {"fogangles", "0 90 0"}};
    camera.properties = {{"classname", "sky_camera"}, {"origin", "0 0 50"}, {"useworldfog", "0"}, {"fogenable", "0"}};
    auto f = map::environment_sky_fog(camera, world, 10);
    if (!f.valid || f.k[0][0] != 1000 || f.k[0][1] != .01f || f.k[0][3] != 2 || f.k[1][0] <= 1 || f.k[1][3] != -2 ||
        f.k[3][1] != -1 || f.k[3][3] != 0 || f.k[4][0] != 40 || f.k[4][1] != 70)
        throw std::runtime_error("S3 sky fog transform or packing failed");
    world.set_property("forceontosky", "0");
    if (map::environment_sky_fog(camera, world, 10).valid)
        throw std::runtime_error("Disabled sky fog inherited world fog");
    camera.set_property("useworldfog", "1");
    if (!map::environment_sky_fog(camera, world, 10).valid)
        throw std::runtime_error("Sky world fog selection failed");
    map::SkyCameraDraft draft;
    draft.angles = {0, 90, 0};
    draft.sky_scale = 10;
    Camera eye, sky;
    eye.eye = {10, 0, 0};
    eye.yaw = eye.pitch = 0;
    std::string why;
    if (!environment_sky_view(draft, eye, sky, why) || std::abs(sky.eye.y - 1) > 1e-6 ||
        std::abs(sky.forward().y - 1) > 1e-6 || std::abs(sky.right().x - 1) > 1e-6)
        throw std::runtime_error("Sky rotation failed");
}

// AngleMatrix rows and the sky camera setup.
// Apply rotation to the entire basis, including custom orthographic views.
bool environment_sky_view(const SkyCameraDraft &draft, const Camera &world, Camera &sky, std::string &error)
{
    constexpr double rad = 3.14159265358979323846 / 180.;
    const auto a = draft.angles;
    const double cp = std::cos(a.x * rad), sp = std::sin(a.x * rad);
    const double cy = std::cos(a.y * rad), sy = std::sin(a.y * rad);
    const double cr = std::cos(a.z * rad), sr = std::sin(a.z * rad);
    auto rotate = [&](Vec3 v) {
        const double y = cr * v.y - sr * v.z, z = sr * v.y + cr * v.z;
        const double x = cp * v.x + sp * z;
        return Vec3{cy * x - sy * y, sy * x + cy * y, cp * z - sp * v.x};
    };
    if (!sky_camera_view_origin(draft, world.eye, sky.eye, error))
        return false;
    sky.eye = draft.origin + rotate(world.eye) * (1. / draft.sky_scale);
    sky.custom_forward = rotate(world.forward());
    sky.custom_right = rotate(world.right());
    sky.custom_up = rotate(world.up());
    sky.custom = true;
    return true;
}

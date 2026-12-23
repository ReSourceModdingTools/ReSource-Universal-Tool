// Out-of-line Vec3 operators, as in modules/ReBuild/map_document.cpp (a separate translation unit).
struct Vec3
{
    double x{}, y{}, z{};
    Vec3 operator+(Vec3 b) const;
    Vec3 operator*(double s) const;
};
Vec3 Vec3::operator+(Vec3 b) const { return {x + b.x, y + b.y, z + b.z}; }
Vec3 Vec3::operator*(double s) const { return {x * s, y * s, z * s}; }

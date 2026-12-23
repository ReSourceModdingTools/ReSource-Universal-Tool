#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace resource::materials::native
{

using ProjectionVector = std::array<float, 3>;
const char *ProjectWorldDecal(std::string_view route, const ProjectionVector &position, const ProjectionVector &normal,
                              float scale, float fadeDelay, float fadeDuration) noexcept;

}

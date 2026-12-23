#pragma once
#include "modules/ReBuild/map_face_surface.hpp"
namespace rsr::map
{
// Contents only; true requests Create. Caller can regenerate preview on changed.
bool draw_face_surface_options(FaceSurfaceOptions &, bool &changed);
}

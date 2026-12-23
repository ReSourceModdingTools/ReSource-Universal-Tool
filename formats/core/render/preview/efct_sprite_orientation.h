// Native-proven C_OP_RenderSprites orientation geometry, separate from simulation.
#pragma once
#include <foundation/core/render/preview/particle_billboard.h>
namespace EfctSpriteOrientation
{
enum class Mode : uint32_t
{
    ScreenAligned = 0,
    SourceWorldXY = 2
};
// Native orientation 2, CP -1. A CP-bound renderer requires a separately
// validated frame policy; this helper does not select or sample a control point.
// Native A=X,C=-Y, quad rotation uses sin(-angle). With this preview's UV
// corner convention the equivalent axes are right=-A, up=-C, using the SAME
// authored angle. Convert Source XYZ to RSX XZY once here; do not mirror U.
inline EfctPreviewGeometry::Basis SourceWorldXY()
{
    return {{-1, 0, 0}, {0, 0, 1}};
}
}

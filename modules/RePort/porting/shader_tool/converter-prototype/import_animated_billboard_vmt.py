"""Select exact TF|2 animated SpriteCard billboards and convert their sheet textures."""

from import_animated_spline_vmt import sheet_present
from particle_vmt import parse_spritecard

ANIMATED_ADDITIVE_ROUTE = ("SpriteCard VMT", "PTCU", "Animated additive billboard with vertex fog")
ANIMATED_ALPHA_NO_Z = ("SpriteCard VMT", "PTCU", "Animated translucent billboard with no depth test")
ANIMATED_ADD_NO_Z = ("SpriteCard VMT", "PTCU", "Animated additive billboard with no depth test")
ANIMATED_ALPHA_ROUTE = ("SpriteCard VMT", "PTCU", "Animated translucent billboard with vertex fog")
ANIMATED_DEPTH_ROUTE = ("SpriteCard VMT", "PTCU", "Animated translucent billboard with depth feather")
ANIMATED_ADDITIVE_DEPTH_ROUTE = ("SpriteCard VMT", "PTCU", "Animated additive billboard with depth feather")
ANIMATED_RAMP_ROUTE = ("SpriteCard VMT", "PTCU", "Animated additive billboard with color ramp")
ANIMATED_RAMP_DEPTH_ROUTE = ("SpriteCard VMT", "PTCU", "Animated additive billboard with ramp and depth feather")
ANIMATED_SMOKE_ROUTE = ("SpriteCard VMT", "PTCU", "Animated translucent billboard with color ramp")
ANIMATED_SMOKE_DEPTH_ROUTE = ("SpriteCard VMT", "PTCU", "Animated translucent billboard with ramp and depth feather")
ANIMATED_BILLBOARD_ROUTES = (
    ANIMATED_ADDITIVE_ROUTE,
    ANIMATED_ALPHA_ROUTE,
    ANIMATED_DEPTH_ROUTE,
    ANIMATED_ALPHA_NO_Z,
    ANIMATED_ADD_NO_Z,
    ANIMATED_ADDITIVE_DEPTH_ROUTE,
    ANIMATED_RAMP_ROUTE,
    ANIMATED_RAMP_DEPTH_ROUTE,
    ANIMATED_SMOKE_ROUTE,
    ANIMATED_SMOKE_DEPTH_ROUTE,
)


def animated_billboard_route(vmt, parsed=None):
    reference, values = parsed if parsed is not None else parse_spritecard(vmt)
    if values.get('$splinetype', '0') != '0' or not sheet_present(vmt, reference):
        return None
    additive = values.get('$additive') == '1'
    depth = values.get('$depthblend') == '1'
    if '$ramptexture' in values:
        if additive:
            return ANIMATED_RAMP_DEPTH_ROUTE if depth else ANIMATED_RAMP_ROUTE
        return ANIMATED_SMOKE_DEPTH_ROUTE if depth else ANIMATED_SMOKE_ROUTE
    if values.get('$ignorez') == '1':
        return ANIMATED_ADD_NO_Z if additive else ANIMATED_ALPHA_NO_Z
    if depth:
        return ANIMATED_ADDITIVE_DEPTH_ROUTE if additive else ANIMATED_DEPTH_ROUTE
    return ANIMATED_ADDITIVE_ROUTE if additive else ANIMATED_ALPHA_ROUTE

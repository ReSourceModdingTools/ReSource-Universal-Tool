"""Import selected TF|2 animated SpriteCard splines with original BC3 sheet texels."""

import json
from pathlib import Path

from import_spline_vmt import original_texture, spline_profile
from material_creator import save_project, publish_project
from rut_scratch import TemporaryDirectory
from particle_vmt import parse_spritecard

ANIMATED_DIRT_ROUTE = ("SpriteCard VMT", "PTCS", "Animated dirt spline with vertex fog")
ANIMATED_BURNER_ROUTE = ("SpriteCard VMT", "PTCS", "Animated additive afterburner spline")
ANIMATED_FOG_ROUTE = ("SpriteCard VMT", "PTCS", "Animated translucent spline with vertex fog")
ANIMATED_ADDITIVE_ROUTE = ("SpriteCard VMT", "PTCS", "Animated additive spline with vertex fog")
ANIMATED_DEPTH_ROUTE = ("SpriteCard VMT", "PTCS", "Animated translucent spline with depth feather")
ANIMATED_ADDITIVE_DEPTH_ROUTE = ("SpriteCard VMT", "PTCS", "Animated additive spline with depth feather")
MUZZLE_RAMP_ROUTE = ("SpriteCard VMT", "PTCS", "Animated muzzle flash spline with color ramp")
ANIMATED_SPLINE_ROUTES = (
    ANIMATED_DIRT_ROUTE,
    ANIMATED_BURNER_ROUTE,
    ANIMATED_FOG_ROUTE,
    ANIMATED_ADDITIVE_ROUTE,
    ANIMATED_DEPTH_ROUTE,
    ANIMATED_ADDITIVE_DEPTH_ROUTE,
    MUZZLE_RAMP_ROUTE,
)


def sheet_present(vmt, reference):
    from particle_atlas_sheet import has_sheet

    try:
        texture = original_texture(vmt, reference)
    except ValueError:
        return False
    return has_sheet(texture.read_bytes())


def muzzle_profile(vmt):
    _, values = parse_spritecard(vmt)
    if values.get('$splinetype', '0') == '0' or '$ramptexture' not in values:
        return None
    profile = spline_profile(vmt)
    return profile, profile.color_ramp


def animated_spline_route(vmt):
    reference, values = parse_spritecard(vmt)
    if values.get('$splinetype', '0') == '0' or not sheet_present(vmt, reference):
        return None
    spline_profile(vmt)  # a setting that cannot be converted is refused here, before the port starts
    if '$ramptexture' in values:
        return MUZZLE_RAMP_ROUTE
    additive = values.get('$additive') == '1'
    if values.get('$depthblend') == '1':
        return ANIMATED_ADDITIVE_DEPTH_ROUTE if additive else ANIMATED_DEPTH_ROUTE
    return ANIMATED_ADDITIVE_ROUTE if additive else ANIMATED_FOG_ROUTE


def save_animated_project(destination, package_name, material_name, material, uber, wrapper, textures, txan):
    destination = Path(destination).resolve()
    if destination.exists():
        raise FileExistsError(f"Choose a new project folder: {destination}")
    destination.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix=".animated-material-", dir=destination.parent) as temporary:
        staged = Path(temporary) / "project"
        txan_route = f"texture_anim/{material_name}.rpak"
        material = material | {"$textureAnimation": txan_route}
        manifest = save_project(staged, package_name, material_name, material, uber, wrapper, textures)
        encoded = (staged / "assets" / txan_route).with_suffix(".txan")
        encoded.parent.mkdir(parents=True, exist_ok=True)
        encoded.write_bytes(txan)
        build = json.loads(manifest.read_bytes())
        build["files"].insert(-1, {"_type": "txan", "_path": txan_route})
        build.update(assetsDir=str(destination / "assets"), outputDir=str(destination / "output"))
        manifest.write_text(json.dumps(build, indent=2) + "\n", encoding="utf-8")
        publish_project(staged, destination)
    return destination / "build.json"


def import_animated_spline_vmt(vmt, destination, package_name, material_name):
    from import_spline_vmt import import_spline_vmt

    return import_spline_vmt(vmt, destination, package_name, material_name)

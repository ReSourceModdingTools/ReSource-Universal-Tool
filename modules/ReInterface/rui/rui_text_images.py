"""The images that the texts of a game name themselves, as in %$rui/image%.

The game looks such an image up by the name in the text, so it can not get a private name. An image name has 1 atlas, so 1 package
holds these images for every converted mod, beside the fonts of the texts.
"""

import sys
from pathlib import Path

import atlas_names
import rut_paths
from rui_atlas_port import build_atlas_recipe
from rui_preview_bindings import text_images
from rui_retail_converter import atlas_catalog, sprite_hash, sprite_source
from rui_universal_port import pack_atlases
from rui_unpack import open_native_package

MOD = 'mods/ResourceTitanfallFonts'


def build(source, callback, resources, targets, work, name):
    """The paks with the text images of the source game that the target game lacks.

    source, callback: the interface package and its program. resources: more packages with images. targets: packages of the target game.
    """
    decoder = rut_paths.HOST
    with open_native_package(Path(source), decoder) as (package, _):
        wanted = text_images(package.data)
    wanted |= text_images(Path(callback).read_bytes())
    there = {image for pak in targets for atlas in atlas_names.atlases(pak, decoder) for image in atlas['names']}
    catalog, sheets = atlas_catalog([source, *resources], work / 'images'), {}
    for image in sorted(wanted):
        if int(sprite_hash(image), 16) not in there and (sheet := sprite_source(catalog, image)):
            sheets.setdefault(sheet, []).append(image)
    recipes = [
        build_atlas_recipe(sheet, work / 'sheets' / str(at), f'{name}_{at}', {sprite_hash(i): i for i in images}, image_aliases={i: i for i in images})
        for at, (sheet, images) in enumerate(sheets.items())
    ]
    (work / 'out/paks/Win64').mkdir(parents=True)
    return [work / 'out/paks/Win64' / pak for pak in pack_atlases(recipes, work / 'out', name)] if recipes else []


def installed(game):
    """The images that build() put in the installed mod."""
    if (folder := str(rut_paths.ROOT / 'modules/ReDeploy/scripts')) not in sys.path:
        sys.path.append(folder)
    import universal_mod_packs as packs

    paks = sorted((packs.real(game, MOD) / 'paks/Win64').glob('*.rpak'))
    names = {name for pak in paks for atlas in atlas_names.atlases(pak, rut_paths.HOST) for name in atlas['names'].values()}
    if not names:
        raise ValueError(f'{Path(game) / MOD} has no images for texts; install or update the TF|2 Fonts first')
    return names

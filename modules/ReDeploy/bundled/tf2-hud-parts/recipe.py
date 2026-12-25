"""The widgets and images of the Titanfall 2 HUD. They change nothing by themselves: other mods draw with them."""

import sys

import rut_paths

for folder in ('app/scripts', 'modules/ReInterface/rui'):
    if (path := str(rut_paths.ROOT / folder)) not in sys.path:
        sys.path.append(path)

import rui_hud  # noqa: E402

build = rui_hud.convert

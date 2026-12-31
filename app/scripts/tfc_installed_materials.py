"""Select installed TF|2 world materials for ReSearch's troot export."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import rut_paths
import rut_scratch
from pathlib import Path
import re

from modules.RePort.porting.resource_model.identity import material_guid
from tfc_container import consolidated, read_source, siblings
from universal_map_tf2_materials import BSP37_TEXDATA_LIMIT, _converter_modules, surface


def source_packages(source_game, map_name):
    """Select one native patch head per source family, in map-first order."""
    if not re.fullmatch(r'mp_[a-z0-9_]{1,60}', map_name):
        raise ValueError('Expected an mp_ map name')
    directory = (Path(source_game) / 'r2/paks/Win64').resolve(strict=True)
    # ReSearch opens a selected head and resolves the actual chain and
    # streaming files. Adding its base as another provider duplicates GUIDs.
    with _converter_modules():
        from camo_sources import package_families

        families = package_families([directory])
    packages = []
    for name in (map_name, 'common'):
        entry = families.get((directory, name))
        if not entry or not entry[1].is_file():
            raise ValueError(f'Missing TF|2 package family {name} in {directory}')
        packages.append(entry[1])
    return packages


def _inventory(bsp, host, lump_folder):
    from universal_maps import _call

    source = Path(bsp).resolve(strict=True)
    native = host or (Path(__file__).resolve().parents[2] / 'build/resource_universal.exe')
    with rut_scratch.TemporaryDirectory(prefix='tfc-materials-') as tmp:
        work = Path(tmp)
        # Native inventory reads an internal BSP. Mirror tfc_route's handling
        # of decoded sibling lumps, preserving the original map filename.
        if siblings(source, lump_folder):
            effective = work / source.name
            effective.write_bytes(consolidated(read_source(source, lump_folder)))
            source = effective
        return _call(native, ['map-bsp-inventory', source], work / 'inventory.log')


def material_args(bsp, packages, *, host=None, lump_folder=None):
    """Build only the arguments between ReSearch export and --out."""
    inventory = bsp if isinstance(bsp, dict) else _inventory(bsp, host, lump_folder)
    names = inventory.get('materials')
    if (
        inventory.get('source_profile') != 'respawn-tf2-bsp37'
        or inventory.get('source_version') != 37
        or not isinstance(names, list)
        or not 1 <= len(names) <= BSP37_TEXDATA_LIMIT
    ):
        raise ValueError('Expected a TF|2 BSP37 inventory with world surfaces')
    args = [str(path) for path in packages]
    if not args:
        raise ValueError('Missing source world material packages')
    for name in dict.fromkeys(surface(raw) for raw in names):
        provider = {'debug/debugempty': 'tools/toolsnodraw'}.get(name, name)
        guid = material_guid(provider + '_wld')
        args.extend(['--guid', f'0x{guid:016x}'])
    args.append('--with-dependencies')
    return args

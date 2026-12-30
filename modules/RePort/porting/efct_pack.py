"""JSON-driven S3 EFCT2 / RPAK8 packer (native encoder via the RUT host).

Consumes explicit compiled EFCT records, never PCF values or guessed defaults.
Structural output requires separate native/runtime validation before release.
"""

import hashlib
import json
import subprocess
import tempfile
from pathlib import Path


def host_executable():
    """RUT host whose verified EFCT encoder (rsr::efct_edit::encode_efct_asset) writes the package."""
    from porting_core import host_executable as shared_host

    return shared_host()


def unregistered_children(effects, registered):
    """(effect, element, child) for each child the game would look up before it is registered, which crashes it at startup.

    The game registers elements in the order of the package and finds children by name at once. The first definition of a
    name wins. registered: the names registered by earlier packages; the names of these effects are added.
    """
    found = []
    for effect in effects:
        for element in effect['elements']:
            if element['name'] in registered:
                continue
            for link in element.get('children', ()):
                child = effect['elements'][link['index']]['name']
                if child not in registered:
                    found.append((effect['name'], element['name'], child))
            registered.add(element['name'])
    return found


# These draw a strip along a path, and the game gives them the spline form (ptcs) of a material. All others draw cards (ptcu).
STRIP_RENDERERS = frozenset({'render_sprite_trail', 'render_rope'})


def material_types(element):
    """The forms in which the game asks for the material of an element: {'ptcs'}, {'ptcu'} or both. Without a renderer: a card."""
    strips = [operation['name'].casefold() in STRIP_RENDERERS for operation in element.get('renderers', ())]
    return ({'ptcs'} if any(strips) else set()) | (set() if strips and all(strips) else {'ptcu'})


def material_asset(name, particle_type):
    """The asset that holds a particle's material in this form."""
    name = name.replace('\\', '/')
    for ending in ('.vmt', '.rson'):  # Season 3's own effects name most materials with one of these; the asset has neither
        if name.casefold().endswith(ending):
            name = name[:-len(ending)]
    return f'material/{name}_{particle_type}.rpak'


def missing_materials(effects, provided):
    """[(effect, element, material, form)] that no asset of provided (GUIDs) has."""
    from resource_model.identity import asset_guid

    found = []
    for effect in effects:
        for element in effect['elements']:
            if name := element.get('material'):
                for kind in sorted(material_types(element)):
                    if asset_guid(material_asset(name, kind)) not in provided:
                        found.append((effect['name'], element['name'], name, kind))
    return found


def check_materials(effects, provided):
    """Refuse effects that draw a material of these packages (GUIDs) in a form that the packages do not have.

    The game takes a card for a missing strip, and then writes the points of the trail outside its buffer: it crashes when
    the effect plays. A missing card draws the error material. Returns the materials that no package here has in any form.
    """
    from resource_model.identity import asset_guid

    elsewhere = set()
    wrong = []
    for row in missing_materials(effects, provided):
        ours = any(asset_guid(material_asset(row[2], kind)) in provided for kind in ('ptcu', 'ptcs'))
        wrong.append(row) if ours else elsewhere.add((row[2], row[3]))
    if wrong:
        effect, element, name, kind = wrong[0]
        raise ValueError(
            f'{len(wrong)} parts of effects draw a material in a form that was not converted, which can crash the game. '
            f'First: {element} in {effect} needs {name} as {kind}. Convert the materials again with the types the effects ask for.'
        )
    return sorted(elsewhere)


def effects_of(package):
    """The effects of an RPak, in the order of its asset table."""
    with tempfile.TemporaryDirectory(prefix='rut-efct-unpack-') as work:
        target = Path(work) / 'effects.json'
        done = subprocess.run(
            [str(host_executable()), 'efct-unpack', str(package), str(target)],
            stdin=subprocess.DEVNULL,
            capture_output=True,
            text=True,
            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
        )
        if done.returncode != 0 or not target.is_file():
            raise ValueError(f'Effects of {package} could not be read: ' + (done.stderr or done.stdout).strip()[-2000:])
        return json.loads(target.read_text(encoding='utf-8'))['effects']


def check_registration(packages):
    """Refuse packages, in load order, with an effect that crashes the game while it loads. Returns their effects."""
    registered, everything = set(), []
    for package in packages:
        effects = effects_of(package)
        everything += effects
        if found := unregistered_children(effects, registered):
            effect, element, child = found[0]
            raise ValueError(
                f'{Path(package).name} would crash the game while it loads: {len(found)} child effects come after their parent. '
                f'First: {child}, a child of {element} in {effect}. Pack the effects again.'
            )
    return everything


def pack(document):
    """Pack a resource-efct-pack-v1 document into a standalone RPak8 of EFCT assets.

    Delegates to the native `efct-pack` command, whose encoder reproduces the shipped
    effects.rpak layout (22086/22090 assets byte-identical; the rest differ only by dead
    child-link bytes the loader ignores). The former Python layout wrote the child count
    into the scripts pointer (+0x20) and was retired 2026-12-12. The host keeps an element order
    the game can load and puts children before parents in any other (order_for_registration).
    """
    host = host_executable()
    if not host.is_file():
        raise FileNotFoundError(f'RUT host not found for EFCT packing: {host}')
    with tempfile.TemporaryDirectory(prefix='rut-efct-pack-') as work:
        source = Path(work) / 'effects.json'
        target = Path(work) / 'effects.rpak'
        source.write_text(json.dumps(document), encoding='utf-8')
        done = subprocess.run(
            [str(host), 'efct-pack', str(source), str(target)],
            stdin=subprocess.DEVNULL,
            capture_output=True,
            text=True,
            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
        )
        if done.returncode != 0 or not target.is_file():
            raise ValueError(
                'EFCT packing failed: ' + ((done.stderr or done.stdout).strip()[-2000:] or f'exit {done.returncode}')
            )
        return target.read_bytes()


def pack_file(manifest, output):
    source = Path(manifest)
    output = Path(output)
    from porting_core import fits_in_memory

    if not fits_in_memory(source.stat().st_size):
        raise ValueError('EFCT manifest does not fit in available memory')
    payload = pack(json.loads(source.read_text(encoding='utf-8-sig')))
    output.parent.mkdir(parents=True, exist_ok=True)
    with output.open('xb') as stream:
        stream.write(payload)
    return dict(
        schema='resource-efct-pack-receipt-v1',
        output=str(output.resolve()),
        bytes=len(payload),
        sha256=hashlib.sha256(payload).hexdigest(),
        nativeValidated=False,
        inGameValidated=False,
    )

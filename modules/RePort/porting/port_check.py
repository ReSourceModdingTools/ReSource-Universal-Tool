"""Compare every installed ported asset with its original and say what is lost, missing or changed.

Nothing is installed, changed or started: the paks of the enabled mods, the stock paks and the source game are read through
ReSearch into a temporary folder.
"""

import argparse
from collections import defaultdict
from concurrent.futures import as_completed
import json
from pathlib import Path
import re
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)
import package_listings  # noqa: E402
import rut_scratch  # noqa: E402

sys.path.append(str(Path(__file__).with_name('shader_tool') / 'converter-prototype'))
from material_creator import resource_definition  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402
from resource_model.concurrency import ProgramPool, model_batch, process_pool  # noqa: E402
from pilots.player_settings import RawPackage  # noqa: E402
import runtime_skins  # noqa: E402

PLATFORM = 'Win64'
COMMAND_GUIDS = 700  # GUID arguments of 1 export command; Windows takes 32,767 characters


def key(guid):
    return int(str(guid), 16)


def plain(name):
    return name.replace('\\', '/').casefold()


class Finding(dict):
    """check, cause (what the converter lost), asset, detail."""

    def __init__(self, check, cause, asset, detail='', **more):
        super().__init__(check=check, cause=cause, asset=asset, detail=detail, **more)


# ---------------------------------------------------------------- what is installed


def mod_homes(folder, name):
    """The folders at or below this one that hold a mods folder of this name, without those inside a mods folder."""
    if (folder / name).is_dir():
        return [folder]
    return [home for child in sorted(folder.iterdir()) if child.is_dir() for home in mod_homes(child, name)]


class Installed:
    """The enabled mods of a game folder, or those of built, and the assets of the paks they load.

    built: folders with mods that are not installed. Each has the mods folder of a game in it, at any depth."""

    def __init__(self, tools, game, built=()):
        self.game = Path(game)
        name = tf2port.redeploy.MODS_DIR
        homes = [home for folder in built for home in mod_homes(Path(folder), name)] if built else [self.game]
        if built and not homes:
            raise ValueError(f'No {name} folder in ' + ', '.join(map(str, built)))
        scans = [tf2port.redeploy.scan(home, files=True) for home in homes]
        self.scan = scans[0]
        self.mods = [m for scan in scans for m in scan['mods'] if m['load_state'] == 'enabled']
        self.paks = {}  # pak file: mod id
        for mod in self.mods:
            data = mod['paks'].get(PLATFORM)
            for row in data['rpaks'] if data else ():
                if row['file'] not in data['unlisted']:
                    self.paks[str((Path(mod['path']) / tf2port.redeploy.PAKS_DIR / PLATFORM / row['file']).resolve())] = mod['id']
        self.unread = []
        self.assets = self._list(tools, self.paks)
        self.stock = self._list(tools, map(str, package_listings.opened(self.game / 'paks' / PLATFORM)))
        self.known = {key(row['guid']): row for rows in (self.stock, self.assets) for row in rows if row.get('guid')}

    def _list(self, tools, paks):
        failed = {}
        rows = tools.listed(list(paks), failed)
        self.unread += [f'{Path(pak).name}: {cause}' for pak, cause in failed.items()]
        return rows


# ---------------------------------------------------------------- reading assets


def _export(tools, package, options, folder):
    tools._json(['export', package, *options, '--no-auto-dependencies', '--out', folder])
    return folder


def exported(tools, wanted, folder, *options):
    """{package: folder} of the wanted assets, {package: GUIDs or None for all of 1 type given in options}."""
    jobs = []
    for package, guids in wanted.items():
        if guids is None:
            jobs.append((package, list(options)))
            continue
        guids = sorted(guids)
        for at in range(0, len(guids), COMMAND_GUIDS):
            jobs.append((package, [*(a for g in guids[at:at + COMMAND_GUIDS] for a in ('--guid', f'{g:016x}')), *options]))
    out, failed = [], []
    with ProgramPool(name='export') as pool:
        running = {pool.submit(_export, tools, package, args, Path(folder) / f'{at:05}'): package for at, (package, args) in enumerate(jobs)}
        for job in as_completed(running):
            try:
                at = job.result()
                if (at / 'resource-export.json').is_file():
                    out.append((running[job], at))
                else:
                    failed.append(f'{Path(running[job]).name}: ReSearch exported none of the wanted assets')
            except (RuntimeError, OSError) as error:
                failed.append(f'{Path(running[job]).name}: {error}')
    return out, failed


def rows_of(folder):
    """[(asset row, [files])] of 1 export."""
    data = json.loads((folder / 'resource-export.json').read_text(encoding='utf-8'))
    return [(row, [folder / f for f in row.get('generated_files', ())]) for row in data['assets'] if not row.get('skipped')]


# ---------------------------------------------------------------- shaders


def reflection(code):
    """{'textures': {slot: name}, 'fields': {name: (offset, bytes)}} a compiled shader names itself, or None."""
    chunk = resource_definition(code)
    if chunk is None:
        return None
    buffers, table, bindings, bound = struct.unpack_from('<4I', chunk)

    def text(offset):
        return chunk[offset:chunk.index(b'\0', offset)].decode('latin1')

    out = {'textures': {}, 'fields': {}}
    for at in range(bindings):
        label, kind, _, _, _, slot, _, _ = struct.unpack_from('<8I', chunk, bound + at * 32)
        if kind == 2:
            out['textures'][slot] = text(label)
    for at in range(buffers):
        label, count, fields, size = struct.unpack_from('<4I', chunk, table + at * 24)
        if text(label).casefold() not in ('cbufuberstatic', 'material', 'materialconstants'):
            continue
        for row in range(count):
            name, start, length, flags = struct.unpack_from('<4I', chunk, fields + row * 40)
            if flags & 2:
                out['fields'][text(name)] = (start, length)
    return out


def _pixel(code):
    """Whether a compiled shader is a pixel shader (its program type is 0)."""
    count, = struct.unpack_from('<I', code, 28)
    for at in struct.unpack_from(f'<{count}I', code, 32):
        if code[at:at + 4] in (b'SHEX', b'SHDR'):
            return struct.unpack_from('<I', code, at + 8)[0] >> 16 == 0
    return False


def _shader_file(item):
    """(key, what the pixel shaders of 1 file read) of (key, path)."""
    guid, path = item
    data = Path(path).read_bytes()
    out = {'textures': {}, 'fields': {}}
    for match in re.finditer(b'DXBC', data):
        code = data[match.start():match.start() + struct.unpack_from('<I', data, match.start() + 24)[0]]
        if _pixel(code) and (found := reflection(code)):
            out['textures'].update(found['textures'])
            out['fields'].update(found['fields'])
    return guid, out


# ---------------------------------------------------------------- check 5: sounds


def _sequence_sounds(path):
    """(whole sound names, names without their footstep type) of 1 rseq."""
    from port_sounds import sequence_rows, sounds_by_type

    data = Path(path).read_bytes()
    return {text for *_, text in sequence_rows(data) if text}, sounds_by_type(data)


def sounds(tools, installed, folder):
    """Every sound of the source game that a port asks for, in a bank that the game loads."""
    from miles_v13_import import LegacyBank
    import port_sounds
    import sound_names
    from universal_map_audio_names import miles_inventory

    ship = port_sounds.target_ship([installed.game / 'mods'])
    unread = {}
    present = {sound_names.event_key(event) for _, event in miles_inventory(tools.host, port_sounds.loaded_banks(ship), unread)}
    installed.unread += [f'{bank.name}: {cause}' for bank, cause in unread.items()]
    disabled = {}  # event: bank on the disk that no list loads
    loaded = {p.stem.casefold() for p in port_sounds.loaded_banks(ship)}
    for bank in sorted(p for p in ship.glob('*.mbnk') if p.stem.casefold() not in loaded):
        try:
            for _, event in miles_inventory(tools.host, [bank]):
                disabled.setdefault(sound_names.event_key(event), bank.stem)
        except (RuntimeError, ValueError, OSError) as error:
            installed.unread.append(f'{bank.name}: {error}')
    _, bank = port_sounds.source_install(())
    known = {sound_names.event_key(event): event for event in LegacyBank(bank).events}
    # The names that a port says are the source's, or their new names. present holds those new names too, so ask for each.
    marked = {sound_names.event_key(sound_names.renamed(name, port_sounds.source_tag(bank))): name for name in known.values()}
    asked, inherited = defaultdict(set), set()  # event key: places; what the game's own copy of a changed script says too
    for mod in installed.mods:
        for path in sound_names.text_files([mod['path']]):
            stock = installed.game / 'platform/scripts' / sound_names.script_path(path)
            own = set(sound_names.quoted(stock, sound_names._text(stock))) if stock.is_file() else set()
            inherited |= {sound_names.event_key(text) for text in own}
            for text in sound_names.quoted(path, sound_names._text(path)):
                asked[sound_names.event_key(text)].add(f'{mod["id"]}: {path.relative_to(mod["path"]).as_posix()}')
    wanted = defaultdict(set)
    for row in installed.assets:
        if row['type'] == 'aseq':
            wanted[row['package']].add(key(row['guid']))
    folders, failed = exported(tools, wanted, folder)
    installed.unread += failed
    files = [(package, row['name'], path) for package, at in folders for row, paths in rows_of(at) for path in paths if path.suffix == '.rseq']
    pool, _ = process_pool(None)
    for (package, name, _), (whole, _) in zip(files, pool.map(_sequence_sounds, [path for *_, path in files], chunksize=64)):
        for text in whole:
            asked[sound_names.event_key(text)].add(f'{installed.paks[package]}: {name}')
    found = []
    for event, places in sorted(asked.items()):
        if event in present or not (original := known.get(event) or marked.get(event)):
            continue
        cause = 'sound is only in a bank that no enabled mod loads' if event in disabled else 'sound of the source game is in no bank'
        if event in inherited:
            cause = "a script of Season 3 itself names a sound that it does not have"
        found.append(Finding('sounds', cause, original, f'{len(places)} places, {sorted(places)[0]}', bank=disabled.get(event), places=sorted(places)))
    return found, {'asked': sum(e in known or e in marked for e in asked), 'sequences': len(files)}


# ---------------------------------------------------------------- the original of a material


def candidates(name, endings):
    """Names that the original of a port's material can have, the closest first.

    A port puts its own folders before the name and its roles, sizes and shader family behind it.
    """
    folders = plain(name).removeprefix('material/').removesuffix('.rpak').split('/')
    words = folders.pop().split('_')
    for end in range(len(words), 0, -1):
        for start in range(len(folders)):
            for ending in endings:
                yield '/'.join([*folders[start:], '_'.join(words[:end])]) + ending


def originals(names, endings, known):
    """{port material: (name, key)} of the source game's own material. known: the keys of its materials."""
    out = {}
    for name in names:
        for candidate in candidates(name, ['', *endings]):
            guid = key(tf2port.name_guid(f'material/{candidate}.rpak'))
            if guid in known:
                out[name] = candidate, guid
                break
    return out


def source_assets(tools, installed):
    """(Source, asset rows) of the installed source game."""
    profile = tf2port.load_profile()
    source = tf2port.Source(tools, profile, profile['default_source'], tf2port.find_source(profile, profile['default_source']))
    return source, installed._list(tools, sorted(p for part in source.parts for p in part.paks))


def few_packages(holders, wanted):
    """{package: keys} that has every wanted key once, from as few packages as a simple choice gives. holders: {key: [packages]}."""
    left, out = {guid for guid in wanted if guid in holders}, {}
    has = defaultdict(set)
    for guid in left:
        for package in holders[guid]:
            has[package].add(guid)
    while left:
        package = max(sorted(has), key=lambda p: len(has[p] & left))
        out[package] = has.pop(package) & left
        left -= out[package]
    return out


# ---------------------------------------------------------------- check 7: materials

ASKED = ('shaderSet', '$depthShadowMaterial', '$depthPrepassMaterial', '$depthVSMMaterial', '$depthShadowTightMaterial', '$colpassMaterial', '$textureAnimation', 'snapshotMaterial')


def differences(port, original, textures):
    """[(cause, detail)] of 1 material against its original.

    Both are {'textures': {texture name of the shader: key}, 'surface': surface type}; textures: {key: (width, height, mips)}.
    """
    out = []
    for name, was in sorted(original['textures'].items()):
        if name not in port['textures']:
            continue  # the new shader does not read it
        now = port['textures'][name]
        if not now:
            out.append(('shader reads a texture that the port left empty', name))
        elif was in textures and now in textures and textures[now][0] * textures[now][1] < textures[was][0] * textures[was][1]:
            out.append(('texture is smaller than the original', '{} {} instead of {}'.format(name, *('x'.join(map(str, textures[k][:2])) for k in (now, was)))))
        elif was in textures and now in textures and textures[now][:2] == textures[was][:2] and textures[now][2] < textures[was][2]:
            out.append(('texture has fewer mips than the original', f'{name} {textures[now][2]} instead of {textures[was][2]}'))
    if original['surface'] and port['surface'] != original['surface']:
        out.append(('surface type is not that of the original', f'{port["surface"] or "none"} instead of {original["surface"]}'))
    return out


def _records(tools, installed, wanted, folder, *options):
    """{key: exported JSON} of the wanted assets. wanted: {package: keys}."""
    folders, failed = exported(tools, wanted, folder, *options)
    installed.unread += failed
    return {key(row['guid']): json.loads(path.read_text(encoding='utf-8'))
            for _, at in folders for row, paths in rows_of(at) for path in paths if path.suffix == '.json'}


def _slots(material):
    return {int(slot): key(guid) for slot, guid in material['$textures'].items()}


def _named_textures(tools, installed, sets, places, needs, folder):
    """{shader set: {slot: texture name}} that its pixel shader reads."""
    shaders = {guid: {key(g) for g in needs[guid]} for guid in sets if guid in needs}
    folders, failed = exported(tools, few_packages(places, set().union(*shaders.values())), folder)
    installed.unread += failed
    files = [(key(row['guid']), path) for _, at in folders for row, paths in rows_of(at) for path in paths if path.suffix == '.msw']
    pool, _ = process_pool(None)
    read = {guid: found['textures'] for guid, found in pool.map(_shader_file, files, chunksize=16)}
    return {guid: {slot: name for part in parts for slot, name in read.get(part, {}).items()} for guid, parts in shaders.items()}


def materials(tools, installed, folder):
    """Every ported material, with what it asks for, its textures and its surface, against the material of the source game."""
    places = {guid: [row['package']] for guid, row in installed.known.items()}
    rows = {key(row['guid']): row for row in installed.assets if row['type'] == 'matl'}
    ported = _records(tools, installed, few_packages(places, rows), folder / 'materials')
    found = []
    for guid, material in ported.items():
        asked = {field: key(material.get(field) or '0') for field in ASKED}
        asked |= {f'texture {slot}': texture for slot, texture in _slots(material).items()}
        if lost := sorted(f'{field} {value:016x}' for field, value in asked.items() if value and value not in installed.known):
            found.append(Finding('materials', 'asks for an asset that no pak has', rows[guid]['name'], ', '.join(lost)))
    passes = {key(material[field]) for material in ported.values() for field in ASKED if 'Material' in field and material.get(field)}
    drawn = {guid: material for guid, material in ported.items() if material['$textures'] and guid not in passes}

    holders, old_needs, known = defaultdict(list), {}, set()
    source, listed = source_assets(tools, installed)
    for row in listed:
        guid = key(row['guid'])
        holders[guid].append(row['package'])
        old_needs[guid] = row['dependencies']
        if row['type'] == 'matl':
            known.add(guid)
    pairs = originals(sorted({rows[guid]['name'] for guid in drawn}), source.data['material_suffixes'], known)
    was = _records(tools, installed, few_packages(holders, {guid for _, guid in pairs.values()}), folder / 'originals')
    needs = {guid: row['dependencies'] for guid, row in installed.known.items() if row['type'] == 'shds'}
    names = _named_textures(tools, installed, {key(m['shaderSet']) for m in drawn.values()}, places, needs, folder / 'shaders')
    old_names = _named_textures(tools, installed, {key(m['shaderSet']) for m in was.values()}, holders, old_needs, folder / 'original-shaders')

    def described(material, named):
        slots = _slots(material)
        read = named.get(key(material['shaderSet']), {})
        return {'textures': {name: slots.get(slot, 0) for slot, name in read.items()}, 'surface': material.get('surfaceProp')}

    new = {guid: described(m, names) for guid, m in drawn.items()}
    old = {guid: described(m, old_names) for guid, m in was.items()}
    for row in old.values():
        row['textures'] = {name: guid for name, guid in row['textures'].items() if guid}
    sizes = {}
    for side, sides, at in ((new, places, 'textures'), (old, holders, 'original-textures')):
        wanted = {guid for row in side.values() for guid in row['textures'].values()}
        for guid, data in _records(tools, installed, few_packages(sides, wanted), folder / at, '--texture-format', 'metadata').items():
            sizes[guid] = data['width'], data['height'], data['mips']
    for guid, row in new.items():
        pair = pairs.get(rows[guid]['name'])
        for cause, detail in differences(row, old[pair[1]], sizes) if pair and pair[1] in old else ():
            found.append(Finding('materials', cause, rows[guid]['name'], detail, original=pair[0]))
    return found, {'materials': len(ported), 'compared': sum(rows[g]['name'] in pairs for g in drawn), 'without an original': sum(rows[g]['name'] not in pairs for g in drawn)}


# ---------------------------------------------------------------- textures of effects

PARTICLE_FAMILIES = ('_ptcu', '_ptcs')


def streamed_mips(package, wanted, work):
    """{texture key: (width, height, mips in the pak, mips in a stream file)} of the wanted textures of a package."""
    with RawPackage(package, work, b'txtr') as raw:
        out = {}
        for guid in wanted & set(raw.headers):
            at = raw.headers[guid]
            optional, = raw._at('<B', at + 0x1D)
            resident, mandatory = raw._at('<2B', at + 0x21)
            out[guid] = *raw._at('<2H', at + 0x10), resident, mandatory + optional
        return out


def effect_textures(tools, installed, folder):
    """No effect draws a texture that streams its large mips: they can arrive after the particle is gone."""
    users = defaultdict(set)
    for row in installed.assets:
        if row['type'] == 'matl' and Path(row['name']).stem.endswith(PARTICLE_FAMILIES):
            for guid in row['dependencies']:
                users[key(guid)].add(row['name'])
    holders = defaultdict(set)  # every pak: the game takes the newest of a texture that is in more than 1
    for row in installed.assets:
        if row['type'] == 'txtr' and key(row['guid']) in users:
            holders[row['package']].add(key(row['guid']))
    found, count = [], 0
    for package, wanted in sorted(holders.items()):
        with rut_scratch.TemporaryDirectory(dir=folder) as work:
            for guid, (width, height, resident, streamed) in sorted(streamed_mips(package, wanted, work).items()):
                count += 1
                if streamed:
                    found.append(Finding('effect textures', 'the large mips of an effect are not in memory', f'{Path(package).name}: {guid:016x}',
                                         f'{width}x{height}, {streamed} of {resident + streamed} mips are streamed, used by ' + ', '.join(sorted(users[guid]))))
    return found, {'textures': count, 'streamed': len(found)}


# ---------------------------------------------------------------- check 8: what models and other assets ask for


def references(tools, installed, folder):
    """Every ported asset asks for assets that a pak has, and a model or rig has the key of its own name.

    The game finds a model by its key and then the rig by the name that the rig holds.
    """
    found = []
    for row in installed.assets:
        if lost := sorted(guid for guid in row['dependencies'] if key(guid) not in installed.known):
            found.append(Finding('references', 'asks for an asset that no pak has', row['name'], ', '.join(lost)))
        if row['type'] in ('mdl_', 'arig') and row['name'] and key(tf2port.name_guid(row['name'])) != key(row['guid']):
            found.append(Finding('references', 'the game looks it up by a name that is not its own', f'{Path(row["package"]).name}: {row["guid"]}', row['name']))
    return found, {'assets': len(installed.assets)}


# ---------------------------------------------------------------- check 9: images of menus and the HUD

PLACE = ('u', 'v', 'size_u', 'size_v', 'name', 'hash')  # where an image is in its atlas and what it is called; a port changes both


def _images(tools, installed, packages, folder):
    """{image key: [(fields, slices, atlas and name)]} of the atlases in these packages."""
    folders, failed = exported(tools, dict.fromkeys(packages), folder, '--type', 'uimg')
    installed.unread += failed
    out = defaultdict(list)
    for package, at in folders:
        for _, paths in rows_of(at):
            for data in (json.loads(p.read_text(encoding='utf-8')) for p in paths if p.suffix == '.json'):
                slices = data['slice_descriptors']
                for index, values in enumerate(data['rows']):
                    row = dict(zip(data['columns'], values))
                    out[row['hash']].append(({k: v for k, v in row.items() if k not in PLACE}, slices[index] if index < len(slices) else None,
                                             f'{Path(package).name}: {row["name"]}'))
    return out


def image_original(image, name, original):
    """The key that a ported image has in the original game: a port can put its own folders before the name."""
    from rui_retail_converter import sprite_hash

    folders = (name or '').split('/')
    tails = (sprite_hash('/'.join(folders[at:])).removeprefix('0x') for at in range(len(folders)))
    return next((key for tail in (image.removeprefix('0x'), *tails) for key in (tail, '0x' + tail) if key in original), None)


def image_differences(ported, original):
    """[(cause, image)] of ported images whose fields or slices no original with that name has."""
    out = []
    for image in ported.keys() & original.keys():
        for fields, slices, place in ported[image]:
            if not any(slices == was for _, was, _ in original[image]):
                out.append(('image stretches in another way than the original', place))
            elif not any(fields == was for was, *_ in original[image]):
                was = original[image][0][0]
                out.append(('image has other settings than the original', f'{place}: ' + ', '.join(f'{k} {v} instead of {was.get(k)}' for k, v in fields.items() if v != was.get(k))))
    return sorted(out)


def images(tools, installed, folder):
    """Every ported menu and HUD image against the image of the source game with the same name."""
    made = _images(tools, installed, {row['package'] for row in installed.assets if row['type'] == 'uimg'}, folder / 'ported')
    _, listed = source_assets(tools, installed)
    original = _images(tools, installed, {row['package'] for row in listed if row['type'] == 'uimg'}, folder / 'originals')
    ported = defaultdict(list)
    for image, rows in made.items():
        for row in rows:
            ported[image_original(image, row[2].partition(': ')[2], original)].append(row)
    found = [Finding('images', cause, place) for cause, place in image_differences(ported, original)]
    return found, {'images': len(made), 'compared': len(ported.keys() & original.keys())}


# ---------------------------------------------------------------- check 6: effects


def _started(item):
    """(key, effects that 1 rseq starts) of (key, path)."""
    from effect_event_links import sequence_effects

    where, path = item
    return where, {name.casefold() for name in sequence_effects(Path(path).read_bytes())}


def undrawn(asked, defined, provided):
    """[Finding] of the started effects that draw a material or model which no pak has, or that no pak has themselves.

    asked: {effect: places that start it}. defined: {effect: (whether a port made it, effect)}, the first definition of each
    name. provided: the GUIDs of all loaded assets. Names are in lower case.
    """
    from efct_pack import material_asset, material_types
    from particle_assets import draws_material, inventory

    found = []
    for name, places in sorted(asked.items()):
        chain, seen, lost = [name], set(), set()
        while chain:
            if (part := chain.pop()) in seen:
                continue
            seen.add(part)
            if part not in defined:
                lost.add(('effect', part))
                continue
            effect = defined[part][1]
            for element in effect['elements']:
                if (material := element.get('material')) and draws_material(element):
                    lost |= {('material', path) for kind in material_types(element)
                             if key(tf2port.name_guid(path := material_asset(material, kind))) not in provided}
            for row in inventory({'schema': 'resource-efct-pack-v1', 'effects': [effect]})['dependencies']:
                if row['kind'] == 'effect':
                    chain.append(row['name'])
                elif row['kind'] == 'model' and key(tf2port.name_guid(path := f'mdl/{row["name"]}.rmdl')) not in provided:
                    lost.add(('model', path))
        if not lost:
            continue
        if name not in defined:
            cause = 'effect is in no pak'
        elif defined[name][0]:
            cause = 'converted effect without all that it draws'
        else:
            cause = "the game's own effect of that name has lost what it draws; the port must start the converted one"
        found.append(Finding('effects', cause, name, ', '.join(path for _, path in sorted(lost)), places=sorted(places)))
    return found


def effects(tools, installed, folder):
    """Every effect that the sequences and scripts of the enabled mods start, with all that it draws."""
    from efct_pack import effects_of
    import sound_names

    defined = {}
    for rows, ported in ((installed.stock, False), (installed.assets, True)):  # the game registers its own first
        for package in dict.fromkeys(row['package'] for row in rows if row['type'] == 'efct'):
            try:
                for effect in effects_of(package):
                    defined.setdefault(effect['name'].casefold(), (ported, effect))
            except ValueError as error:
                installed.unread.append(str(error))
    asked, wanted = defaultdict(set), defaultdict(set)
    for mod in installed.mods:
        for path in sound_names.text_files([mod['path']]):
            stock = installed.game / 'platform/scripts' / sound_names.script_path(path)
            own = set(sound_names.quoted(stock, sound_names._text(stock))) if stock.is_file() else set()
            for text in set(sound_names.quoted(path, sound_names._text(path))) - own:
                if (name := plain(text)) in defined:  # a quoted text that no effect has may be anything
                    asked[name].add(f'{mod["id"]}: {path.relative_to(mod["path"]).as_posix()}')
    for row in installed.assets:
        if row['type'] == 'aseq':
            wanted[row['package']].add(key(row['guid']))
    folders, failed = exported(tools, wanted, folder)
    installed.unread += failed
    files = [((package, row['name']), path) for package, at in folders for row, paths in rows_of(at) for path in paths if path.suffix == '.rseq']
    pool, _ = process_pool(None)
    for (package, name), started in pool.map(_started, files, chunksize=64):
        for effect in started:
            asked[effect].add(f'{installed.paks[package]}: {name}')
    return undrawn(asked, defined, installed.known), {'asked': len(asked), 'sequences': len(files)}


CHECKS = {'sounds': sounds, 'effects': effects, 'materials': materials, 'effect textures': effect_textures, 'references': references, 'images': images}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('game', type=Path, help='the game folder; it is only read')
    parser.add_argument('--check', choices=sorted(CHECKS), action='append', help='all checks without this')
    parser.add_argument('--out', type=Path, help='a JSON file for the findings')
    args = parser.parse_args()
    tools = tf2port.Tools()
    installed, found, counts = Installed(tools, args.game), [], {}
    for name in args.check or CHECKS:
        with rut_scratch.TemporaryDirectory(prefix='rut-port-check-') as folder:
            rows, counts[name] = CHECKS[name](tools, installed, Path(folder))
        found += rows
    if args.out:
        args.out.write_text(json.dumps({'findings': found, 'counts': counts, 'unread': installed.unread}, indent=1), encoding='utf-8', newline='\n')
    for row in found:
        print(f'{row["check"]}: {row["asset"]}: {row["cause"]} ({row["detail"]})')
    print(json.dumps(counts))
    for text in installed.unread:
        print('Not read:', text, file=sys.stderr)
    return bool(found or installed.unread)


if __name__ == '__main__':
    raise SystemExit(main())

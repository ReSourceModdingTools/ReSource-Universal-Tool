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
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)

import universal_tf2port as tf2port  # noqa: E402
from resource_model.concurrency import ProgramPool, model_batch, process_pool  # noqa: E402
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


class Installed:
    """The enabled mods of a game folder and the assets of the paks they load."""

    def __init__(self, tools, game):
        self.game = Path(game)
        self.scan = tf2port.redeploy.scan(self.game, files=True)
        self.mods = [m for m in self.scan['mods'] if m['load_state'] == 'enabled']
        self.paks = {}  # pak file: mod id
        for mod in self.mods:
            data = mod['paks'].get(PLATFORM)
            for row in data['rpaks'] if data else ():
                if row['file'] not in data['unlisted']:
                    self.paks[str((Path(mod['path']) / tf2port.redeploy.PAKS_DIR / PLATFORM / row['file']).resolve())] = mod['id']
        self.unread = []
        self.assets = self._list(tools, self.paks)
        self.stock = self._list(tools, map(str, sorted((self.game / 'paks' / PLATFORM).glob('*.rpak'))))
        self.known = {key(row['guid']): row for rows in (self.stock, self.assets) for row in rows if row.get('guid')}

    def _list(self, tools, paks):
        paks = list(paks)
        try:
            return tools.listed(paks)
        except (RuntimeError, OSError):
            rows = []
            for pak in paks:
                try:
                    rows += tools.listed([pak])
                except (RuntimeError, OSError) as error:
                    self.unread.append(f'{Path(pak).name}: {error}')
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
    with ProgramPool() as pool:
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
    from material_creator import resource_definition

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
    present = {sound_names.event_key(event) for _, event in miles_inventory(tools.host, port_sounds.loaded_banks(ship))}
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


def originals(source, names, loose_root=None):
    """{port material: ('matl', name, packages) or ('vmt', path)}."""
    endings = ['', *source.data['material_suffixes']]
    keys = {}
    for name in names:
        for candidate in candidates(name, endings):
            if candidate not in keys:
                keys[candidate] = tf2port.name_guid(f'material/{candidate}.rpak')
    held = source.holders(set(keys.values()))
    out = {}
    for name in names:
        for candidate in candidates(name, endings):
            if packages := held[keys[candidate]]:
                out[name] = 'matl', candidate, keys[candidate], packages
                break
            if loose_root and (vmt := loose_root / 'materials' / f'{candidate}.vmt').is_file():
                out[name] = 'vmt', candidate, str(vmt), ()
                break
    return out


def vmt(path):
    """{key: value} of a loose material, the shader under ''."""
    text = re.sub(r'//[^\n]*', '', Path(path).read_bytes().decode('latin-1'))
    words = [a or b for a, b in re.findall(r'"([^"]*)"|([^\s"{}]+)', text)]
    return {'': words[0].casefold(), **{k.casefold(): v for k, v in zip(words[1::2], words[2::2])}} if words else {}


def vtf(path):
    """(width, height, mips) of a loose texture."""
    with Path(path).open('rb') as file:
        head = file.read(64)
    return (*struct.unpack_from('<HH', head, 16), head[56]) if head[:3] == b'VTF' else None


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


CHECKS = {'sounds': sounds, 'effects': effects}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('game', type=Path, help='the game folder; it is only read')
    parser.add_argument('--check', choices=sorted(CHECKS), action='append', help='all checks without this')
    parser.add_argument('--out', type=Path, help='a JSON file for the findings')
    args = parser.parse_args()
    tools = tf2port.Tools()
    installed, found, counts = Installed(tools, args.game), [], {}
    for name in args.check or CHECKS:
        with tempfile.TemporaryDirectory(prefix='rut-port-check-') as folder:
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

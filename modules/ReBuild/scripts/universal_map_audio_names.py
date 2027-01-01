"""Canonical spelling of audio names in S3 entity partitions.

S3 copies entity audio keys verbatim (r5apex trigger_soundscape keyvalues
The game strncpy's play_event/soundscape_name/environment/soundscape
into 64-byte buffers) and resolves Miles events by exact name. A source spelling
that differs only in case from the target's definition therefore never plays.

Namespaces come from target data only: Miles events from every bank under
audio/ship (native inventory), soundscape definitions from the soundscape
manifest and per-map soundscape scripts, environments from environments.rson.
Field roles come from the native audio entity schema (universal_map_audio_point).
Keys without a schema role are canonicalized only when the value matches exactly
one namespace case-insensitively and is not an entity name in the same map.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)
import rut_scratch  # noqa: E402
import rut_pack_time


import rut_paths
from universal_pipeline import configured_timeout
import csv
import hashlib
import json
import re
import shutil
import struct
import subprocess
import tempfile
import zlib
from pathlib import Path

from universal_map_audio_point import FIELD_ROLES
import universal_mod_rpak_only as rpak_only

PAIR = re.compile(rb'"([^"\r\n]*)"[ \t]+"([^"\r\n]*)"')
BLOCK = re.compile(rb'\{[^{}]*\}')


def bank_events(native, banks):
    """Exact Miles event names in a bank file or every .mbnk in a folder."""
    root = Path(banks)
    files = sorted(root.glob('*.mbnk')) if root.is_dir() else [root]
    if not files or not all(p.is_file() for p in files):
        raise ValueError('Select a Miles .mbnk file or folder: ' + str(root))
    return {name for _, name in readable_events(native, files)}


def readable_events(native, files):
    """miles_inventory of the banks that can be read; each other one is named. An error when none can be read."""
    unread = {}
    rows = miles_inventory(native, files, unread)
    causes = [f'{bank}: {cause}' for bank, cause in unread.items()]
    if causes and len(causes) == len(set(files)):
        raise ValueError('No sound bank could be read: ' + '; '.join(causes))
    for cause in causes:
        print('Sound bank not read, so its sounds count as missing: ' + cause, file=sys.stderr)
    return rows


# One native inventory per identical bank selection and native build in this
# process: canonicalization and provider matching read the same banks. Keys
# carry every file's size and mtime, so any change re-runs the native listing.
_INVENTORY = {}


def _stamp(path):
    stat = Path(path).stat()
    return stat.st_size, stat.st_mtime_ns


def miles_inventory(native, files, failed=None):
    """(bank file name, exact event name) rows from the native Miles inventory.

    failed: a dict that gets {bank: cause} of those that cannot be read, and the rows of the others are returned."""
    files = sorted({Path(p) for p in files})
    if failed is not None:
        import package_listings
        from resource_model.concurrency import ProgramPool

        with ProgramPool(name='list banks') as pool:
            found, unread = package_listings._found(lambda paths: miles_inventory(native, paths), files, pool, True)
        failed.update(unread)
        return tuple(found)
    before = {path: _stamp(path) for path in files}
    try:
        build = _stamp(native)
    except OSError:
        build = None  # The launch reports a missing component; failures are never cached.
    key = (str(native), build, tuple((str(p), s) for p, s in before.items()))
    cached = _INVENTORY.get(key)
    if cached is not None:
        return cached
    from modules.RePort.porting.research_argv import command

    with (
        rut_scratch.TemporaryDirectory() as work,
        tempfile.TemporaryFile('w+', encoding='utf-8-sig', newline='') as out,
        tempfile.TemporaryFile() as errors,
    ):
        args = command(
            [str(native), 'list', *map(str, files), '--type', 'miles_event', '--format', 'csv'],
            Path(work) / 'banks.argv.json',
        )
        result = subprocess.run(
            args,
            stdin=subprocess.DEVNULL,
            stdout=out,
            stderr=errors,
            timeout=configured_timeout('subprocessTimeoutSeconds'),
            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
        )
        if result.returncode or any(_stamp(path) != stamp for path, stamp in before.items()):
            errors.seek(0)
            raise ValueError('Miles inventory failed or banks changed: ' + errors.read(512).decode(errors='replace'))
        out.seek(0)
        rows = csv.DictReader(out, strict=True)
        if rows.fieldnames != ['type', 'guid', 'file_name', 'asset_name']:
            raise ValueError('Unexpected native Miles inventory header')
        found = tuple((row['file_name'], row['asset_name']) for row in rows if row['type'] == 'miles_event')
    _INVENTORY[key] = found
    return found


def _keyvalue_roots(text):
    # Top-level "Name" { ... } blocks of a KeyValues script.
    names, depth = set(), 0
    for token in re.finditer(r'//[^\n]*|"([^"\n]*)"|([{}])', text):
        if token.group(2) == '{':
            depth += 1
        elif token.group(2) == '}':
            depth = max(0, depth - 1)
        elif token.group(1) is not None and depth == 0:
            names.add(token.group(1))
    return names


def soundscape_names(install_root, map_name=None):
    """Soundscape definitions the game loads: manifest files plus scripts/soundscapes_<map>.txt."""
    names = set()
    for base in (Path(install_root) / 'platform', Path(install_root)):
        manifest = base / 'scripts/audio/audio_soundscapes_manifest.txt'
        if manifest.is_file():
            for rel in re.findall(r'"file"\s+"([^"]+)"', manifest.read_text(encoding='utf-8', errors='replace')):
                path = base / rel
                if path.is_file():
                    roots = _keyvalue_roots(path.read_text(encoding='utf-8', errors='replace'))
                    names.update(roots - {'soundscapes_manifest'})
        if map_name:
            path = base / 'scripts' / ('soundscapes_' + map_name + '.txt')
            if path.is_file():
                names.update(_keyvalue_roots(path.read_text(encoding='utf-8', errors='replace')))
    return names


def environment_names(install_root):
    names = set()
    for base in (Path(install_root) / 'platform', Path(install_root)):
        path = base / 'scripts/audio/environments.rson'
        if path.is_file():
            names.update(re.findall(r'^\s*name:\s*"([^"]+)"', path.read_text(encoding='utf-8', errors='replace'), re.M))
    return names


def install_root_for(banks):
    """S3 install that owns a bank folder (the ancestor holding audio/ship)."""
    path = Path(banks).resolve()
    for parent in [path, *path.parents]:
        if (parent / 'audio' / 'ship').is_dir() and parent / 'audio' / 'ship' in (path, path.parent, *path.parents):
            return parent
    return None


def namespaces(native, banks, install_root, map_name=None):
    return dict(
        event=bank_events(native, banks),
        soundscape=soundscape_names(install_root, map_name),
        environment=environment_names(install_root),
    )


def _folded(spaces):
    # name.casefold() -> {role: exact spelling}; ambiguous spellings within a role are dropped.
    table, clash = {}, set()
    for role, names in spaces.items():
        seen = {}
        for name in names:
            key = name.casefold()
            if key in seen and seen[key] != name:
                clash.add((role, key))
            seen[key] = name
        for key, name in seen.items():
            if (role, key) not in clash:
                table.setdefault(key, {})[role] = name
    return table


class Canonicalizer:
    def __init__(self, spaces):
        self.table = _folded(spaces)
        self.exact = {role: set(names) for role, names in spaces.items()}

    def value(self, classname, key, value, entity_names):
        """Return (canonical, role) or (None, reason) for one keyvalue."""
        if not value:
            return None, None
        role = FIELD_ROLES.get((classname, key)) or FIELD_ROLES.get((None, key))
        if role == 'entity':
            return None, None
        if role:
            if value in self.exact.get(role, ()):
                return None, None
            hit = self.table.get(value.casefold(), {}).get(role)
            return (hit, role) if hit else (None, 'unresolved ' + role)
        if value in entity_names or any(value in names for names in self.exact.values()):
            return None, None
        hits = self.table.get(value.casefold(), {})
        if len(set(hits.values())) == 1:
            role, hit = next(iter(hits.items()))
            return hit, role
        return None, ('ambiguous ' + '/'.join(sorted(hits))) if hits else None

    def partition(self, data):
        """Canonicalize one .ent partition. Returns (bytes, changes, problems)."""
        blocks = list(BLOCK.finditer(data))
        entity_names = set()
        for block in blocks:
            for key, value in PAIR.findall(block.group()):
                if key in (b'targetname', b'link_guid'):
                    entity_names.add(value.decode('utf-8', errors='replace'))
        out, last, changes, problems = bytearray(), 0, [], []
        for block in blocks:
            pairs = PAIR.findall(block.group())
            classname = next((v.decode('utf-8', errors='replace') for k, v in pairs if k == b'classname'), None)

            def sub(match):
                key = match.group(1).decode('utf-8', errors='replace')
                value = match.group(2).decode('utf-8', errors='replace')
                new, info = self.value(classname, key, value, entity_names)
                if new is None:
                    if info:
                        problems.append(dict(classname=classname, key=key, value=value, reason=info))
                    return match.group()
                changes.append(dict(classname=classname, key=key, value=value, canonical=new, role=info))
                return b'"' + match.group(1) + b'" "' + new.encode('utf-8') + b'"'

            out += data[last : block.start()]
            out += PAIR.sub(sub, block.group())
            last = block.end()
        out += data[last:]
        return bytes(out), changes, problems


def canonicalize_entities(entities, canon):
    """Apply to RUT entity records ({'classname', 'properties': [[k, v], ...]})."""
    names = {v for row in entities for k, v in row['properties'] if k in ('targetname', 'link_guid')}
    changes = []
    for row in entities:
        props = []
        for key, value in row['properties']:
            new, role = canon.value(row.get('classname'), key, value, names)
            if new is not None:
                changes.append(dict(classname=row.get('classname'), key=key, value=value, canonical=new, role=role))
                value = new
            props.append([key, value])
        row['properties'] = props
    return changes


# Respawn v2.3 map VPK members (stored, uncompressed, written by map-package-mod).
def _vpk_entries(index):
    (tree_size,) = struct.unpack_from('<I', index, 8)
    if struct.unpack_from('<I', index)[0] != 0x55AA1234:
        raise ValueError('Not a VPK directory')
    pos, end = 16, 16 + tree_size

    def string():
        nonlocal pos
        stop = index.index(b'\0', pos)
        text = index[pos:stop].decode('utf-8')
        pos = stop + 1
        return text

    while pos < end:
        ext = string()
        if not ext:
            break
        while True:
            parent = string()
            if not parent:
                break
            while True:
                stem = string()
                if not stem:
                    break
                crc_at = pos
                _, preload = struct.unpack_from('<IH', index, pos)
                pos += 6
                fragments = []
                while True:
                    (archive,) = struct.unpack_from('<H', index, pos)
                    if archive == 0xFFFF:
                        pos += 2
                        break
                    _, _, _, offset, stored, size = struct.unpack_from('<HHIQQQ', index, pos)
                    pos += 32
                    fragments.append((archive, offset, stored, size))
                if preload:
                    raise ValueError('Preloaded VPK members are not supported')
                name = (stem + '.' + ext) if parent.strip() == '' else (parent + '/' + stem + '.' + ext)
                yield name, crc_at, fragments


def _archive(index_path, number):
    name = index_path.name
    stem = re.sub(r'_dir\.vpk$', '', name)
    stem = re.sub(r'^english', '', stem)
    return index_path.with_name(f'{stem}_{number:03d}.vpk')


def repair_mod(mod, native, banks, install_root, *, apply=False, backup=None):
    """Report (and with apply rewrite) audio-name spellings in an installed map mod."""
    mod = Path(mod)
    manifest_path = mod / 'ReSourceMapMod.json'
    map_name = mod.name.removeprefix('ReSource_')
    canon = Canonicalizer(namespaces(native, banks, install_root, map_name))
    report = dict(schema='resource-audio-name-repair-v1', mod=str(mod), applied=bool(apply), files=[], problems=[])
    writes = {}
    for path in sorted((mod / 'maps').glob('*.ent')):
        data = path.read_bytes()
        new, changes, problems = canon.partition(data)
        report['problems'] += [dict(file=str(path.relative_to(mod)), **p) for p in problems]
        if changes:
            writes[path] = new
            report['files'].append(dict(file=str(path.relative_to(mod)), changes=changes))
    for index_path in sorted((mod / 'vpk').glob('*_dir.vpk')):
        index = bytearray(index_path.read_bytes())
        archives = {}
        modified = set()
        dirty = False
        for name, crc_at, fragments in list(_vpk_entries(bytes(index))):
            if not name.endswith('.ent'):
                continue
            pieces = []
            for archive, offset, stored, size in fragments:
                if stored != size:
                    raise ValueError('Compressed VPK entity member ' + name)
                path = _archive(index_path, archive)
                # Read each archive once (setdefault would re-read it per fragment).
                blob = archives.get(path)
                if blob is None:
                    blob = archives[path] = bytearray(writes.get(path) or path.read_bytes())
                pieces.append(bytes(blob[offset : offset + stored]))
            data = b''.join(pieces)
            new, changes, problems = canon.partition(data)
            member = str(index_path.relative_to(mod)) + ':' + name
            report['problems'] += [dict(file=member, **p) for p in problems]
            if not changes:
                continue
            if len(new) != len(data):
                raise ValueError(
                    'Canonical spelling changes the size of VPK member ' + name + '; rebuild the map package'
                )
            at = 0
            for archive, offset, stored, size in fragments:
                path = _archive(index_path, archive)
                archives[path][offset : offset + stored] = new[at : at + stored]
                modified.add(path)
                at += stored
            struct.pack_into('<I', index, crc_at, zlib.crc32(new))
            dirty = True
            report['files'].append(dict(file=member, changes=changes))
        if dirty:
            writes[index_path] = bytes(index)
            # Only archives that received a rewritten member change on disk.
            for path in modified:
                writes[path] = bytes(archives[path])
    for pak, name, offset, size in rpak_only.packed_files(mod):
        if not name.lower().endswith('.ent'):
            continue
        data = rpak_only.read_payload(pak, offset, size)
        new, changes, problems = canon.partition(data)
        member = str(pak.relative_to(mod)) + ':' + name
        report['problems'] += [dict(file=member, **p) for p in problems]
        if not changes:
            continue
        if len(new) != size:
            raise ValueError('Canonical spelling changes the size of ' + member + '; rebuild the map package')
        blob = bytearray(writes.get(pak) or pak.read_bytes())
        blob[offset : offset + size] = new
        rut_pack_time.renew(blob)
        writes[pak] = bytes(blob)
        report['files'].append(dict(file=member, changes=changes))
    report['changed_files'] = sorted(str(p.relative_to(mod)) for p in writes)
    if not apply or not writes:
        return report
    manifest = json.loads(manifest_path.read_text(encoding='utf-8')) if manifest_path.is_file() else None
    if backup:
        backup = Path(backup)
        backup.mkdir(parents=True, exist_ok=False)
        for path in [*writes, *([manifest_path] if manifest else [])]:
            target = backup / path.relative_to(mod)
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(path, target)
    for path, data in writes.items():
        tmp = path.with_name(path.name + '.audio-names.tmp')
        tmp.write_bytes(data)
        rut_scratch.replace(tmp, path)
    if manifest is not None:
        updated = 0

        def walk(node):
            nonlocal updated
            if isinstance(node, dict):
                path = node.get('path')
                if isinstance(path, str) and mod / path in writes and 'sha256' in node:
                    node['sha256'] = hashlib.sha256(writes[mod / path]).hexdigest()
                    node['bytes'] = len(writes[mod / path])
                    updated += 1
                for value in node.values():
                    walk(value)
            elif isinstance(node, list):
                for value in node:
                    walk(value)

        walk(manifest)
        manifest_path.write_text(json.dumps(manifest, indent=2), encoding='utf-8')
        report['manifest_entries_updated'] = updated
    return report


def _running(name):
    out = subprocess.run(
        ['tasklist', '/FI', 'IMAGENAME eq ' + name, '/NH'],
        capture_output=True,
        text=True,
        creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
    ).stdout
    return name.casefold() in out.casefold()


def register(sub):
    p = sub.add_parser('repair-audio-names', help='Report or fix audio-name spellings in installed S3 map mods')
    p.add_argument('mods', nargs='+', help='Installed map mod folder(s)')
    p.add_argument('--install-dir', help='S3 install root; default is the parent of mods/')
    p.add_argument('--banks', help='Miles bank file or folder; default <install>/audio/ship')
    p.add_argument('--apply', action='store_true', help='Rewrite the mod (game must be closed); default reports only')
    p.add_argument('--backup', help='Fresh folder for copies of rewritten files')
    p.add_argument('--out', help='Report JSON file')


def run(args):
    native = (Path(__file__).resolve().parents[3] / 'build/resource_universal.exe')
    reports = []
    for mod in args.mods:
        mod = Path(mod).resolve(strict=True)
        install = Path(args.install_dir).resolve() if args.install_dir else mod.parent.parent
        banks = Path(args.banks) if args.banks else install / 'audio' / 'ship'
        if args.apply and any(_running(exe.name) for exe in install.glob('*.exe')):
            raise ValueError('Close the game before rewriting an installed mod')
        backup = Path(args.backup) / mod.name if args.backup and args.apply else None
        reports.append(repair_mod(mod, native, banks, install, apply=args.apply, backup=backup))
    result = dict(schema='resource-audio-name-repair-batch-v1', reports=reports)
    if args.out:
        Path(args.out).write_text(json.dumps(result, indent=2), encoding='utf-8')
    return result

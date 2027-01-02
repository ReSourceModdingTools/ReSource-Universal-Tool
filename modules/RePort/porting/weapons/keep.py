"""Assets that other mods use from a mod that is made again.

A converted asset gets its GUID from its route, and the porter may give a part of a model another route than an older porter did.
Packages of other mods still use the older GUID. The part they use is taken from the package that is replaced, as it is.
"""

import json
from pathlib import Path
import re
import struct

from format_profiles import rpak_header
import universal_redeploy as redeploy
import universal_tf2port as tf2port

QUOTED = re.compile(rb'"([^"\r\n]+)"')


def packages(folder, platform):
    return sorted((Path(folder) / redeploy.PAKS_DIR / platform).glob('*.rpak'))


def named(folders):
    """The GUIDs of what the text files of these mods name. The name of an asset is ASCII; other text there names none."""
    found = set()
    for folder in folders:
        for path in (p for part in ('scripts', 'cfg') for p in (Path(folder) / part).rglob('*') if p.is_file()):
            found |= {n.decode('utf-8', 'replace').replace('\\\\', '/').replace('\\', '/') for n in QUOTED.findall(path.read_bytes())}
    return {tf2port.name_guid(n) for n in found if '/' in n and n.isascii()}


def lost(tools, old, new, others, names=()):
    """({guid: row} to keep, the GUIDs that others use themselves). old, new and others are packages; names are GUIDs that texts use."""
    key = tf2port.guid_key
    before = {key(r['guid']): r for r in tools.listed(old)} if old else {}
    gone = before.keys() - {key(r['guid']) for r in tools.listed(new)}
    used = gone & set(names)
    for package in others if gone else ():
        rows = tools.listed([package])
        own = {key(r['guid']) for r in rows}
        used |= {d for r in rows for d in map(key, r.get('dependencies', ()))} & gone - own
    uses = {guid: {key(d) for d in row.get('dependencies', ())} for guid, row in before.items()}
    return {guid: before[guid] for guid in tf2port.closure(used, [uses]) & gone}, used


def created(package):
    with open(package, 'rb') as stream:
        head = stream.read(1 << 10)
    return struct.unpack_from('<Q', head, rpak_header('created', struct.unpack_from('<H', head, rpak_header('version', '*'))[0]))[0]


def export(tools, package, rows, sources, folder, name):
    """A project with exactly these assets of a package. What they use besides is in the new packages, or in another project."""
    folder.mkdir(parents=True, exist_ok=True)
    request = folder.with_suffix('.json')
    request.write_text(json.dumps({
        'schema': 'resource-port-selection-v1', 'source_reader': 'resource-retriever', 'files': [], 'packages': [str(package)],
        'assets': [{'guid': r['guid'], 'name': r['name'], 'type': r['type'], 'container_type': 'RPAK'} for r in rows.values()],
    }), encoding='utf-8')
    made = tools.porter(['port', '--request', request, '--output', folder, '--name', name, '--target', 'apex-s3', '--physics', 'preserve',
                         '--material-policy', 'compatible', '--deduplicate', '--no-sounds', *(part for p in sources for part in ('--source-package', p))])
    if made.get('status') != 'complete':
        raise ValueError(f'What other mods use could not be kept: {tf2port.porter_reason(made)}')
    manifest = Path(made['manifest'])
    build = json.loads(manifest.read_text(encoding='utf-8-sig'))
    build['files'] = [f for f in build['files'] if tf2port.guid_key(f['$guid'] if '$guid' in f else tf2port.name_guid(f['_path'])) in rows]
    manifest.write_text(json.dumps(build, indent=2) + '\n', encoding='utf-8', newline='\n')
    return manifest


def keep(tools, old, new, others, work, name, names=(), report=lambda text: None):
    """The package with what other mods still use of the replaced packages (old) and the new ones lack, or None."""
    rows, used = lost(tools, old, new, others, names)
    if not rows:
        return None
    report(f'Other mods use {len(used)} assets that the new packages no longer have, so {len(rows)} are kept from the replaced ones')
    work, left, manifests = Path(work), set(rows), []
    # More than 1 replaced package can hold an asset. The game uses the one of the newest package.
    for package in sorted(old, key=created, reverse=True):
        take = {g: r for r in tools.listed([package]) if (g := tf2port.guid_key(r['guid'])) in left}
        if take:
            manifests.append(export(tools, package, take, old, work / f'assets{len(manifests)}', name))
            left -= take.keys()
    merged = tools.porter(['merge', *manifests, '--output', work / 'pak', '--name', name, '--pack', '--link'])
    if merged.get('status') != 'complete':
        raise ValueError(f'What other mods use could not be packed: {tf2port.porter_reason(merged)}')
    pak = Path(merged['rpak'])
    if left := rows.keys() - {tf2port.guid_key(r['guid']) for r in tools.listed([pak])}:
        raise ValueError(f'Other mods use {len(left)} assets that could not be kept: ' + ', '.join(sorted(rows[g]['name'] or g for g in left)))
    return pak

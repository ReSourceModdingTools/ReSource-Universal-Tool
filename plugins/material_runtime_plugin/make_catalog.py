"""Makes ResourceMaterial.catalog.json, the authored fields of the animated materials (VMT files with proxies) of the
user's own Titanfall 2. RUT carries none of them. `make()` is what ReDeploy runs; as a program it writes the file named.
The file is kept in the workspace until the game's archives or this code change."""

import hashlib
import json
from pathlib import Path
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)
import kept_results  # noqa: E402
import rut_scratch  # noqa: E402

for folder in ('app/scripts', 'formats/resource_kv', 'modules/RePort/porting'):
    if str(ROOT / folder) not in sys.path:
        sys.path.append(str(ROOT / folder))

WITHOUT = 'Titanfall 2 was not found on this PC. The plugin works, but has no Titanfall 2 material values.'


def _texts(source):
    """The VMT files of the game by path, each from what counts first in Source.archives()."""
    import vpk_reader

    folder, extension = source.data['loose_material']
    found, unpacked = {}, {}
    for package in source.archives():
        if package.is_dir():
            for path in sorted((package / folder).rglob('*' + extension)):
                name = path.relative_to(package).as_posix().casefold()
                if name not in found:
                    unpacked.setdefault(name, path)
            continue
        entries, embedded = vpk_reader.package_entries(package, lambda _, suffix: suffix.casefold() == extension)
        new = {}
        for entry in entries:
            path = entry['name'].replace('\\', '/').casefold()
            if path.startswith(folder) and path not in found and path not in unpacked:
                new[path] = entry
        vpk_reader.package_chunks(package, new.values(), embedded)
        found.update(new)
    texts, problem = vpk_reader.decode_entries(found, rut_paths.WORKSPACE)
    if problem:
        raise ValueError(problem)
    return {**texts, **{name: path.read_bytes() for name, path in unpacked.items()}}


def make():
    import port_materials
    import universal_tf2port

    profile = universal_tf2port.load_profile()
    game = universal_tf2port.find_source(profile, 'tf2')
    if game is None:
        return None
    source = universal_tf2port.Source(universal_tf2port.Tools(), profile, 'tf2', game)
    kept = rut_paths.WORKSPACE / 'cache/material-catalog' / (_state(source) + '.json')
    try:
        body = kept.read_bytes()
        json.loads(body)
        return body
    except (OSError, ValueError):  # not made yet, or damaged
        pass
    body = _made(source, port_materials)
    try:
        kept.parent.mkdir(parents=True, exist_ok=True)
        for old in kept.parent.glob('*.json'):
            old.unlink()
        with tempfile.TemporaryDirectory(dir=kept.parent) as folder:
            (Path(folder) / kept.name).write_bytes(body)
            rut_scratch.replace(Path(folder) / kept.name, kept)
    except OSError as error:  # only saves time
        print(f'The material values could not be kept: {error}', file=sys.stderr, flush=True)
    return body


def _state(source):
    """What the catalog is made of: the archives and unpacked files of the game by size and time, and the code."""
    import port_materials
    import vpk_reader

    folder, extension = source.data['loose_material']
    parts, beside = [], {}
    for package in source.archives():
        if package.is_dir():
            parts.append([str(package), [row for row in kept_results.tree(package / folder) if row[0].casefold().endswith(extension)]])
        else:
            if package.parent not in beside:  # the data of an archive lies in the files beside it
                beside[package.parent] = [row for row in kept_results.tree(package.parent) if row[0].casefold().endswith(package.suffix.casefold())]
                parts.append([str(package.parent), beside[package.parent]])
            parts.append(str(package))
    return kept_results.key('materials', parts, [folder, extension], kept_results.code(__file__, port_materials.__file__, vpk_reader.__file__))


def _made(source, port_materials):
    rows = []
    for path, body in sorted(_texts(source).items()):
        try:
            vmt = port_materials.parse_vmt(body.decode('utf-8', 'replace'))
        except ValueError:  # the game has a few files with broken text
            continue
        if not vmt['proxies']:
            continue
        fields = dict(vmt['values'])
        for number, proxy in enumerate(vmt['proxies']):
            fields[f'proxy.{number}.name'] = proxy['name']
            fields.update({f'proxy.{number}.{key}': value for key, value in proxy['values'].items()})
        rows.append(dict(source=path, sha256=hashlib.sha256(body).hexdigest(), fields=sorted(fields.items())))
    return json.dumps(dict(schema='resource-material-catalog-v1', materials=rows), indent=1).encode('utf-8')


if __name__ == '__main__':
    made = make()
    if made is None:
        sys.exit(WITHOUT)
    Path(sys.argv[1]).write_bytes(made)

"""Makes ResourceMaterial.catalog.json, the authored fields of the animated materials (VMT files with proxies) of the
user's own Titanfall 2. RUT carries none of them. `make()` is what ReDeploy runs; as a program it writes the file named."""

import hashlib
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)

for folder in ('app/scripts', 'formats/resource_kv', 'modules/RePort/porting'):
    if str(ROOT / folder) not in sys.path:
        sys.path.append(str(ROOT / folder))

WITHOUT = 'Titanfall 2 was not found on this PC. The plugin works, but has no Titanfall 2 material values.'


def _texts(game, source):
    """The VMT files of the game by path. What the shared archives hold wins over the copy of a map."""
    import vpk_reader

    folder, extension = source['loose_material']
    shared = source['shared_archives']
    packages = sorted(game.glob(source['model_archives']), key=lambda p: (not any(s in p.name for s in shared), p.name))
    found = {}
    for package in packages:
        entries, embedded = vpk_reader.package_entries(package, lambda _, suffix: suffix.casefold() == extension)
        new = {}
        for entry in entries:
            path = entry['name'].replace('\\', '/').casefold()
            if path.startswith(folder) and path not in found:
                new[path] = entry
        vpk_reader.package_chunks(package, new.values(), embedded)
        found.update(new)
    texts, problem = vpk_reader.decode_entries(found, rut_paths.WORKSPACE)
    if problem:
        raise ValueError(problem)
    return texts


def make():
    import port_materials
    import universal_tf2port

    profile = universal_tf2port.load_profile()
    game = universal_tf2port.find_source(profile, 'tf2')
    if game is None:
        return None
    rows = []
    for path, body in sorted(_texts(game, profile['sources']['tf2']).items()):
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

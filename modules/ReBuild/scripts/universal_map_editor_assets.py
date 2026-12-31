"""Connect editable source maps to their existing converted asset providers.

This writes only a small editor companion; geometry and assets are never copied.
Names come from conversion bindings, never from map-specific lookup tables.
"""

import json
import os
from pathlib import Path, PurePosixPath
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_scratch  # noqa: E402

SCHEMA = 'resource-map-editor-assets-v1'


def prepare(document, profile, package):
    document, profile, package = (Path(p).resolve() for p in (document, profile, package))

    def load(path):
        return json.loads(Path(path).read_text(encoding='utf-8-sig'))

    data = load(profile)
    bindings = {}

    def bind(kind, source, target):
        if not source or not target:
            return
        source = source.replace('\\', '/').lower()
        if kind == 'material' and source.startswith('textures/'):
            source = source[9:]
        key = kind, source
        if key in bindings and bindings[key] != target:
            raise ValueError('Conflicting editor asset binding: ' + source)
        bindings[key] = target

    material_path = data.get('material_bindings')
    if material_path:
        for row in load(material_path).get('materials', []):
            if row.get('status') == 'converted':
                bind('material', row.get('source_material'), row.get('private_asset') or row.get('target_asset'))
    model_path = data.get('model_bindings')
    if model_path:
        for row in load(model_path).get('required_models', []):
            bind('model', row.get('model'), row.get('binding', {}).get('target_model'))
    providers = {}
    manifest = load(package / 'ReSourceMapMod.json')
    if manifest.get('schema') != 'resource-map-mod-v1':
        raise ValueError('Editor providers require a published ReSource map package')
    for row in manifest.get('files', []):
        relative = PurePosixPath(row['path'].replace('\\', '/'))
        if (
            len(relative.parts) != 3
            or relative.parts[0].lower() != 'paks'
            or relative.parts[1].lower() != 'win64'
            or relative.suffix.lower() != '.rpak'
        ):
            continue
        provider = (package / str(relative)).resolve()
        if not provider.is_relative_to(package) or not provider.is_file():
            raise FileNotFoundError('Published editor package provider is missing: ' + str(provider))
        providers[str(provider).casefold()] = str(provider)
    for receipt in [data.get('isolation_receipt'), *data.get('additional_isolation_receipts', [])]:
        if not receipt:
            continue
        isolation = load(receipt if isinstance(receipt, str) else receipt['path'])
        for row in isolation.get('files', []):
            name = Path(row['path']).name
            if name.lower().endswith('.rpak'):
                provider = package / 'paks' / 'Win64' / name
                if not provider.is_file():
                    raise FileNotFoundError('Editor package provider is missing: ' + str(provider))
                if str(provider.resolve()).casefold() not in providers:
                    raise ValueError(
                        'Editor isolation provider is not declared by the published package: ' + str(provider)
                    )
        for row in isolation.get('identities', []):
            kind = {'mdl_': 'model', 'efct': 'particle'}.get(row.get('type'))
            if kind:
                bind(kind, row.get('source_name'), row.get('private_name'))
    if not document.is_file() or not providers:
        raise ValueError('Editor preview requires an existing editable map and converted packages')
    result = dict(
        schema=SCHEMA,
        document=str(document),
        profile=str(profile),
        providers=sorted(providers.values()),
        bindings=[dict(kind=k[0], source=k[1], target=v) for k, v in sorted(bindings.items())],
    )
    output = Path(str(document) + '.assets.json')
    if output.exists() and load(output).get('schema') != SCHEMA:
        raise ValueError('Refusing to overwrite an unrelated editor companion')
    temporary = output.with_name(output.name + '.tmp-' + str(os.getpid()))
    try:
        temporary.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
        rut_scratch.replace(temporary, output)
    finally:
        temporary.unlink(missing_ok=True)
    return dict(
        schema=SCHEMA, path=str(output), document=str(document), providers=len(providers), bindings=len(bindings)
    )

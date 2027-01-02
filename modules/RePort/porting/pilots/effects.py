"""Particle effects of the source game under names of their own, with their materials, as paks."""

import json
import struct
from pathlib import Path

from efct_pack import material_types, pack
from particle_assets import draws_material, inventory, reference_name
from pcf_pipeline import parse_batch
from pcf_to_efct import convert
from resource_model.identity import asset_guid


def libraries(files, names):
    """The particle files of the source game that hold any of these effects."""
    wanted = [n.encode().lower() + b'\0' for n in names]
    paths = files.unpack([r for r in files.names if r.startswith('particles/') and r.endswith('.pcf')])
    return [path for _, path in sorted(paths.items()) if any(n in data for data in [path.read_bytes().lower()] for n in wanted)]


def compiled(files, names, namespace):
    document = convert(parse_batch(libraries(files, names)), namespace=namespace, systems=sorted(names))
    made = {e['name'].removeprefix('effect/').removesuffix('.rpak').removeprefix(namespace + '/').casefold() for e in document['effects']}
    if missing := sorted(n for n in names if n.casefold() not in made):
        why = {e['name'].casefold(): e['features'] for e in document['blockedEffects']}
        raise ValueError('Effects could not be converted: ' + '; '.join(f'{n} ({", ".join(why.get(n.casefold(), []))})' for n in missing))
    return document


def needs(document):
    """({material: the forms (ptcu, ptcs) in which it is drawn}, models) of the effects, as source routes. A decal has no form."""
    found = inventory(document)
    if found['issues']:
        raise ValueError(f'Effects name assets that cannot exist: {found["issues"]}')
    rows = found['dependencies']
    materials = {f'materials/{r["name"]}.vmt': set() for r in rows if r['kind'] == 'material'}
    drawn = {name for effect in document['effects'] for e in effect['elements'] if draws_material(e) and (name := e.get('material'))}
    drawn = {reference_name(name, 'material') for name in drawn}
    for element in (e for effect in document['effects'] for e in effect['elements'] if e.get('material')):
        # The game also looks up the material of an element that draws nothing with it. It keeps the source name unless others draw it.
        if (name := reference_name(element['material'], 'material')) in drawn:
            materials[f'materials/{name}.vmt'] |= material_types(element)
    return {route: sorted(kinds) for route, kinds in materials.items()}, [f'models/{r["name"]}.mdl' for r in rows if r['kind'] == 'model']


def bind(document, materials, models):
    """Point the effects at the converted assets. materials {source route: (name, [asset route])}, models {source path: route}.

    A model without a route (None) keeps its source name and is no dependency: a game that waits for an asset that is in no pak ends."""
    # Effects share operations, and a rewritten name is not found again: every effect gets operations of its own.
    document = json.loads(json.dumps(document))
    materials = {reference_name(k, 'material'): v for k, v in materials.items()}
    models = {reference_name(k, 'model'): v for k, v in models.items()}

    def text_field(operation, value):
        data = bytearray.fromhex(operation['payloadHex'])
        raw = value.encode()
        if len(raw) >= 256:
            raise ValueError(f'{value} is too long for a particle')
        data[:256] = raw.ljust(256, b'\0')
        operation['payloadHex'] = data.hex()

    for effect in document['effects']:
        used = set()

        def material(name):
            row = materials.get(reference_name(name, 'material'))
            if row:
                used.update(map(asset_guid, row[1]))
            return row[0] if row else name

        for element in effect['elements']:
            if element.get('material'):
                element['material'] = material(element['material'])
            if element.get('fallback'):
                used.add(asset_guid('effect/' + element['fallback'] + '.rpak'))
            for operation in (o for kind in ('initializers', 'operators', 'renderers', 'emitters', 'forces', 'constraints') for o in element[kind]):
                if operation['name'].casefold() == 'render models':
                    route = models[reference_name(bytes.fromhex(operation['payloadHex'])[:256].split(b'\0')[0].decode(), 'model')]
                    if route:
                        text_field(operation, route)
                        used.add(asset_guid(route))
                for field in operation.get('payloadStrings', []):
                    if field['value'] and (new := material(field['value'])) != field['value']:
                        field['value'] = new
                        data = bytearray.fromhex(operation['payloadHex'])
                        struct.pack_into('<Q', data, field['offset'] + 8, len(new.encode()) + 1)
                        operation['payloadHex'] = data.hex()
        effect['dependencies'] = [hex(n) for n in sorted(used)]
    return document


def write(document, path):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(pack(document))
    return path

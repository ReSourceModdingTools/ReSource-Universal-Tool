"""The names of converted materials: the route in the source game and a digest of what the material is made from.

Texts of a mod (scripts, the rows of the material plugin) name a material by its route in the source game. They get the final name
from the packages of the finished mod, so nobody types it.
"""

import functools
import json
import re
from pathlib import Path

import private_names
import rut_paths

DIGEST = rf'_[0-9a-f]{{{private_names.DIGITS}}}'
OWN = re.compile(DIGEST + r'(?=(?:_colpass)?_[a-z]{4}\.rpak$)')  # the family of its shaders ends a name
FAMILY = re.compile(r'_[a-z]{4}\.rpak$')
NAMED = re.compile(r'"(material/[^"\n]+\.rpak)"', re.I)
CONTRACTS = rut_paths.ROOT / 'plugins/material_runtime_plugin/ResourceMaterial.contracts.json'


def own_name(name, source):
    """name: without the shader family. source: the digest of what the material is made from, or None when the caller named it."""
    return f'{name}_{source[:private_names.DIGITS]}' if source else name


def source_route(route):
    """The route that a converted material has without its digest."""
    return OWN.sub('', route.replace('\\', '/').casefold())


def source_name(route):
    """source_route without the shader family, which the source game may not have in its name."""
    return FAMILY.sub('', source_route(route))


def look_name(name, suffix, changed):
    """The name of a copy of a converted material in another look. changed: {texture slot: route} of what the look replaces.
    The digest says what the copy is made from: the material behind it, and the textures, whose names say it of themselves."""
    route, own, companion = re.fullmatch(rf'(.+?)({DIGEST})?(_colpass)?', name).groups()
    return own_name(route + suffix, private_names.digest('look', name, suffix, changed)) + (companion or '')


@functools.cache
def driven():
    """{route: row} of the materials whose values the material plugin sets."""
    return {row['route'].casefold(): row for row in json.loads(CONTRACTS.read_text(encoding='utf-8'))['contracts']}


def finals(rows):
    """{route in the source game: {final routes}} of the materials in these package rows."""
    found = {}
    for row in rows:
        if row['type'] == 'matl' and row['name']:
            found.setdefault(source_route(row['name']), set()).add(row['name'].replace('\\', '/'))
    return found


def name_scripts(folder, *groups):
    """Write the final names into the scripts of a mod folder. groups: package rows, those of the mod itself before those in use that
    it needs. The first group that has a material decides its name."""
    groups = [finals(rows) for rows in groups]
    for path in sorted(p for p in Path(folder).rglob('*') if p.suffix in ('.nut', '.gnut') and p.is_file()):
        def final(match):
            route = match[1].casefold()
            names = next((made[route] for made in groups if route in made), ())
            if not names or route in {name.casefold() for name in names}:  # lacking.check() names one that nothing holds
                return match[0]
            if len(names) > 1:
                raise ValueError(f'{path.name} names {match[1]}, and the packages have {len(names)} of it: {", ".join(sorted(names))}')
            return f'"{next(iter(names))}"'

        old = path.read_bytes().decode('latin-1')  # every byte that is not in a name stays
        if (new := NAMED.sub(final, old)) != old:
            path.write_bytes(new.encode('latin-1'))

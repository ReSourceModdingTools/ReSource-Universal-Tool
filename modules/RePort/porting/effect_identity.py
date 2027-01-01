"""Names of converted effects that say what an effect is, so every mod with the same one has it under 1 name.

The game has 1 table for the names of all effects, and it takes the first of 2 definitions with the same name. So the same effect must
have the same name in every mod, and a different one never may. While a mod is made, its texts write an effect as
<namespace of the mod>/<source name>. Once all effects are known they get resource/<source game>/<source name>_<digest>. Scripts name
effects, so the digest covers only what the source game and the mod give: the PCF and the element in it, what a mod asked to have
changed, the children, the replacement effect, and the materials, textures and models. Nothing that RUT makes is in it, because then
every improvement of the conversion would give all effects other names.
"""

import hashlib
from pathlib import Path
import re

from particle_assets import reference_name
from private_names import DIGITS, digest
from resource_model.identity import asset_guid

QUOTED = re.compile(r'"([^"\n]+/[^"/\n]+)"')
MADE = re.compile(rf'_[0-9a-f]{{{DIGITS}}}$')
ANYWHERE = re.compile(rf'_[0-9a-f]{{{DIGITS}}}(?![0-9A-Za-z])')
TEXTS = ('.txt', '.nut', '.gnut')


def prefix(source):
    """What the names of everything from this source game begin with."""
    return f'resource/{source.id}'


def undigested(name):
    """The name of a converted asset of any kind without its digest, which can be in a folder or before the ending of a material type."""
    return ANYWHERE.sub('', name)


def _routes(element):
    """The files of the source game that an element draws."""
    kinds = {True: ('model', 'models/', '.mdl'), False: ('material', 'materials/', '.vmt')}
    found = [(name, *kinds[name.endswith('.mdl')]) for name in element['source']['assets']]
    return [(folder + reference_name(name, kind) + ending).casefold() for name, kind, folder, ending in found]


def _own(element, digests):
    """What an element is without the elements it names."""
    return digest(element['source'], _base(element), [digests.get(route) for route in _routes(element)])


def _base(element):
    """The name of an element in its game. One of several with the same name also has its ID there."""
    return element['name'].rpartition('/')[2].removesuffix('_' + str(element.get('id', '')).replace('-', ''))


def identified(document, names_begin, digests):
    """(the document with its final names, {name in lower case: final name}).

    digests: {route in lower case: digest} of what the effects draw. A file can be one that the source game lacks.
    The names are those that texts can have: the written one, and the final one without its digest."""
    effects = document['effects']
    roots = {effect['name'].casefold(): (number, next(i for i, e in enumerate(effect['elements']) if e['name'] == effect['name']))
             for number, effect in enumerate(effects)}
    own = [[_own(element, digests) for element in effect['elements']] for effect in effects]

    def whole(number, at):
        """The digest of an element with everything it can start, in the order in which it names them. A replacement can name the first one again."""
        numbers, waiting, rows = {(number, at): 0}, [(number, at)], []

        def seen(place):
            if place not in numbers:
                numbers[place] = len(numbers)
                waiting.append(place)
            return numbers[place]

        for place in waiting:
            element = effects[place[0]]['elements'][place[1]]
            rows.append([own[place[0]][place[1]], [[c['time'], c['flags'], seen((place[0], c['index']))] for c in element['children']],
                         seen(roots[element['fallback'].casefold()]) if element.get('fallback') else None])
        return digest(rows)[:DIGITS]

    finals = [[f'{names_begin}/{_base(element)}_{whole(number, at)}' for at, element in enumerate(effect['elements'])]
              for number, effect in enumerate(effects)]
    written = {name: finals[number][at] for name, (number, at) in roots.items()}
    made = [{**effect, 'name': written[effect['name'].casefold()],
             'elements': [{**{key: value for key, value in element.items() if key != 'source'}, 'name': name, 'fallback': written.get((element.get('fallback') or '').casefold(), '')} for element, name in zip(effect['elements'], names)]}
            for effect, names in zip(effects, finals)]
    for effect in made:
        effect['guid'] = hex(asset_guid(f'effect/{effect["name"]}.rpak'))
        if effect.get('worldCompanionOf'):
            effect['worldCompanionOf'] = written[effect['worldCompanionOf'].casefold()]
    names = written | {MADE.sub('', final).casefold(): final for final in written.values()}
    return {**document, 'effects': made}, names


def of_mod(document, files):
    """identified() for effects of the source game with these files."""
    routes = sorted({route for effect in document['effects'] for element in effect['elements'] for route in _routes(element)})
    models = [route for route in routes if route.endswith('.mdl')]
    found = {model: digest(hashlib.sha256(Path(path).read_bytes()).hexdigest())
             for model, row in zip(models, files.source.named_models(models)) if row for path, _ in files.source.files([row[:2]])}
    return identified(document, prefix(files.source), found | files.digests(route for route in routes if route not in found and route in files.names))


def harvested(text, namespace, begin):
    """The source names of the effects that a text names: with the namespace of its mod, or as a finished mod has them."""
    written = re.findall(rf'(?i)"{re.escape(namespace)}/([^"/\n]+)"', text)
    final = re.findall(rf'(?i)"{re.escape(begin)}/([^"/\n]+)_[0-9a-f]{{{DIGITS}}}"', text)
    return {*written, *final}


def renamed(text, names):
    """A text with the final names of the effects it names."""
    def final(match):
        low = match[1].casefold()
        return f'"{names.get(low) or names.get(MADE.sub("", low)) or match[1]}"'

    return QUOTED.sub(final, text)


def rename_folder(folder, names):
    """renamed() for the settings, impact tables and scripts of a mod folder."""
    for path in (p for p in Path(folder).rglob('*') if p.suffix in TEXTS and p.is_file()):
        old = path.read_bytes().decode('latin-1')  # every byte that is not in a name stays
        if (new := renamed(old, names)) != old:
            path.write_bytes(new.encode('latin-1'))

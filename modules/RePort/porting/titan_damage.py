"""Damage effects and gibs of the Titans of Titanfall 2 for Season 3, made from the scripts of the source game.

The engine shows them by itself: a client script lists per model which effect and which gib belongs to a body group that breaks."""

import re

FILE = re.compile(r'scripts/vscripts/client/objects/cl_titan_(\w+)\.nut')
INIT = re.compile(r'(?m)^void function ClTitan\w+_Init\( asset (\w+) \)')
MODEL = re.compile(r'\$"(models/[^"]+\.mdl)"')
EFFECT = re.compile(r'(?m)^[^\n/]*\bModelFX_Add\w+\([^\n]*?\$"([^"./]+)"')
PREFIX = 'ResourceTF2TitanDamage_'


def families(names, read):
    """{family: script text}: the scripts that take the model of a Titan and list its damage."""
    found = {m[1].casefold(): read(name).replace('\r\n', '\n') for name in sorted(names) if (m := FILE.fullmatch(name))}
    return {name: text for name, text in found.items() if INIT.search(text)}


def bodies(rows, texts):
    """{body model: family}, as each class of the source game names them."""
    out = {}
    for row in rows:
        values = {key.casefold(): value for part in ('top', 'global') for key, value in row['settings'][part].items()}
        family, model = (str(values.get(key, '')).strip('"').casefold() for key in ('autoprecache_script', 'bodymodel'))
        model = re.sub(r'[\\/]+', '/', model)
        if not family or not model:
            continue
        if family not in texts:
            raise ValueError(f'The Titan {row["id"]} asks for the damage of "{family}", which has no script')
        if out.setdefault(model, family) != family:
            raise ValueError(f'{model} has the damage of 2 Titans: {out[model]} and {family}')
    return out


def gibs(texts):
    return sorted({m.casefold() for text in texts.values() for line in text.split('\n') for m in MODEL.findall(line.split('//')[0])})


def script(texts, bodies, models):
    """The client script. `models` is {source model: its place in Season 3} for the bodies and the gibs."""
    used = sorted(set(bodies.values()))
    out = [f'global function {PREFIX}Init', '', f'void function {PREFIX}Init()', '{']
    out += [f'\tPrecacheModel( $"{models[gib]}" )' for gib in gibs({name: texts[name] for name in used})]
    out += [f'\tPrecacheParticleSystem( $"{fx}" )' for fx in sorted({fx for name in used for fx in EFFECT.findall(texts[name])})]
    out += [f'\t{PREFIX}{family.capitalize()}( $"{models[body]}" )' for body, family in sorted(bodies.items())]
    out += ['}', '']
    for name in used:
        text = re.sub(r'(?m)^global function [^\n]*\n+', '', texts[name])
        text = '\n'.join(line.split('//')[0].rstrip() for line in text.split('\n'))
        text = INIT.sub(lambda m: f'void function {PREFIX}{name.capitalize()}( asset {m[1]} )', text)
        out += [MODEL.sub(lambda m: f'$"{models[m[1].casefold()]}"', text).strip(), '']
    return '\n'.join(out)

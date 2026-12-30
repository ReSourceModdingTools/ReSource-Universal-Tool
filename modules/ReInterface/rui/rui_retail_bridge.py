"""Pair converted widgets with their original callback program, for rui_adapter.write_adapter."""

import re
import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402,F401  (finds every scripts folder and the workspace)

from rui_adapter import PROFILES  # noqa: E402


def install_program(source_dll, destination):
    """Copy a callback program under a name made from its content, so it can never be mixed up with the game's ui.dll."""
    from native_analysis import Image

    source_dll, destination = Path(source_dll).resolve(strict=True), Path(destination)
    image = Image(source_dll)
    inventory = image.inventory()
    # These RUI modules are self-contained native programs. New imported DLL
    # contracts need an explicit dependency handler, rather than a search-path guess.
    if inventory['imports']:
        raise ValueError(f'{source_dll.name} needs other DLLs, which the adapter cannot supply.')
    leaf = 'resource_retail_' + image.sha[:16] + '.dll'
    destination.mkdir(parents=True, exist_ok=True)
    if not (destination / leaf).exists():
        shutil.copyfile(source_dll, destination / leaf)
    return dict(module=leaf, sha256=image.sha, exports={row['name'] for row in inventory['exports'] if not row['forwarder']})


def mesh_widgets(text):
    """The widgets that a weapon file of Titanfall 2 draws on a mesh of the model: blocks with "ui" and "mesh"."""
    out, stack = set(), [{}]
    for token in re.finditer(r'//[^\n]*|([{}])|"([^"\n]*)"[ \t]*(?:"([^"\n]*)")?', text):
        if token[1] == '{':
            stack.append({})
        elif token[1] == '}' and len(stack) > 1:
            block = stack.pop()
            if block.get('mesh') and block.get('ui'):
                out.add(block['ui'].replace('\\', '/').removeprefix('ui/').removesuffix('.rpak'))
        elif token[3] is not None:
            stack[-1][token[2].casefold()] = token[3]
    return out


def scene_lights(project):
    """Instance offsets of the red, green and blue floats of every colour of the styles, unless another property uses them too."""
    colours, others = set(), {project['retail_conversion'][name] for name in ('zero_offset', 'one_offset')}
    for words in project['layout']['style_words']:
        colours.update(tuple(words[at : at + 3]) for at in (1, 5, 9))
        others.update(word for at, word in enumerate(words) if at and at not in (1, 2, 3, 5, 6, 7, 9, 10, 11))
    return sorted(colour for colour in colours if others.isdisjoint(colour))


def adapter_widget(project, program, *, image_aliases=None, source_profile='classic-tf2-v30', scalar_overrides=None, in_scene=False):
    """The write_adapter row of one converted project. in_scene: the widget is drawn on a mesh, so its colours are light."""
    if source_profile not in PROFILES:
        raise ValueError(f'Unsupported callback program: {source_profile}')
    source_name = project['retail_conversion']['source_name']
    if source_name not in program['exports']:
        raise ValueError(f'The callback program has no {source_name}. Choose the DLL of the same game revision as the RPAK.')
    if any(offset + 4 > project['counts']['instance_bytes'] for offset in scalar_overrides or {}):
        raise ValueError('A scalar override is outside the widget.')
    return dict(
        name=project['name'],
        source_name=source_name,
        retail_module=program['module'],
        source_profile=source_profile,
        job_offsets=[tuple(row) for row in project['retail_conversion']['job_offsets']],
        image_aliases=dict(image_aliases or {}),
        scalar_overrides=dict(scalar_overrides or {}),
        lights=scene_lights(project) if in_scene else [],
    )

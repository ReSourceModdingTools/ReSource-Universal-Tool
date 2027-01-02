"""The physics tasks of ReMDL that RUT does itself: show and check the physics of a model, and change its values."""

import argparse
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path[:0] = [str(ROOT / 'foundation/scripts'), str(ROOT / 'modules/RePort/porting')]
import rut_paths  # noqa: E402,F401  (finds every scripts folder and the workspace)

MODELS = 'FILE.rmdl|FILE.mdl|FILE.phy'


def inspect_parser():
    result = argparse.ArgumentParser(
        prog='physics-inspect', description='Lists the parts, joints and limits of a model\'s physics and what is wrong in it.')
    result.add_argument('--json', action='store_true', help='Print the result as JSON.')
    result.add_argument('input', metavar=MODELS, help='A model, or its .phy file.')
    return result


def edit_parser():
    result = argparse.ArgumentParser(
        prog='physics-edit', description='Changes the mass, damping, surface and joint limits of a model\'s physics.')
    result.add_argument('--out', metavar='FOLDER', required=True, help='New output folder.')
    result.add_argument('--part', help='Name of the part to change. Empty changes every part.')
    result.add_argument('--mass', type=float, help='Mass of the part in kilograms.')
    result.add_argument('--damping', type=float, help='How fast a movement slows down.')
    result.add_argument('--rotdamping', type=float, help='How fast a turn slows down.')
    result.add_argument('--inertia', type=float, help='How hard the part is to turn. 1 is what its shape gives.')
    result.add_argument('--surface', help='Surface of the part: sound, friction and bounce.')
    result.add_argument('--joint', help='Name of the part that hangs on the joint. Empty changes every joint.')
    result.add_argument('--axis', choices=['x', 'y', 'z'], help='Axis of the joint. Empty changes all 3.')
    result.add_argument('--min', type=float, help='Lowest angle of the joint in degrees.')
    result.add_argument('--max', type=float, help='Highest angle of the joint in degrees.')
    result.add_argument('--friction', type=float, help='How stiff the joint is.')
    result.add_argument('input', metavar=MODELS, help='A model with its .phy beside it, or a .phy file.')
    return result


def load(path):
    """(model bytes or None, its PHY or b'', file the PHY is in). The PHY is in the model or beside it."""
    from resource_model.input_files import read_input
    from resource_model.model import embedded_companions

    path = Path(path).resolve(strict=True)
    if path.suffix.lower() == '.phy':
        model = next((m for m in (path.with_suffix('.rmdl'), path.with_suffix('.mdl')) if m.is_file()), None)
        return read_input(model) if model else None, read_input(path), path
    model = read_input(path)
    beside = path.with_suffix('.phy')
    if beside.is_file():
        return model, read_input(beside), beside
    inside = embedded_companions(model).get('physics', b'') if path.suffix.lower() == '.mdl' else b''
    return model, inside, path


def surfaces():
    """Names of the surfaces the chosen game knows, or None without a game."""
    from resource_model.surface_catalog import load_surface_catalog
    from universal_studio_surfaces import target_list

    listed = target_list()
    return {name.casefold() for name in load_surface_catalog(listed)['surfaces']} if listed else None


def describe(facts):
    lines = [f"Form: {facts['form']}. Parts: {len(facts['shapes'])}. Joints: {len(facts['joints'])}."]
    names = {row['index']: row['name'] for row in facts['solids']}
    for row in facts['solids']:
        lines.append(f"  {row['name'] or row['index']}: mass {row.get('mass', 1):g} kg, damping {row.get('damping', 0):g}, "
                     f"turn damping {row.get('rotdamping', 0):g}, inertia {row.get('inertia', 1):g}, "
                     f"surface {row['surface'] or 'default'}, {row['hulls']} shapes")
    for row in facts['joints']:
        limits = ', '.join(f"{a} {row[a + 'min']:g} to {row[a + 'max']:g} (friction {row[a + 'friction']:g})" for a in 'xyz')
        lines.append(f"  {names.get(row['parent'], row['parent'])} to {names.get(row['child'], row['child'])}: {limits}")
    if facts['pieces']:
        lines.append('Breaks into: ' + ', '.join(facts['pieces']))
    return lines


def inspect(argv):
    import model_physics_check

    args = inspect_parser().parse_args(argv)
    model, data, _ = load(args.input)
    if not data:
        print(json.dumps({'physics': None, 'problems': []}) if args.json else 'This model has no physics.')
        return 0
    facts, problems = model_physics_check.problems(data, model, surfaces=surfaces())
    if args.json:
        print(json.dumps({'physics': facts, 'problems': problems}, indent=1))
    else:
        print('\n'.join(describe(facts) if facts else []))
        print('\n'.join(('Problems:', *(f'  {text}' for _, text in problems))) if problems else 'No problems found.')
    return 0


def edit(argv):
    import model_physics_check
    import model_physics_edit
    import universal_cleanup as cleanup

    args = edit_parser().parse_args(argv)
    values = {key: value for key, value in (('mass', args.mass), ('damping', args.damping), ('rotdamping', args.rotdamping),
              ('inertia', args.inertia), ('surfaceprop', args.surface or None)) if value is not None}
    limits = {key: value for key, value in (('min', args.min), ('max', args.max), ('friction', args.friction))
              if value is not None}
    if not values and not limits:
        raise ValueError('Enter at least 1 value to change.')
    model, data, origin = load(args.input)
    if not data:
        raise ValueError('This model has no physics. Compile model makes it from a collision mesh, Create ragdoll from bones.')
    output = cleanup.checked(args.out)
    if output.exists():
        raise ValueError('Choose a new output folder; existing files are kept.')
    new, total = model_physics_edit.edit(data, part=args.part or None, values=values, joint=args.joint or None,
                                         axis=args.axis, limits=limits)
    files = {origin.stem + '.phy': new}
    if model is not None and (facts := model_physics_check.model_facts(model)):
        if facts['version'] == 54:
            files[origin.stem + '.rmdl'] = model = model_physics_edit.bind(model, new, total if 'mass' in values else None)
        elif origin.suffix.lower() == '.mdl':
            raise ValueError('The physics lies inside this model. Decompile it, change the values in its QC and compile it again.')
    _, problems = model_physics_check.problems(new, model, surfaces=surfaces())
    output.mkdir(parents=True)
    for name, raw in files.items():
        (output / name).write_bytes(raw)
        print(f'Wrote {output / name}')
    for _, text in problems:
        print(f'Warning: {text}')
    return 0


COMMANDS = {'physics-edit': (edit_parser, edit), 'physics-inspect': (inspect_parser, inspect)}

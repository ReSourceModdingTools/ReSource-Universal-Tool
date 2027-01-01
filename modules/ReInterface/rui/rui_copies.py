"""Copies of the game's own widgets under new names, with changes to their places, styles or values, and the program that runs them."""

import json
import struct
from pathlib import Path

import rui_universal_port as rui  # also gives the shared modules
import rut_paths
from rui_adapter import write_adapter
from rui_consolidate import consolidate_packages
from rui_pack import recompile_project
from rui_retail_bridge import adapter_widget, install_program

FIT, RESIZE, CANVAS = 7, 4, 0  # transform operations, and the frame of the whole surface
FITTED, THING = 3, 4  # the frames that the first 2 operations make: the first 3 ones are those of the engine
MIDDLE = 0.5


def write_copies(copies, target, work, paks, name):
    """Write <name>_widgets.rpak and .dll into the folder paks. copies: rows of the name of the copy, the control file of the widget it is
    made from, the changed project and the values that the callback must keep. target: the ui package of the game. Gives {copy: route}."""
    work, paks = Path(work), Path(paks)
    program = install_program(Path(target).with_suffix('.dll'), paks)
    packages, rows = [], []
    for title, source, project, fixed in copies:
        control = source.with_name(title + '.json')
        control.write_text(json.dumps(project), encoding='utf-8')
        package = work / (title + '.rpak')
        recompile_project(control, package, private_name=title, with_module=True)
        jobs = project['render_jobs']
        offsets = [job['offset'] for job in jobs['jobs']] + [jobs['bytes_consumed']]
        project.update(name=title, retail_conversion={'source_name': project['name'], 'job_offsets': [(at, at) for at in offsets]})
        packages.append(package)
        rows.append(adapter_widget(project, program, source_profile='classic-s3-v39', scalar_overrides=fixed))
    consolidate_packages(packages, paks / f'{name}_widgets.rpak')
    write_adapter(paks / f'{name}_widgets.dll', rows)
    return {title: f'ui/{title}.rpak' for title, *_ in copies}


def middle(project, defaults):
    """Where the values of a widget have its constant 0.5, or None. The arguments are left out, as scripts change them."""
    size = {'Float2': 8, 'Float3': 12, 'Float4': 16, 'Color': 16}
    taken = {at for row in project['argument_descriptors'] if row.get('editable') for at in range(row['offset'], row['offset'] + size.get(row['type'], 4), 4)}
    return next((at for at in range(0, len(defaults) - 3, 4) if at not in taken and struct.unpack_from('<f', defaults, at)[0] == MIDDLE), None)


def fill(project, defaults):
    """Turn a widget that has 1 thing of a fixed size in a corner of the screen into one that has it in the middle of its surface.
    The size of the widget becomes the one of the thing, so that the thing is as wide as any surface. RuiSetResolution can not do that: the
    engine scales with the size in the widget. Gives False when the widget is made in another way."""
    rows = project['transform_records']
    at = middle(project, defaults)
    size = project['preview_bindings'].get('geometry', {}).get(str(THING), {}).get('size')
    if at is None or not size or len(rows) < 2 or (rows[0]['opcode'], rows[1]['opcode']) != (FIT, RESIZE) or rows[0]['words'][0] != CANVAS or rows[1]['words'][0] != FITTED:
        return False
    project['transform_edits'] = {str(row['offset']): [row['words'][0], at, at, at, at] for row in rows[:2]}
    project['layout'].update(zip(('width', 'height'), size))
    return True


def filled_copies(wanted, target, work, paks, name):
    """Copies of all widgets that wanted( name ) says, each in the middle of its surface. Gives {widget: route of its copy}, [left out]."""
    target, work = Path(target), Path(work)
    _, known = rui._widgets(target, target.stat().st_mtime_ns)
    copies, left, titles = [], [], {}
    for widget, made in rui.retail_projects(target, sorted(filter(wanted, known)), work / 'projects', rut_paths.HOST):
        source = Path(made['project'])
        project = json.loads(source.read_text(encoding='utf-8'))
        if not fill(project, (source.parent / 'defaults.bin').read_bytes()):
            left.append(widget)
            continue
        titles[widget] = f'{name}_{widget}'
        copies.append((titles[widget], source, project, {}))
    routes = write_copies(copies, target, work, paks, name) if copies else {}
    return {widget: routes[title] for widget, title in titles.items()}, left


STRIP = 'basic_masked_image'  # the widget of the game with a picture, a mask and 2 numbers
STRIP_ZERO, STRIP_ONE, STRIP_FROM, STRIP_TO = 4, 8, 16, 32  # its constants, and where it has its rotation and its alpha
STRIP_U = {9: STRIP_FROM, 11: STRIP_TO}  # words of its job: the left and the right end of the picture
JOB_FLAGS, REPEAT_X, BLEND = 21, 0x10, 17


def strip(project):
    """Turn that widget into a piece of a picture that repeats sideways: its rotation is where the piece begins, its alpha where it ends.
    What it draws is added to what is behind it."""
    record, = project['layout']['job_records']
    words = list(struct.unpack(f'<{len(record) // 4}H', bytes.fromhex(record)))
    for at, value in STRIP_U.items():
        words[at] = value
    words[JOB_FLAGS] |= REPEAT_X
    project['layout']['job_records'] = [struct.pack(f'<{len(words)}H', *words).hex()]
    style, = project['layout']['style_words']
    style[BLEND] = STRIP_ZERO
    style[4] = STRIP_ONE  # the alpha of the color
    row = next(row for row in project['transform_records'] if STRIP_FROM in row['words'])
    project['transform_edits'] = {str(row['offset']): [STRIP_ZERO if word == STRIP_FROM else word for word in row['words']]}


def strip_widget(title, target, work, paks, name):
    """Write 1 widget as strip() says. Gives its route."""
    (_, made), = rui.retail_projects(Path(target), [STRIP], Path(work) / 'projects', rut_paths.HOST)
    source = Path(made['project'])
    project = json.loads(source.read_text(encoding='utf-8'))
    strip(project)
    return write_copies([(title, source, project, {})], target, Path(work), paks, name)[title]

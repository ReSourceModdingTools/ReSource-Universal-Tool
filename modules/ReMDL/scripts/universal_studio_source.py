"""Decompile of models that ReMDL does not read itself but RePort's model reader does.

The model is converted in a temporary folder, with its animations put back into it, and ReMDL decompiles the result."""

from pathlib import Path
import struct
import sys
import tempfile

REMDL_VERSIONS = (53, 54)
GAMES = {48: 'Source', 49: 'Source', 52: 'Titanfall 1'}
HEADER_BYTES = 524  # the longest header of the Apex layouts RePort reads
EXTRA_WEIGHTS = 0x4000


def _reader():
    folder = str(Path(__file__).resolve().parents[3] / 'modules/RePort/porting')
    if folder not in sys.path:
        sys.path.insert(0, folder)


def described(source):
    """What the model is, as text, when RePort's reader is the one that takes it; None for every other file."""
    try:
        with open(source, 'rb') as file:
            header = file.read(HEADER_BYTES)
    except OSError:
        return None
    if len(header) < 8 or header[:4] != b'IDST':
        return None
    version = struct.unpack_from('<i', header, 4)[0]
    _reader()
    if version == 54:
        from resource_model.modern_model import studio_layout

        layout = studio_layout(header)
        return f'an Apex model of studio layout {layout}' if layout else None
    from resource_model.model import SOURCE_VERSIONS

    if version in REMDL_VERSIONS or version not in SOURCE_VERSIONS:
        return None
    return f'a {GAMES.get(version, "Source")} model (v{version})'


def _later_apex(source, vg):
    from resource_model.input_files import read_input
    from resource_model.modern_model_bundle import convert_modern_model_bundle

    data = read_input(source)
    physics = source.with_suffix('.phy')
    outputs, receipt = convert_modern_model_bundle(
        source,
        vg=vg,
        weight_profile='packed-extended' if struct.unpack_from('<I', data, 156)[0] & EXTRA_WEIGHTS else 'packed-three',
        native_physics=physics if physics.is_file() else None,
        omit_included_models=True,
    )
    report = receipt['report']
    left_out = report['left_out']
    surfaces = (report['collision'] or {}).get('surface_tables')
    notes = []
    if 'unknown_header_number' in left_out:
        notes.append(f"A number in its header that nothing explains ({left_out['unknown_header_number']}) is left out.")
    if 'events' in left_out:
        notes.append(f"Its {left_out['events']} animation events are left out. Layouts 12.2 and 12.3 store them in "
                     'different sizes and the file does not say which layout it is.')
    if 'included_models' in left_out:
        notes.append('It uses the animations of other models. Their names are not in the file, so they are left out.')
    if surfaces and not surfaces['variants']:
        notes.append('Its collision has no surfaces. They are set to default.')
    elif surfaces and surfaces['variants_left_out']:
        notes.append('Its collision has other surfaces for other skins. It keeps those of the first skin, '
                     'Season 3 has 1 set for all skins.')
    return outputs, {}, notes


def _source_model(source, physics):
    from resource_model.bundle import convert_bundle
    from resource_model.input_files import read_input
    from resource_model.modern_model import embed_sequences
    from resource_model.physics import PhysicsError, bind_s3_physics
    from resource_model.rig_bundle import convert_rig_bundle

    animations_only = not any(source.with_suffix(suffix).is_file() for suffix in ('.vvd', '.vtx', '.dx11.vtx'))
    if animations_only:
        outputs, manifest = convert_rig_bundle(source)
    else:
        outputs, manifest = convert_bundle(source, omit_physics=True)
    rig = next(data for path, data in outputs.items() if path.endswith('.rrig'))
    rows = sorted(manifest['sequences'], key=lambda row: row['sequence_identity'])
    model = bytearray(rig if animations_only else outputs[manifest['model']])
    bones = struct.unpack_from('<i', model, 160)[0]
    if not bones:
        raise ValueError(f'{source.name} has no bones, meshes or animations of its own. It only names other models.')
    if rows:
        embed_sequences(model, [outputs[row['path']] for row in rows], bones)
    notes = []
    files = {'.vg': data for path, data in outputs.items() if path.endswith('.vg')}
    physics = physics or source.with_suffix('.phy')
    if not animations_only and physics.is_file():
        payload = bytearray(read_input(physics))
        # Source loads the physics of another build of the model too, so the number of the build is no reason to drop it.
        payload[12:16] = model[8:12]
        try:
            model, files['.phy'], _ = bind_s3_physics(
                model, payload, source_profile='apex-s3-compatible-valve-vphy256'
            )
        except PhysicsError as error:
            notes.append(f'Its physics ({physics.name}) is left out: {error}')
    if manifest['report'].get('embedded_collision_omitted'):
        notes.append('Its collision is left out. RePort converts it when it gets the surfaces of Season 3.')
    files['.rmdl'] = bytes(model)
    return files, {row['guid']: row['label'] for row in rows}, notes


def _named_layers(folder, before, names):
    """Animation layers point to a sequence by its asset number; the files name the sequence instead."""
    for path in folder.rglob('*'):
        if path.suffix.lower() not in ('.qc', '.qci') or path in before:
            continue
        text = old = path.read_text(encoding='utf-8')
        for guid, label in names.items():
            text = text.replace(f'"0x{guid}"', f'"{label}"')
        if text != old:
            path.write_text(text, encoding='utf-8', newline='\n')


def _value(args, option):
    return args[args.index(option) + 1] if option in args[:-1] else None


def decompile(run, args, index, kind, working):
    """run(args, working) with the model at args[index] converted first."""
    _reader()
    source = Path(working or '.', args[index])
    # The options are relative to the folder ReMDL starts in.
    at = {option: Path(working or '.', _value(args, option)) for option in ('--vg', '--phy', '--out')
          if _value(args, option)}
    print(f'{source.name} is {kind}. RePort reads it first.', flush=True)
    with tempfile.TemporaryDirectory(prefix='rut-remdl-') as folder:
        if struct.unpack_from('<i', source.read_bytes()[:8], 4)[0] == 54:
            outputs, names, notes = _later_apex(source, at.get('--vg'))
            files = {Path(path).suffix: data for path, data in outputs.items() if path != 'conversion.json'}
        elif '--vg' in at:
            raise ValueError(f'--vg is for Apex models. {source.name} has its geometry in its .vvd and .vtx files.')
        else:
            files, names, notes = _source_model(source, at.get('--phy'))
        for suffix, data in files.items():
            Path(folder, source.stem + suffix).write_bytes(data)
        for note in notes:
            print(note, flush=True)
        converted = list(args)
        converted[index] = str(Path(folder, source.stem + '.rmdl'))
        for option in ('--vg', '--phy'):
            if option in at:  # its content is in the converted files
                place = converted.index(option)
                del converted[place : place + 2]
        before = set(at['--out'].rglob('*')) if '--out' in at else set()
        code = run(converted, working)
        if code == 0 and '--out' in at:
            _named_layers(at['--out'], before, names)
        return code

"""ReShader designer worker actions (merge 2026-12-19, research/merge-20261219/SPEC.md, owner P5).

`shader-native design-reflect` reflects a family reference shaderset into the ABI JSON the composer consumes.
`shader-native design-build` compiles a composed design, rebuilds the reference shaderset wrapper around it (every
descriptor, flag and count comes from the reference; nothing is a fixed header), proves the result against the
reference with abi-plan and optionally exports and packs a material project.

Everything reuses the converter: windows_shader_compiler, shader_abi, shader_abi_plan, convert_reflection's MSW
reader, material_creator projects and packing, research_adapter extraction. The converter directory is on
sys.path when universal_shader_worker dispatches here.
"""

from hashlib import sha256
import json
from pathlib import Path
import struct
import subprocess

ROOT = Path(__file__).resolve().parents[3]
FAMILIES = (Path(__file__).resolve().parents[3] / 'engine/res/designer/shader_families')


def _host(host):
    return Path(host or Path(__file__).resolve().parents[3] / 'build/resource_universal.exe')


def _run_host(host, args):
    result = subprocess.run(
        [str(_host(host)), *map(str, args)],
        capture_output=True,
        text=True,
        creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
    )
    return result


def _guid(value):
    return int(str(value), 0) if isinstance(value, str) else int(value)


def _owning_packages(packages, guids, types, host):
    """The given packages, then those that hold what is asked for and is not in them: the assets and, for the given
    asset types, all they use. The first asset names the owner when no package is given.
    """
    packages = [Path(p) for p in packages if Path(p).is_file()]
    ids = [part for guid in guids for part in ('--guid', f'{guid:016X}')]
    result = _run_host(host, ['locate', *packages, *ids, '--expand-types', types])
    if result.returncode:
        if packages:
            return packages  # no game to search; the packages may hold everything themselves
        raise ValueError(f'{guids[0]:016X} could not be looked up: {result.stderr.strip()}')
    found = {
        int(row['query'], 16): [Path(c['package']) for c in row['candidates']]
        for row in json.loads(result.stdout)['queries']
    }
    if not packages and not found.get(guids[0]):
        raise ValueError(f'{guids[0]:016X} is in no package of the game.')
    for candidates in [found.pop(guids[0], []), *found.values()]:
        if candidates and not any(p in packages for p in candidates):
            packages.append(candidates[0])
    return packages


def _reference_packages(reference, host):
    """The packages of a {rpak, guid} reference: its own first, then those of the shader stages it does not hold.

    A design from another installation is found again by its GUID.
    """
    try:
        return _owning_packages([reference['rpak']], [_guid(reference['guid'])], 'shds', host)
    except ValueError as error:
        raise ValueError(f"Reference shaderset {error} {reference['rpak']} is not there.") from None


def _porting_path():
    import sys

    porting = str(Path(__file__).resolve().parents[3] / 'modules/RePort/porting')
    if porting not in sys.path:
        sys.path.insert(0, porting)


def resolve_reference(reference, work, host=None):
    """Return a local MSW for a reference given as a path or as {rpak, guid} (extracted with ReSearch)."""
    if isinstance(reference, str):
        path = Path(reference)
        if not path.is_file():
            raise ValueError(f'Reference shaderset {reference} does not exist.')
        return path
    if not isinstance(reference, dict) or not reference.get('rpak') or reference.get('guid') is None:
        raise ValueError('Reference must be a shaderset path or {"rpak", "guid"}.')
    _porting_path()
    from research_adapter import extract
    from shader_contract import source_path
    from rut_scratch import make

    output = make('reference-', work)
    output.rmdir()  # extract() requires a fresh directory it creates itself
    root = extract(_host(host), _reference_packages(reference, host), [_guid(reference['guid'])], output)
    path = Path(source_path(root, {'shaderSet': f"0x{_guid(reference['guid']):016X}"}))
    if not path.is_file():
        raise ValueError('The shader set of the game material could not be read from the game files.')
    return path


def complete_material(request, work, host):
    """Fill what a material request leaves to its game material, from the game files.

    `reference` is {packages, guid} of that material. It gives the shader set, the parameters and the textures that are
    named by GUID; a file the request already has is kept.
    """
    textures = [row for row in request.get('textures', []) if not row.get('dds') and row.get('guid')]
    missing = [name for name in ('shader', 'uber') if not request.get(name)]
    if not textures and not missing:
        return request
    reference = request.get('reference')
    if not isinstance(reference, dict) or not reference.get('packages') or reference.get('guid') is None:
        raise ValueError('Choose the shader set (.msw) and the parameter file (.uber), or a game material.')
    _porting_path()
    from port_packages import load_source_evidence
    from research_adapter import extract
    from shader_contract import source_path

    guid = _guid(reference['guid'])
    wanted = {guid, *(_guid(row['guid']) for row in textures)}
    # The material comes first: it names the packages when those of the request are not there.
    guids = [guid, *sorted(wanted - {guid})]
    packages = _owning_packages(reference['packages'], guids, 'matl,shds', host)
    root = extract(host, packages, guids, Path(work) / 'game-material')
    files = {}
    for path, asset in load_source_evidence(root).items():
        files.setdefault(_guid(asset['guid']), Path(path))

    def exported(value, suffix, what):
        # The parameters are beside the material and have no line of their own in the evidence.
        path = files[value].with_suffix(suffix) if value in files else None
        if path is None or not path.is_file():
            raise ValueError(f'{what} could not be read from the game files.')
        return path

    result = dict(request)
    if 'shader' in missing:
        data = json.loads(exported(guid, '.json', 'The game material').read_text(encoding='utf-8-sig'))
        result['shader'] = str(source_path(root, data))
        result['game_slots'] = [int(slot) for slot in data.get('$textures') or ()]
    if 'uber' in missing:
        result['uber'] = str(exported(guid, '.uber', 'The parameters of the game material'))
    result['textures'] = [
        dict(row, dds=str(exported(_guid(row['guid']), '.dds', f"The game texture of slot {row['slot']}")))
        if row in textures
        else row
        for row in request.get('textures', [])
    ]
    return result


def _stage(layout, name):
    return next((s for s in layout['stages'] if s['stage'] == name), None)


def reflect(reference_msw):
    """Family ABI: the converter's full ABI reflection plus the material-creator views of the first pixel program."""
    from convert_reflection import inspect
    from material_creator import reflected_textures, reflected_uber_layout
    from shader_abi import inspect_shader_abi

    data = Path(reference_msw).read_bytes()
    pixel = _stage(inspect(reference_msw), 'pixel')
    first = next((e for e in (pixel or {}).get('entries', ()) if e['kind'] == 'standard'), None)
    code = data[first['file_offset'] : first['file_offset'] + first['bytes']] if first else b''
    return dict(
        schema='resource-shader-design-reflect-v1',
        reference=str(reference_msw),
        textures=sorted(reflected_textures(code) or ()) if code else [],
        uber_layout=reflected_uber_layout(code, detailed=True) if code else None,
        abi=inspect_shader_abi(Path(reference_msw)),
    )


def _write_new(path, report):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(report, indent=2, default=str) + '\n', encoding='utf-8')


def design_reflect(request, host=None):
    output = Path(request['output'])
    output.unlink(missing_ok=True)
    from rut_scratch import TemporaryDirectory

    with TemporaryDirectory(prefix='rut-design-reflect-') as work:
        report = reflect(resolve_reference(request['reference'], Path(work), host))
    report['reference'] = request['reference']  # path or {rpak, guid}, as design-build accepts it
    _write_new(output, report)
    return report


def _family(family_id):
    path = FAMILIES / family_id / 'family.json'
    if not family_id or not path.is_file():
        raise ValueError(f'Unknown shader family {family_id}.')
    data = json.loads(path.read_text(encoding='utf-8-sig'))
    vertex = data.get('vertex')
    return data, (path.parent / vertex).resolve() if vertex else None


def _rebuild_wrapper(reference, pixel, vertex, identity, folder):
    """Copy the reference MSW; every standard descriptor of the replaced stages points at the new bytecode."""
    from convert_reflection import inspect

    layout = inspect(reference)
    wrapper = bytearray(Path(reference).read_bytes())
    for name, code in (('pixel', pixel), ('vertex', vertex)):
        stage = _stage(layout, name)
        if code is None:
            continue
        if stage is None or not any(e['kind'] == 'standard' for e in stage['entries']):
            raise ValueError(f'The reference shaderset has no standard {name} program to replace.')
        for entry in stage['entries']:
            if entry['kind'] != 'standard':
                continue  # null entries and aliases keep pointing where the reference points
            wrapper.extend(bytes(-len(wrapper) % 8))
            descriptor = stage['header_offset'] + 16 + 24 * entry['index']
            struct.pack_into('<II', wrapper, descriptor, len(code), len(wrapper) - descriptor)
            wrapper.extend(code)
    # Same identity scheme as write_shaderset, so new programs never collide with converted or native assets.
    set_guid, ps_guid, vs_guid = (
        int.from_bytes(sha256(f'resource-shader-design:v1:{identity}:{stage}'.encode()).digest()[:8], 'little')
        for stage in ('shaderset', 'pixel', 'vertex')
    )
    struct.pack_into('<Q', wrapper, 5, ps_guid)
    if vertex is not None:
        struct.pack_into('<Q', wrapper, 13, vs_guid)
    route = f'shaderset/0x{set_guid:016X}.rpak'
    path = (folder / 'assets' / route).with_suffix('.msw')
    path.parent.mkdir(parents=True)
    path.write_bytes(wrapper)
    output = folder / 'output'
    output.mkdir()
    manifest = {
        'name': f'resource_design_{set_guid:016x}',
        'version': 8,
        'assetsDir': str(folder / 'assets'),
        'outputDir': str(output),
        'keepDevOnly': True,
        'files': [{'_type': 'shds', '_path': route, '$guid': f'0x{set_guid:016X}'}],
    }
    (folder / 'build.json').write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8')
    # The rebuilt wrapper must read back with every untouched descriptor identical to the reference.
    rebuilt = inspect(path)
    for name, code in (('pixel', pixel), ('vertex', vertex)):
        before, after = _stage(layout, name), _stage(rebuilt, name)
        for old, new in zip(before['entries'], after['entries']):
            if old['kind'] == 'standard' and code is not None:
                assert new['bytecode_sha256'] == sha256(code).hexdigest()
            else:
                assert old == new
    return path, folder / 'build.json'


def _first_abi(report, stage):
    rows = next((s for s in report['stages'] if s['stage'] == stage), {}).get('variants', ())
    return next((r['abi'] for r in rows if r.get('kind') == 'standard'), None)


def derive_aliases(candidate, reference):
    """abi-plan matches by name; designs name their resources freely, so map them by register and offset."""
    from shader_abi_plan import field_lanes

    source, target = _first_abi(candidate, 'pixel'), _first_abi(reference, 'pixel')
    aliases = {'resources': {}, 'buffers': {}, 'fields': {}}
    if not source or not target:
        return aliases
    for row in source['resources']:
        if row['kind'] == 0:
            continue
        match = [t for t in target['resources'] if t['kind'] == row['kind'] and t['first'] == row['first']]
        if len(match) == 1:
            aliases['resources'][row['name']] = match[0]['name']
    for buffer in source['constant_buffers']:
        if len(buffer['registers']) != 1:
            continue
        register = buffer['registers'][0]['first']
        match = [b for b in target['constant_buffers'] if b['registers'][:1] == buffer['registers'][:1]]
        if len(match) != 1 or register == 0:
            continue
        aliases['buffers'][buffer['name']] = match[0]['name']
        try:
            lanes, _ = field_lanes(buffer, True)
            target_lanes = {offset: name for name, offset, _ in field_lanes(match[0])[0]}
        except ValueError:
            continue
        for name, offset, _ in lanes:
            if offset in target_lanes:
                aliases['fields'][buffer['name'] + '.' + name] = target_lanes[offset]
    return aliases


def _compose(design, abi_path, folder, host):
    result = _run_host(host, ['shader-design', 'compose', design, '-o', folder, '--reference-abi', abi_path])
    compose = folder / 'compose.json'
    if not compose.is_file():
        raise RuntimeError('The shader code could not be made: ' + (result.stderr or result.stdout)[-2000:])
    return json.loads(compose.read_text(encoding='utf-8'))


def design_build(request, host=None, default_packer=None):
    """Build a designed shader; the report at request['output'] is always fresh (written on failure too)."""
    output = Path(request['output'])
    output.unlink(missing_ok=True)
    report = dict(
        schema='resource-shader-design-build-v1',
        shaderset=None,
        pixel=None,
        vertex=None,
        abi_plan=None,
        uber_layout=[],
        textures=[],
        manifest=None,
        rpak=None,
        errors=[],
    )
    try:
        _design_build(request, host, output, report, default_packer)
    except (OSError, ValueError, RuntimeError, AssertionError, KeyError, subprocess.SubprocessError) as error:
        # Our own errors are whole sentences; anything else needs its type to be understood.
        plain = isinstance(error, (ValueError, RuntimeError)) and str(error)
        report['errors'].append(str(error) if plain else f'{type(error).__name__}: {error}')
    _write_new(output, report)
    return report


def _design_build(request, host, output, report, default_packer):
    from shader_identity import shader_identity
    from windows_shader_compiler import compile_hlsl
    from shader_abi import inspect_shader_abi

    design_path = Path(request['design'])
    design = json.loads(design_path.read_text(encoding='utf-8-sig'))
    name = design.get('name') or design_path.stem
    family, family_vertex = _family(request.get('family') or design.get('family'))
    work = Path(request.get('work') or output.with_name(output.stem + '-build'))
    if work.exists():
        raise ValueError(f'The folder {work} is there already. Choose another one.')
    work.mkdir(parents=True)

    reference = resolve_reference(request.get('reference') or design.get('reference'), work, host)
    reference_abi = reflect(reference)
    abi_path = work / 'reference-abi.json'
    _write_new(abi_path, reference_abi)

    pixel_hlsl = request.get('pixel_hlsl')
    compose = None
    if not pixel_hlsl:
        compose = _compose(design_path, abi_path, work / 'compose', host)
        if not compose.get('export_allowed'):
            report['errors'].extend(compose.get('errors', ()))
            raise ValueError('The shader has errors, so it was not compiled for the game.')
        pixel_hlsl = compose['pixel']
    else:
        sibling = Path(pixel_hlsl).with_name('compose.json')
        compose = json.loads(sibling.read_text(encoding='utf-8')) if sibling.is_file() else None
    if compose:
        report['uber_layout'] = compose.get('uber_layout', [])
        report['textures'] = compose.get('textures', [])

    pixel = compile_hlsl(Path(pixel_hlsl), request.get('pixel_profile', 'ps_5_0'))
    (work / 'pixel.dxbc').write_bytes(pixel)
    report['pixel'] = str(work / 'pixel.dxbc')
    vertex = None
    choice = request.get('vertex', 'reference')
    if choice != 'reference':
        source = family_vertex if choice in (None, '', 'family') else Path(choice)
        if not source or not source.is_file():
            raise ValueError(f'The vertex shader file is not there: {source}')
        defines = family.get('vertex_defines') or {}
        preamble = ''.join(f'#define {k} {v}\n' for k, v in defines.items()).encode()
        vertex = compile_hlsl(source, request.get('vertex_profile', 'vs_5_0'), preamble=preamble)
        (work / 'vertex.dxbc').write_bytes(vertex)
        report['vertex'] = str(work / 'vertex.dxbc')
    else:
        report['vertex'] = 'reference'

    identity = f"{name}:{shader_identity(pixel, vertex)}"  # the source, not the code of this PC's compiler
    shaderset, shaderset_manifest = _rebuild_wrapper(reference, pixel, vertex, identity, work / 'shaderset')
    report['shaderset'] = str(shaderset)

    from shader_abi_plan import plan_shader_abi

    candidate = inspect_shader_abi(shaderset)
    aliases = derive_aliases(candidate, reference_abi['abi'])
    # The new set is a copy of the reference, so each program stands in the place of the same one there. The input
    # flags alone do not tell them apart: a set can hold several programs with the same flags.
    places = {
        str(row['index']): row['index']
        for stage in candidate['stages']
        if stage['stage'] == 'pixel'
        for row in stage['variants']
        if row['kind'] == 'standard'
    }
    plan = plan_shader_abi(
        shaderset, reference, aliases=aliases, preserve_material_buffer=True, permutation_map=places
    )
    plan['aliases'] = aliases
    plan_path = work / 'abi-plan.json'
    _write_new(plan_path, plan)
    report['abi_plan'] = str(plan_path)
    if not plan['mapping_complete']:
        raise ValueError('The compiled shader reads inputs that the game material does not supply. Open Game check for the list.')

    if not request.get('package'):
        report['manifest'] = str(shaderset_manifest)
        return
    _export_project(request, design, compose, shaderset, work, report, default_packer)


def _export_project(request, design, compose, shaderset, work, report, default_packer):
    from material_creator import MATERIAL_STATE_FIELDS, create_custom_project, pack_project

    family, _ = _family(request.get('family') or design.get('family'))
    state = request.get('state')
    if state is None and request.get('material'):
        sample = json.loads(Path(request['material']).read_text(encoding='utf-8-sig'))
        state = {field: sample[field] for field in MATERIAL_STATE_FIELDS}
    if state is None:
        raise ValueError('The game material behind this shader is missing. Choose it again under Game material.')
    if not compose:
        raise ValueError('The compiled shader is incomplete. Compile it again.')
    uber = bytearray(bytes.fromhex(compose.get('uber_defaults_hex', '')))
    if request.get('uber'):
        # Reference material values fill the reflected fields; design parameters keep their composed defaults.
        reference_values = Path(request['uber']).read_bytes()
        design_start = min((f['offset'] for f in compose['uber_layout'] if not f['preserved']), default=len(uber))
        span = min(len(reference_values), design_start, len(uber))
        uber[:span] = reference_values[:span]
    constants = work / 'uber.bin'
    constants.write_bytes(uber)
    files = request.get('textures') or {}
    slots = {}
    for binding in compose.get('textures', ()):
        dds = files.get(binding['name'])
        if not dds:
            raise ValueError(f"The texture {binding['name']} is not set. Choose a DDS file for it in the effect.")
        if not binding.get('role'):
            raise ValueError(f"The feature texture {binding['name']} declares no material texture role.")
        slots[int(binding['slot'])] = (binding['role'], Path(dds))
    manifest = create_custom_project(
        Path(request.get('project') or work / 'project'),
        request['package'],
        request.get('material_name') or f"{request['package']}/{design.get('name')}",
        family['material_type'],
        shaderset,
        constants,
        slots,
        state,
    )
    report['manifest'] = str(manifest)
    if request.get('pack'):
        packer = request.get('repak') or default_packer
        if not packer:
            raise ValueError('RePackage was not found. Set its path in Settings, then pack again.')
        pack_project(Path(manifest), Path(packer))
        rpaks = sorted(Path(manifest).parent.rglob('*.rpak'))
        report['rpak'] = str(rpaks[-1]) if rpaks else None

"""Original source-reflected lighting feature policy; no asset-name rules."""

from functools import cache
from hashlib import sha256
from pathlib import Path


def source_environment_reflection(report):
    """Keep cube reflection only when source pixel reflection proves a cube SRV.

    D3D reflected resource dimensions9/10 are cube/cube-array. A source pixel
    program without either cannot sample a cubemap. References reuse inspected
    standard permutations; disagreement requires a separate target profile.
    This does not disable direct-light specular or infer anything from names.
    """
    uses = set()
    for stage in report['stages']:
        if stage['stage'] != 'pixel':
            continue
        for variant in stage['variants']:
            if variant['kind'] == 'standard':
                uses.add(any(row['kind'] == 2 and row['dimension'] in (9, 10) for row in variant['abi']['resources']))
    if len(uses) != 1:
        raise ValueError('Source pixel variants disagree on cube-resource use or have no inspected program.')
    return uses.pop()


def _direct_ambient_sh(text):
    """Recognize TF|2 rigid SH + visible sky, including instanced registers."""
    ops = [line.strip().split(None, 1) for line in text.splitlines() if line.strip()]
    pattern = 'dp3 add dp3 add dp3 add max dp3 sqrt mul dp3 max add mul_sat mad'.split()
    for i, op in enumerate(ops):
        if i < 14 or op[0] != 'mad' or 'cb2[16].xyzx' not in op[1]:
            continue
        block = ops[i - 14 : i + 1]
        if [row[0] for row in block] != pattern:
            continue
        args = [row[1].split(', ') for row in block]
        sh = args[6][0].split('.')[0]
        if (
            args[6][:2] != [sh + '.xyz', sh + '.xyzx']
            or args[6][2:] != ['l(0.000000', '0.000000', '0.000000', '0.000000)']
            or args[14][2:] != ['cb2[16].xyzx', sh + '.xyzx']
        ):
            continue
        # The three normal dot products feed the clamped RGB vector.
        # Sky visibility may reuse its W register, but cannot overwrite RGB.
        if all(
            args[k + 1][0] == sh + '.' + ch and args[k][0] in args[k + 1][1:] and args[k][1] == args[10][1]
            for k, ch in zip((0, 2, 4), 'xyz')
        ):
            return all(row[0].split('.')[0] != sh or row[0] == sh + '.w' for row in args[7:14])
    return False


def source_pixel_lighting(source, *, rigid=False):
    # Many materials share a shader, so the answer is kept with the shader's own bytes and this code as its key.
    from batch_work_cache import cached_bytes

    path = Path(source)
    raw = path.read_bytes()
    key = {'shader': sha256(raw).hexdigest(), 'rigid': bool(rigid), 'code': _code_identity()}
    made = cached_bytes('lighting', key, lambda: _read_pixel_lighting(path, raw, rigid), remember=True)
    return made[:1] == b'1', made[1:]


@cache
def _code_identity():
    import rut_paths
    from code_version import code_version

    folder = Path(__file__).parent
    files = [folder / name for name in ('../disassemble_material_shaders.py', 'convert_reflection.py')]
    return code_version([(__file__, '_read_pixel_lighting')], files, rut_paths.WORKSPACE / 'cache/code-versions')


def _read_pixel_lighting(path, raw, rigid):
    # These entrypoints already admit only TF2 source shader ABI contracts.
    # Read the actual executable program, not a model/material name or GUID.
    from convert_reflection import inspect
    from disassemble_material_shaders import disassemble

    observed = set()
    direct_sh = rigid
    for stage in inspect(path)['stages']:
        if stage['stage'] != 'pixel':
            continue
        for entry in stage['entries']:
            if entry['kind'] == 'standard':
                text = disassemble(raw[entry['file_offset'] : entry['file_offset'] + entry['bytes']])
                observed.add('l(0.125000)' in text)
                direct_sh = direct_sh and _direct_ambient_sh(text)
    if len(observed) != 1:
        raise ValueError('Source pixel variants disagree on TF2 direct BRDF policy')
    return (b'1' if observed.pop() else b'0') + (
        b'#define RESOURCE_TF2_DIRECT_AMBIENT_SH 1\n' if direct_sh else b''
    )


def source_titanfall_brdf(source):
    return source_pixel_lighting(source)[0]


def source_lighting_flags(source, *, rigid=False):
    brdf, ambient = source_pixel_lighting(source, rigid=rigid)
    from shader_abi import inspect_shader_abi

    return (
        (
            b''
            if source_environment_reflection(inspect_shader_abi(source))
            else b'#define RESOURCE_COLOR_NO_ENVIRONMENT 1\n'
        )
        + (b'#define RESOURCE_TF2_UBER_BRDF 1\n' if brdf else b'')
        + ambient
    )

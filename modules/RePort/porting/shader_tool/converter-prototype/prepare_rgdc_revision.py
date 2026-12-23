"""Compile reviewed rigid shader replacements without copying texture/model data."""

import json
import shutil
import sys
from hashlib import sha256
from pathlib import Path

from import_float_rgdc import HERE, compile_float_vertex, float_wrapper, depth_wrapper
from import_opaque_fix import select_fix_layout, SEVEN_MAP
from import_compatible_fix import compatible_fix_profile, KIND_FLAGS, PROFILES, SLOTS
from source_lighting_features import source_environment_reflection, source_pixel_lighting
from import_compatible_wld import layered_vertex_tint
from import_translucent_skn import translucent_profile, EPG
from skn_translucent_shader import compile_translucent_pixel
from import_cut_color_skn import (
    float_cut_profile,
    write_float_cut_wrapper,
    VERTEX_ALPHA_CUT,
    FIX_VERTEX_ALPHA_CUT,
    FIX_VERTEX_ALPHA_CAVITY_CUT,
)
from sknp_instancing import compile_variant
from windows_shader_compiler import compile_hlsl
from shader_abi import inspect_shader_abi

sys.path.insert(0, str(HERE.parents[1]))
from port_packages import asset_path_guid


def source_profile(original):
    kind = compatible_fix_profile(original)
    if kind:
        return 'compatible-' + kind.replace('_', '-')
    if float_cut_profile(original, allow_state_bit2=True) is not None:
        return 'verified-cut'
    if select_fix_layout(original) is not None:
        return 'verified-opaque'
    if translucent_profile(original) is not None:
        return 'verified-translucent'
    return None


def plan(request):
    rows = []
    for family in request['families']:
        raw = Path(family['source_json']).read_bytes()
        original = json.loads(raw)
        profile = source_profile(original)
        rows.append(
            dict(
                primary_route=family['primary_route'],
                profile=profile,
                source_json_sha256=sha256(raw).hexdigest(),
                source_shader=original.get('shaderSet'),
                cutout=profile in ('verified-cut', 'compatible-flow-cut'),
            )
        )
    return dict(
        schema='resource-rgdc-instance-revision-plan-v1',
        families=rows,
        complete=all(row['profile'] for row in rows),
        conversion_performed=False,
    )


def revision_lighting_flags(flags, profile, source_abi):
    """Keep the original direct-light response when recompiling a lit RGDC pass."""
    if profile not in ('verified-opaque', 'verified-cut', 'compatible-detail-normal', 'compatible-layered'):
        return flags, 'profile'
    # Older revision requests may carry only the ABI after export cleanup.
    # Preserve their previous profile without trusting a stale shader path.
    shader = Path(source_abi.get('source') or '')
    if not shader.is_file() or not source_abi.get('source_sha256'):
        return flags, 'unverified-source-unavailable'
    if sha256(shader.read_bytes()).hexdigest() != source_abi['source_sha256']:
        return flags, 'unverified-source-mismatch'
    brdf, ambient = source_pixel_lighting(shader, rigid=True)
    flags += ambient
    if b'RESOURCE_TF2_UBER_BRDF' in flags:
        return flags, 'layout'
    if brdf:
        flags += b'#define RESOURCE_TF2_UBER_BRDF 1\n'
        return flags, 'source-tf2-uber'
    return flags, 'source-default'


def prepare(request):
    output = Path(request['output']).resolve()
    source = Path(request['assets_dir']).resolve()
    isolation_path = Path(request['isolation_receipt']).resolve()
    receipt_bytes = isolation_path.read_bytes()
    isolation = json.loads(receipt_bytes)
    # Revision history may retain two private generations of an old shader.
    # Only requested identities need a unique route; unused historic shader
    # aliases must not prevent replacing an unambiguous material/texture graph.
    identities, ambiguous = {}, set()
    for row in isolation['identities']:
        key = row['source_name'].lower()
        if key in identities:
            ambiguous.add(key)
        else:
            identities[key] = row
    for key in ambiguous:
        del identities[key]
    # GUID lookups resolve to the first unambiguous identity, as a linear scan did.
    by_guid = {}
    for row in identities.values():
        by_guid.setdefault(int(row['source_guid'], 16), row)
    families = request['families']
    scope = request.get('material_scope', 'all')
    if scope not in ('all', 'cutout'):
        raise ValueError('Unknown rigid revision material scope')
    if scope == 'cutout':
        # Select by the admitted source shader contract, never by a material,
        # model or map filename. Keep each primary's declared companion graph.
        families = [
            family
            for family in families
            if source_profile(json.loads(Path(family['source_json']).read_bytes()))
            in ('verified-cut', 'compatible-flow-cut')
        ]
    if not families:
        raise ValueError('Rigid revision request selects no material families')
    output.mkdir(parents=True, exist_ok=False)
    assets = output / 'assets'
    entries, replacements = {}, []

    def relative(route):
        path = Path(route)
        if path.is_absolute() or path.drive or '..' in path.parts or '\\' in route or ':' in route:
            raise ValueError('Unsafe asset route')
        return route

    def reference(value):
        if not isinstance(value, str):
            raise ValueError('Expected a typed GUID/route reference')
        if value.lower() in ('0x0', '0x0000000000000000'):
            return value
        key = value.lower()
        if key in ambiguous:
            raise ValueError('Requested reference has ambiguous isolation generations: ' + value)
        found = identities.get(key)
        if found is None:
            found = by_guid.get(int(key, 16) if key.startswith('0x') else asset_path_guid(key))
        if found is None:
            raise ValueError('Reference is absent from pinned isolation receipt: ' + value)
        return '0x' + found['private_guid']

    def stage(wrapper):
        abi = inspect_shader_abi(wrapper)
        vertex_stage = next(s for s in abi['stages'] if s['stage'] == 'vertex')
        variants = [
            v for v in vertex_stage['variants'] if v['kind'] == 'standard' and int(v['input_flags'][0], 16) & 0x40
        ]
        if not variants or any(
            not any(r['first'] == 61 and r['name'] == 'instanceModels' for r in v['abi']['resources'])
            or not any(
                s['semantic'] == 'COLOR' and s['index'] == 1 and s['component_type'] == 1 for s in v['abi']['inputs']
            )
            for v in variants
        ):
            raise ValueError('Replacement lacks independently reflected t61/COLOR1 instancing')
        guid = wrapper.stem.removeprefix('0x')
        route = 'shaderset/0x' + guid.upper() + '.rpak'
        destination = (assets / route).with_suffix('.msw')
        destination.parent.mkdir(parents=True, exist_ok=True)
        if route not in entries:
            shutil.copyfile(wrapper, destination)
            destination.with_suffix('.abi.json').write_text(json.dumps(abi, indent=2), encoding="utf-8")
            entries[route] = {'_type': 'shds', '_path': route, '$guid': '0x' + guid}
        return '0x' + guid

    for index, family in enumerate(families):
        root = relative(family['primary_route'].lower())
        if root not in identities or identities[root]['type'] != 'matl':
            raise ValueError('Primary material has no exact isolation identity')
        primary = json.loads((source / root).with_suffix('.json').read_bytes())
        profile = family['profile']
        source_json = Path(family['source_json'])
        source_json_bytes = source_json.read_bytes()
        source_json_sha256 = sha256(source_json_bytes).hexdigest()
        original = json.loads(source_json_bytes)
        if original.get('name') != family['source_material']:
            raise ValueError('Source material identity differs')
        if profile == 'auto':
            profile = source_profile(original)
            if profile is None:
                raise ValueError('No verified existing rigid converter profile for ' + root)
        if profile.startswith('compatible-'):
            kind = profile.removeprefix('compatible-').replace('-', '_')
            if compatible_fix_profile(original) != kind:
                raise ValueError('Explicit compatible profile differs from source contract')
            if kind == 'fade':
                flags = (
                    b'#define RESOURCE_FIX_SIMPLE_FADE 1\n#define RESOURCE_FIX_EDGE 1\n'
                    b'#define RESOURCE_FIX_FLOATPOS 1\n'
                )
                vertex_color, pixel_count = True, 1
            else:
                flags = b'#define RESOURCE_COMPATIBLE_MODEL 1\n' + KIND_FLAGS[kind]
                vertex_color = kind == 'layered'
                if vertex_color and layered_vertex_tint(json.loads(Path(family['source_abi']).read_bytes())):
                    flags += b'#define RESOURCE_VERTEX_COLOR_TINT 1\n'
                pixel_count = max(int(SLOTS[slot]) for slot in PROFILES[kind]) + 1
        elif profile == 'verified-cut':
            layout = float_cut_profile(original, allow_state_bit2=True)
            if layout is None:
                raise ValueError('Source does not match an admitted rigid cutout layout')
            flags = layout.flags
            vertex_color, pixel_count = layout.vertex_color, layout.pixel_count
        elif profile == 'verified-opaque':
            layout = select_fix_layout(original)
            if layout is None:
                raise ValueError('Source does not match an admitted rigid opaque layout')
            flags = layout.preamble
            vertex_color, pixel_count = layout.vertex_color, layout.pixel_count
        elif profile == 'verified-translucent':
            layout = translucent_profile(original)
            if layout is None:
                raise ValueError('Source has no admitted translucent layout')
            vertex_color, pixel_count = layout.vertex_alpha or layout.vertex_tint, layout.pixel_count
            options = dict(
                opacity_map=layout.opacity_map,
                ao='11' in layout.slots,
                cavity='12' in layout.slots,
                emissive='4' in layout.slots,
                feedback=layout is not EPG,
                additive=layout.additive,
                vertex_alpha=layout.vertex_alpha,
                alpha_discard=layout.alpha_discard,
                premultiplied=layout.premultiplied,
                vertex_tint=layout.vertex_tint,
                entity_fade=layout.entity_fade,
            )
        else:
            raise ValueError('Unreviewed rigid revision profile')
        if family.get('normal_tangent_profile', 'packed') == 'float32' and (
            profile != 'verified-opaque' or layout is not SEVEN_MAP
        ):
            raise ValueError('Float TBN requires the measured seven-map opaque source contract')
        source_abi_bytes = Path(family['source_abi']).read_bytes()
        source_abi = json.loads(source_abi_bytes)
        environment = source_environment_reflection(source_abi)
        brdf_policy = 'profile'
        if profile != 'verified-translucent':
            flags, brdf_policy = revision_lighting_flags(flags, profile, source_abi)
        scratch = output / ('compile_' + str(index))
        scratch.mkdir()
        cache = {}

        def color(clipped):
            # Source cutout shaders discard in every color permutation, including
            # depth-equal companions; depth equality does not replace coverage.
            clipped = clipped or profile == 'verified-cut'
            key = ('color', clipped)
            if key not in cache:
                selected = flags if profile != 'verified-translucent' else b''
                if not environment:
                    selected += b'#define RESOURCE_COLOR_NO_ENVIRONMENT 1\n'
                if profile == 'verified-cut' and clipped:
                    selected += (
                        b'#define RESOURCE_COLOR_VERTEX_ALPHA_CUT 1\n'
                        if layout in (VERTEX_ALPHA_CUT, FIX_VERTEX_ALPHA_CUT, FIX_VERTEX_ALPHA_CAVITY_CUT)
                        else (
                            b'#define RESOURCE_COLOR_OPACITY_CUT 1\n'
                            if '7' in layout.roles
                            else b'#define RESOURCE_COLOR_ALBEDO_CUT 1\n'
                        )
                    )
                fade = profile == 'compatible-fade'
                ps = HERE / ('rigid-unlit-distortion-ps.hlsl' if fade else 'rigid-color-validation/rigid-color-ps.hlsl')
                vp = HERE / 'rigid-unlit-distortion-vs.hlsl'
                pixel = (
                    compile_translucent_pixel(**options)
                    if profile == 'verified-translucent'
                    else compile_hlsl(ps, 'ps_5_0', preamble=selected)
                )
                ipixel = (
                    compile_translucent_pixel(instanced=True, **options)
                    if profile == 'verified-translucent'
                    else (
                        compile_hlsl(ps, 'ps_5_0', preamble=selected + b'#define RESOURCE_FIX_INSTANCED 1\n')
                        if fade
                        else compile_variant(ps, 'ps_5_0', preamble=selected)
                    )
                )
                normal_profile = family.get('normal_tangent_profile', 'packed')
                vertex = (
                    compile_hlsl(vp, 'vs_5_0', preamble=selected)
                    if fade
                    else compile_float_vertex(scratch, vertex_color=vertex_color, normal_tangent_profile=normal_profile)
                )
                ivertex = (
                    compile_hlsl(vp, 'vs_5_0', preamble=selected + b'#define RESOURCE_FIX_INSTANCED 1\n')
                    if fade
                    else compile_float_vertex(
                        scratch, vertex_color=vertex_color, instanced=True, normal_tangent_profile=normal_profile
                    )
                )
                wrapper = float_wrapper(
                    scratch,
                    pixel,
                    vertex,
                    pixel_count,
                    instanced_pixel=ipixel,
                    instanced_vertex=ivertex,
                    blended=fade or profile == 'verified-translucent',
                    pixel_flags=0x4034002000D01 if vertex_color else 0x4030002000D01,
                    vertex_flags=(0x02000901 if normal_profile == 'float32' else 0x02000201)
                    | (0x10 if vertex_color else 0),
                )
                cache[key] = stage(wrapper)
            return cache[key]

        def depth(vsm):
            key = ('depth', vsm)
            if key not in cache:
                if profile == 'verified-opaque' or (
                    profile.startswith('compatible-') and profile != 'compatible-flow-cut'
                ):
                    wrapper = depth_wrapper(scratch / ('opaque_depth_' + str(vsm)), vsm)
                elif profile == 'verified-cut':
                    wrapper = write_float_cut_wrapper(
                        scratch,
                        masked='7' in layout.roles,
                        vsm=vsm,
                        vertex_alpha=layout in (VERTEX_ALPHA_CUT, FIX_VERTEX_ALPHA_CUT, FIX_VERTEX_ALPHA_CAVITY_CUT),
                        alpha_threshold_literal=family.get('diagnostic_depth_alpha_threshold'),
                    )
                else:
                    defines = b'#define RESOURCE_DEPTH_FLOW 1\n#define RESOURCE_DEPTH_MASK 1\n'
                    if vsm:
                        defines += b'#define RESOURCE_VSM 1\n'
                    vs = HERE / 'rigid-float-depth-vs.hlsl'
                    wrapper = float_wrapper(
                        scratch,
                        compile_hlsl(HERE / 'skinned-cut-depth-ps.hlsl', 'ps_5_0', preamble=defines),
                        compile_hlsl(vs, 'vs_5_0', preamble=defines + b'#define RESOURCE_DEPTH_CUT 1\n'),
                        10,
                        samplers=3,
                        instanced_vertex=compile_variant(
                            vs, 'vs_5_0', preamble=defines + b'#define RESOURCE_DEPTH_CUT 1\n'
                        ),
                        cut_depth=True,
                        vsm=vsm,
                        pixel_flags=0x30002000000 if vsm else 0x02000000,
                        vertex_flags=0x02000001,
                    )
                cache[key] = stage(wrapper)
            return cache[key]

        # Isolation deliberately replaces semantic filenames with private GUID
        # names. Pass behavior comes from the primary material's links, never
        # from a suffix in the resulting path.
        pass_roles = {root: ('color', primary['depthStencilFlags'] != '0x5')}
        for field in (
            '$depthShadowMaterial',
            '$depthPrepassMaterial',
            '$depthVSMMaterial',
            '$depthShadowTightMaterial',
            '$colpassMaterial',
        ):
            route = primary.get(field, '0x0')
            if route.lower() not in ('0x0', '0x0000000000000000'):
                route = route.lower()
                role = ('color', False) if field == '$colpassMaterial' else ('depth', field == '$depthVSMMaterial')
                if route in pass_roles and pass_roles[route] != role:
                    raise ValueError('One material is referenced by incompatible pass roles')
                pass_roles[route] = role
        if len(pass_roles) > 6:
            raise ValueError('Material pass graph is ambiguous or outside profile')
        for route, (pass_kind, pass_option) in pass_roles.items():
            identity = identities.get(relative(route))
            if identity is None or identity['type'] != 'matl':
                raise ValueError('Linked pass material has no exact isolation identity: ' + route)
            src = (source / route).with_suffix('.json')
            raw, uber = src.read_bytes(), src.with_suffix('.uber').read_bytes()
            data = json.loads(raw)
            if data.get('shaderType') != 'rgdc':
                raise ValueError('Revision material is outside RGDC profile')
            data['shaderSet'] = depth(pass_option) if pass_kind == 'depth' else color(pass_option)
            if pass_kind == 'depth' and profile in ('verified-cut', 'compatible-flow-cut'):
                data['samplers'] = '0x1D0300'
            data['name'] = identity['private_name'].removeprefix('material/').rsplit('_', 1)[0]
            for field in (
                '$depthShadowMaterial',
                '$depthPrepassMaterial',
                '$depthVSMMaterial',
                '$depthShadowTightMaterial',
                '$colpassMaterial',
                '$textureAnimation',
            ):
                if field in data:
                    data[field] = reference(data[field])
            data['$textures'] = {k: reference(v) for k, v in data.get('$textures', {}).items()}
            target_route = relative(identity['private_name'])
            if target_route in entries:
                raise ValueError('Explicit replacement material repeated')
            target = (assets / target_route).with_suffix('.json')
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(json.dumps(data, indent=2) + '\n', encoding="utf-8")
            target.with_suffix('.uber').write_bytes(uber)
            entries[target_route] = {'_type': 'matl', '_path': target_route, '$guid': '0x' + identity['private_guid']}
            replacements.append(
                dict(
                    guid=identity['private_guid'],
                    name=target_route,
                    type='matl',
                    source_profile=profile,
                    source_json_sha256=source_json_sha256,
                    source_abi_sha256=sha256(source_abi_bytes).hexdigest(),
                    source_environment_reflection=environment,
                    direct_lighting_policy=brdf_policy,
                    source_recipe_sha256=sha256(raw).hexdigest(),
                    source_uber_sha256=sha256(uber).hexdigest(),
                    replacement_recipe_sha256=sha256(target.read_bytes()).hexdigest(),
                    shader_set=data['shaderSet'],
                    pass_role=(
                        ('vsm' if pass_option else 'depth')
                        if pass_kind == 'depth'
                        else ('color-cut' if pass_option else 'color-equal')
                    ),
                )
            )
    manifest = dict(
        name=request['package'],
        version=8,
        keepDevOnly=True,
        assetsDir=str(assets),
        outputDir=str(output / 'output'),
        files=list(entries.values()),
    )
    (output / 'build.json').write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    result = dict(
        schema='resource-rgdc-shader-revision-input-v1',
        isolation_receipt=str(isolation_path),
        isolation_receipt_sha256=sha256(receipt_bytes).hexdigest(),
        replacements=replacements,
        manifest=str(output / 'build.json'),
        copied_texture_bytes=0,
        copied_model_bytes=0,
        runtime_visual_parity_checked=False,
    )
    (output / 'revision-input.json').write_text(json.dumps(result, indent=2), encoding="utf-8")
    return result

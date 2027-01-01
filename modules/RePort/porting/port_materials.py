"""Bounded legacy material parsing and explicit S3-compatible material routes.

The compatible UnlitTwoTexture route generates a S3 shader from supported
AnimatedTexture, TextureScroll and UniformNoise parameters and original artwork.
The generated stages bind artwork and atlas data directly from the source.
Temporal GPU noise and Respawn-specific layer composition remain approximations.
No game asset name or installation path is an editable/conversion allowlist.
"""

from pathlib import Path, PurePosixPath
from functools import lru_cache
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_job_log  # noqa: E402
from porting_core import material_route_key, vmt_texture_route
import hashlib
import json
import math
import re
import shutil
import struct
import tempfile
import rut_scratch
from vmt_recipe_registry import engine_texture, matches as recipe_matches

# MaterialDXState_t rasterizerFlags: bits 1-2 hold the D3D11_CULL_MODE (retail S3 materials: 0x6 back-culled
# walls and floors, 0x2 two-sided glass and grates); RASTERIZER_DEPTH_BIAS marks mesh-decal depth bias.
D3D11_CULL_NONE, D3D11_CULL_FRONT, D3D11_CULL_BACK = 1, 2, 3
RASTERIZER_CULL_SHIFT, RASTERIZER_CULL_MASK, RASTERIZER_DEPTH_BIAS = 1, 3, 0x10


def rasterizer_with_cull(flags, cull):
    return (flags & ~(RASTERIZER_CULL_MASK << RASTERIZER_CULL_SHIFT)) | (cull << RASTERIZER_CULL_SHIFT)


TEXTURE_KEYS = {
    '$basetexture',
    '$basetexture2',
    '$texture',
    '$texture2',
    '$bumpmap',
    '$bumpmap2',
    '$detail',
    '$ramptexture',
    '$normalmap',
    '$opacitymap',
    '$envmapmask',
    '$flowmap',
}
APPROXIMATION = (
    'A new shader is made for this material. AnimatedTexture and TextureScroll use the values and the textures of the source. '
    'UniformNoise flickers with a fixed random pattern, not with the same random numbers as in the source game.'
)


def _check(ok, message):
    if not ok:
        raise ValueError(message)


def _cancel(cancel):
    if cancel is not None and cancel.is_set():
        raise RuntimeError('Port cancelled.')


def _safe_name(value):
    raw = str(value).replace('\\', '/')
    _check(
        raw
        and not raw.startswith('/')
        and ':' not in raw
        and all(part not in {'', '.', '..'} for part in raw.split('/')),
        'Material output name must be a safe relative asset route.',
    )
    return raw


# One KeyValues token per match: skipped whitespace/comments, an unterminated block comment, a brace,
# a quoted string (possessive so an escaped quote can never close it) or a bare word.
_VMT_TOKEN = re.compile(r'(\s+|//[^\n]*\n?|/\*.*?\*/)|(/\*)|([{}])|"((?:\\"|[^"])*+)"|([^\s{}"]+)', re.S)


def _tokens(text):
    tokens = []
    i = 0
    end = len(text)
    match = _VMT_TOKEN.match
    while i < end:
        found = match(text, i)
        _check(found is not None, 'Unterminated VMT string.')
        skip, open_comment, brace, quoted, word = found.groups()
        _check(open_comment is None, 'Unterminated VMT comment.')
        if skip is None:
            tokens.append(brace or word if quoted is None else quoted.replace('\\"', '"'))
        i = found.end()
    return tokens


def parse_vmt(text):
    tokens = _tokens(text)
    at = 0
    _check(len(tokens) >= 3 and tokens[1] == '{', 'Expected one VMT shader block.')
    shader = tokens[0].casefold()
    at = 2

    pairs, parents = [], []
    while True:
        _check(at < len(tokens), 'Unterminated VMT block.')
        key = tokens[at]
        at += 1
        if key == '}':
            if not parents:
                break
            block = pairs
            name, pairs = parents.pop()
            pairs.append((name, block))
            continue
        _check(key not in '{}', 'Invalid VMT key.')
        _check(at < len(tokens), 'VMT key has no value.')
        value = tokens[at]
        at += 1
        if value == '{':
            parents.append((key.casefold(), pairs))
            pairs = []
            continue
        _check(value != '}', 'VMT key has no value.')
        pairs.append((key.casefold(), value))
    _check(at == len(tokens), 'Unexpected data after VMT block.')
    values = {}
    proxies = []
    other = []
    for key, value in pairs:
        if key == 'proxies':
            _check(isinstance(value, list), 'VMT Proxies must be a nested block.')
            for name, fields in value:
                _check(isinstance(fields, list), 'Each VMT proxy must be a block.')
                proxy = {}
                for field, setting in fields:
                    _check(isinstance(setting, str) and field not in proxy, 'Duplicate/nested proxy field.')
                    proxy[field] = setting
                proxies.append({'name': name, 'values': proxy})
        elif isinstance(value, list):
            other.append({'name': key, 'values': value})
        else:
            _check(key not in values or values[key] == value, 'Duplicate VMT key with conflicting values: ' + key)
            values[key] = value
    return {'shader': shader, 'values': values, 'proxies': proxies, 'other_blocks': other}


def vmt_references(text):
    """All actual top-level texture values; proxy variable names are not paths."""
    return _references(parse_vmt(text))


def _references(parsed):
    from port_vmt_surface_model import texture_references
    from vmt_recipe_registry import runtime_base_texture

    runtime_base = runtime_base_texture(parsed)
    named = [
        value
        for key, value in parsed['values'].items()
        if key in TEXTURE_KEYS and not (runtime_base and key == '$basetexture')
    ]
    return list(dict.fromkeys(named + texture_references(parsed)))


def vmt_material_references(text):
    """Top-level Patch/include references; no nested proxy fields."""
    parsed = parse_vmt(text)
    return [parsed['values']['include']] if parsed['values'].get('include') else []


def _profile(parsed, *, draw_family=None, vertex_color_stream=None, runtime_proxy_contract=None):
    from port_vmt_proxies import inspect_proxies

    parameters = inspect_proxies(
        parsed,
        draw_family=draw_family,
        vertex_color_stream=vertex_color_stream,
        runtime_proxy_contract=runtime_proxy_contract,
    )
    parameters['single_texture'] = bool(parsed.get('single_texture'))
    tint = parameters['tint']
    maximum = max(tint)
    return {
        'tint': tuple(v / maximum for v in tint) if maximum else (0.0, 0.0, 0.0),
        'texture': parsed['values']['$texture2'],
        'parameters': parameters,
    }


def material_texture_references(text, policy='compatible'):
    # Resolve declared inputs independently from the selected target draw path.
    return vmt_references(text)


def inspect_material(
    path,
    source_root=None,
    policy='compatible',
    *,
    draw_family=None,
    vertex_color_stream=None,
    runtime_proxy_contract=None,
):
    """Which converter takes this material. One it takes only without the inputs of the running game is read as declared."""
    from port_vmt_declared import declared

    try:
        parsed = parse_vmt(shown_text(path, source_root))
    except (OSError, ValueError, UnicodeError) as error:
        return {'supported': False, 'profile': None, 'notes': [], 'required_texture_refs': [], 'error': str(error)}
    context = {'draw_family': draw_family, 'vertex_color_stream': vertex_color_stream}
    result = _inspect_parsed(parsed, policy, runtime_proxy_contract=runtime_proxy_contract, **context)
    if result['supported'] or policy != 'compatible':
        return _follow_game(result, parsed)
    try:
        plain = declared(parsed)
    except (KeyError, ValueError):
        plain = None
    if plain:
        second = _inspect_parsed(plain[0], policy, runtime_proxy_contract=None, **context)
        if second['supported']:
            second['notes'] = [*second['notes'], *plain[1]]
            return _follow_game(second, parsed)
        if second['error'] != result['error']:
            result['error'] += ' As declared: ' + second['error']
    return result


def _follow_game(result, parsed):
    """Let a material of the two layer shader take the values that its proxies read from the running game."""
    from port_vmt_declared import UNCONNECTED
    from port_vmt_live import plan

    parameters = result.get('parameters') or {}
    # A material with a contract, or 1 that a client script shows, gets its values another way.
    if result['supported'] and 'layers' in parameters and not (result.get('runtime_proxy_contract') or 'weak_spot' in parameters):
        if live := plan(parsed):
            parameters['live'] = live
            result['notes'] = [*(n for n in result['notes'] if not n.startswith(UNCONNECTED)), 'These values follow the running game through the material plugin: '
                               + ', '.join(live['sinks']) + ' (' + ', '.join(live['inputs']) + ').']
    return result


# What a material can be made for, as the window says it.
USES = {
    'sknp': 'models with a skeleton',
    'rgdp': 'models without a skeleton',
    'rgdc': 'models without a skeleton that have full vertex colors',
    'rgdu': 'flat panels and marks',
}


def _live_inputs(parsed):
    """The runtime inputs that this material's own proxies and textures ask for, in the order to try them."""
    from port_vmt_bound_proxies import PROXY_NAMES
    from port_vmt_camera_monitor import CONTRACT as CAMERA, uses_camera_target
    from port_vmt_damage_arrow import CONTRACT as DAMAGE_ARROW, is_damage_arrow
    from port_vmt_projected import CONTRACT as PROJECTED, is_projected_candidate
    from port_vmt_vgui import SCRIPT_UV_CONTRACT

    names = {proxy['name'].casefold() for proxy in parsed['proxies']}
    found = [CAMERA] if uses_camera_target(parsed) else []
    found += [DAMAGE_ARROW] if is_damage_arrow(parsed) else []
    found += [PROJECTED] if is_projected_candidate(parsed) else []
    found += [SCRIPT_UV_CONTRACT] if 'scriptmodify' in names else []
    return found + [contract for contract, inputs in PROXY_NAMES.items() if inputs & names]


def subrect(path):
    """(material, x, y, width, height) that a Subrect cuts out of another material, or None for all other materials."""
    try:
        parsed = parse_vmt(Path(path).read_text(encoding='utf-8-sig'))
        if parsed['shader'] != 'subrect':
            return None
        values = parsed['values']
        place = [int(float(n)) for key in ('$pos', '$size') for n in values[key].split()]
        return (re.sub(r'[\\/]+', '/', values['$material']).casefold(), *place) if len(place) == 4 else None
    except (OSError, KeyError, ValueError, UnicodeError):
        return None


def shown_vmt(path, source_root=None):
    """The VMT that says what this one draws: the page beside it for a Subrect that shows all of the page, else itself."""
    cut = subrect(path)
    if not cut or cut[1:3] != (0, 0):
        return Path(path)
    try:
        page = _source_file(path, cut[0], '.vmt', source_root)
        base = parse_vmt(page.read_text(encoding='utf-8-sig'))['values']['$basetexture']
    except (OSError, KeyError, ValueError, UnicodeError):
        return Path(path)
    try:
        size = _vtf_size(_source_file(path, base, '.vtf', source_root))
    except (OSError, ValueError):
        return page  # Its image is still in a package. The conversion comes back here with it.
    return page if size == cut[3:] else Path(path)


def beside(path, material):
    """The VMT of this name in the source files that this VMT is part of, or None."""
    try:
        return _source_file(path, material, '.vmt')
    except ValueError:
        return None


def mark_note(path):
    """What the port of a mark cannot hold: the game finds no value of its own in a material from a package."""
    try:
        values = parse_vmt(Path(path).read_text(encoding='utf-8-sig'))['values']
        scale, change = (float(values.get(key, 0)) for key in ('$decalscale', '$decalscalevariation'))
    except (OSError, ValueError, UnicodeError):
        return ''
    if not scale:
        return ''
    return (f'Its size as a mark (scale {scale:g}' + (f', changing by {change:g}' if change else '')
            + ') is no part of a Season 3 material. Set it where the mark is placed.')


def _vtf_size(path):
    with open(path, 'rb') as file:
        return struct.unpack_from('<HH', file.read(20), 16)


def shown_text(path, source_root=None, errors='strict'):
    """The text of the VMT that says what this one draws."""
    return shown_vmt(path, source_root).read_text(encoding='utf-8-sig', errors=errors)


def inspect_material_use(path, source_root=None, policy='compatible', *, owned=True, **context):
    """inspect_material() for a port that does not say what draws the material or which live inputs it has.

    The material is tried as given first. Without an owner (owned=False) it is then tried for each kind of geometry that a
    converter writes, and last with the live inputs that it names itself.
    """
    shown = shown_vmt(path, source_root)
    if shown != Path(path):
        for family in () if owned else ('rgdu', 'rgdp'):  # A Subrect is a mark, and a mark has no skeleton.
            result = inspect_material(shown, source_root, policy, **{**context, 'draw_family': family})
            if result['supported']:
                result = _for_use(result, family, owned)
                break
        else:
            result = inspect_material_use(shown, source_root, policy, owned=owned, **context)
        result['notes'] = [f'It shows all of {shown.name}, whose image it takes.', *filter(None, [mark_note(path)]), *result['notes']]
        return result
    result = inspect_material(path, source_root, policy, **context)
    if result['supported'] or policy != 'compatible' or context.get('runtime_proxy_contract') or 'parsed' not in result:
        return result
    given = context.get('draw_family')
    families = [given]
    if not owned:
        families = list(USES)
        parts = [part.casefold() for part in Path(path).parts]
        if 'materials' in parts and 'vgui' in parts[parts.index('materials') + 1:][:1]:
            families.sort(key='rgdu'.__ne__)  # The game looks up the materials of its panels below materials/vgui.
    live = _live_inputs(result['parsed'])
    for family in families:
        for contract in (None, *live) if family == 'rgdu' else (None,):
            if (family, contract) == (given, None):
                continue
            found = inspect_material(path, source_root, policy, **{**context, 'draw_family': family, 'runtime_proxy_contract': contract})
            if found['supported']:
                return _for_use(found, family, owned)
    for contract in live:
        found = inspect_material(path, source_root, policy, **{**context, 'runtime_proxy_contract': contract})
        if found['supported']:
            return _for_use(found, given, owned)
    return result


def _for_use(found, family, owned):
    found['draw_family'] = found.get('draw_family') or family or 'sknp'
    notes = []
    if not owned:
        notes.append(f'No added file uses this material, so it is made for {USES[found["draw_family"]]}. '
                     'For another use, add the model that uses it.')
    if found.get('runtime_proxy_contract'):
        notes.append('Some of its values come from the running game. It is drawn only while they are sent to it.')
    found['notes'] = [*notes, *found['notes']]
    return found


def _inspect_parsed(parsed, policy, *, draw_family, vertex_color_stream, runtime_proxy_contract):
    result = {'supported': False, 'profile': None, 'notes': [], 'required_texture_refs': [], 'parsed': parsed}
    try:
        # Basic uses one layer, while the shared proxy compiler already owns
        # scrolling, vertex modulation, additive blending and distance fade.
        if parsed['values'].get('$basetexture') and recipe_matches('basic-as-unlittwotexture', parsed):
            from vmt_recipe_registry import recipe

            rewrite = recipe('basic-as-unlittwotexture')['rewrite']
            parsed = dict(
                parsed,
                shader=rewrite['shader'],
                **rewrite.get('flags', {}),
                values=dict(
                    parsed['values'], **{target: parsed['values'][source] for target, source in rewrite['copy'].items()}
                ),
            )
            result['parsed'] = parsed
        from port_vmt_camera_monitor import CONTRACT, inspect_camera_monitor, uses_camera_target

        if uses_camera_target(parsed):
            _check(
                runtime_proxy_contract == CONTRACT and draw_family in {None, 'sknp'},
                'This screen shows a live camera image, which only a model with a skeleton can have here.',
            )
            _check(policy == 'compatible', 'Strict material policy requires exact native camera rendering.')
            parameters = inspect_camera_monitor(parsed)
            result.update(
                supported=True,
                profile='sknp-camera-monitor',
                draw_family='sknp',
                runtime_proxy_contract=CONTRACT,
                parameters=parameters,
                notes=parameters['warnings'],
                required_texture_refs=[parsed['values']['$texture2']],
            )
            return result
        if runtime_proxy_contract == 'rgdu-projected-impact-v1':
            from port_vmt_projected import COMPOSITION_NOTE, PROFILE, WARNING, inspect_projected, is_projected_candidate

            if is_projected_candidate(parsed):
                _check(draw_family in {None, 'rgdu'}, 'An impact mark is projected onto surfaces and cannot be the material of a model.')
                _check(policy == 'compatible', 'Strict material policy requires original projected pixel equivalence.')
                parameters = inspect_projected(parsed)
                result.update(
                    supported=True,
                    profile=PROFILE,
                    draw_family='rgdu',
                    parameters=parameters,
                    runtime_proxy_contract=runtime_proxy_contract,
                    notes=[WARNING, COMPOSITION_NOTE],
                    required_texture_refs=_references(parsed),
                )
                return result
        from port_vmt_damage_arrow import CONTRACT as damage_arrow_contract, inspect_damage_arrow, is_damage_arrow

        if is_damage_arrow(parsed):
            _check(
                runtime_proxy_contract == damage_arrow_contract,
                'The color and opacity of this material come from the running game.',
            )
            _check(draw_family in {None, 'sknp'}, 'The damage arrow is converted only for a model with a skeleton.')
            _check(policy == 'compatible', 'Strict material policy requires native damage arrow pixel behavior.')
            parameters, binding = inspect_damage_arrow(parsed)
            result.update(
                supported=True,
                profile='skinned-damage-arrow-proxy',
                draw_family='sknp',
                runtime_proxy_contract=damage_arrow_contract,
                runtime_input_binding=binding,
                notes=parameters['warnings'],
                parameters=parameters,
                required_texture_refs=_references(parsed),
            )
            return result
        from port_vmt_bound_proxies import PROXY_NAMES, RUNTIME_NOTE, inspect_bound_proxies

        binding_names = PROXY_NAMES.get(runtime_proxy_contract, set().union(*PROXY_NAMES.values()))
        if runtime_proxy_contract and any(p['name'].casefold() in binding_names for p in parsed['proxies']):
            from dataclasses import asdict

            _check(runtime_proxy_contract in PROXY_NAMES, 'Unknown runtime proxy contract.')
            _check(draw_family in {None, 'sknp'}, 'Values from the running game reach only a model with a skeleton.')
            _check(policy == 'compatible', 'Strict material policy requires the native source pixel behavior.')
            _check(recipe_matches('bound-proxies', parsed), 'Values from the running game reach only an UnlitTwoTexture material.')
            parameters, binding = inspect_bound_proxies(parsed, runtime_proxy_contract)
            profile = (
                'skinned-mesh-decal-proxy' if parameters.get('bound_lstar_heat') else 'generated-vmt-proxy-hologram'
            )
            result.update(
                supported=True,
                profile=profile,
                draw_family='sknp',
                runtime_proxy_contract=runtime_proxy_contract,
                runtime_input_binding=asdict(binding),
                notes=[RUNTIME_NOTE, APPROXIMATION] + parameters['warnings'],
                parameters=parameters,
                required_texture_refs=_references(parsed),
            )
            return result
        from port_vmt_surface_model import PROFILE as LIT_SURFACE, SHADERS as LIT_SHADERS, inspect_surface

        from port_vmt_vgui import is_panel_image

        if draw_family == 'rgdu' and (is_panel_image(parsed) or parsed['shader'] not in LIT_SHADERS):
            from port_vmt_vgui import APPROXIMATION as VGUI_APPROXIMATION, IMAGE_NOTE, SCRIPT_UV_CONTRACT, inspect_vgui, is_additive

            _check(policy == 'compatible', 'Strict material policy requires original VGUI composite pixel equivalence.')
            parameters = inspect_vgui(parsed, runtime_proxy_contract=runtime_proxy_contract)
            result.update(
                supported=True,
                profile='rgdu-vgui-two-layer',
                parameters=parameters,
                draw_family=draw_family,
                notes=[IMAGE_NOTE if is_panel_image(parsed) else VGUI_APPROXIMATION],
                required_texture_refs=_references(parsed),
                template='vgui/damageindicator_3d' if is_additive(parsed) else 'vgui/btn_bg_over',
            )
            if isinstance(parameters, dict) and parameters.get('SCRIPT_UV'):
                result['runtime_proxy_contract'] = SCRIPT_UV_CONTRACT
            return result
        if parsed['shader'] in LIT_SHADERS:
            _check(policy == 'compatible', 'Strict material policy requires the original lit pixel behavior.')
            _check(draw_family in {None, 'sknp', 'rgdp', 'rgdc'}, 'A lit material needs a model here, not a flat panel.')
            surface = inspect_surface(parsed)
            result.update(
                supported=True,
                profile=LIT_SURFACE,
                notes=surface['warnings'],
                draw_family=draw_family or 'sknp',
                required_texture_refs=list(surface['maps'].values()),
            )
            return result
        if parsed['shader'] == 'basic':
            from port_vmt_basic_model import inspect_basic

            basic = inspect_basic(parsed, policy)
            scrolling = 'scroll' in basic
            if scrolling:
                _check(draw_family in (None, 'sknp'), 'Translucent Basic scrolling requires a skinned model.')
            result.update(
                supported=True,
                profile='basic-translucent-model-scroll' if scrolling else 'basic-opaque-model-defaults',
                notes=basic['warnings'],
                draw_family=draw_family or 'sknp',
                required_texture_refs=_references(parsed),
            )
            return result
        if draw_family == 'wldu':
            from port_vmt_world_grid import WARNING, inspect_world_grid

            _check(policy == 'compatible', 'Strict material policy needs native world pixel equivalence.')
            parameters = inspect_world_grid(parsed)
            result.update(
                supported=True,
                profile='wldu-unlit-grid',
                parameters=parameters,
                draw_family=draw_family,
                notes=[WARNING],
                required_texture_refs=_references(parsed),
            )
            return result
        if recipe_matches('opaque-rigid-two-layer', parsed, draw_family=draw_family):
            from port_vmt_opaque_model import inspect_opaque

            _check(policy == 'compatible', 'Strict material policy rejects the compatible opaque layer shader.')
            parameters = inspect_opaque(parsed, runtime_proxy_contract=runtime_proxy_contract)
            result.update(
                supported=True,
                profile='opaque-rigid-two-layer',
                parameters=parameters,
                draw_family=draw_family,
                notes=[f'Opaque two-layer shader for {draw_family.upper()} rigid draws.'],
                required_texture_refs=_references(parsed),
            )
            if parameters.get('bound_sonar_input'):
                _check(draw_family == 'rgdp', 'The sonar binding requires packed rigid geometry.')
                result['runtime_proxy_contract'] = runtime_proxy_contract
                result['notes'].extend(parameters['warnings'])
            return result
        profile = _profile(
            parsed,
            draw_family=draw_family,
            vertex_color_stream=vertex_color_stream,
            runtime_proxy_contract=runtime_proxy_contract,
        )
        _check(policy == 'compatible', 'Strict material policy rejects the native hologram approximation.')
        parameters = profile['parameters']
        if parameters.get('opaque_znear'):
            result.update(
                supported=True,
                profile='opaque-skinned-znear-proxy',
                notes=parameters['warnings'],
                required_texture_refs=_references(parsed),
                parameters=parameters,
                draw_family=draw_family,
            )
            return result
        if parameters.get('skinned_mesh_decal'):
            _check(
                not parameters['unresolved_gameplay_proxies'],
                'Skinned mesh decal depends on unresolved gameplay material inputs.',
            )
            result.update(
                supported=True,
                profile='skinned-mesh-decal-proxy',
                notes=parameters['warnings'],
                required_texture_refs=_references(parsed),
                parameters=parameters,
                draw_family=draw_family,
            )
            return result
        if draw_family in {'rgdp', 'rgdc'}:
            # Reuse the existing float COLOR0 shader for the bounded additive
            # two-layer scrolling model profile. No gameplay callbacks or
            # additional view-dependent controls are admitted by this route.
            scrolling_float = (
                recipe_matches(
                    'additive-scroll-float',
                    parsed,
                    draw_family=draw_family,
                    vertex_color_stream=vertex_color_stream is True,
                )
                and parameters.get('additive')
                and parameters.get('vertex_alpha')
                and not parameters.get('unresolved_gameplay_proxies')
            )
            _check(
                parameters.get('screen_blend')
                or parameters.get('responsive_tsaa')
                or parameters.get('depth_edge')
                or parameters.get('godray')
                or parameters.get('rigid_fresnel')
                or parameters.get('mesh_decal_depth_bias')
                or scrolling_float
                or parameters.get('opaque')
                or (
                    parameters.get('additive') and not parameters.get('unresolved_gameplay_proxies')
                ),
                'Rigid translucent proxy conversion requires a verified screen, responsive TSAA, or vertex-tinted '
                'additive profile.',
            )
            _check(
                parameters.get('godray')
                or parameters.get('rigid_fresnel')
                or parameters.get('depth_edge')
                or not (parameters.get('fresnel') or parameters.get('secondary_fresnel')),
                'Rigid VMT proxy Fresnel needs a verified normal-bearing draw.',
            )
            result.update(
                supported=True,
                profile='translucent-rigid-vmt-proxy',
                notes=[APPROXIMATION] + parameters['warnings'],
                required_texture_refs=_references(parsed),
                parameters=parameters,
                draw_family=draw_family,
            )
            if scrolling_float:
                result['source_draw_profile'] = 'float-color-additive-texture-scroll'
            if parameters.get('heatsink_phase_input'):
                result['runtime_proxy_contract'] = runtime_proxy_contract
            return result
        result.update(
            supported=True,
            profile='generated-vmt-proxy-hologram',
            notes=[APPROXIMATION] + profile['parameters']['warnings'],
            required_texture_refs=_references(parsed),
            parsed=parsed,
            tint=list(profile['tint']),
            parameters=profile['parameters'],
        )
    except (OSError, ValueError, UnicodeError, OverflowError) as error:
        result['error'] = str(error)
    return result


def _texture_path(source, reference, source_root=None):
    return _source_file(source, reference, '.vtf', source_root)


def _source_file(source, reference, suffix, source_root=None):
    raw = reference.replace('\\', '/')
    path = PurePosixPath(raw)
    _check(raw and not path.is_absolute() and ':' not in raw and '..' not in path.parts, 'Unsafe VMT texture path.')
    relative = Path(*path.parts).with_suffix(suffix)
    roots = []
    if source_root:
        roots.append(Path(source_root).resolve())
    for parent in Path(source).resolve().parents:
        if parent.name.casefold() == 'materials':
            roots.append(parent.parent)
            break
    found = set()
    for root in roots:
        for candidate in (root / 'materials' / relative, root / relative):
            if candidate.is_file() and not candidate.is_symlink() and candidate.resolve().is_relative_to(root):
                found.add(candidate.resolve())
    _check(len(found) == 1, 'Secondary VMT texture is missing or ambiguous: ' + reference)
    return next(iter(found))


def missing_textures(source, source_root, chosen=()):
    """{what is missing: its file in a package} for the textures a VMT names that are not beside it.

    chosen: the texture files that are selected with it, in any folder.
    """
    missing = {}
    for reference in material_texture_references(shown_text(source, source_root, 'surrogateescape')):
        if reference.casefold().startswith('_rt_') or reference.casefold() == 'env_cubemap' or engine_texture(reference):
            continue
        try:
            _texture_path(source, reference, source_root)
        except ValueError:
            if (route := vmt_texture_route(reference)) not in chosen:
                missing[f'{Path(source).name}: missing texture {reference}'] = {'file': route}
    return missing


def _hash(path):
    digest = hashlib.sha256()
    with Path(path).open('rb') as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            digest.update(block)
    return digest.hexdigest()


def _report(target_packages, rsx_exe, cache_dir, emit=None, cancel=None):
    import port_packages

    packages = [Path(p).resolve(strict=True) for p in target_packages]
    _check(
        packages and all(p.suffix.casefold() == '.rpak' for p in packages),
        'Choose target S3 RPAKs for compatible materials.',
    )
    identity = [{'path': str(p), 'bytes': p.stat().st_size, 'mtime_ns': p.stat().st_mtime_ns} for p in packages]
    executable = Path(rsx_exe).resolve(strict=True)
    identity.append(
        {'reader': str(executable), 'bytes': executable.stat().st_size, 'mtime_ns': executable.stat().st_mtime_ns}
    )
    key = hashlib.sha256(json.dumps(identity, sort_keys=True).encode()).hexdigest()[:16]
    cache = Path(cache_dir).resolve() / key
    cache.mkdir(parents=True, exist_ok=True)
    report = cache / 'material-report.json'
    refresh = not report.is_file()
    if not refresh:
        cached = json.loads(report.read_text(encoding='utf-8-sig'))
        refresh = cached.get('schema') != 'resource-material-report-v1' or any(
            'texture_guids' not in row for row in cached.get('materials', [])
        )
    if refresh:
        with rut_scratch.TemporaryDirectory(prefix='rpt-mr-') as temporary:
            short = Path(temporary).resolve()
            _check(
                short.parent == Path(tempfile.gettempdir()).resolve() and short.name.startswith('rpt-mr-'),
                'Unexpected report workspace.',
            )
            port_packages.run_external(
                [str(Path(rsx_exe).resolve()), '-nogui', '--material-report', short / 'materials.json', *packages],
                short,
                short / 'material-report.log',
                emit=emit,
                cancel=cancel,
            )
            _check(
                (short / 'materials.json').is_file(),
                'This ReSource ReSearch build lacks material-report support; select the updated ReSource ReSearch.',
            )
            shutil.copy2(short / 'materials.json', report)
            shutil.copy2(short / 'material-report.log', cache / 'material-report.log')
    document = json.loads(report.read_text(encoding='utf-8-sig'))
    _check(
        document.get('schema') == 'resource-material-report-v1' and isinstance(document.get('materials'), list),
        'Invalid ReSource ReSearch target material report.',
    )
    _check(
        all('texture_guids' in row for row in document['materials']),
        'The selected ReSource ReSearch build lacks native texture identity reporting; choose the updated ReSource '
        'ReSearch.',
    )
    return document['materials'], packages, cache


def _template_export(row, packages, rsx_exe, cache, emit, cancel):
    import port_packages

    guid = int(str(row['guid']), 0)
    export = cache / f'export_{guid:016x}'
    if not export.exists():
        port_packages.extract_selection(rsx_exe, packages, guid, export, emit=emit, cancel=cancel)
    evidence = port_packages.load_source_evidence(export)
    matches = [
        Path(file) for file, meta in evidence.items() if meta['type'] == 'matl' and int(str(meta['guid']), 0) == guid
    ]
    _check(len(matches) == 1, 'Target material export did not provide one exact selected material.')
    return {
        'material_json': str(matches[0]),
        'assets_root': str(export),
        'source_guid': f'0x{guid:016X}',
        'material_metadata': row,
        'report_path': str(cache / 'material-report.json'),
    }


def _canonical_material(value):
    return material_route_key(value, ('.rpak', '.json', '.vmt'))


class NoCompatibleMaterial(ValueError):
    pass


def target_material_score(source, native, family):
    """Compare v12 and v15 semantic slots and render state before ranking extras."""
    from porting_core import shader_module

    rigid = shader_module('import_compatible_fix')
    slots = rigid.SLOTS
    number = rigid.number
    if native.get('shaderType') != family or source.get('shaderType') not in ('fix', 'skn'):
        return None
    if (source['shaderType'] == 'skn') != (family == 'sknp'):
        return None
    # The common model feature word changed between v12 and v15. Unknown
    # cross-version words cannot be compared as if they were the same bitset.
    features = number(source['features'])
    required = 0x1F5A92BD if features == 0x40D33E8F else features
    actual = number(native['features'])
    if (features != 0x40D33E8F and actual != features) or actual & required != required:
        return None
    for field in ('blendStateMask', 'depthStencilFlags', 'rasterizerFlags', 'glueFlags2'):
        if number(source[field]) != number(native[field]):
            return None
    flags, other = number(source['glueFlags']), number(native['glueFlags'])
    if other & flags != flags or (flags ^ other) & 0x93:
        return None
    blend = list(map(number, source['blendStates']))
    target = list(map(number, native['blendStates']))
    if len(blend) != 8 or len(target) != 8:
        return None
    if blend != target:
        trans = shader_module('import_translucent_skn')
        if blend == list(map(number, trans.SOURCE_BLEND)):
            if target[:3] + target[4:] != list(map(number, trans.TARGET_BLEND[:3] + trans.TARGET_BLEND[4:])) or target[
                3
            ] not in (0, 0xF0000000):
                return None
        elif blend == list(map(number, trans.SOURCE_ADDITIVE_BLEND)):
            if target != list(map(number, trans.TARGET_ADDITIVE_BLEND)):
                return None
        elif blend != [0xF0138004] * 3 + [0x138004] + [0] * 4 or target != [0xF0000000] * 8:
            return None
    if not source['$textures'].keys() <= slots.keys():
        return None
    needed = {slots[k] for k in source['$textures']}
    available = {k for k, v in native['$textures'].items() if v and v != '0x0'}
    if len(needed) != len(source['$textures']) or not needed <= available:
        return None
    roles = source.get('$textureTypes') or {}
    if not roles:
        # GUID-only exports omit textureTypes. Resolve roles through the
        # converter profiles, rejecting unknown or ambiguous slot semantics.
        known = rigid.BASE | {'4': 'emissiveTexture', '11': 'aoTexture'}
        for profile in rigid.PROFILES.values():
            known.update(profile)
        if not source['$textures'].keys() <= known.keys():
            return None
        roles = {k: known[k] for k in source['$textures']}
    target_roles = native.get('$textureTypes') or {}
    for k, role in roles.items():
        if target_roles and target_roles.get(slots.get(k)) != role:
            return None
    return (
        (actual ^ required).bit_count() + (other ^ flags).bit_count(),
        len(available - needed),
        int(bool(roles) and not target_roles),
    )


def logical_material_name(data):
    name = _canonical_material(data['name'])
    family = str(data.get('shaderType') or '').casefold()
    return name.removesuffix('_' + family) if family else name


def native_binding_match(source, row):
    """Match logical identity plus actual resource bindings across material versions."""
    if row.get('version') != 15 or source.get('version') != 12:
        return False
    family = row.get('shader_type')
    if not family or logical_material_name(source) != _canonical_material(row['name']).removesuffix('_' + family):
        return False
    textures = source.get('$textures')
    if not isinstance(textures, dict):
        return False
    try:
        lhs = {str(k): int(str(v), 0) for k, v in textures.items()}
        rhs = {str(k): int(str(v), 0) for k, v in row['texture_guids'].items()}
        if lhs != rhs or not all(0 < x < 1 << 64 for x in lhs.values()):
            return False
        if not source.get('shaderType'):
            return int(str(source['shaderSet']), 0) == int(str(row['shader_set']), 0)
        return bool(lhs) or row.get('uber_bytes') == 0
    except (ValueError, TypeError, KeyError, AttributeError):
        return False


def _target_index(rows):
    index = {}
    for row in rows:
        family = row.get('shader_type')
        if not family or row.get('version') != 15:
            continue
        name = _canonical_material(row['name']).removesuffix('_' + family)
        index.setdefault((family, name), []).append(row)
    return index


def prepare_templates(requests, report, rsx_exe, emit, cancel):
    """Index the report once and stage the union before ranking candidates."""
    import port_packages

    rows, packages, cache = report
    index = _target_index(rows)
    candidates = []
    for family, name in requests:
        candidates.extend(index.get((family, _canonical_material(name)), ()))
    selections = {}
    for row in candidates:
        guid = int(str(row['guid']), 0)
        export = cache / f'export_{guid:016x}'
        if not export.exists():
            selections[guid] = export
    if selections:
        port_packages.extract_template_graphs(rsx_exe, packages, selections, emit, cancel)
    return index


def find_compatible_material(
    original_name,
    target_packages,
    rsx_exe,
    cache_dir,
    emit=None,
    cancel=None,
    shader_type='sknp',
    *,
    source=None,
    report=None,
    index=None,
):
    """Match a native target by complete logical material name, never basename."""
    rows, packages, cache = report or _report(target_packages, rsx_exe, cache_dir, emit, cancel)
    if index is None:
        index = _target_index(rows)
    logical = logical_material_name(source) if source else _canonical_material(original_name)
    matches = (
        index.get((shader_type, logical), ())
        if shader_type
        else [row for (family, name), group in index.items() if name == logical for row in group]
    )
    if source and (not shader_type or not source.get('$textures') or source.get('shaderType') not in ('fix', 'skn')):
        exact = {int(str(row['guid']), 0): row for row in matches if native_binding_match(source, row)}
        if len(exact) == 1:
            return _template_export(next(iter(exact.values())), packages, rsx_exe, cache, emit, cancel)
        if not shader_type or source.get('shaderType') not in ('fix', 'skn'):
            raise NoCompatibleMaterial(f'{len(exact)} exact native binding matches for {logical}')
    if source is None:
        _check(len(matches) == 1, 'No unique compatible target material for ' + original_name)
        return _template_export(matches[0], packages, rsx_exe, cache, emit, cancel)
    ranked = []
    for row in matches:
        template = _template_export(row, packages, rsx_exe, cache, emit, cancel)
        native = json.loads(Path(template['material_json']).read_bytes())
        score = target_material_score(source, native, shader_type)
        if score is not None:
            ranked.append((score, row['name'].casefold(), int(str(row['guid']), 0), template))
    if not ranked:
        raise NoCompatibleMaterial(f'{len(matches)} named {shader_type} candidates, 0 compatible for {original_name}')
    return min(ranked, key=lambda entry: entry[:3])[-1]


@lru_cache(maxsize=1)
def _report_by_guid(path, size, modified):
    report = json.loads(path.read_text(encoding='utf-8-sig'))
    return {int(str(row['guid']), 0): row for row in report['materials']}


# What a Season 3 material can use, with the asset version of the game. txan holds the frames of an animated texture.
NATIVE_GRAPH_VERSIONS = {'matl': 15, 'txtr': 8, 'shds': 11, 'shdr': 12, 'txan': 1}


def _copy_native_graph(target_template, assets, exclude=(), cancel=None):
    """Copy proven native assets and retain GUID identity in exported JSON refs."""
    import port_packages

    template = Path(
        target_template['material_json'] if isinstance(target_template, dict) else target_template
    ).resolve()
    root = (
        Path(target_template['assets_root']).resolve()
        if isinstance(target_template, dict) and target_template.get('assets_root')
        else _export_root(template)
    )
    _check(root is not None, 'Native template needs hash-bound ReSource ReSearch export evidence.')
    evidence = port_packages.load_source_evidence(root)
    _check(
        str(template) in evidence and evidence[str(template)]['type'] == 'matl',
        'Native template has no source identity evidence.',
    )
    rows = {}
    if isinstance(target_template, dict):
        report_path = target_template.get('report_path')
        if report_path:
            path = Path(report_path)
            info = path.stat()
            index = _report_by_guid(path, info.st_size, info.st_mtime_ns)
            for meta in evidence.values():
                guid = int(str(meta['guid']), 0)
                if guid in index:
                    rows[guid] = index[guid]
        if target_template.get('material_metadata'):
            row = target_template['material_metadata']
            rows[int(str(row['guid']), 0)] = row
    entries = []
    # Native shaders may reserve handles for runtime resources absent from $textures.
    reservations = {}
    for raw, meta in evidence.items():
        if meta['type'] != 'shds':
            continue
        with Path(raw).open('rb') as stream:
            header = stream.read(37)
        _check(len(header) == 37 and header[:5] == b'MSW\x03\x01', 'Invalid target shader header.')
        reservations[int(str(meta['guid']), 0)] = sum(struct.unpack_from('<HH', header, 21))
    for raw, metadata in evidence.items():
        _cancel(cancel)
        file = Path(raw)
        relative = file.relative_to(root)
        guid = int(str(metadata['guid']), 0)
        if guid in exclude:
            continue
        wanted = NATIVE_GRAPH_VERSIONS.get(metadata['type'])
        _check(wanted is not None, f"The material uses an asset of the type {metadata['type']}, which has no place in a material.")
        _check(metadata['version'] == wanted, 'A native template dependency is not a matching S3 asset version.')
        target = assets / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(file, target)
        for ext in ('.uber', '.json'):
            companion = file.with_suffix(ext)
            if companion.is_file() and companion != file:
                other = assets / companion.relative_to(root)
                other.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(companion, other)
        if metadata['type'] == 'matl':
            native = json.loads(target.read_text(encoding='utf-8-sig'))
            _normalize_texture_guids(native, rows.get(guid, {}))
            required = reservations.get(int(str(native.get('shaderSet') or 0), 0), 0)
            if required > int(native.get('textureSlotCount') or 0):
                native['textureSlotCount'] = required
            target.write_text(json.dumps(native, indent=2) + '\n', encoding='utf-8')
        entries.append(
            {'_type': metadata['type'], '_path': relative.with_suffix('.rpak').as_posix(), '$guid': metadata['guid']}
        )
    return entries, evidence, rows


def _normalize_texture_guids(native, row):
    textures = native.get('$textures', {})
    if not textures:
        return
    proof = row.get('texture_guids', {})
    normalized = {}
    for slot, value in textures.items():
        if isinstance(value, str) and re.fullmatch(r'0x[0-9a-fA-F]{1,16}', value):
            normalized[slot] = value
            continue
        _check(
            slot in proof, 'ReSource ReSearch target material report lacks the texture GUID identity for slot ' + slot
        )
        guid = int(str(proof[slot]), 0)
        _check(0 <= guid <= 0xFFFFFFFFFFFFFFFF, 'Invalid reported target texture GUID.')
        normalized[slot] = f'0x{guid:016X}'
    native['$textures'] = normalized


def _write_build(destination, package_name, entries):
    import manifest_core

    build = {
        'name': package_name,
        'version': 8,
        'assetsDir': str(destination / 'assets'),
        'outputDir': str(destination / 'output'),
        'keepDevOnly': True,
        'streamFileMandatory': f'paks/Win64/{package_name}.starpak',
        'streamFileOptional': f'paks/Win64/{package_name}.opt.starpak',
        'files': sorted(entries, key=lambda entry: manifest_core.ORDER.get(entry['_type'], 999)),
    }
    manifest = destination / 'build.json'
    manifest.write_text(json.dumps(build, indent=2) + '\n', encoding='utf-8')
    return manifest


@rut_job_log.tracked('material')
def stage_target_material(target_template, destination, package_name, *, rename=None, emit=None, cancel=None):
    """Explicit compatible-policy target equivalent, with all exported deps. rename: the name it gets instead of its own."""
    destination = Path(destination).resolve()
    _check(not destination.exists(), 'Choose a fresh native material output directory.')
    (destination / 'assets').mkdir(parents=True)
    entries, evidence, rows = _copy_native_graph(target_template, destination / 'assets', cancel=cancel)
    template = Path(target_template['material_json']).resolve()
    selected = evidence[str(template)]
    receipt = {
        'route': 'native-target-equivalent-compatible',
        'target_material_guid': selected['guid'],
        'target_material': str(template),
        'warning': 'Compatible policy used an exact full-name S3 material equivalent; original TF|2 shader behavior '
            'is not claimed identical.',
    }
    (destination / 'material-conversion.json').write_text(json.dumps(receipt, indent=2) + '\n', encoding='utf-8')
    if emit:
        emit({'kind': 'log', 'message': receipt['warning'], 'verbose': False})
    if rename:
        _rename_material(destination / 'assets', entries, template.relative_to(target_template['assets_root']), rename)
    return _write_build(destination, package_name, entries)


def renamed_material(old, name):
    """The file of a staged material under another name. The shader family stays the end of its file name."""
    return Path('material', name + old.stem[old.stem.rindex('_'):] + old.suffix)


def _rename_material(assets, entries, old, name):
    """Give a staged material another name. Its GUID follows from the name."""
    new = renamed_material(old, name)
    (assets / new).parent.mkdir(parents=True, exist_ok=True)
    body = json.loads((assets / old).read_text(encoding='utf-8-sig'))
    (assets / old).unlink()
    (assets / new).write_text(json.dumps({**body, 'name': name}, indent=2) + '\n', encoding='utf-8', newline='\n')
    if (assets / old.with_suffix('.uber')).is_file():
        (assets / old.with_suffix('.uber')).replace(assets / new.with_suffix('.uber'))
    route = old.with_suffix('.rpak').as_posix()
    for entry in entries:
        if entry['_path'] == route:
            entry.pop('$guid')
            entry['_path'] = new.with_suffix('.rpak').as_posix()


def _export_root(material):
    for parent in material.resolve().parents:
        if (parent / '.port-reports/source-evidence.json').is_file():
            return parent
    return None


def _decode_565(word):
    return (
        ((word >> 11 & 31) * 255 + 15) // 31,
        ((word >> 5 & 63) * 255 + 31) // 63,
        ((word & 31) * 255 + 15) // 31,
        255,
    )


def _tint_vtf(path, tint, cancel=None):
    """Bounded supported VTF -> sRGB RGBA DDS, retaining every mip and alpha bit."""
    from porting_core import inspect_still_vtf

    info = inspect_still_vtf(path)
    _check(info['fmt'] in {0, 2, 3, 12, 13, 14, 15, 20}, 'Unsupported static secondary VTF format.')
    source = Path(path).read_bytes()
    cursor = info['offset']
    levels = []
    for mip in reversed(range(info['mips'])):
        _cancel(cancel)
        width, height = max(1, info['width'] >> mip), max(1, info['height'] >> mip)
        size = info['sizes'][mip]
        blocks = source[cursor : cursor + size]
        cursor += size
        if info['fmt'] not in {13, 20}:
            from port_vtf_atlas import decode_frame

            pixels = decode_frame(blocks, width, height, info['fmt'], cancel=cancel)
            if tuple(tint) != (1.0, 1.0, 1.0):
                for at in range(0, len(pixels), 4):
                    for channel in range(3):
                        pixels[at + channel] = round(pixels[at + channel] * tint[channel])
            levels.append(pixels)
            continue
        pixels = bytearray(width * height * 4)
        blocks_wide = (width + 3) // 4
        for block, (c0, c1, indices) in enumerate(struct.iter_unpack('<HHI', blocks)):
            if block % 4096 == 0:
                _cancel(cancel)
            a, b = _decode_565(c0), _decode_565(c1)

            def mix(m, n):
                return tuple((m * x + n * y) // (m + n) for x, y in zip(a, b))

            palette = (a, b, mix(2, 1), mix(1, 2)) if c0 > c1 else (a, b, mix(1, 1), (0, 0, 0, 0))
            colors = [bytes([round(color[k] * tint[k]) for k in range(3)] + [color[3]]) for color in palette]
            bx, by = (block % blocks_wide) * 4, (block // blocks_wide) * 4
            for y in range(min(4, height - by)):
                for x in range(min(4, width - bx)):
                    start = ((by + y) * width + bx + x) * 4
                    pixels[start : start + 4] = colors[(indices >> (2 * (4 * y + x))) & 3]
        levels.append(pixels)
    header = bytearray(148)
    header[:4] = b'DDS '
    struct.pack_into('<7I', header, 4, 124, 0x2100F, info['height'], info['width'], info['width'] * 4, 0, info['mips'])
    struct.pack_into('<II4s', header, 76, 32, 4, b'DX10')
    struct.pack_into('<I', header, 108, 0x401008 if info['mips'] > 1 else 0x1000)
    struct.pack_into('<5I', header, 128, 29, 3, 0, 1, 0)
    return bytes(header) + b''.join(reversed(levels))


@rut_job_log.tracked('material', name=3)
def convert_material(
    source,
    destination,
    package_name,
    material_name,
    target_template=None,
    *,
    source_root=None,
    policy='compatible',
    emit=None,
    cancel=None,
    draw_family='sknp',
    vertex_color_stream=None,
    runtime_proxy_contract=None,
):
    import port_packages

    source = Path(source).resolve()
    destination = Path(destination).resolve()
    material_name = _safe_name(material_name)
    _cancel(cancel)
    inspected = inspect_material(
        source,
        source_root,
        policy,
        draw_family=draw_family,
        vertex_color_stream=vertex_color_stream,
        runtime_proxy_contract=runtime_proxy_contract,
    )
    _check(inspected['supported'], inspected.get('error', 'Unsupported VMT material.'))
    _check(not destination.exists(), 'Choose a fresh material output directory.')
    opaque = inspected['parameters'].get('opaque', False)
    opaque_znear = inspected['parameters'].get('opaque_znear', False)
    native = dict(
        shaderType=draw_family,
        depth=0,
        glueFlags='0x10100086',
        glueFlags2='0x0',
        blendStates=['0xF0138086', '0x138286', '0xF0008286', '0x0', '0xF0138086', '0x0', '0x0', '0x0'],
        blendStateMask='0x5',
        depthStencilFlags='0x7',
        rasterizerFlags='0x2',
        uberBufferFlags='0x0',
        features='0x1F5A92BD',
        samplers='0x1D0300',
        surfaceProp='default',
        surfaceProp2='',
    )
    native.update(
        {
            '$textures': {},
            '$textureTypes': {'0': 'albedoTexture', '8': 'proxyFrames'},
            '$depthShadowMaterial': '0x0',
            '$depthPrepassMaterial': '0x0',
            '$depthVSMMaterial': '0x0',
            '$depthShadowTightMaterial': '0x0',
            '$colpassMaterial': '0x0',
            '$textureAnimation': '0x0',
        }
    )
    # The declared values are compiled into the shader. Only what follows the running game is read from the material constants.
    import material_identity
    import port_vmt_live

    if material_identity.source_route(f'material/{material_name}_{draw_family}.rpak') in material_identity.driven():
        inspected['parameters'].pop('live', None)  # the plugin has a row of its own for it
    live = inspected['parameters'].get('live')
    uber = port_vmt_live.uber(live, inspected['parameters']) if live else bytes(16)
    if inspected['parameters'].get('depth_edge'):
        native.update(glueFlags='0x10120086', blendStateMask='0x9')
    if opaque:
        native.update(
            glueFlags='0x10000400' if opaque_znear else '0x10000000',
            blendStateMask='0x4',
            depthStencilFlags='0x13' if opaque_znear else '0x17',
            blendStates=['0xF0000000'] * 8,
        )
    texture = _texture_path(source, inspected['parsed']['values']['$texture2'], source_root)
    noise_texture = _texture_path(source, inspected['parsed']['values']['$basetexture'], source_root)
    assets = destination / 'assets'
    assets.mkdir(parents=True)
    entries = []
    texture_route = 'texture/' + material_name + '.rpak'
    material_route = 'material/' + material_name + '_' + draw_family + '.rpak'
    output_texture = (assets / texture_route).with_suffix('.dds')
    output_texture.parent.mkdir(parents=True, exist_ok=True)
    from import_spline_vmt import vtf_to_dds
    from port_vtf_atlas import build_atlas, inspect_vtf_frames, still_layout

    secondary_info = inspect_vtf_frames(texture)
    parameters = inspected['parameters']
    if parameters.get('godray', {}).get('implicit_alpha'):
        # TF2 blend classification considers base texture transparency even
        # when a material omits an explicit $translucent declaration.
        source_alpha = inspect_vtf_frames(noise_texture)['flags'] & 0x3000
        parameters['godray']['sample_alpha'] = bool(source_alpha)
    secondary_atlas = None
    if secondary_info['frames'] > 1:
        secondary_atlas = build_atlas(texture, output_texture, cancel=cancel, srgb=True)
    else:
        output_texture.write_bytes(vtf_to_dds(texture.read_bytes(), name=texture))
    from port_vmt_proxies import write_wrapper

    atlas_route = 'texture/' + material_name + '_proxy_frames.rpak'
    # Native UnlitTwoTexture loads both layers with gamma-read flag 0x80000.
    # Keep encoded pixels intact and let the sRGB view decode before filtering.
    # Frames become the layers of a texture array. 1 frame is bound as it is. Both keep all mips.
    noise_output = (assets / atlas_route).with_suffix('.dds')
    noise_info = inspect_vtf_frames(noise_texture)
    if noise_info['frames'] > 1:
        atlas = build_atlas(noise_texture, noise_output, cancel=cancel, srgb=True)
    else:
        noise_output.write_bytes(vtf_to_dds(noise_texture.read_bytes(), name=noise_texture))
        atlas = still_layout(noise_info)
    _cancel(cancel)
    shader = write_wrapper(
        assets / 'shaderset',
        parameters,
        atlas,
        secondary_atlas=secondary_atlas,
        secondary_frame_count=secondary_info['frames'],
        draw_family=draw_family,
    )
    shader_guid = shader.stem
    shader_route = shader.relative_to(assets).with_suffix('.rpak').as_posix()
    native.update(name=material_name, **{'$textures': dict(native['$textures'])})
    if inspected['parsed']['values'].get('$surfaceprop'):
        native['surfaceProp'] = inspected['parsed']['values']['$surfaceprop']
    native['$textures'].update({'0': texture_route, '8': atlas_route})
    native['shaderSet'] = shader_guid
    # The source VMT uses $translucent, without $additive. The generated PS
    # premultiplies RGB by alpha, as the native UnlitTwoTexture PS does.
    # Replace the initial ONE/ONE color blending with ONE/INV_SRC_ALPHA
    # on scene color and ambient color; preserve all auxiliary target state.
    native['blendStates'] = list(native['blendStates'])
    blend_mode, blend_state = 'premultiplied-transparency', '0xF0138286'
    if inspected['parameters'].get('additive'):
        blend_mode, blend_state = 'additive', '0xF0138086'
    elif inspected['parameters'].get('screen_blend'):
        blend_mode, blend_state = 'screen', '0xF0138186'
    if opaque:
        blend_mode = 'opaque'
    else:
        native['blendStates'][0] = native['blendStates'][4] = blend_state
    if inspected['parameters'].get('responsive_tsaa'):
        native['blendStates'][1] = '0xF0138286'
    if inspected['parameters'].get('ignore_z'):
        native['depthStencilFlags'] = '0x0'
    if '$nocull' in inspected['parsed']['values']:
        cull = D3D11_CULL_NONE if inspected['parsed']['values']['$nocull'] == '1' else D3D11_CULL_BACK
        native['rasterizerFlags'] = f"0x{rasterizer_with_cull(int(native['rasterizerFlags'],16),cull):X}"
    if inspected['parameters'].get('mesh_decal_depth_bias'):
        native['rasterizerFlags'] = f"0x{int(native['rasterizerFlags'],16) | RASTERIZER_DEPTH_BIAS:X}"
    native.update(width=secondary_info['width'], height=secondary_info['height'])
    material = (assets / material_route).with_suffix('.json')
    material.parent.mkdir(parents=True, exist_ok=True)
    if opaque and not opaque_znear:
        from port_vmt_basic_model import depth_passes
        from porting_core import shader_module
        from rut_scratch import TemporaryDirectory

        with TemporaryDirectory(prefix='rpt-opaque-depth-') as scratch:
            shader_module('import_opaque_skn').link_passes(
                assets, {'name': package_name, 'files': entries}, material_name, native, uber, Path(scratch), *depth_passes(draw_family)
            )
    material.write_text(json.dumps(native, indent=2) + '\n', encoding='utf-8')
    material.with_suffix('.uber').write_bytes(uber)
    entries.extend(
        [
            {'_type': 'shds', '_path': shader_route, '$guid': shader_guid},
            {'_type': 'txtr', '_path': texture_route},
            {'_type': 'txtr', '_path': atlas_route},
            {'_type': 'matl', '_path': material_route},
        ]
    )
    manifest = _write_build(destination, package_name, entries)
    from skinned_frame_policy import vertex_profile

    receipt = {
        'route': 'generated-vmt-proxy-hologram',
        'warning': APPROXIMATION,
        'source': str(source),
        'source_sha256': _hash(source),
        'secondary_texture': str(texture),
        'secondary_texture_sha256': _hash(texture),
        'source_proxy_metadata': inspected['parsed']['proxies'],
        'source_values': inspected['parsed']['values'],
        'proxy_parameters': inspected['parameters'],
        'animated_texture': str(noise_texture),
        'animated_texture_sha256': _hash(noise_texture),
        'frame_atlas': atlas,
        'secondary_frame_atlas': secondary_atlas,
        'secondary_frames': secondary_info['frames'],
        'secondary_frame_selection': (
            'AnimatedTexture selects secondary frames at the authored rate.'
            if 'secondary_animation_fps' in inspected['parameters']
            else 'Declared default frame 0; no secondary AnimatedTexture proxy is present.'
        ),
        'target_template_guid': None,
        'target_shader_set': shader_guid,
        'draw_family': draw_family,
        'vertex_profile': vertex_profile(),
        'blend_mode': blend_mode,
        'blend_states': native['blendStates'],
        'rasterizer_flags': native['rasterizerFlags'],
        'unresolved_gameplay_proxies': inspected['parameters'].get('unresolved_gameplay_proxies', []),
        'live_values': live and {key: live[key] for key in ('inputs', 'sinks')},
        'gameplay_callbacks_executed': bool(live),
        'ignore_z': inspected['parameters'].get('ignore_z', False),
        'generated_shader_sha256': _hash(shader),
        'warnings': inspected['parameters']['warnings'],
    }
    if parameters.get('heatsink_phase_input'):
        receipt['runtime_input_contract'] = {
            'schema': inspected['runtime_proxy_contract'],
            'pixel_command_slot': 'b13',
            'command_bytes': 16,
            'binding': {
                'cookie': 'HSP1',
                'fields': ['uint cookie', 'uint cooling', 'float start_time', 'uint reserved'],
                'scope': 'Replicated map phase shared by the draw.',
            },
            'clock': 'PS b2 c0.x',
            'live_verified': False,
        }
    elif inspected.get('runtime_proxy_contract'):
        from port_vmt_bound_proxies import RUNTIME_NOTE

        receipt['runtime_input_contract'] = {
            'schema': inspected['runtime_proxy_contract'],
            'binding': inspected['runtime_input_binding'],
            'pixel_command_slot': 'b13',
            'command_bytes': 48,
            'pixel_instanced_rows_slot': 't127',
            'row_bytes': 32,
            'write_mask': parameters['bound_proxy_writes'],
            'live_verified': False,
        }
        receipt['warnings'] = [RUNTIME_NOTE] + receipt['warnings']
    (destination / 'material-conversion.json').write_text(json.dumps(receipt, indent=2) + '\n', encoding='utf-8')
    if emit:
        emit({'kind': 'log', 'message': APPROXIMATION, 'verbose': False})
        for warning in inspected['parameters']['warnings']:
            emit({'kind': 'log', 'message': warning, 'verbose': False})
    return manifest

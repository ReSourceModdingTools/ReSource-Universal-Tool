"""Authored S3 SKNP shader for a bounded UnlitTwoTexture proxy subset.

TextureScroll formula follows Valve's texturescrollmaterialproxy.cpp (Source
SDK 2013): scaled UV plus fractional time/rate/direction translation.
https://github.com/ValveSoftware/source-sdk-2013/blob/master/src/game/client/texturescrollmaterialproxy.cpp
The composition is an experimental multiply-layer interpretation, supported by
Valve's stdshaders/unlittwotexture_ps2x.fxc:
https://github.com/ValveSoftware/source-sdk-2013/blob/master/src/materialsystem/stdshaders/unlittwotexture_ps2x.fxc
Respawn's layer-color, layer-alpha,
and screen-square extensions have not been established as pixel-identical.
UniformNoise uses deterministic time-stepped GPU noise, not per-bind engine RNG.
"""

from pathlib import Path
from hashlib import sha256
import math
import re
import struct
import sys

import port_vmt_live
from port_vmt_visual_math import OPERATORS, VisualMath, references, shader_defines
from vmt_recipe_registry import matches as recipe_matches

HERE = Path(__file__).resolve().parent
SHADERS = HERE / 'shader_tool' / 'converter-prototype'
NOISE_WARNING = (
    'UniformNoise flickers with a fixed random pattern at 60 Hz, '
    'not with the same random numbers as in the source game.'
)
GAUSSIAN_WARNING = (
    'GaussianNoise flickers with a fixed random pattern at 60 Hz, '
    'not with the same random numbers as in the source game.'
)
COMPOSITION_WARNING = (
    'The frames of AnimatedTexture and the speed of TextureScroll are taken over. '
    'How the layers are mixed on the screen is close to the source game, not measured to be the same.'
)


def _number(value, label):
    try:
        result = float(value)
    except (ValueError, TypeError):
        raise ValueError('Invalid numeric ' + label) from None
    if not math.isfinite(result) or abs(result) > 1e6:
        raise ValueError('Non-finite or excessive ' + label)
    return result


def _vector(value, label, count):
    raw = str(value).strip()
    if raw.startswith('[') and raw.endswith(']'):
        raw = raw[1:-1]
    parts = raw.split()
    if len(parts) != count:
        raise ValueError(label + ' requires ' + str(count) + ' components.')
    result = [_number(x, label) for x in parts]
    return result


def teamless_sonar_color(fields, values):
    """What EntitySonarColor writes for an entity without a team, as every client-side gib is, whoever looks at it."""
    variable = (fields.get('neutralteamcolorvar') or fields['otherteamcolorvar']).casefold()
    if variable not in values:
        raise ValueError(f'Undeclared sonar color variable: {variable}')
    return _vector(values[variable], variable, 3)


def _legacy_noise(proxy, values):
    if proxy['name'].casefold() != 'uniformnoise':
        return False
    fields = proxy['values']
    if set(fields) != {'resultvar', 'minval', 'maxval'}:
        return False
    target = fields['resultvar'].casefold()
    indexed = re.fullmatch(r'(\$[a-z0-9_]+)\[[01]\]', target)
    if target != '$color' and not indexed:
        return False
    try:
        _number(fields['minval'], 'noise min')
        _number(fields['maxval'], 'noise max')
        if indexed:
            _vector(values.get(indexed[1], ''), indexed[1], 2)
    except ValueError:
        return False
    return True


EDGE_FIELDS = {
    '$edgedetection',
    '$edge.silhouette',
    '$edge.depth',
    '$edge.outlinecolor',
    '$edge.outlineopacity',
    '$edge.outlinewidth',
    '$edge.outlinefalloffexp',
    '$edge.fadeinstart',
    '$edge.fadeinend',
    '$edge.fadeoutstart',
    '$edge.fadeoutend',
}
EDGE_FALLOFF = '$edge.outlinefalloffexp'


def _outline_noise(proxy):
    return (
        proxy['name'].casefold() == 'uniformnoise'
        and str(proxy['values'].get('resultvar', '')).casefold() == EDGE_FALLOFF
    )


def inspect_proxies(
    parsed, *, draw_family=None, vertex_color_stream=None, runtime_proxy_contract=None, camera_monitor=False
):
    if parsed.get('shader') != 'unlittwotexture':
        raise ValueError('Expected UnlitTwoTexture.')
    if parsed.get('other_blocks'):
        raise ValueError('Unsupported nested non-proxy VMT block.')
    values = parsed.get('values', {})
    allowed = {
        '%tooltexture',
        '$surfaceprop',
        '$basetexture',
        '$texture2',
        '$translucent',
        '$allowditherfade',
        '$screenspacecoordssquare1',
        '$screenspacecoordssquare2',
        '$layercolor1',
        '$layercolor2',
        '$layeralpha1',
        '$layeralpha2',
        '$alpha',
        '$additive',
        '$addlayers',
        '$ignorez',
        '$nofog',
        '$fresnel',
        '$fresnel2',
        '$fresnelsharpness1',
        '$fresnelsharpness2',
        '$fresnelouterstrength1',
        '$fresnelouterstrength2',
        '$fresnelinnerstrength1',
        '$fresnelinnerstrength2',
        '$model',
        '$nodecal',
        '$no_fullbright',
        '$allowoverbright',
        '$nocull',
        '$color',
        '$color2',
        '$allowdiffusemodulation',
        '$t2offset',
        '$vertexalpha',
        '$vertexcolor',
        '$tsaaresponsive',
        '$tsaamotionalphathreshold',
        '$tsaamotionalpharamp',
        '$screenblend',
        '$vertcoloristint',
        '$godray',
        '$godrayminfadedist',
        '$godraymaxfadedist',
        '%compilepassbullets',
        '$multamount',
        '$znearer',
    } | EDGE_FIELDS
    # Declared scratch vectors are admitted only when an observed supported
    # proxy consumes them. They never become paths or source-code text.
    edge_noise = any(_outline_noise(proxy) for proxy in parsed.get('proxies', []))
    arithmetic = [
        proxy
        for proxy in parsed.get('proxies', [])
        if proxy['name'].casefold() in OPERATORS and not _outline_noise(proxy)
    ]
    visual_ops = [proxy for proxy in arithmetic if not _legacy_noise(proxy, values)]
    legacy_noise = not visual_ops
    if visual_ops:
        visual_ops = arithmetic
    program_variables = references(visual_ops)
    variable_keys = set(program_variables)
    for proxy in parsed.get('proxies', []):
        f = proxy['values']
        name = proxy['name'].casefold()
        if name == 'entitysonarcolor':
            variable_keys.update(str(f[k]).casefold() for k in ('sameteamcolorvar', 'otherteamcolorvar') if k in f)
        if name == 'texturetransform':
            variable_keys.update(
                str(f[k]).casefold() for k in ('translatevar', 'scalevar', 'centervar', 'rotatevar') if k in f
            )
        if name == 'texturescroll':
            var = str(f.get('texturescrollvar', '')).casefold()
            if var not in {'$basetexturetransform', '$texture2transform'}:
                variable_keys.add(var)
            for key in ('texturescrollrate', 'texturescrollangle', 'texturescale'):
                field = f.get(key, '').casefold()
                if field.startswith('$'):
                    variable_keys.add(field)
    # This declaration is a proxy operand in related shipped materials. With
    # no consumer, the verified zero declaration has no shader effect.
    unused_scroll = (
        '$t1scroll' in values and '$t1scroll' not in variable_keys and values['$t1scroll'].strip() in {'0', '0.0', '.0'}
    )
    if unused_scroll:
        variable_keys.add('$t1scroll')
    rigid_model = draw_family in {'rgdp', 'rgdc'} and values.get('$model') != '0'
    skinned_model = draw_family == 'sknp' and values.get('$model') != '0'
    if (rigid_model or skinned_model) and '$decal' not in variable_keys:
        allowed.add('$decal')
    # This token is consumed by the source map compiler. A verified rigid
    # model owner can retain it as metadata without inferring a world draw.
    if rigid_model and values.get('%compilenonsolid') in {'0', '1'} and '%compilenonsolid' not in variable_keys:
        allowed.add('%compilenonsolid')
    if set(values) - allowed - variable_keys:
        raise ValueError('Unsupported VMT fields: ' + ', '.join(sorted(set(values) - allowed - variable_keys)))

    def flag(key, default='0'):
        value = values.get(key, default)
        if value not in {'0', '1'}:
            raise ValueError('Invalid Boolean VMT field ' + key)
        return value == '1'

    flag('$nocull')
    vertex_alpha = flag('$vertexalpha')
    vertex_color = flag('$vertexcolor')
    godray = flag('$godray')
    additive = flag('$additive')
    translucent = flag('$translucent')
    # A blended decal only needs the depth bias. The additive one has a draw route of its own.
    skinned_decal = skinned_model and flag('$decal') and (additive or not translucent)
    if skinned_decal and (not additive or not translucent or vertex_alpha or vertex_color):
        raise ValueError('Skinned mesh decals require the additive packed-model draw without vertex modulation.')
    opaque = (
        (skinned_model or rigid_model)
        and not translucent
        and not (additive or vertex_alpha or vertex_color or godray or flag('$ignorez'))
        and not camera_monitor
    )
    opaque_znear = draw_family == 'sknp' and opaque and flag('$znearer') and flag('$nofog')
    if '$znearer' in values and not opaque_znear:
        raise ValueError('$znearer is converted only with $nofog on the opaque material of a skinned model: port the model that uses it.')
    rigid_fresnel = rigid_model and (flag('$fresnel') or flag('$fresnel2'))
    edge = flag('$edgedetection')
    if edge and (
        draw_family not in {'rgdp', 'rgdc'}
        or not rigid_model
        or not additive
        or not translucent
        or not flag('$edge.depth')
        or flag('$edge.silhouette')
    ):
        raise ValueError('$edgedetection is converted only by depth, on the additive material of a model without a skeleton: port the model that uses it.')
    if edge and draw_family == 'rgdc' and not (vertex_alpha or vertex_color):
        raise ValueError('Float-position depth outlines require the verified vertex modulation stream.')
    if edge and not (vertex_color or vertex_alpha) and type(vertex_color_stream) is not bool:
        raise ValueError(
            'Select the original rigid model to resolve the physical color stream in this depth-outline draw.'
        )
    if not edge and ((values.keys() & (EDGE_FIELDS - {'$edgedetection'})) or edge_noise):
        raise ValueError('Outline fields require depth edges to be enabled.')
    neutral_multiplier = '$multamount' in values
    if neutral_multiplier and (
        not edge or '$multamount' in variable_keys or _number(values['$multamount'], 'outline multiplier') != 1
    ):
        raise ValueError('Only the unbound neutral outline multiplier is supported.')
    if godray and (not rigid_model or not (vertex_color or vertex_alpha)):
        raise ValueError('$godray is converted only for a model without a skeleton that has vertex colors: port the model that uses it.')
    if not translucent and not (camera_monitor or opaque or (godray and additive and rigid_model)):
        raise ValueError('An UnlitTwoTexture material without $translucent is converted only with its model: port the model that uses it.')
    if '%compilepassbullets' in values and (not rigid_model or not godray or '%compilepassbullets' in variable_keys):
        raise ValueError('The BSP bullet-pass compile flag needs an explicit world-surface route.')
    if (vertex_alpha or vertex_color) and values.get('$model') != '1' and not rigid_model:
        raise ValueError('The material takes its color from the vertices of a model ($vertexcolor or $vertexalpha), and $model is not set.')
    legacy_vertex_tint = flag('$vertcoloristint')
    if legacy_vertex_tint and (not rigid_model or not vertex_color or '$vertcoloristint' in variable_keys):
        raise ValueError('Unbound vertex tint metadata requires a rigid COLOR0 draw.')
    if flag('$allowditherfade'):
        raise ValueError('Dither fade is unsupported.')
    if not values.get('$basetexture') or not values.get('$texture2'):
        raise ValueError('Both texture layers are required.')
    if _number(values.get('$t2offset', '0'), 't2offset') != 0:
        raise ValueError('Nonzero unbound t2offset needs a separate verified route.')
    layers = []
    for i in (1, 2):
        tint = _vector(
            values.get('$layercolor' + str(i), values.get('$color' if i == 1 else '$color2', '[1 1 1]')),
            'layercolor' + str(i),
            3,
        )
        alpha = _number(values.get('$layeralpha' + str(i), '1'), 'layeralpha' + str(i))
        if min(tint + [alpha]) < 0:
            raise ValueError('Negative layer color/alpha is unsupported.')
        layers.append(
            {
                'tint': tint,
                'alpha': alpha,
                'screenspace_square': flag('$screenspacecoordssquare' + str(i)),
                'scroll_rate': 0.0,
                'scroll_angle': 0.0,
                'scroll_scale': 1.0,
                'scale': [1.0, 1.0],
                'translate': [0.0, 0.0],
                'center': [0.5, 0.5],
                'rotation': 0.0,
                'vector_scroll': False,
                'fresnel_sharpness': _number(values.get('$fresnelsharpness' + str(i), '0'), 'fresnel sharpness'),
                'fresnel_outer': _number(values.get('$fresnelouterstrength' + str(i), '1'), 'fresnel outer'),
                'fresnel_inner': _number(values.get('$fresnelinnerstrength' + str(i), '1'), 'fresnel inner'),
            }
        )
    result = {
        'animation_fps': 0.0,
        'scroll_rate': 0.0,
        'scroll_angle': 0.0,
        'scroll_scale': 1.0,
        'noise_min': 1.0,
        'noise_max': 1.0,
        'tint': layers[1]['tint'],
        'layer_alpha': [x['alpha'] for x in layers],
        'screenspace_square': layers[0]['screenspace_square'],
        'layers': layers,
        'global_alpha': _number(values.get('$alpha', '1'), 'alpha'),
        'additive': additive,
        'add_layers': flag('$addlayers'),
        'ignore_z': flag('$ignorez'),
        'no_fog': flag('$nofog'),
        'fresnel': flag('$fresnel'),
        'allow_overbright': flag('$allowoverbright'),
        'allow_diffuse_modulation': flag('$allowdiffusemodulation', '1'),
        'warnings': [COMPOSITION_WARNING],
        'proxy_order': [],
        'unresolved_gameplay_proxies': [],
    }
    if vertex_alpha or vertex_color:
        result.update(vertex_alpha=vertex_alpha, vertex_color=vertex_color)
    if opaque:
        result['opaque'] = True
    if opaque_znear:
        result['opaque_znear'] = True
    if flag('$decal'):
        result['mesh_decal_depth_bias'] = True
    if skinned_decal:
        result['skinned_mesh_decal'] = True
    if legacy_vertex_tint:
        result['legacy_vertex_tint'] = True
        result['warnings'].append('The unregistered $vertcoloristint declaration is retained as source metadata.')
    ray_fields = {'$godrayminfadedist', '$godraymaxfadedist'}
    if godray:
        if not ray_fields <= values.keys() or ray_fields & variable_keys:
            raise ValueError('Godray requires explicitly authored, static fade distances.')
        near = _number(values['$godrayminfadedist'], 'Godray minimum distance')
        far = _number(values['$godraymaxfadedist'], 'Godray maximum distance')
        result['godray'] = {'minimum': near, 'scale': 1 / (far - near) if far > near else 1}
        if additive and not translucent:
            result['godray']['implicit_alpha'] = True
        if '%compilepassbullets' in values:
            flag('%compilepassbullets')
            result['warnings'].append('The BSP-only %compilepassbullets metadata does not change model collision.')
    elif values.keys() & ray_fields:
        raise ValueError('Godray fade distances are only supported with Godray enabled.')
    if edge:
        required = EDGE_FIELDS - {'$edgedetection'}
        if not required <= values.keys() or variable_keys & required:
            raise ValueError('Depth outlines require all authored parameters and static settings except falloff.')
        distances = [
            _number(values['$edge.fade' + key], 'edge distance') for key in ('instart', 'inend', 'outstart', 'outend')
        ]
        color = _vector(values['$edge.outlinecolor'], 'outline color', 3)
        opacity = _number(values['$edge.outlineopacity'], 'outline opacity')
        width = _number(values['$edge.outlinewidth'], 'outline width')
        falloff = _number(values[EDGE_FALLOFF], 'outline falloff')
        if (
            distances != sorted(distances)
            or min(color) < 0.0
            or not 0.0 <= opacity <= 1.0
            or width <= 0.0
            or falloff <= 0.0
        ):
            raise ValueError('Invalid depth outline parameters.')
        result['depth_edge'] = {
            'outline_color': color,
            'outline_opacity': opacity,
            'outline_width': width,
            'outline_falloff': [falloff, falloff],
            'source_distance_values': distances,
        }
        if not (vertex_color or vertex_alpha):
            result['depth_edge']['color_stream'] = vertex_color_stream
        if neutral_multiplier:
            result['warnings'].append('The unbound neutral $multamount declaration is retained as source metadata.')
    if '$screenblend' in values and flag('$screenblend'):
        if result['additive']:
            raise ValueError('Conflicting screen and additive blending.')
        result['screen_blend'] = True
    motion_fields = {'$tsaaresponsive', '$tsaamotionalphathreshold', '$tsaamotionalpharamp'}
    if values.keys() & motion_fields:
        if values.get('$model') != '1' and not rigid_model:
            raise ValueError('Responsive TSAA requires a model motion input.')
        if not motion_fields <= values.keys() or not flag('$tsaaresponsive'):
            raise ValueError('Responsive TSAA requires an explicit threshold and ramp.')
        threshold = _number(values['$tsaamotionalphathreshold'], 'TSAA motion alpha threshold')
        ramp = _number(values['$tsaamotionalpharamp'], 'TSAA motion alpha ramp')
        if not 0 <= threshold <= 1 or ramp <= 0:
            raise ValueError('Responsive TSAA requires a threshold in [0,1] and a positive ramp.')
        result['responsive_tsaa'] = {'threshold': threshold, 'ramp': ramp}
    if unused_scroll:
        result['warnings'].append('The unreferenced zero $t1scroll declaration is retained as source metadata.')
    if '$fresnel2' in values:
        result['secondary_fresnel'] = flag('$fresnel2')
    if result['global_alpha'] < 0:
        raise ValueError('Negative global alpha is unsupported.')
    if rigid_fresnel and not (godray or edge):
        result['rigid_fresnel'] = True
    if '%compilenonsolid' in values:
        result['source_map_compile_nonsolid'] = flag('%compilenonsolid')
        result['warnings'].append(
            'Source %compilenonsolid is retained as map compiler metadata for the rigid model draw.'
        )
    defaults = {
        '$alpha': [result['global_alpha']],
        '$layeralpha1': [layers[0]['alpha']],
        '$layeralpha2': [layers[1]['alpha']],
        '$layercolor1': layers[0]['tint'],
        '$layercolor2': layers[1]['tint'],
    }
    color_aliases = {}
    for alias, name in (('$color', '$layercolor1'), ('$color2', '$layercolor2')):
        if name not in values:
            color_aliases[alias] = name
        elif alias in program_variables:
            defaults[alias] = _vector(values.get(alias, '[1 1 1]'), alias, 3)
    visual = VisualMath(values, defaults, variable_keys - allowed, color_aliases)
    matrices = {'$basetexturetransform': 0, '$texture2transform': 1}
    writers = set()
    scratch = {}
    scratch_consumed = set()
    for proxy in parsed.get('proxies', []):
        name = proxy['name'].casefold()
        fields = proxy['values']
        result['proxy_order'].append(name)

        def only(keys, required=()):
            if set(fields) - set(keys) or not set(required) <= set(fields):
                raise ValueError('Unsupported ' + name + ' fields.')

        def claim(target):
            if target in writers:
                raise ValueError('Unsupported or conflicting proxy writer: ' + target)
            writers.add(target)

        if _outline_noise(proxy):
            only({'resultvar', 'minval', 'maxval'}, {'resultvar', 'minval', 'maxval'})
            claim(EDGE_FALLOFF)
            falloff = [_number(fields[key], 'outline falloff') for key in ('minval', 'maxval')]
            if min(falloff) <= 0:
                raise ValueError('Outline falloff must stay positive.')
            result['depth_edge']['outline_falloff'] = falloff
            result['warnings'].append(NOISE_WARNING)
        elif name in OPERATORS and not (name == 'uniformnoise' and legacy_noise):
            visual.apply(name, fields)
            warning = {'uniformnoise': NOISE_WARNING, 'gaussiannoise': GAUSSIAN_WARNING}.get(name)
            if warning and warning not in result['warnings']:
                result['warnings'].append(warning)
        elif name == 'animatedtexture':
            only(
                {'animatedtexturevar', 'animatedtextureframenumvar', 'animatedtextureframerate'},
                {'animatedtexturevar', 'animatedtextureframenumvar', 'animatedtextureframerate'},
            )
            source = fields['animatedtexturevar'].casefold()
            destination = fields['animatedtextureframenumvar'].casefold()
            if (source, destination) not in {('$basetexture', '$frame'), ('$texture2', '$frame2')}:
                raise ValueError('Unsupported animatedtexture variable target.')
            claim(destination)
            rate = _number(fields['animatedtextureframerate'], 'animation fps')
            if rate < 0:
                raise ValueError('Negative AnimatedTexture framerate is unsupported.')
            result['animation_fps' if destination == '$frame' else 'secondary_animation_fps'] = rate
        elif name == 'uniformnoise':
            only({'resultvar', 'minval', 'maxval'}, {'resultvar', 'minval', 'maxval'})
            indexed = re.fullmatch(r'(\$[a-z0-9_]+)\[([01])\]', fields['resultvar'].casefold())
            if indexed:
                variable, component = indexed.group(1), int(indexed.group(2))
                if variable not in values:
                    raise ValueError('Noise vector is undeclared.')
                initial = _vector(values[variable], variable, 2)
                claim(fields['resultvar'].casefold())
                entry = scratch.setdefault(
                    variable, {'noise_translate_min': list(initial), 'noise_translate_max': list(initial)}
                )
                if 'noise_translate_min' not in entry:
                    raise ValueError('Conflicting dynamic vector writer.')
                entry['noise_translate_min'][component] = _number(fields['minval'], 'noise min')
                entry['noise_translate_max'][component] = _number(fields['maxval'], 'noise max')
                result['warnings'].append(NOISE_WARNING)
                continue
            if fields['resultvar'].casefold() != '$color':
                raise ValueError('Unsupported uniformnoise variable target.')
            claim('$color')
            result['noise_min'] = _number(fields['minval'], 'uniformnoise min')
            result['noise_max'] = _number(fields['maxval'], 'uniformnoise max')
            result['warnings'].append(NOISE_WARNING)
        elif name == 'texturescroll':
            # Retail TextureScroll::Init reads exactly four named keys.
            misplaced = {'$surfaceprop', '$basetexture', '$translucent'}
            if godray and misplaced & fields.keys():
                fields = {key: value for key, value in fields.items() if key not in misplaced}
                result['warnings'].append('TextureScroll ignores material declarations nested inside its proxy block.')
            only({'texturescrollvar', 'texturescrollrate', 'texturescrollangle', 'texturescale'}, {'texturescrollvar'})
            target = fields['texturescrollvar'].casefold()
            claim(target)
            settings = {}
            for field, key, default in [
                ('texturescrollrate', 'scroll_rate', '1'),
                ('texturescrollangle', 'scroll_angle', '0'),
                ('texturescale', 'scroll_scale', '1'),
            ]:
                value = fields.get(field, default)
                if value.startswith('$'):
                    if value.casefold() in program_variables:
                        raise ValueError('The running game sets the speed of a scrolling texture of this material.')
                    if value.casefold() not in values:
                        raise ValueError('TextureScroll references an undeclared variable: ' + value)
                    value = values[value.casefold()]
                settings[key] = _number(value, key)
            if target in matrices:
                layers[matrices[target]].update(settings)
            elif target in values:
                if target in program_variables:
                    raise ValueError('Mixed math and TextureScroll ownership of ' + target)
                _vector(values[target], target, 2)
                scratch[target] = settings
            else:
                raise ValueError('Unsupported texturescroll variable target.')
        elif name == 'texturetransform':
            only(
                {'translatevar', 'scalevar', 'centervar', 'rotatevar', 'resultvar', 'texturescrollangle'}, {'resultvar'}
            )
            if 'texturescrollangle' in fields:
                _number(fields['texturescrollangle'], 'unused TextureTransform scroll angle')
                result['warnings'].append(
                    'TextureTransform has no scroll-angle input. Use TextureScroll to set a direction.'
                )
            target = fields['resultvar'].casefold()
            if target not in matrices:
                raise ValueError('Unsupported texturetransform variable target.')
            claim(target)
            layer = layers[matrices[target]]

            def optional_variable(key):
                variable = fields[key].casefold()
                if variable in values:
                    return variable
                if variable.startswith('$'):
                    raise ValueError('TextureTransform references an undeclared variable: ' + variable)
                # Retail TF2 resolves these fields as names. A missing numeric
                # name selects the native neutral matrix operation.
                _number(variable, 'unresolved TextureTransform variable name')
                result['warnings'].append(
                    'TextureTransform '
                    + key
                    + ' has no declared variable named '
                    + variable
                    + '. Using the native neutral transform component.'
                )
                return None

            for key, destination, count in [
                ('translatevar', 'translate', 2),
                ('scalevar', 'scale', 2),
                ('centervar', 'center', 2),
            ]:
                if key not in fields:
                    continue
                variable = optional_variable(key)
                if variable is None:
                    continue
                if variable in scratch:
                    if key != 'translatevar':
                        raise ValueError('Dynamic TextureTransform is supported only for translation.')
                    layer.update(scratch[variable])
                    layer['vector_scroll'] = True
                    scratch_consumed.add(variable)
                elif not visual.bind_uv(matrices[target] + 1, destination, variable):
                    raw = str(values[variable]).strip()
                    layer[destination] = (
                        [_number(raw, variable)] * 2
                        if key == 'scalevar' and len(raw.split()) == 1 and not raw.startswith('[')
                        else _vector(raw, variable, count)
                    )
            if 'rotatevar' in fields:
                variable = optional_variable('rotatevar')
                if variable is not None and not visual.bind_uv(matrices[target] + 1, 'rotation', variable):
                    layer['rotation'] = _number(values[variable], variable)
        elif name in {'entityscript', 'entitysonarcolor', 'basecritcolor', 'holosight'}:
            if name == 'entityscript':
                only({'scriptfuncname', 'resultvar'}, {'scriptfuncname', 'resultvar'})
                if fields['resultvar'].casefold() != '$alpha':
                    raise ValueError('Unsupported EntityScript result target.')
                if fields['scriptfuncname'] == 'VMTCallback_HeatSinkGlow':
                    if draw_family != 'rgdp' or runtime_proxy_contract != 'beacon-heat-phase-v1':
                        raise ValueError(
                            'The glow of this heat sink comes from the running game, and is converted only for a model without a skeleton.'
                        )
                    visual.set_runtime_writer('$alpha')
                    result['heatsink_phase_input'] = True
                    result['warnings'].append(
                        'The glow of the heat sink follows the Beacon of the running game. It is drawn only while the game sends that value.'
                    )
                    continue
            elif name == 'holosight':
                only({'resultvar'}, {'resultvar'})
                if fields['resultvar'].casefold() != '$alpha':
                    raise ValueError('Unsupported HoloSight result target.')
            elif name == 'basecritcolor':
                only({'resultvar'}, {'resultvar'})
                if fields['resultvar'].casefold() not in {'$layercolor1', '$layercolor2'}:
                    raise ValueError('Unsupported BaseCritColor result target.')
            else:
                only(
                    {'sameteamcolorvar', 'otherteamcolorvar', 'neutralteamcolorvar', 'resultvar'},
                    {'sameteamcolorvar', 'otherteamcolorvar', 'resultvar'},
                )
                if fields['resultvar'].casefold() not in {'$layercolor1', '$layercolor2'}:
                    raise ValueError('Unsupported EntitySonarColor result target.')
                for key in ('sameteamcolorvar', 'otherteamcolorvar'):
                    variable = fields[key].casefold()
                    if variable not in values:
                        raise ValueError('EntitySonarColor color variable is undeclared.')
                    _vector(values[variable], variable, 3)
                target = fields['resultvar'].casefold()
                layers[int(target[-1]) - 1]['tint'][:] = teamless_sonar_color(fields, values)
            import copy

            visual.set_runtime_writer(fields['resultvar'].casefold())
            result['unresolved_gameplay_proxies'].append(copy.deepcopy(proxy))
            result['warnings'].append(
                'Unresolved gameplay proxy '
                + name
                + ': target game callback is not executed; '
                + ('using the color of an entity without a team for ' if name == 'entitysonarcolor' else 'retaining declared ')
                + fields['resultvar']
                + ('' if name == 'entitysonarcolor' else ' default')
                + '. Complete source proxy metadata is preserved.'
            )
        else:
            raise ValueError('Unsupported or conflicting proxy writer: ' + name)
    if set(scratch) - scratch_consumed:
        raise ValueError('Unsupported or out-of-order scratch-vector proxy writer.')
    program = visual.finish()
    if program is not None:
        result['visual_proxy_program'] = program
    if recipe_matches('weak-spot', parsed):
        # Shown to nobody until a client script picks a skin for its own player, as the callback returns 0 by default.
        colored = [p['values']['resultvar'].casefold() for p in parsed['proxies'] if p['name'] == 'basecritcolor']
        result['weak_spot'] = {
            'alpha': result['global_alpha'],
            'layers': [i for i in range(2) if f'$layercolor{i + 1}' in colored],
        }
        result['global_alpha'] = 0.0
    # Keep the original sentry parameter API and shader constants stable.
    for key in ('scroll_rate', 'scroll_angle', 'scroll_scale'):
        result[key] = layers[0][key]
    return result


def write_wrapper(folder, params, atlas_info, *, secondary_atlas=None, secondary_frame_count=None, draw_family='sknp'):
    """Compile authored HLSL; only validated numeric constants enter preamble."""
    folder = Path(folder)
    folder.mkdir(parents=True, exist_ok=True)
    for path in (SHADERS, HERE / 'shader_tool'):
        if str(path) not in sys.path:
            sys.path.insert(0, str(path))
    from shader_identity import shader_identity
    from windows_shader_compiler import compile_hlsl

    camera_monitor = params.get('camera_monitor', False)
    if camera_monitor and (atlas_info is not None or draw_family != 'sknp'):
        raise ValueError('Camera monitor needs its external texture and packed SKNP vertices.')
    if camera_monitor:
        atlas_info = {}  # The camera variant compiles out the atlas lookup.

    def integer(key, fallback=None):
        value = atlas_info.get(key, fallback)
        if isinstance(value, bool) or not isinstance(value, int) or value < 1:
            raise ValueError('Invalid atlas ' + key)
        return value

    columns = integer('columns', 1)
    rows = integer('rows', 1)
    frames = integer('frame_count', atlas_info.get('frames', 1))
    layered = bool(atlas_info.get('layers'))
    if not layered and frames > columns * rows:
        raise ValueError('Atlas frames exceed its cells.')
    width = integer('atlas_width', columns)
    height = integer('atlas_height', rows)
    cell_w = integer('cell_width', max(1, width // columns))
    cell_h = integer('cell_height', max(1, height // rows))
    frame_w = integer('frame_width', cell_w)
    frame_h = integer('frame_height', cell_h)
    origin = atlas_info.get('content_origin', [atlas_info.get('padding', 0)] * 2)
    if len(origin) != 2 or any(isinstance(v, bool) or not isinstance(v, int) or v < 0 for v in origin):
        raise ValueError('Invalid atlas content origin.')
    if (
        columns * cell_w > width
        or rows * cell_h > height
        or origin[0] + frame_w > cell_w
        or origin[1] + frame_h > cell_h
    ):
        raise ValueError('Invalid padded atlas bounds.')
    defines = {
        'ALLOW_DIFFUSE_MODULATION': int(params.get('allow_diffuse_modulation', True)),
        'PROXY_FPS': params['animation_fps'],
        'PROXY_RATE': params['scroll_rate'],
        'PROXY_ANGLE': params['scroll_angle'] * math.pi / 180.0,
        'PROXY_SCALE': params['scroll_scale'],
        'PROXY_MIN': params['noise_min'],
        'PROXY_MAX': params['noise_max'],
        'LAYER_ALPHA1': params['layer_alpha'][0],
        'LAYER_ALPHA2': params['layer_alpha'][1],
        'TINT_R': params['tint'][0],
        'TINT_G': params['tint'][1],
        'TINT_B': params['tint'][2],
        'ATLAS_COLUMNS': columns,
        'ATLAS_FRAMES': frames,
        'ATLAS_LAYERS': int(layered),
        'ATLAS_STILL': int(not layered and frames == 1 and (frame_w, frame_h) == (width, height)),
        'FRAME_TEXELS_U': frame_w,
        'FRAME_TEXELS_V': frame_h,
        'FRAME_U': frame_w / width,
        'FRAME_V': frame_h / height,
        'STEP_U': cell_w / width,
        'STEP_V': cell_h / height,
        'ORIGIN_U': origin[0] / width,
        'ORIGIN_V': origin[1] / height,
        'SCREEN_SQUARE': int(params['screenspace_square']),
        'WRAP_S': int(bool(atlas_info.get('wrap_s', True))),
        'WRAP_T': int(bool(atlas_info.get('wrap_t', True))),
    }
    defines['SECONDARY_ATLAS'] = int(secondary_atlas is not None)
    if 'secondary_animation_fps' in params and secondary_atlas is None and secondary_frame_count != 1:
        raise ValueError('Secondary AnimatedTexture requires a validated atlas or a single-frame source.')
    if secondary_atlas is not None:
        # Reuse the same bounded atlas validation for the secondary layer.
        saved = atlas_info
        atlas_info = secondary_atlas
        sw = integer('atlas_width')
        sh = integer('atlas_height')
        fw = integer('frame_width')
        fh = integer('frame_height')
        cw = integer('cell_width')
        ch = integer('cell_height')
        cols = integer('columns')
        rows2 = integer('rows')
        frames2 = integer('frame_count')
        origin2 = atlas_info.get('content_origin', [0, 0])
        if (
            len(origin2) != 2
            or any(isinstance(v, bool) or not isinstance(v, int) or v < 0 for v in origin2)
            or not atlas_info.get('layers') and frames2 > cols * rows2
            or cols * cw > sw
            or rows2 * ch > sh
            or origin2[0] + fw > cw
            or origin2[1] + fh > ch
        ):
            raise ValueError('Invalid secondary atlas bounds.')
        defines.update(
            SECONDARY_LAYERS=int(bool(atlas_info.get('layers'))),
            SECONDARY_TEXELS_U=fw,
            SECONDARY_TEXELS_V=fh,
            SECONDARY_ORIGIN_U=origin2[0] / sw,
            SECONDARY_ORIGIN_V=origin2[1] / sh,
            SECONDARY_FRAME_U=fw / sw,
            SECONDARY_FRAME_V=fh / sh,
            SECONDARY_WRAP_S=int(bool(atlas_info.get('wrap_s', True))),
            SECONDARY_WRAP_T=int(bool(atlas_info.get('wrap_t', True))),
        )
        if 'secondary_animation_fps' in params:
            defines.update(
                SECONDARY_ANIMATION=1,
                SECONDARY_FPS=params['secondary_animation_fps'],
                SECONDARY_COLUMNS=cols,
                SECONDARY_FRAMES=frames2,
                SECONDARY_STEP_U=cw / sw,
                SECONDARY_STEP_V=ch / sh,
            )
        atlas_info = saved
    layers = params.get('layers')
    if layers:
        defines.update(
            GLOBAL_ALPHA=params['global_alpha'],
            ADD_LAYERS=int(params['add_layers']),
            ADDITIVE=int(params['additive']),
            FRESNEL=int(params['fresnel']),
            SCREEN_SQUARE2=int(layers[1]['screenspace_square']),
        )
        if 'secondary_fresnel' in params:
            defines['FRESNEL2'] = int(params['secondary_fresnel'])
        extended = (
            'visual_proxy_program' in params
            or 'live' in params
            or 'bound_proxy_writes' in params
            or params.get('heatsink_phase_input')
            or params['add_layers']
            or params['additive']
            or params['fresnel']
            or params['global_alpha'] != 1
            or params.get('secondary_fresnel', False)
            or layers[0]['tint'] != [1, 1, 1]
            or layers[1]['screenspace_square']
            or any(
                layers[1][key] != default
                for key, default in [
                    ('scroll_rate', 0),
                    ('scroll_scale', 1),
                    ('scale', [1, 1]),
                    ('translate', [0, 0]),
                    ('rotation', 0),
                ]
            )
            or any(
                layers[0][key] != default
                for key, default in [('scale', [1, 1]), ('translate', [0, 0]), ('rotation', 0)]
            )
            or any('noise_translate_min' in layer for layer in layers)
        )
        defines['EXTENDED_LAYERS'] = int(extended)
        for i, layer in enumerate(layers, 1):
            for axis, value in zip('UV', layer.get('noise_translate_min', [0.0, 0.0])):
                defines[f'LAYER{i}_NOISE_MIN_{axis}'] = value
            for axis, value in zip('UV', layer.get('noise_translate_max', [0.0, 0.0])):
                defines[f'LAYER{i}_NOISE_MAX_{axis}'] = value
            for axis, value in zip('RGB', layer['tint']):
                defines[f'LAYER{i}_TINT_{axis}'] = value
            for axis, value in zip('UV', layer['scale']):
                defines[f'LAYER{i}_SCALE_{axis}'] = value
            for axis, value in zip('UV', layer['translate']):
                defines[f'LAYER{i}_TRANSLATE_{axis}'] = value
            for axis, value in zip('UV', layer['center']):
                defines[f'LAYER{i}_CENTER_{axis}'] = value
            defines.update(
                {
                    f'LAYER{i}_ROTATION': layer['rotation'] * math.pi / 180.0,
                    f'LAYER{i}_RATE': layer['scroll_rate'],
                    f'LAYER{i}_ANGLE': layer['scroll_angle'] * math.pi / 180.0,
                    f'LAYER{i}_SCROLL_SCALE': layer['scroll_scale'],
                    f'LAYER{i}_FRESNEL_SHARPNESS': layer['fresnel_sharpness'],
                    f'LAYER{i}_FRESNEL_OUTER': layer['fresnel_outer'],
                    f'LAYER{i}_FRESNEL_INNER': layer['fresnel_inner'],
                }
            )
    else:
        defines['EXTENDED_LAYERS'] = 0
    vertex_color = bool(params.get('vertex_color', False))
    vertex_alpha = bool(params.get('vertex_alpha', False))
    uses_vertex_modulation = vertex_color or vertex_alpha
    has_vertex_color = uses_vertex_modulation or bool(params.get('depth_edge', {}).get('color_stream'))
    vertex_preamble = b'#define RESOURCE_SKIN_HOLOGRAM 1\n'
    if uses_vertex_modulation:
        vertex_preamble += b'#define RESOURCE_SKIN_VERTEX_COLOR 1\n'
        defines.update(PROXY_VERTEX_COLOR=int(vertex_color), PROXY_VERTEX_ALPHA=int(vertex_alpha))
    if motion := params.get('responsive_tsaa'):
        defines.update(
            PROXY_TSAA_RESPONSIVE=1, PROXY_TSAA_THRESHOLD=motion['threshold'], PROXY_TSAA_RAMP=motion['ramp']
        )
    if params.get('heatsink_phase_input'):
        defines['PROXY_HEATSINK_PHASE'] = 1
    opaque_pass = params.get('opaque', False) or camera_monitor
    if opaque_pass:
        defines['PROXY_OPAQUE_ZNEAR'] = 1
    if camera_monitor:
        defines['PROXY_CAMERA_MONITOR'] = 1
    if params.get('additive') or params.get('skinned_mesh_decal'):
        # The native additive pass multiplies the RGB by its alpha, then takes the peak RGB as opacity.
        defines.update(PROXY_PEAK_ADDITIVE=1, PROXY_PEAK_SAMPLE_ALPHA=1)
    if params.get('bound_lstar_heat'):
        defines['PROXY_PEAK_BOUND_ALPHA'] = 1
    if ray := params.get('godray'):
        defines.update(PROXY_GODRAY=1, PROXY_GODRAY_MIN=ray['minimum'], PROXY_GODRAY_SCALE=ray['scale'])
        if params.get('additive'):
            defines.update(PROXY_PEAK_ADDITIVE=1, PROXY_PEAK_SAMPLE_ALPHA=int(ray.get('sample_alpha', True)))
    if edge := params.get('depth_edge'):
        defines.update(
            PROXY_DEPTH_EDGE=1,
            PROXY_EDGE_OPACITY=edge['outline_opacity'],
            PROXY_EDGE_WIDTH=edge['outline_width'],
            PROXY_EDGE_MIN_FALLOFF=edge['outline_falloff'][0],
            PROXY_EDGE_MAX_FALLOFF=edge['outline_falloff'][1],
        )
        if not uses_vertex_modulation:
            defines['PROXY_EDGE_NO_MODULATION'] = 1
            defines['PROXY_EDGE_COLOR_STREAM'] = int(has_vertex_color)
        if params.get('additive'):
            defines.update(PROXY_PEAK_ADDITIVE=1, PROXY_PEAK_SAMPLE_ALPHA=1)
        for index, axis in enumerate('RGB'):
            defines['PROXY_EDGE_COLOR_' + axis] = edge['outline_color'][index]
    rigid = draw_family in {'rgdp', 'rgdc'}
    world = draw_family == 'wldu' and params.get('world_grid_payload')
    if 'bound_proxy_writes' in params:
        if draw_family != 'sknp' or params['bound_proxy_writes'] not in (1, 3, 5):
            raise ValueError('Invalid SKNP runtime proxy shader contract.')
        defines['BOUND_PROXY_WRITES'] = params['bound_proxy_writes']
    if not rigid and not world and draw_family != 'sknp':
        raise ValueError('Unsupported VMT proxy draw family.')
    if world:
        defines.update(PROXY_WORLD_GRID=1, PROXY_RIGID_FRESNEL=1)
    if rigid:
        if not (edge or ray or params.get('rigid_fresnel')) and (
            params.get('fresnel') or params.get('secondary_fresnel')
        ):
            raise ValueError('Rigid VMT proxy Fresnel needs a verified normal-bearing draw.')
        defines['PROXY_RIGID'] = 1
        if params.get('rigid_fresnel'):
            defines['PROXY_RIGID_FRESNEL'] = 1
    if draw_family == 'rgdc':
        defines['PROXY_FLOAT_POSITION'] = 1
    defines['PROXY_SINGLE_LAYER'] = int(params.get('single_texture', False))
    define_text = ''.join(
        '#define ' + key + ' (' + format(_number(value, key), '.17g') + ')\n' for key, value in defines.items()
    )
    if 'visual_proxy_program' in params:
        define_text += shader_defines(params['visual_proxy_program'])
    if 'live' in params:
        define_text += port_vmt_live.defines(params['live'])
    preamble = define_text.encode('ascii')
    pixel = compile_hlsl(SHADERS / 'vmt-proxy-hologram-ps.hlsl', 'ps_5_0', preamble=preamble)
    if world:
        from port_vmt_world_grid import write_world_wrapper

        return write_world_wrapper(folder, pixel)
    from sknp_instancing import INSTANCE_BUFFER, color_stages, compile_variant

    instance_preamble = preamble
    if 'bound_proxy_writes' in params:
        instance_preamble += b'#define BOUND_PROXY_INSTANCED 1\n'
    ipixel = compile_variant(SHADERS / 'vmt-proxy-hologram-ps.hlsl', 'ps_5_0', preamble=instance_preamble)
    if rigid:
        vertex_source = SHADERS / 'rigid-vmt-proxy-vs.hlsl'
        vertex = compile_hlsl(vertex_source, 'vs_5_0', preamble=preamble)
        ivertex = compile_hlsl(
            vertex_source, 'vs_5_0', preamble=preamble + b'#define PROXY_INSTANCE 1\n' + INSTANCE_BUFFER.encode('ascii')
        )
    else:
        vertex_source = SHADERS / 'skinned-color-validation/skinned-color-vs.hlsl'
        vertex = compile_hlsl(vertex_source, 'vs_5_0', preamble=vertex_preamble)
        ivertex = compile_variant(vertex_source, 'vs_5_0', preamble=vertex_preamble)
    digest = shader_identity(pixel, vertex, ipixel, ivertex)
    guid, ps, vs = (
        int.from_bytes(sha256(f'resource:{draw_family}:vmt-proxies:{digest}:{stage}'.encode()).digest()[:8], 'little')
        for stage in ('set', 'pixel', 'vertex')
    )
    # Same normal-bearing SKNP hologram stream and stage masks as the existing
    # verified write_hologram_wrapper; only the authored PS changes.
    flags = 0x0004034002000101 if uses_vertex_modulation else 0x0004030002000101
    vertex_input = 0x02005212 if uses_vertex_modulation else 0x02005202
    if rigid:
        flags = 0x0004034002000001 if has_vertex_color else 0x0004030002000001
        flags |= 0x100 if params.get('additive') else 0
        vertex_input = 0x02000212 if has_vertex_color else 0x02000002
        if (edge or params.get('rigid_fresnel')) and not has_vertex_color:
            vertex_input = 0x02000202
    if draw_family == 'rgdc':
        # Position encoding is independent of whether the material consumes COLOR0.
        flags = 0x0004034002000101 if has_vertex_color else 0x0004030002000101
        vertex_input = 0x02000211
    count = 0x01000000000000FF
    ps_header = struct.pack('<QIIIIQQ', count, 0, 0, len(pixel), 24, flags, 0)
    vs_header = struct.pack('<QIIIIQQ', count, 0, 0, len(vertex), 24, vertex_input, flags)
    pstage, vstage = color_stages(pixel, vertex, ipixel, ivertex, vertex_input, flags, blended=not opaque_pass)
    if draw_family == 'rgdc' or edge or (rigid and uses_vertex_modulation and (params.get('additive') or ray)):
        from sknp_instancing import build_stage

        pstage = build_stage(
            0x020002000100FF, [(pixel, flags, 0), (ipixel, flags | 0x40, 0), (0, flags, 0), (1, flags | 0x40, 0)]
        )
    texture_slots = 1 if camera_monitor else 9
    header = b'MSW\x03\x01' + struct.pack('<QQHHHBBII', ps, vs, texture_slots, 0, 3, 0, 0, 37, 37 + len(pstage))
    path = folder / f'0x{guid:016X}.msw'
    path.write_bytes(header + pstage + vstage)
    return path

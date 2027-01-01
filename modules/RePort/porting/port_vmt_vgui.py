"""Compile VGUI materials of 1 image or of 2 layers for the flat panels of Season 3 (RGDU)."""

from hashlib import sha256
import json
import math
from pathlib import Path
import struct
import sys
from rut_scratch import TemporaryDirectory

HERE = Path(__file__).resolve().parent
SHADERS = HERE / "shader_tool" / "converter-prototype"
LAYERS = {"0": "$basetexture", "1": "$texture2"}
ROLES = {"0": "albedoTexture", "1": "scrollLayerTexture"}
FLAGS = {"$translucent", "$vertexcolor", "$vertexalpha", "$ignorez", "$no_fullbright"}
SCRIPT_UV_CONTRACT = "rgdu-script-uv-v1"
SCRIPT_UV_COOKIE = 0x31565556  # VUV1
APPROXIMATION = "Compatible two-layer VGUI modulation with authored transforms and source textures."


# Settings that change nothing on a panel: it is flat, drawn at full brightness over everything, and never fades with the distance.
PLAIN = {
    "$ignorez", "$znearer", "$nodecal", "$nocull", "$nofog", "$model", "$no_fullbright", "$allowoverbright", "$use_in_fillrate_mode",
    "$shadersrgbread360", "$surfaceprop", "$detailscale", "$dofenable", "$angle", "nolod", "$nolod", "nonice",
    "$vertcoloristint", "$vertcolor_is_tint",  # The color of a panel always multiplies its image.
}
DRAWN = {"$translucent", "$additive", "$vertexcolor", "$vertexalpha", "$alphatest", "$alphatestreference", "$alpha", "$color", "$color2"}
TRANSFORMS = {"$basetexturetransform": 1, "$texture2transform": 2}
ON_SCREEN = "$screenspacecoordssquare2"  # The 2nd image lies on the screen, as wide as it is high, and not on the panel.
IMAGE_NOTE = "This image is drawn by a panel of the game's menus or HUD (VGUI)."


def is_panel_image(parsed):
    """1 image that takes its color and opacity from the panel and is drawn over everything."""
    return parsed["shader"] in {"basic", "unlitgeneric"} and "$texture2" not in parsed["values"]


def is_additive(parsed):
    """Whether the panel adds its light to what is behind it. The Season 3 material that it is made from follows this."""
    from port_vmt_visual_math import number

    return number(parsed["values"].get("$additive", "0")) != 0


def widget_pixels(pixels, *, additive, premultiplied):
    """The sRGB RGBA pixels of a panel material as an image style of a RUI widget draws them the same way.

    The style draws rgb over background * (1 - alpha), and multiplies rgb by alpha first unless it is premultiplied. The
    blend happens in linear light. Light that is only added covers nothing: alpha 0. A style that is not premultiplied
    cannot draw that, so there the light is as solid as it is bright.
    """
    from texture_recolor import _LINEAR, _from_linear

    result = bytearray(pixels)
    for at in range(0, len(result), 4):
        rgb, alpha = [_LINEAR[value] for value in result[at : at + 3]], result[at + 3] / 255
        if additive and premultiplied:
            result[at + 3] = 0
            continue
        if additive:
            alpha = max(rgb)
            rgb = [value / alpha if alpha else 0 for value in rgb]
        elif premultiplied:
            rgb = [value * alpha for value in rgb]
        result[at : at + 4] = bytes((*map(_from_linear, rgb), round(255 * alpha)))
    return bytes(result)


def _place(visual, layer, moves):
    """Give a layer the place that a texture transform sets: scale and turn around the center, then move."""
    from port_vmt_visual_math import UV_SINKS

    for field, start in (("scale", [1.0]), ("rotation", [0.0]), ("center", [0.5]), ("translate", [0.0])):
        macros, value = UV_SINKS[layer, field], moves.get(field, start)
        visual.bind(macros, value * len(macros) if len(value) == 1 else value)


def _written_transform(text):
    """The parts of a transform that the VMT writes out itself: center x y scale x y rotate a translate x y."""
    from port_vmt_visual_math import number

    words, result = text.strip(' "').casefold().split(), {}
    while words:
        name, count = words.pop(0), 0
        while count < min(2, len(words)) and not words[count].isalpha():
            count += 1
        if name not in {"center", "scale", "rotate", "translate"} or not count:
            raise ValueError(f"Unknown texture transform: {text}")
        result["rotation" if name == "rotate" else name] = [number(word) for word in words[:count]]
        del words[:count]
    return result


def _inspect_layers(parsed):
    """1 image, or 2 that multiply each other, with the settings and proxies that every flat panel can have."""
    from port_vmt_proxies import _vector
    from port_vmt_visual_math import OPERATORS, VisualMath, number, references

    values, proxies = parsed["values"], parsed["proxies"]
    single = "$texture2" not in values
    if parsed["shader"] not in ({"basic", "unlitgeneric"} if single else {"unlittwotexture"}):
        raise ValueError(f"A panel has no conversion for the shader {parsed['shader']} with these images.")
    if not values.get("$basetexture") or not single and not values["$texture2"]:
        raise ValueError("A panel image needs a texture.")
    read = {
        value.casefold().partition("[")[0]
        for proxy in proxies if proxy["name"] in {"texturetransform", "texturescroll", "animatedtexture"}
        for value in proxy["values"].values() if value.startswith("$")
    }
    scratch = (references(proxies) | read) - DRAWN - set(LAYERS.values()) - TRANSFORMS.keys()
    unknown = values.keys() - PLAIN - DRAWN - scratch - set(LAYERS.values()) - TRANSFORMS.keys() - (set() if single else {ON_SCREEN})
    if left := {*(name for name in unknown if values[name].strip() not in {"0", "0.0"}), *parsed["other_blocks"]}:  # 0 is off.
        raise ValueError("A panel image has no conversion for: " + ", ".join(sorted(left)))

    def on(name):
        return number(values.get(name, "0")) != 0

    opacity = number(values.get("$alpha", "1"))
    if not 0 <= opacity <= 1:
        raise ValueError("The opacity of a panel image must be from 0 to 1.")
    result = {"PANEL_LAYERS": 1, "opacity": opacity}
    if single:
        result["SINGLE_PANEL"] = 1
    elif on(ON_SCREEN):
        result["SCREEN_OVERLAY"] = 1
    if on("$alphatest"):
        result["ALPHA_TEST"] = number(values.get("$alphatestreference", "0.5"))
    result.update({macro: 1 for macro, name in (("NO_VERTEX_COLOR", "$vertexcolor"), ("NO_VERTEX_ALPHA", "$vertexalpha")) if not on(name)})
    if not on("$translucent") and not on("$vertexalpha"):
        result["SOLID"] = 1  # The opacity of the image is only its cutoff.
    tint = [1.0] * 3
    for name in ("$color", "$color2"):
        if name in values:
            tint = [a * b for a, b in zip(tint, _vector(values[name], name, 3))]
    if tint != [1.0] * 3:
        result["tint"] = tint
    visual = VisualMath(values, {"$alpha": [opacity]}, scratch, {})
    layers = {TRANSFORMS[name]: _written_transform(values[name]) for name in TRANSFORMS if name in values}
    for proxy in proxies:
        name, fields = proxy["name"], proxy["values"]
        if name in OPERATORS:
            visual.apply(name, fields)
        elif name == "texturetransform":
            layer = TRANSFORMS.get(fields.get("resultvar", "").casefold())
            parts = {"translatevar": "translate", "scalevar": "scale", "rotatevar": "rotation", "centervar": "center"}
            if not layer or fields.keys() - parts.keys() - {"resultvar"}:
                raise ValueError("A texture transform of a panel must move 1 of its images.")
            layers[layer] = {parts[key]: visual.read(value) for key, value in fields.items() if key in parts}
        elif name == "texturescroll":
            layer = TRANSFORMS.get(fields.get("texturescrollvar", "").casefold())
            rate, angle, scale = (
                visual.read(fields.get(key, start))
                for key, start in (("texturescrollrate", 1), ("texturescrollangle", 0), ("texturescale", 1))
            )
            if not layer or any(len(part) != 1 or not isinstance(part[0], float) for part in (rate, angle, scale)) or scale[0] <= 0:
                raise ValueError("Unsupported VGUI scroll parameters.")
            turn = math.radians(angle[0])
            moved = []
            for share in (math.cos(turn), math.sin(turn)):
                moved.append(len(visual.instructions))
                visual.instructions.append(("linearramp", [rate[0] * share, 0.0]))
            layers[layer] = {"translate": moved, "scale": scale, "center": [0.0]}
        elif name == "animatedtexture":
            slot = {field: slot for slot, field in LAYERS.items()}.get(fields.get("animatedtexturevar", "").casefold())
            rate = visual.read(fields.get("animatedtextureframerate", 15))
            if slot is None or slot == "1" and single or len(rate) != 1 or not isinstance(rate[0], float):
                raise ValueError("Unsupported frame animation of a panel image.")
            result[f"FRAME_RATE_{slot}"] = rate[0]
        else:
            raise ValueError(f"A panel image has no conversion for the proxy {name}.")
    for layer, moves in layers.items():
        result[f"MOVED_{layer - 1}"] = 1
        _place(visual, layer, moves)
    if program := visual.finish():
        result["visual_program"] = program
    elif visual.sinks:  # A transform that stays as it is.
        result.update({key: math.radians(value) if key.endswith("_ROTATION") else value for key, value in visual.sinks.items()})
    return result


def uses_builtin_white(parsed):
    from vmt_recipe_registry import matches

    return matches("vgui-builtin-white", parsed)


def _inspect_panel_noise(parsed):
    from port_vmt_visual_math import number

    values = parsed["values"]
    if (
        parsed["shader"] != "unlittwotexture"
        or parsed["other_blocks"]
        or values.keys() != set(LAYERS.values()) | {"$translucent", "$selfillum"}
        or values["$translucent"] != "0"
        or values["$selfillum"] != "1"
        or any(not values[field] for field in LAYERS.values())
        or len(parsed["proxies"]) != 1
    ):
        raise ValueError("Expected an opaque VGUI screen with two unlit layers.")
    noise = parsed["proxies"][0]
    fields = noise["values"]
    if (
        noise["name"] != "uniformnoise"
        or fields.keys() != {"resultvar", "minval", "maxval"}
        or fields["resultvar"].casefold() not in {"$color", "$alpha"}
    ):
        raise ValueError("Expected one color or alpha UniformNoise writer on the VGUI panel.")
    low, high = sorted(number(fields[k]) for k in ("minval", "maxval"))
    if low < 0 or high > 1:
        raise ValueError("Expected a normalized VGUI modulation range.")
    if fields["resultvar"].casefold() == "$alpha":
        # TF2 marks alpha-writing materials at initialization and selects the
        # translucent snapshot if the current material alpha differs from 1.
        if high >= 1:
            raise ValueError("VGUI alpha noise must stay in the translucent draw range.")
        return {"ALPHA_NOISE_PANEL": 1, "ALPHA_NOISE_MIN": low, "ALPHA_NOISE_MAX": high}
    return {"OPAQUE_PANEL": 1, "COLOR_NOISE_MIN": low, "COLOR_NOISE_MAX": high}


def _inspect_script_uv(parsed):
    from port_vmt_proxies import _vector

    values = parsed["values"]
    flags = {"$translucent", "$vertexcolor", "$vertexalpha", "$ignorez"}
    optional = {"$surfaceprop", "$additive"}
    if (
        parsed["shader"] != "unlittwotexture"
        or parsed["other_blocks"]
        or any(values.get(key) != "1" for key in flags)
        or not all(values.get(key) for key in LAYERS.values())
        or values.get("$surfaceprop", "default") != "default"
        or len(parsed["proxies"]) != 2
    ):
        raise ValueError("Expected an explicit VGUI script UV input for a depth-disabled panel.")
    transform, script = parsed["proxies"]
    fields = {key: value.casefold() for key, value in transform["values"].items()}
    script_fields = {key: value.casefold() for key, value in script["values"].items()}
    if transform["name"] != "texturetransform" or script["name"] != "scriptmodify":
        raise ValueError("The VGUI UV input must follow the authored transform and callback order.")
    required = flags | set(LAYERS.values()) | {"$scale"}
    if (
        script_fields == {"scriptfuncname": "vmtcallback_compasstickeroffset", "resultvar": "$offset"}
        and fields == {"scalevar": "$scale", "translatevar": "$offset", "resultvar": "$basetexturetransform"}
        and required | {"$offset"} <= values.keys() <= required | {"$offset"} | optional
        and values.get("$additive") == "1"
    ):
        scale = _vector(values["$scale"], "$scale", 2)
        _vector(values["$offset"], "$offset", 2)
        return {"SCRIPT_UV": 1, "SCRIPT_UV_SCALE": 0, "UV_X": scale[0], "UV_Y": scale[1]}
    if (
        script_fields == {"scriptfuncname": "vmtcallback_superbarfill", "resultvar": "$scale"}
        and fields == {"scalevar": "$scale", "centervar": "$center", "resultvar": "$basetexturetransform"}
        and required | {"$center"} <= values.keys() <= required | {"$center"} | optional
        and values.get("$additive", "0") == "0"
    ):
        center = _vector(values["$center"], "$center", 2)
        _vector(values["$scale"], "$scale", 2)
        return {"SCRIPT_UV": 1, "SCRIPT_UV_SCALE": 1, "UV_X": center[0], "UV_Y": center[1]}
    raise ValueError("Unsupported VGUI script callback, transform, or material state.")


def _inspect_white(parsed):
    """The second image over the whole screen, scrolling. The first is the plain white of the engine."""
    from port_vmt_visual_math import number

    values, proxies = parsed["values"], parsed["proxies"]
    if (
        parsed["shader"] != "unlittwotexture"
        or parsed["other_blocks"]
        or values.keys() - (FLAGS | set(LAYERS.values()) | {"$dofenable", "$dofenabled", "$screenspacecoordssquare2"})
        or values.get("$translucent") != "1"
        or any(values.get(flag, "0") not in {"0", "1"} for flag in FLAGS)
        or any(values.get(flag, "0") != "0" for flag in ("$dofenable", "$dofenabled"))
        or len(proxies) != 1
        or proxies[0]["name"] != "texturescroll"
        or proxies[0]["values"].get("texturescrollvar", "").casefold() != "$texture2transform"
        or proxies[0]["values"].keys() - {"texturescrollvar", "texturescrollrate", "texturescrollangle", "texturescale"}
    ):
        raise ValueError("Expected a translucent VGUI panel whose second image scrolls over the screen.")
    rate, angle, scale = (
        number(proxies[0]["values"].get(key, start))
        for key, start in (("texturescrollrate", 1), ("texturescrollangle", 0), ("texturescale", 1))
    )
    if scale <= 0:
        raise ValueError("Unsupported VGUI scroll parameters.")
    return {"SCROLL_U": rate * math.cos(math.radians(angle)), "SCROLL_V": rate * math.sin(math.radians(angle)), "SCROLL_SCALE": scale}


def inspect_vgui(parsed, *, runtime_proxy_contract=None):
    if any(proxy["name"] == "scriptmodify" for proxy in parsed["proxies"]):
        if runtime_proxy_contract != SCRIPT_UV_CONTRACT:
            raise ValueError("A script of the running game moves the texture of this panel (ScriptModify).")
        return _inspect_script_uv(parsed)
    if parsed["values"].get("$selfillum") == "1" and parsed["values"].get("$translucent") == "0":
        return _inspect_panel_noise(parsed)
    if uses_builtin_white(parsed):
        return _inspect_white(parsed)
    return _inspect_layers(parsed)


def _wrapper(folder, transform, sampling=()):
    from sknp_instancing import build_stage
    from shader_identity import shader_identity
    from windows_shader_compiler import compile_hlsl

    values = {**transform, **dict(sampling)}
    program = values.pop("visual_program", None)
    opacity = values.pop("opacity", 1)
    if not values.get("SINGLE_PANEL"):  # A single image has them as constants of the material.
        values["GLOBAL_ALPHA"] = opacity
        values.update(zip(("TINT_R", "TINT_G", "TINT_B"), values.get("tint", (1, 1, 1))))
    values.pop("tint", None)
    preamble = "".join(f"#define {name} ({value:.17g})\n" for name, value in values.items()).encode("ascii")
    if program:
        from port_vmt_visual_math import shader_defines

        preamble += shader_defines(program).encode("ascii")
    batched = b"#define BATCHED 1\n"
    ordinary_ps = compile_hlsl(SHADERS / "vgui_layers_ps.hlsl", "ps_5_0", preamble=preamble)
    batched_ps = compile_hlsl(SHADERS / "vgui_layers_ps.hlsl", "ps_5_0", preamble=preamble + batched)
    ordinary_vs = compile_hlsl(SHADERS / "vgui_layers_vs.hlsl", "vs_5_0")
    batched_vs = compile_hlsl(SHADERS / "vgui_layers_vs.hlsl", "vs_5_0", preamble=batched)
    digest = shader_identity(ordinary_ps, batched_ps, ordinary_vs, batched_vs)
    identity, ps, vs = (
        int.from_bytes(sha256(f"resource:rgdu:vgui-layers:{digest}:{key}".encode()).digest()[:8], "little")
        for key in ("set", "ps", "vs")
    )
    varying = 0x0000004002000000
    pixel_inputs = varying | int(bool(values.get("SCREEN_SQUARE") or values.get("SCREEN_OVERLAY")))
    pixel_stage = build_stage(
        0x020002000100FF,
        [
            (ordinary_ps, pixel_inputs, 0),
            (batched_ps, pixel_inputs | 0x40, 0),
            (None, pixel_inputs, 0),
            (None, pixel_inputs | 0x40, 0),
        ],
    )
    vertex_stage = build_stage(
        0x000200000100FF,
        [
            (ordinary_vs, 0x02000011, varying | 1),
            (batched_vs, 0x02000051, varying | 0x41),
        ],
    )
    header = b"MSW\x03\x01" + struct.pack(
        "<QQHHHBBII", ps, vs, 1 if values.get("SINGLE_PANEL") else 2, 0, 3, 0, 0, 37, 37 + len(pixel_stage)
    )
    wrapper = folder / f"0x{identity:016X}.msw"
    wrapper.write_bytes(header + pixel_stage + vertex_stage)
    return wrapper


def convert_vgui(
    source,
    destination,
    package_name,
    material_name,
    source_root,
    template,
    policy="compatible",
    *,
    cancel=None,
    runtime_proxy_contract=None,
):
    for path in (SHADERS.parent, SHADERS):
        if str(path) not in sys.path:
            sys.path.insert(0, str(path))
    import port_materials as materials
    from import_spline_vmt import vtf_to_dds
    from material_creator import save_project
    from port_vtf_atlas import build_atlas, inspect_vtf_frames

    if policy != "compatible":
        raise ValueError("Strict policy requires original VGUI composite pixel equivalence.")
    parsed = materials.parse_vmt(materials.shown_text(source, source_root))
    transform = inspect_vgui(parsed, runtime_proxy_contract=runtime_proxy_contract)
    state = json.loads(template.read_bytes())
    additive = is_additive(parsed)
    expected_shader = 0xADA3A7FF96EC9700 if additive else 0xF4E091DEB05F05D3
    if (
        int(str(state.get("shaderSet", "0x0")), 0) != expected_shader
        or state.get("shaderType") != "rgdu"
        or state.get("depthStencilFlags") != "0x0"
        or any(
            int(str(state.get(f, "0x0")), 0)
            for f in (
                "$depthShadowMaterial",
                "$depthPrepassMaterial",
                "$depthVSMMaterial",
                "$depthShadowTightMaterial",
                "$colpassMaterial",
                "$textureAnimation",
            )
        )
    ):
        raise ValueError(f"The Season 3 material {template.stem} does not have the draw state that a panel needs.")
    constants = template.with_suffix(".uber").read_bytes()
    image = bool(transform.get("SINGLE_PANEL"))
    if image:
        constants = bytearray(constants)
        struct.pack_into("<3f", constants, 356, *transform.get("tint", (1, 1, 1)))
        struct.pack_into("<f", constants, 144, transform["opacity"])
        constants = bytes(constants)
    textures = {}
    sampling = {}
    builtin_white = uses_builtin_white(parsed)
    if builtin_white:
        sampling["SCREEN_SQUARE"] = 1
        sampling["NO_VERTEX_COLOR"] = int(parsed["values"].get("$vertexcolor") != "1")
        sampling["NO_VERTEX_ALPHA"] = int(parsed["values"].get("$vertexalpha") != "1")
    with TemporaryDirectory(prefix="rpt-vgui-") as temp:
        folder = Path(temp)
        for slot, field in LAYERS.items():
            materials._cancel(cancel)
            if slot == "0" and builtin_white or slot == "1" and image:
                continue
            found = materials._texture_path(source, parsed["values"][field], source_root)
            info = inspect_vtf_frames(found)
            frames = info["frames"] if transform.get("PANEL_LAYERS") else 1
            if frames != info["frames"]:
                raise ValueError("This kind of panel requires images without frames.")
            for axis, dimension in (("s", "width"), ("t", "height")):
                if not info[f"wrap_{axis}"]:
                    sampling[f"CLAMP_{slot}_{axis.upper()}"] = 0.5 / info[dimension]
            textures[slot] = folder / f"layer-{slot}.dds"
            if frames == 1:
                textures[slot].write_bytes(vtf_to_dds(found.read_bytes(), name=found))
                from batch_work_cache import made_dds

                made_dds(textures[slot], 'vtf', found.read_bytes())
            else:
                atlas = build_atlas(found, textures[slot], cancel=cancel, srgb=True)
                if not atlas.get("layers"):
                    raise ValueError(f"{found.name} has more frames than a panel image can hold.")
                sampling[f"FRAMES_{slot}"] = frames
            if slot == "0":
                state.update(width=info["width"], height=info["height"])
        roles = {"0": ROLES["0"]} if image else ROLES
        state.update({"$textures": {slot: ROLES[slot] for slot in textures}, "$textureTypes": roles})
        manifest = save_project(
            destination, package_name, material_name, state, constants, _wrapper(folder, transform, sampling), textures
        )
    warnings = [IMAGE_NOTE if image else APPROXIMATION]
    if builtin_white:
        warnings.append("VGUI depth uses the selected S3 UI draw state.")
    program = transform.get("visual_program") or {"instructions": ()}
    if transform.get("OPAQUE_PANEL") or transform.get("ALPHA_NOISE_PANEL") or any(
        operation in {"uniformnoise", "gaussiannoise"} for operation, _ in program["instructions"]
    ):
        from port_vmt_proxies import NOISE_WARNING

        warnings.append(NOISE_WARNING)
    receipt = {
        "route": "rgdu-vgui-image" if image else "rgdu-vgui-two-layer",
        "source": str(source),
        "source_values": parsed["values"],
        "source_proxy_metadata": parsed["proxies"],
        "layer_transform": transform,
        "builtin_white": builtin_white,
        "warnings": warnings,
    }
    if transform.get("SCRIPT_UV"):
        warnings.append("A script of the running game sets how this panel is filled. It is drawn only while the game sends those values.")
        receipt["runtime_input_contract"] = {
            "schema": SCRIPT_UV_CONTRACT,
            "cookie": SCRIPT_UV_COOKIE,
            "pixel_command_slot": "b13",
            "command_bytes": 32,
            "pixel_instanced_rows_slot": "t127",
            "row_bytes": 16,
            "component": "scale" if transform["SCRIPT_UV_SCALE"] else "translation",
            "sample": "resolved transform input at native bind order before the subsequent ScriptModify write",
            "live_verified": False,
        }
    (destination / "material-conversion.json").write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")
    return manifest

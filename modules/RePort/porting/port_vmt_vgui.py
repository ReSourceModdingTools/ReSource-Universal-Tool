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


IMAGE_FLAGS = {"$translucent", "$vertexcolor", "$vertexalpha", "$ignorez"}
# Settings that change nothing on a panel: it is always drawn at full brightness and never fades with the distance.
IMAGE_PLAIN = {"$no_fullbright", "$use_in_fillrate_mode", "$shadersrgbread360", "$nofog"}
IMAGE_NOTE = "This image is drawn by a panel of the game's menus or HUD (VGUI)."


def is_panel_image(parsed):
    """1 image that takes its color and opacity from the panel and is drawn over everything."""
    return (
        parsed["shader"] in {"basic", "unlitgeneric"}
        and "$texture2" not in parsed["values"]
        and all(parsed["values"].get(flag) == "1" for flag in IMAGE_FLAGS)
    )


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


def _inspect_image(parsed):
    from port_vmt_visual_math import OPERATORS, UV_SINKS, VisualMath, number, references

    values = parsed["values"]
    scratch = references(parsed["proxies"])
    known = IMAGE_FLAGS | IMAGE_PLAIN | scratch | {"$basetexture", "$alpha", "$alphatest", "$alphatestreference", "$additive"}
    if parsed["other_blocks"] or values.keys() - known:
        raise ValueError("A panel image has no conversion for: " + ", ".join(sorted({*values.keys() - known, *parsed["other_blocks"]})))
    if not values.get("$basetexture") or values.get("$additive", "0") != "0":
        raise ValueError("A panel image needs a texture and must not be additive.")
    opacity = number(values.get("$alpha", "1"))
    if not 0 <= opacity <= 1:
        raise ValueError("The opacity of a panel image must be from 0 to 1.")
    result = {"SINGLE_PANEL": 1, "opacity": opacity}
    if values.get("$alphatest", "0") == "1":
        result["ALPHA_TEST"] = number(values.get("$alphatestreference", "0.5"))
    if not parsed["proxies"]:
        return result
    *steps, transform = parsed["proxies"]
    fields = {key: value.casefold() for key, value in transform["values"].items()}
    if (
        transform["name"] != "texturetransform"
        or fields.keys() != {"rotatevar", "resultvar"}
        or fields["resultvar"] != "$basetexturetransform"
        or any(step["name"] not in OPERATORS for step in steps)
    ):
        raise ValueError("A panel image can only turn around its middle.")
    visual = VisualMath(values, {}, scratch, {})
    for step in steps:
        visual.apply(step["name"], step["values"])
    visual.bind(UV_SINKS[1, "rotation"], visual.read(fields["rotatevar"]))
    result.update(TURNING_PANEL=1, visual_program=visual.finish())
    return result


def uses_builtin_white(parsed):
    from vmt_recipe_registry import matches

    return matches("vgui-builtin-white", parsed)


def _inspect_damage(parsed):
    values = parsed["values"]
    required = {"$additive", "$translucent", "$vertexcolor", "$rotatespeed", *LAYERS.values()}
    optional = {"$surfaceprop", "$dofenable"}
    if (
        parsed["shader"] != "unlittwotexture"
        or parsed["other_blocks"]
        or not required <= values.keys() <= required | optional
        or any(values[flag] != "1" for flag in ("$additive", "$translucent", "$vertexcolor"))
        or values.get("$dofenable", "0") != "0"
        or values.get("$surfaceprop", "default") != "default"
        or any(not values[field] for field in LAYERS.values())
        or len(parsed["proxies"]) != 2
    ):
        raise ValueError("Expected an additive VGUI overlay with vertex tint.")
    sine, transform = parsed["proxies"]
    if (
        sine["name"] != "sine"
        or sine["values"].get("resultvar", "").casefold() != "$rotatespeed"
        or sine["values"].keys() - {"sinemin", "sinemax", "sineperiod", "resultvar"}
        or transform["name"] != "texturetransform"
        or {key: value.casefold() for key, value in transform["values"].items()}
        != {"rotatevar": "$rotatespeed", "resultvar": "$basetexturetransform"}
    ):
        raise ValueError("Expected Sine driving a centered VGUI base texture rotation.")
    low, high, period = (
        float(sine["values"].get(field, value))
        for field, value in (("sinemin", "0"), ("sinemax", "1"), ("sineperiod", "1"))
    )
    if period <= 0 or not all(math.isfinite(value) and abs(value) <= 1e6 for value in (low, high, period)):
        raise ValueError("Unsupported VGUI sine rotation parameters.")
    return {
        "BASE_ROTATION_MIN": low,
        "BASE_ROTATION_MAX": high,
        "BASE_ROTATION_PERIOD": period,
        "NO_VERTEX_ALPHA": 1,
        "ADDITIVE_OVERLAY": 1,
    }


def _inspect_attacker(parsed):
    from port_vmt_proxies import _vector
    from port_vmt_visual_math import BASE_SINKS, UV_SINKS, VisualMath, number

    values = parsed["values"]
    flags = {"$znearer", "$nodecal", "$nofog", "$translucent", "$vertexcolor", "$vertexalpha", "$ignorez"}
    scratch = {"$scroll", "$t2scale", "$t2rot"}
    expected = flags | scratch | set(LAYERS.values()) | {"$t2offset", "$color", "$color2"}
    if (
        parsed["shader"] != "unlittwotexture"
        or parsed["other_blocks"]
        or values.keys() != expected
        or any(values[k] != "1" for k in flags)
        or any(not values[field] for field in LAYERS.values())
        or number(values["$t2offset"]) != 0
        or len(parsed["proxies"]) != 3
    ):
        raise ValueError("Expected a depth-disabled vertex-tinted VGUI noise overlay.")
    noise_x, noise_y, transform = parsed["proxies"]
    fields = {
        "translatevar": "$scroll",
        "scalevar": "$t2scale",
        "rotatevar": "$t2rot",
        "resultvar": "$texture2transform",
    }
    if (
        transform["name"] != "texturetransform"
        or {key: value.casefold() for key, value in transform["values"].items()} != fields
    ):
        raise ValueError("Expected the VGUI noise to drive the second-layer transform.")
    visual = VisualMath(values, {key: [1.0] * len(macros) for key, macros in BASE_SINKS.items()}, scratch, {})
    for index, proxy in enumerate((noise_x, noise_y)):
        if proxy["name"] != "uniformnoise" or proxy["values"].get("resultvar", "").casefold() != f"$scroll[{index}]":
            raise ValueError("Expected independent UniformNoise inputs for each VGUI UV axis.")
        visual.apply("uniformnoise", proxy["values"])
    visual.bind_uv(2, "translate", "$scroll")
    scale = visual.read("$t2scale")
    rotation = visual.read("$t2rot")
    if len(scale) not in {1, 2} or len(rotation) != 1 or any(value <= 0 for value in scale):
        raise ValueError("Invalid VGUI noise UV scale or rotation.")
    visual.bind(UV_SINKS[2, "scale"], scale * 2 if len(scale) == 1 else scale)
    visual.bind(UV_SINKS[2, "rotation"], rotation)
    result = {"VISUAL_NOISE": 1, "visual_program": visual.finish()}
    for layer, field in enumerate(("$color", "$color2"), 1):
        result.update(zip((f"LAYER{layer}_TINT_{channel}" for channel in "RGB"), _vector(values[field], field, 3)))
    return result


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


def inspect_vgui(parsed, *, runtime_proxy_contract=None):
    if is_panel_image(parsed):
        return _inspect_image(parsed)
    if any(proxy["name"] == "scriptmodify" for proxy in parsed["proxies"]):
        if runtime_proxy_contract != SCRIPT_UV_CONTRACT:
            raise ValueError("A script of the running game moves the texture of this panel (ScriptModify).")
        return _inspect_script_uv(parsed)
    if parsed["values"].get("$translucent") == "0":
        return _inspect_panel_noise(parsed)
    if parsed["values"].get("$znearer") == "1":
        return _inspect_attacker(parsed)
    if parsed["values"].get("$additive") == "1":
        return _inspect_damage(parsed)
    values = parsed["values"]
    screen_square = uses_builtin_white(parsed)
    optional = {"$dofenable", "$angle"}
    if screen_square:
        optional.update(("$dofenabled", "$screenspacecoordssquare2"))
    if (
        parsed["shader"] != "unlittwotexture"
        or parsed["other_blocks"]
        or values.keys() - (FLAGS | set(LAYERS.values()) | optional)
        or (
            screen_square
            and (values.get("$translucent") != "1" or any(values.get(flag, "0") not in {"0", "1"} for flag in FLAGS))
        )
        or (not screen_square and any(values.get(f) != "1" for f in FLAGS))
        or any(values.get(flag, "0") != "0" for flag in ("$dofenable", "$dofenabled"))
        or any(not values.get(layer) for layer in LAYERS.values())
        or not parsed["proxies"]
    ):
        raise ValueError("Expected a translucent, depth-disabled VGUI panel with vertex modulation.")
    proxies = parsed["proxies"]
    if not screen_square and len(proxies) == 2 and "$angle" in values:
        ramp, transform = proxies
        if (
            ramp["name"] != "linearramp"
            or ramp["values"].get("resultvar", "").casefold() != "$angle"
            or ramp["values"].keys() - {"rate", "initialvalue", "resultvar"}
            or transform["name"] != "texturetransform"
            or {key: value.casefold() for key, value in transform["values"].items()}
            != {"rotatevar": "$angle", "resultvar": "$texture2transform"}
        ):
            raise ValueError("Expected a LinearRamp driving one centered VGUI layer rotation.")
        rate = float(ramp["values"].get("rate", "1"))
        initial = float(ramp["values"].get("initialvalue", "0"))
        if not all(math.isfinite(value) and abs(value) <= 1e6 for value in (rate, initial)):
            raise ValueError("Unsupported VGUI rotation parameters.")
        return 0.0, 0.0, 1.0, rate, initial
    if len(proxies) != 1 or "$angle" in values:
        raise ValueError("Unexpected proxy or variable in scrolling VGUI material.")
    proxy = proxies[0]
    fields = proxy["values"]
    if (
        proxy["name"] != "texturescroll"
        or fields.get("texturescrollvar", "").casefold() != "$texture2transform"
        or fields.keys() - {"texturescrollvar", "texturescrollrate", "texturescrollangle", "texturescale"}
    ):
        raise ValueError("Expected one VGUI TextureScroll writing the second layer.")
    rate = float(fields.get("texturescrollrate", "1"))
    angle = float(fields.get("texturescrollangle", "0"))
    scale = float(fields.get("texturescale", "1"))
    if not all(math.isfinite(v) and abs(v) <= 1e6 for v in (rate, angle, scale)) or scale <= 0:
        raise ValueError("Unsupported VGUI scroll parameters.")
    radians = math.radians(angle)
    return rate * math.cos(radians), rate * math.sin(radians), scale


def _wrapper(folder, transform, sampling=()):
    from sknp_instancing import build_stage
    from windows_shader_compiler import compile_hlsl

    names = ("SCROLL_U", "SCROLL_V", "SCROLL_SCALE", "ROTATION_RATE", "ROTATION_START")
    values = dict(transform) if isinstance(transform, dict) else dict(zip(names, transform))
    values.update(sampling)
    program = values.pop("visual_program", None)
    values.pop("opacity", None)  # A constant of the material.
    if "ROTATION_RATE" in values:
        values["ROTATE_LAYER"] = 1
    preamble = "".join(f"#define {name} ({value:.17g})\n" for name, value in values.items()).encode("ascii")
    if program:
        from port_vmt_visual_math import shader_defines

        preamble += shader_defines(program).encode("ascii")
    batched = b"#define BATCHED 1\n"
    ordinary_ps = compile_hlsl(SHADERS / "vgui_layers_ps.hlsl", "ps_5_0", preamble=preamble)
    batched_ps = compile_hlsl(SHADERS / "vgui_layers_ps.hlsl", "ps_5_0", preamble=preamble + batched)
    ordinary_vs = compile_hlsl(SHADERS / "vgui_layers_vs.hlsl", "vs_5_0")
    batched_vs = compile_hlsl(SHADERS / "vgui_layers_vs.hlsl", "vs_5_0", preamble=batched)
    digest = sha256(ordinary_ps + batched_ps + ordinary_vs + batched_vs).hexdigest()
    identity, ps, vs = (
        int.from_bytes(sha256(f"resource:rgdu:vgui-layers:{digest}:{key}".encode()).digest()[:8], "little")
        for key in ("set", "ps", "vs")
    )
    varying = 0x0000004002000000
    pixel_inputs = varying | int(bool(values.get("SCREEN_SQUARE")))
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
    from port_vtf_atlas import inspect_vtf_frames

    if policy != "compatible":
        raise ValueError("Strict policy requires original VGUI composite pixel equivalence.")
    parsed = materials.parse_vmt(materials.shown_text(source, source_root))
    transform = inspect_vgui(parsed, runtime_proxy_contract=runtime_proxy_contract)
    state = json.loads(template.read_bytes())
    additive = parsed["values"].get("$additive") == "1"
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
    image = isinstance(transform, dict) and bool(transform.get("SINGLE_PANEL"))
    if image:
        constants = bytearray(constants)
        struct.pack_into("<3f", constants, 356, 1, 1, 1)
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
            if info["frames"] != 1:
                raise ValueError("VGUI proxy panels require static input texture layers.")
            for axis, dimension in (("s", "width"), ("t", "height")):
                if not info[f"wrap_{axis}"]:
                    sampling[f"CLAMP_{slot}_{axis.upper()}"] = 0.5 / info[dimension]
            textures[slot] = folder / f"layer-{slot}.dds"
            textures[slot].write_bytes(vtf_to_dds(found.read_bytes(), name=found))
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
    if isinstance(transform, dict) and any(
        transform.get(key) for key in ("VISUAL_NOISE", "OPAQUE_PANEL", "ALPHA_NOISE_PANEL")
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
    if isinstance(transform, dict) and transform.get("SCRIPT_UV"):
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

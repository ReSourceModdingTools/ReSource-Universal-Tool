"""Compile the additive UnlitTwoTexture projected impact material contract."""

from hashlib import sha256
import json
from pathlib import Path
from rut_scratch import TemporaryDirectory

from port_vmt_proxies import _number, _vector
from port_vmt_visual_math import BASE_SINKS, VisualMath

CONTRACT = "rgdu-projected-impact-v1"
PROFILE = "rgdu-projected-impact"
WARNING = (
    "This mark is projected onto a surface. Its size, its lifetime, its fade and its second pass "
    "come from the decal that uses it. Not checked in the game."
)
COMPOSITION_NOTE = "Uses compatible unlit layer multiplication and additive scene blending."
FLAGS = {
    "$translucent",
    "$additive",
    "$no_fullbright",
    "$vertexcolor",
    "$vertexalpha",
    "$decal",
    "$decalsecondpass",
}
LAYERS = {"$color", "$color2", "$layercolor1", "$layercolor2", "$layeralpha1", "$layeralpha2"}
TEXTURES = {"0": "$basetexture", "1": "$texture2"}
ROLES = {"0": "albedoTexture", "1": "scrollLayerTexture"}
PROJECTOR = {
    "$decalscale": "scale",
    "$decalfadetime": "fade_start_seconds",
    "$decalfadeduration": "fade_duration_seconds",
}
SCRATCH = {"$scroll", "$t2scale", "$t2rot"}
SHADERS = Path(__file__).resolve().parent / "shader_tool" / "converter-prototype"


def is_projected_candidate(parsed):
    from vmt_recipe_registry import matches

    return matches("projected-impact", parsed)


def inspect_projected(parsed):
    values = parsed["values"]
    animated = bool(parsed["proxies"])
    expected = FLAGS | PROJECTOR.keys() | set(TEXTURES.values())
    optional = LAYERS | {"$allowoverbright", "$texture2transform", "$alphaerosion"}
    if animated:
        expected |= SCRATCH | {"$texture2transform"}
    if (
        not is_projected_candidate(parsed)
        or parsed["other_blocks"]
        or not expected <= values.keys() <= expected | optional
        or values.get("$allowoverbright", "0") not in ("0", "1")
        or any(values[key] != "1" for key in FLAGS)
        or any(not values[key] for key in TEXTURES.values())
        or len(parsed["proxies"]) not in (0, 4)
    ):
        raise ValueError("Expected an additive second-pass projected impact with vertex tint and alpha.")
    layers = _layers(values)
    erosion = _number(values.get("$alphaerosion", "0"), "$alphaerosion")
    layers["alpha_erosion"] = min(max(erosion, 0.0), 1.0)  # the hardness, limited as the engine limits it
    projector = {name: _number(values[key], key) for key, name in PROJECTOR.items()}
    if projector["scale"] <= 0 or projector["fade_start_seconds"] < 0 or projector["fade_duration_seconds"] <= 0:
        raise ValueError("Invalid projected impact scale or lifetime.")
    projector["second_pass"] = True
    if not animated:
        return {"projector": projector, **_static_uv(values), **layers}
    # OnBind runs all three ramps and replaces the authored fallback matrix.
    # Verify the actual fallback grammar before admitting this bounded route.
    fallback = values["$texture2transform"].casefold().split()
    if len(fallback) != 11 or [fallback[i] for i in (0, 3, 6, 8)] != ["center", "scale", "rotate", "translate"]:
        raise ValueError("Invalid projected impact fallback UV matrix.")
    for index in (1, 2, 4, 5, 7, 9, 10):
        _number(fallback[index], "fallback UV matrix component")

    ramps, transform = parsed["proxies"][:-1], parsed["proxies"][-1]
    if transform["name"] != "texturetransform" or {
        key: value.casefold() for key, value in transform["values"].items()
    } != {"scalevar": "$t2scale", "rotatevar": "$t2rot", "translatevar": "$scroll", "resultvar": "$texture2transform"}:
        raise ValueError("Expected a centered secondary-layer TextureTransform.")
    visual = VisualMath(values, {key: [1.0] * len(macros) for key, macros in BASE_SINKS.items()}, SCRATCH, {})
    for proxy, result in zip(ramps, ("$scroll[0]", "$scroll[1]", "$t2rot")):
        if proxy["name"] != "linearramp" or proxy["values"].get("resultvar", "").casefold() != result:
            raise ValueError("Expected LinearRamp for horizontal scroll, vertical scroll and rotation.")
        visual.apply("linearramp", proxy["values"])
    visual.bind_uv(2, "translate", "$scroll")
    visual.bind_uv(2, "rotation", "$t2rot")
    scale_uv = _vector(values["$t2scale"], "$t2scale", 2)
    if any(x <= 0 for x in scale_uv):
        raise ValueError("Projected impact UV scale must be positive.")
    return {"projector": projector, "uv_scale": scale_uv, **layers, "visual_program": visual.finish()}


def _layers(values):
    """$color and $color2 are the older names of the 2 layer colours."""
    tint, alpha = [1.0] * 3, 1.0
    for index, alias in (("1", "$color"), ("2", "$color2")):
        name = "$layercolor" + index
        color = _vector(values.get(name, values.get(alias, "[1 1 1]")), name, 3)
        tint = [x * y for x, y in zip(tint, color)]
        alpha *= _number(values.get("$layeralpha" + index, "1"), "$layeralpha" + index)
    if any(x < 0 for x in tint) or alpha < 0:
        raise ValueError("Projected impact tint cannot be negative.")
    limit = 1e6 if values.get("$allowoverbright") == "1" else 1.0
    return {"tint": tint, "alpha": alpha, "color_limit": limit}


def _static_uv(values):
    words = values.get("$texture2transform", "center .5 .5 scale 1 1 rotate 0 translate 0 0").casefold().split()
    if len(words) != 11 or [words[i] for i in (0, 3, 6, 8)] != ["center", "scale", "rotate", "translate"]:
        raise ValueError("Invalid projected impact UV matrix.")
    center_u, center_v, scale_u, scale_v, rotation, move_u, move_v = (
        float(_number(words[i], "UV matrix component")) for i in (1, 2, 4, 5, 7, 9, 10)
    )
    if (center_u, center_v) != (0.5, 0.5) or scale_u <= 0 or scale_v <= 0:
        raise ValueError("Expected a centered projected impact UV matrix with a positive scale.")
    outputs = {"LAYER2_ROTATION": rotation, "LAYER2_TRANSLATE_U": move_u, "LAYER2_TRANSLATE_V": move_v}
    return {"uv_scale": [scale_u, scale_v], "visual_program": {"instructions": [], "outputs": outputs}}


def convert_projected(source, destination, package_name, material_name, source_root, *, cancel=None):
    from import_projected_decal import write_rgdu
    from import_spline_vmt import vtf_to_dds
    from import_wld_decal import TARGET_BLEND, ZERO_LINKS
    from material_creator import save_project
    from port_materials import _cancel, _texture_path, parse_vmt, shown_text
    from port_packages import asset_path_guid
    from port_vmt_visual_math import shader_defines
    from port_vtf_atlas import inspect_vtf_frames
    from windows_shader_compiler import compile_hlsl

    raw = source.read_bytes()
    parsed = parse_vmt(shown_text(source, source_root))
    params = inspect_projected(parsed)
    textures = {}
    source_textures = {}
    defines = {f"SECONDARY_SCALE_{axis}": value for axis, value in zip("UV", params["uv_scale"])}
    defines.update({f"SECONDARY_TINT_{axis}": value for axis, value in zip("RGB", params["tint"])})
    defines.update(SECONDARY_ALPHA=params["alpha"], COLOR_LIMIT=params["color_limit"])
    if params["alpha_erosion"]:
        defines["ALPHA_EROSION"] = params["alpha_erosion"]
    state = dict(
        ZERO_LINKS,
        shaderType="rgdu",
        glueFlags="0x56000023",
        glueFlags2="0x100000",
        blendStateMask="0x5",
        depthStencilFlags="0x7",
        rasterizerFlags="0x16",
        uberBufferFlags="0x0",
        samplers="0x1D0300",
        features="0x1F5A92BD",
        surfaceProp="default",
        surfaceProp2="",
        depth=0,
        **{"$textures": ROLES, "$textureTypes": ROLES},
    )
    state["blendStates"] = list(TARGET_BLEND)
    state["blendStates"][0] = state["blendStates"][4] = "0xF0138086"
    with TemporaryDirectory(prefix="resource-rgdu-impact-") as temporary:
        folder = Path(temporary)
        for slot, key in TEXTURES.items():
            _cancel(cancel)
            path = _texture_path(source, parsed["values"][key], source_root)
            data = path.read_bytes()
            info = inspect_vtf_frames(path)
            if info["frames"] != 1:
                raise ValueError("Projected impact requires a static source texture in each layer.")
            for axis, dimension in (("s", "width"), ("t", "height")):
                defines[f"CLAMP_{slot}_{axis.upper()}"] = 0.0 if info[f"wrap_{axis}"] else 0.5 / info[dimension]
            textures[slot] = folder / f"texture-{slot}.dds"
            textures[slot].write_bytes(vtf_to_dds(data, name=path))
            from batch_work_cache import made_dds

            made_dds(textures[slot], 'vtf', data)
            source_textures[slot] = {
                "reference": parsed["values"][key],
                "sha256": sha256(data).hexdigest(),
                "mips": info["mips"],
            }
            if slot == "0":
                state.update(width=info["width"], height=info["height"])
        preamble = "".join(f"#define {key} ({value:.17g})\n" for key, value in defines.items())
        preamble += shader_defines(params["visual_program"])
        pixel = compile_hlsl(SHADERS / "projected-impact-ps.hlsl", "ps_5_0", preamble=preamble.encode("ascii"))
        instanced_pixel = compile_hlsl(
            SHADERS / "projected-impact-ps.hlsl",
            "ps_5_0",
            preamble=(preamble + "#define RESOURCE_PROJECTED_INSTANCED 1\n").encode("ascii"),
        )
        shader = write_rgdu(folder, pixel=pixel, instanced_pixel=instanced_pixel, texture_count=2)
        manifest = save_project(destination, package_name, material_name, state, bytes(16), shader, textures)
        shader_set = shader.stem
    material_route = f"material/{material_name}_rgdu.rpak"
    projector = {
        "schema": CONTRACT,
        "material_route": material_route,
        "material_guid": f"0x{asset_path_guid(material_route):016X}",
        "shader_set": shader_set,
        "draw_family": "rgdu",
        "variants": ["ordinary", "instanced"],
        "live_verified": False,
        **params["projector"],
    }
    (destination / "projection-contract.json").write_text(json.dumps(projector, indent=2) + "\n", encoding="utf-8")
    receipt = {
        "route": PROFILE,
        "source": str(source),
        "source_sha256": sha256(raw).hexdigest(),
        "source_values": parsed["values"],
        "source_proxy_metadata": parsed["proxies"],
        "source_textures": source_textures,
        "projection_contract": projector,
        "visual_parameters": params,
        "warnings": [WARNING, COMPOSITION_NOTE],
    }
    (destination / "material-conversion.json").write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")
    return manifest

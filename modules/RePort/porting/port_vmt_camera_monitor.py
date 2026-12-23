"""Compile an opaque SKNP monitor whose base layer is an external camera image."""

from copy import deepcopy
import json
from pathlib import Path

from port_vmt_visual_math import OPERATORS, references

CONTRACT = "sknp-camera-monitor-v1"
COOKIE = "RCT1"
WARNING = (
    "The camera monitor needs its resolved render-target SRV and valid draw marker. "
    "The generated draw discards pixels if the render target is unavailable."
)
EDITOR_FIELDS = {"%tooltexture", "$mappingwidth", "$mappingheight"}
DEAD_FIELDS = {
    "$alpha_bias",
    "$texscale",
    "$tex2scale",
    "$one",
    "$zero",
    "$temp",
    "$a_b_halfwidth",
    "$a_b_noise",
    "$a_s_halfwidth",
    "$a_s_noise",
    "$a_t_halfwidth",
    "$a_threshold",
    "$j_b_halfwidth",
    "$j_b_noise",
    "$j_s_halfwidth",
    "$j_s_noise",
    "$j_t_halfwidth",
    "$j_threshold",
    "$j_basescale",
    "$xo_b_halfwidth",
    "$xo_b_noise",
    "$xo_s_halfwidth",
    "$xo_s_noise",
    "$xo_t_halfwidth",
    "$xo_threshold",
}
LIVE_FIELDS = {
    "$basetexture",
    "$texture2",
    "$surfaceprop",
    "$model",
    "$translucent",
    "$texoffset",
    "$tex2offset",
}


def uses_camera_target(parsed):
    from vmt_recipe_registry import matches

    return matches("camera-monitor", parsed)


def inspect_camera_monitor(parsed):
    from port_vmt_proxies import inspect_proxies

    values = parsed["values"]
    if (
        not uses_camera_target(parsed)
        or parsed["other_blocks"]
        or not values.get("$texture2")
        or values.get("$model") != "1"
        or values.get("$translucent", "0") != "0"
        or values.keys() - (LIVE_FIELDS | EDITOR_FIELDS | DEAD_FIELDS)
    ):
        raise ValueError("Expected an opaque camera monitor on a packed skinned model.")

    lower = deepcopy(parsed)
    lower["proxies"] = []
    unused = []
    expected = [
        ("sine", "$color[0]"),
        ("sine", "$color[1]"),
        ("texturetransform", "$basetexturetransform"),
        ("linearramp", "$tex2offset[1]"),
        ("texturetransform", "$texture2transform"),
    ]
    active = []
    for proxy in parsed["proxies"]:
        name, fields = proxy["name"], proxy["values"]
        target = fields.get("resultvar", "").casefold()
        if target in DEAD_FIELDS:
            if (
                name not in {"gaussiannoise", "abs", "subtract", "lessorequal", "add"}
                or fields.keys() - {"resultvar", *(field for field, _ in OPERATORS[name])}
                or references([proxy]) - DEAD_FIELDS
            ):
                raise ValueError("Unknown intermediate camera monitor effect.")
            unused.append(proxy)
            continue
        active.append((name, target))
        lower["proxies"].append(proxy)
    if active != expected or any(
        value.casefold().split("[", 1)[0] in DEAD_FIELDS
        for proxy in lower["proxies"]
        for value in proxy["values"].values()
    ):
        raise ValueError(
            "Expected visible camera tint and UV transforms. Intermediate noise must have no visible consumer."
        )
    lower["values"] = {key: value for key, value in values.items() if key in LIVE_FIELDS}
    for key in ("$mappingwidth", "$mappingheight"):
        if key in values and (not values[key].isdecimal() or not 1 <= int(values[key]) <= 16384):
            raise ValueError("Expected positive camera monitor mapping dimensions.")
    params = inspect_proxies(lower, draw_family="sknp", camera_monitor=True)
    params["camera_monitor"] = True
    params["unconsumed_source_proxies"] = unused
    params["camera_mapping_size"] = [int(values.get(key, "512")) for key in ("$mappingwidth", "$mappingheight")]
    params["warnings"].append(WARNING)
    return params


def convert_camera_monitor(source, destination, package_name, material_name, source_root, *, cancel=None):
    import port_materials as materials
    from port_vmt_opaque_model import _static_opaque_dds
    from port_vmt_proxies import write_wrapper
    from port_vtf_atlas import inspect_vtf_frames

    parsed = materials.parse_vmt(source.read_text(encoding="utf-8-sig"))
    params = inspect_camera_monitor(parsed)
    texture = materials._texture_path(source, parsed["values"]["$texture2"], source_root)
    info = inspect_vtf_frames(texture)
    if info["frames"] != 1:
        raise ValueError("Camera monitor secondary texture must have one source frame.")
    assets = destination / "assets"
    assets.mkdir(parents=True)
    material_route = f"material/{material_name}_sknp.rpak"
    texture_route = f"texture/{material_name}_scanline.rpak"
    dds_path = (assets / texture_route).with_suffix(".dds")
    dds_path.parent.mkdir(parents=True)
    dds_path.write_bytes(_static_opaque_dds(texture))
    materials._cancel(cancel)
    wrapper = write_wrapper(assets / "shaderset", params, None, draw_family="sknp")
    material = (assets / material_route).with_suffix(".json")
    material.parent.mkdir(parents=True)
    width, height = params["camera_mapping_size"]
    state = {
        "name": material_name,
        "shaderType": "sknp",
        "width": width,
        "height": height,
        "depth": 0,
        "glueFlags": "0x10000400",
        "glueFlags2": "0x0",
        "blendStates": ["0xF0000000"] * 8,
        "blendStateMask": "0x4",
        "depthStencilFlags": "0x17",
        "rasterizerFlags": "0x2",
        "uberBufferFlags": "0x0",
        "features": "0x1F5A92BD",
        "samplers": "0x1D0300",
        "shaderSet": wrapper.stem,
        "surfaceProp": parsed["values"].get("$surfaceprop", "default"),
        "surfaceProp2": "",
        "$textures": {"0": texture_route},
        "$textureTypes": {"0": "scrollLayerTexture"},
        **dict.fromkeys(
            (
                "$depthShadowMaterial",
                "$depthPrepassMaterial",
                "$depthVSMMaterial",
                "$depthShadowTightMaterial",
                "$colpassMaterial",
                "$textureAnimation",
            ),
            "0x0",
        ),
    }
    material.write_text(json.dumps(state, indent=2) + "\n", encoding="utf-8")
    material.with_suffix(".uber").write_bytes(bytes(16))
    entries = [
        {"_type": "shds", "_path": wrapper.relative_to(assets).with_suffix(".rpak").as_posix(), "$guid": wrapper.stem},
        {"_type": "txtr", "_path": texture_route},
        {"_type": "matl", "_path": material_route},
    ]
    receipt = {
        "route": "sknp-camera-monitor",
        "source": str(source),
        "source_sha256": materials._hash(source),
        "source_values": parsed["values"],
        "source_proxy_metadata": parsed["proxies"],
        "parameters": params,
        "secondary_source_texture_sha256": materials._hash(texture),
        "warnings": params["warnings"],
        "runtime_input_contract": {
            "schema": CONTRACT,
            "pixel_command_slot": "b13",
            "command_bytes": 16,
            "cookie": COOKIE,
            "pixel_camera_texture_slot": "t127",
            "source_render_target": parsed["values"]["$basetexture"],
            "scope": "One resolved camera image per draw, including all instances. Live camera slot resolution is "
                "external.",
            "live_verified": False,
        },
    }
    (destination / "material-conversion.json").write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")
    return materials._write_build(destination, package_name, entries)

"""Reuse verified opaque FIX layouts with S3 float-position RGDC geometry."""

from hashlib import sha256
import json
import math
from pathlib import Path
import shutil
import struct
from tempfile import TemporaryDirectory

from import_opaque_fix import (
    PASS_LINK_FIELDS,
    SEVEN_MAP,
    FOUR_MAP,
    TWO_SIDED_PREPASS,
    select_fix_layout,
    texture_for_slot,
    write_json,
)
from material_creator import ASSET_NAME, MATERIAL_STATE_FIELDS, PACKAGE_NAME, save_project
from shader_contract import material_shader, analyze, pass_features, verified_shaderset
from windows_shader_compiler import compile_hlsl
from write_shaderset import write_shaderset
from sknp_instancing import color_stages, compile_variant
from source_lighting_features import source_lighting_flags

HERE = Path(__file__).resolve().parent
ROUTE = ("FIX", "RGDC", "Verified opaque color for float-position geometry")
PASSES = (
    ("$depthShadowMaterial", "shadow", "0x10200080", "0x22", False),
    ("$depthPrepassMaterial", "prepass", "0x10200000", "0x6", False),
    ("$depthVSMMaterial", "vsm", "0x10200080", "0x2", True),
    ("$depthShadowTightMaterial", "shadow_tight", "0x10200080", "0x42", False),
)


def recognizes_float_rgdc(data):
    from import_unlit_fix import unlit_fix_profile

    return select_fix_layout(data) is not None or unlit_fix_profile(data) is not None


def compile_float_vertex(
    folder, *, vertex_color=False, hologram=False, normal_tangent_profile='packed', instanced=False
):
    if normal_tangent_profile not in ('packed', 'float32'):
        raise ValueError('Unknown native normal/tangent shader profile')
    if normal_tangent_profile == 'float32' and hologram:
        raise ValueError('Float normal/tangent hologram input contract is not verified')
    flags = b"#define RESOURCE_RIGID_FLOAT_POSITION 1\n"
    if normal_tangent_profile == 'float32':
        flags += b"#define RESOURCE_RIGID_FLOAT_FRAME 1\n"
    if vertex_color:
        flags += b"#define RESOURCE_RIGID_VERTEX_COLOR 1\n"
    if hologram:
        flags += b"#define RESOURCE_RIGID_HOLOGRAM 1\n"
    compile_stage = compile_variant if instanced else compile_hlsl
    return compile_stage(HERE / "rigid-color-validation/rigid-color-vs.hlsl", "vs_5_0", preamble=flags)


def has_float_frame(code):
    """Match the generated RGDC vertex inputs to the float VG stream."""
    from shader_abi import chunks, signature

    rows = signature(chunks(code)["ISGN"])
    for name, mask in (("POSITION", 7), ("NORMAL", 7), ("TANGENT", 15)):
        matches = [r for r in rows if r["semantic"].upper() == name and r["index"] == 0]
        if len(matches) != 1 or (matches[0]["component_type"], matches[0]["mask"], matches[0]["used_mask"]) != (
            3,
            mask,
            mask,
        ):
            return False
    return True


def verify_float_frame(code):
    if not has_float_frame(code):
        raise ValueError("Generated RGDC vertex shader requires float3 POSITION/NORMAL and float4 TANGENT")


def source_float_frame(path):
    """Inspect standard VS permutations of an already verified FIX shaderset."""
    from shader_contract import inspect

    data = path.read_bytes()
    for stage in inspect(path)["stages"]:
        if stage["stage"] != "vertex":
            continue
        for entry in stage["entries"]:
            if entry["kind"] == "standard":
                start = entry["file_offset"]
                if has_float_frame(data[start : start + entry["bytes"]]):
                    return True
    return False


def color_wrapper(folder, layout=SEVEN_MAP, *, normal_tangent_profile='packed', lighting_flags=b''):
    pixel = compile_hlsl(
        HERE / "rigid-color-validation/rigid-color-ps.hlsl", "ps_5_0", preamble=layout.preamble + lighting_flags
    )
    vertex = compile_float_vertex(
        folder, vertex_color=layout.vertex_color, normal_tangent_profile=normal_tangent_profile
    )
    instance_vertex = compile_float_vertex(
        folder, vertex_color=layout.vertex_color, normal_tangent_profile=normal_tangent_profile, instanced=True
    )
    if normal_tangent_profile == "float32":
        verify_float_frame(vertex)
        verify_float_frame(instance_vertex)
    instance_pixel = compile_variant(
        HERE / "rigid-color-validation/rigid-color-ps.hlsl", "ps_5_0", preamble=layout.preamble + lighting_flags
    )
    return float_wrapper(
        folder,
        pixel,
        vertex,
        layout.pixel_count,
        instanced_pixel=instance_pixel,
        instanced_vertex=instance_vertex,
        pixel_flags=0x0004034002000D01 if layout.vertex_color else 0x0004030002000D01,
        vertex_flags=(0x02000901 if normal_tangent_profile == 'float32' else 0x02000201)
        | (0x10 if layout.vertex_color else 0),
    )


def float_wrapper(
    folder,
    pixel,
    vertex,
    pixel_count,
    *,
    samplers=3,
    pixel_flags=0x0004030002000D01,
    vertex_flags=0x02000201,
    instanced_pixel=None,
    instanced_vertex=None,
    cut_depth=False,
    vsm=False,
    blended=False,
):
    """Ordinary S3 RGDC stage slots; callers supply already admitted pixels."""
    interface = struct.pack('<HHQQ', pixel_count, samplers, pixel_flags, vertex_flags)
    if (instanced_pixel is None) != (instanced_vertex is None) and not cut_depth:
        raise ValueError('RGDC color instancing requires both matching stages')
    identity = sha256(interface + pixel + vertex + (instanced_pixel or b'') + (instanced_vertex or b'')).hexdigest()
    shaderset, ps, vs = (
        int.from_bytes(sha256(f"resource-converter:rgdc:{identity}:{stage}".encode()).digest()[:8], "little")
        for stage in ("set", "pixel", "vertex")
    )
    count = 0x01000000000000FF
    ps_header = struct.pack("<QIIIIQQ", count, 0, 0, len(pixel), 24, pixel_flags, 0)
    vs_header = struct.pack("<QIIIIQQ", count, 0, 0, len(vertex), 24, vertex_flags, pixel_flags | 1)
    if instanced_vertex is not None:
        if cut_depth:
            from sknp_instancing import cut_depth_stages

            ps_header, vs_header = cut_depth_stages(pixel, vertex, instanced_vertex, vertex_flags, pixel_flags, vsm=vsm)
        else:
            ps_header, vs_header = color_stages(
                pixel, vertex, instanced_pixel, instanced_vertex, vertex_flags, pixel_flags, blended=blended
            )
        pixel = vertex = b''
    header = b"MSW\x03\x01" + struct.pack(
        "<QQHHHBBII", ps, vs, pixel_count, 0, samplers, 0, 0, 37, 37 + len(ps_header) + len(pixel)
    )
    path = folder / f"0x{shaderset:016X}.msw"
    path.write_bytes(header + ps_header + pixel + vs_header + vertex)
    return path


def depth_wrapper(folder, vsm):
    vertex = compile_hlsl(
        HERE / "rigid-float-depth-vs.hlsl", "vs_5_0", preamble=b"#define RESOURCE_VSM 1\n" if vsm else b""
    )
    pixel = compile_hlsl(HERE / "rigid-vsm-ps.hlsl", "ps_5_0") if vsm else None
    identity = sha256(vertex + (pixel or b"")).hexdigest()
    instanced = compile_variant(
        HERE / "rigid-float-depth-vs.hlsl", 'vs_5_0', preamble=b"#define RESOURCE_VSM 1\n" if vsm else b''
    )
    folder.mkdir(parents=True, exist_ok=True)
    return write_shaderset(folder, f"rgdc:{identity}", pixel, vertex, depth_inputs=1, instanced_vertex=instanced)


def depth_state(glue, raster, vsm):
    return {
        **dict.fromkeys(PASS_LINK_FIELDS, "0x0"),
        "shaderType": "rgdc",
        "width": 0,
        "height": 0,
        "depth": 0,
        "glueFlags": glue,
        "glueFlags2": "0x100000",
        "blendStates": ["0xF0000000" if vsm else "0x0"] * 8,
        "blendStateMask": "0x4",
        "depthStencilFlags": "0x17",
        "rasterizerFlags": raster,
        "uberBufferFlags": "0x0",
        "features": "0x599E71A8",
        "samplers": "0x300",
        "surfaceProp": "default",
        "surfaceProp2": "",
        "$textures": {},
        "$textureTypes": {},
    }


def translated_constants(source, layout=SEVEN_MAP):
    if len(source) != 224:
        raise ValueError("Expected a verified 224-byte opaque FIX Uber layout.")
    target = bytearray(layout.buffer_size)
    for start, end, size in layout.fields:
        if start != 188 and not all(map(math.isfinite, struct.unpack_from(f"<{size // 4}f", source, start))):
            raise ValueError("Opaque FIX color material settings must be finite.")
        target[end : end + size] = source[start : start + size]
    return bytes(target)


def import_float_rgdc(
    data, source_json, root, destination, package_name, material_name, *, normal_tangent_profile='packed'
):
    if not PACKAGE_NAME.fullmatch(package_name) or not ASSET_NAME.fullmatch(material_name):
        raise ValueError("Use valid lowercase package and material asset names.")
    if not recognizes_float_rgdc(data):
        raise ValueError("The RGDC route requires a verified opaque FIX layout and float-position target geometry.")
    layout = select_fix_layout(data)
    if normal_tangent_profile not in ('packed', 'float32'):
        raise ValueError('Unknown native normal/tangent shader profile')
    if normal_tangent_profile == "float32" and layout is None:
        raise ValueError("Float TBN requires a measured opaque FIX vertex contract.")
    if layout is None:
        from import_unlit_fix import import_unlit_fix

        return import_unlit_fix(
            data, source_json, root, destination, package_name, material_name, geometry_target="rgdc"
        )
    destination = destination.resolve()
    if destination.exists():
        raise FileExistsError(f"Choose a new project folder: {destination}")
    root = root.resolve()
    path, digest = material_shader(root, data, layout.shader)
    if normal_tangent_profile == "float32" and not source_float_frame(path):
        raise ValueError(
            f"{material_name} ({layout.shader}, {digest}): "
            "Float TBN requires a measured float3 NORMAL/float4 TANGENT contract."
        )
    constants = translated_constants(source_json.with_suffix(".uber").read_bytes(), layout)
    textures = {
        layout.slots[slot]: texture_for_slot(
            root, route, slot, extended=layout is not FOUR_MAP, allow_bc1_normal=True, allow_bc7_spec=True
        )
        for slot, route in data["$textures"].items()
    }
    roles = layout.roles
    state = {key: data[key] for key in MATERIAL_STATE_FIELDS if key in data}
    state.update(
        shaderType="rgdc",
        width=0,
        height=0,
        depth=0,
        blendStates=["0xF0000000"] * 8,
        features="0x1F5A92BD",
        surfaceProp=data.get("surfaceProp", "default"),
        surfaceProp2=data.get("surfaceProp2", ""),
    )
    state.update({"$textures": roles, "$textureTypes": roles, **dict.fromkeys(PASS_LINK_FIELDS, "0x0")})
    destination.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix=".rgdc-", dir=destination.parent) as temp:
        folder = Path(temp)
        project = folder / "project"
        manifest = save_project(
            project,
            package_name,
            material_name,
            state,
            constants,
            color_wrapper(
                folder,
                layout,
                normal_tangent_profile=normal_tangent_profile,
                lighting_flags=source_lighting_flags(path, rigid=True),
            ),
            textures,
        )
        assets = project / "assets"
        build = json.loads(manifest.read_bytes())
        main_entry = build["files"].pop()
        main_json = (assets / main_entry["_path"]).with_suffix(".json")
        main = json.loads(main_json.read_bytes())
        wrappers = {vsm: depth_wrapper(folder / f"shaders_{vsm}", vsm) for vsm in (False, True)}
        for field, suffix, glue, raster, vsm in PASSES:
            if field == "$depthPrepassMaterial" and data[field].lower() == TWO_SIDED_PREPASS.lower():
                glue, raster = "0x10200080", "0x2"
            child = folder / suffix
            child_manifest = save_project(
                child,
                package_name,
                f"{material_name}_depth_{suffix}",
                depth_state(glue, raster, vsm),
                bytes(544),
                wrappers[vsm],
                {},
            )
            for entry in json.loads(child_manifest.read_bytes())["files"]:
                if entry not in build["files"]:
                    build["files"].append(entry)
                if entry["_type"] == "matl":
                    main[field] = entry["_path"]
            shutil.copytree(child / "assets", assets, dirs_exist_ok=True)
        if int(data["$colpassMaterial"], 16):
            route = f"material/{material_name}_colpass_rgdc.rpak"
            colpass = (assets / route).with_suffix(".json")
            write_json(colpass, main | {"name": f"{material_name}_colpass", "depthStencilFlags": "0x5"})
            colpass.with_suffix(".uber").write_bytes(constants)
            main["$colpassMaterial"] = route
            build["files"].append({"_type": "matl", "_path": route})
        write_json(main_json, main)
        build["files"].append(main_entry)
        build.update(assetsDir=str(destination / "assets"), outputDir=str(destination / "output"))
        write_json(manifest, build)
        project.rename(destination)
    return destination / "build.json"

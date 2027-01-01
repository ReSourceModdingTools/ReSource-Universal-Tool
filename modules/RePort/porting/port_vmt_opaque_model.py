"""Compile opaque two-layer TF2 VMTs for the Season 3 rigid model ABIs."""

from hashlib import sha256
import json
import math
import os
import subprocess
from pathlib import Path
import struct
import sys

HERE = Path(__file__).resolve().parent
SHADERS = HERE / "shader_tool" / "converter-prototype"
INERT_SELFILLUM = {"$selfillum", "selfillum", "$selfillumtint"}
TEXTURE_SLOTS = {"0": "$basetexture", "4": "$texture2"}
ROLES = {"0": "albedoTexture", "4": "secondUnlitLayerTexture"}
MATRICES = {"$basetexturetransform": 0, "$texture2transform": 1}
OPAQUE_WARNING = "Generated opaque rigid two-layer shader; original TF2 exposure and pixel-level parity are unverified."


def inspect_opaque(parsed, *, runtime_proxy_contract=None):
    if any(proxy['name'] == 'entitysonarcolor' for proxy in parsed.get('proxies', ())):
        from port_vmt_bound_sonar import inspect_bound_sonar

        # Without a draw binder the tint is the one of an entity without a team, which is what gibs are.
        return inspect_bound_sonar(parsed, inspect_opaque, bound=runtime_proxy_contract == 'rgdp-sonar-tint-v1')
    values = parsed["values"]
    color_fields = {
        "$addlayers",
        "$layercolor1",
        "$layercolor2",
        "$screenspacecoordssquare2",
        "$layeralpha1",
        "$layeralpha2",
        "$fresnel",
        "$fresnel2",
        "$boomtownscrolling",
    }
    color_fields.update(
        '$fresnel' + field + str(i) for field in ('sharpness', 'outerstrength', 'innerstrength') for i in (1, 2)
    )
    allowed = INERT_SELFILLUM | set(TEXTURE_SLOTS.values()) | {"$surfaceprop", "$translucent", "$model"} | color_fields
    if (
        parsed["shader"] != "unlittwotexture"
        or parsed["other_blocks"]
        or values.keys() - allowed
        or values.get("$translucent", "0") != "0"
        or values.get("$model", "1") != "1"
        or not all(values.get(key) for key in TEXTURE_SLOTS.values())
    ):
        raise ValueError("Expected a flat opaque two-layer model VMT.")

    for key in ("$selfillum", "selfillum"):
        if key in values and values[key] not in {"0", "1"}:
            raise ValueError("Invalid selfillum flag.")
    if "$selfillumtint" in values:
        raw = values["$selfillumtint"].strip()
        tint = [float(component) for component in raw.strip("[]").split()]
        if len(tint) != 3 or not all(map(math.isfinite, tint)):
            raise ValueError("Invalid selfillum tint metadata.")

    layers = [(0.0, 0.0, 1.0), (0.0, 0.0, 1.0)]
    animation_fps = None
    seen = set()
    scroll_fields = {"texturescrollvar", "texturescrollrate", "texturescrollangle", "texturescale"}
    for proxy in parsed["proxies"]:
        fields = proxy["values"]
        if proxy["name"].casefold() == "animatedtexture":
            if (
                animation_fps is not None
                or fields.keys() != {"animatedtexturevar", "animatedtextureframenumvar", "animatedtextureframerate"}
                or fields["animatedtexturevar"].casefold() != "$basetexture"
                or fields["animatedtextureframenumvar"].casefold() != "$frame"
            ):
                raise ValueError("Expected one AnimatedTexture writer for the base texture frame.")
            animation_fps = float(fields["animatedtextureframerate"])
            if not math.isfinite(animation_fps) or animation_fps <= 0:
                raise ValueError("Invalid opaque AnimatedTexture framerate.")
            continue
        target = fields.get("texturescrollvar", "").casefold()
        if (
            proxy["name"].casefold() != "texturescroll"
            or fields.keys() - scroll_fields
            or target not in MATRICES
            or target in seen
        ):
            raise ValueError("Expected at most one static TextureScroll per texture transform.")
        seen.add(target)
        rate = float(fields.get("texturescrollrate", "1"))
        angle = float(fields.get("texturescrollangle", "0"))
        scale = float(fields.get("texturescale", "1"))
        if not all(math.isfinite(value) for value in (rate, angle, scale)) or scale <= 0:
            raise ValueError("Invalid opaque TextureScroll numeric parameters.")
        radians = math.radians(angle)
        layers[MATRICES[target]] = (math.cos(radians) * rate, math.sin(radians) * rate, scale)

    inert_fields = {key: values[key] for key in sorted(INERT_SELFILLUM & values.keys())}
    warnings = [OPAQUE_WARNING]
    if inert_fields:
        warnings.append(
            "Selfillum declarations are retained as source metadata; this unlit shader has no separate selfillum tint "
            "input."
        )
    profile = {"scroll_constants": layers, "inert_selfillum_fields": inert_fields, "warnings": warnings}
    for key in ("$addlayers", "$screenspacecoordssquare2"):
        if values.get(key, "0") not in {"0", "1"}:
            raise ValueError(f"Invalid opaque layer flag: {key}")
    if values.keys() & color_fields:
        tints = []
        for key in ("$layercolor1", "$layercolor2"):
            raw = values.get(key, "[1 1 1]").strip()
            tint = [float(component) for component in raw.strip("[]").split()]
            if len(tint) != 3 or not all(math.isfinite(value) and value >= 0 for value in tint):
                raise ValueError(f"Invalid opaque layer tint: {key}")
            tints.append(tint)
        profile["layer_tints"] = tints
        profile["add_layers"] = values.get("$addlayers") == "1"
        profile["secondary_screen_square"] = values.get("$screenspacecoordssquare2") == "1"
    profile['layer_effects'] = []
    for i in (1, 2):
        enabled = values.get('$fresnel' if i == 1 else '$fresnel2', values.get('$fresnel', '0'))
        if enabled not in ('0', '1'):
            raise ValueError('Invalid Fresnel enable flag')
        fields = [
            float(values.get(key + str(i), default))
            for key, default in (
                ('$layeralpha', '1'),
                ('$fresnelsharpness', '1'),
                ('$fresnelouterstrength', '1'),
                ('$fresnelinnerstrength', '1'),
            )
        ]
        if not all(math.isfinite(x) and x >= 0 for x in fields):
            raise ValueError('Invalid layer alpha or Fresnel parameters')
        profile['layer_effects'].append([int(enabled), *fields])
    scroll = values.get('$boomtownscrolling', '0')
    if scroll not in ('0', '1'):
        raise ValueError('Invalid scrolling enable flag')
    profile['view_scroll'] = scroll == '1'
    if any(row[0] for row in profile['layer_effects']) or profile['view_scroll']:
        warnings.append(
            'Fresnel uses geometric face normals and the authored strengths. Boomtown scrolling uses view-directed UV '
            'projection. Original shader parity is unverified.'
        )
    if animation_fps is not None:
        profile["base_animation_fps"] = animation_fps
        warnings.append("The animated base keeps all original frames.")
    return profile


def _static_opaque_dds(path):
    """Preserve the source color mip chain used by the opaque shader pass."""
    from import_spline_vmt import vtf_to_dds
    from port_vtf_atlas import inspect_vtf_frames

    info = inspect_vtf_frames(path)
    if info["format"] not in {13, 15} or info["frames"] != 1 or not (info["wrap_s"] and info["wrap_t"]):
        raise ValueError(f"Expected a static repeat-sampled BC1 or BC3 VTF: {path}")
    data = path.read_bytes()
    # Retail UnlitTwoTexture's opaque pass samples both RGB lanes only.
    # BC3 stores alpha independently from RGB; keep it intact in the DDS.
    if info["format"] == 15:
        return vtf_to_dds(data, name=path)
    if info["flags"] & 0x3000:
        raise ValueError(f"BC1 alpha-mode VTF needs its own color interpretation: {path}")
    for level, (offset, size) in enumerate(zip(info["mip_offsets"], info["frame_bytes"], strict=True)):
        width, height = max(1, info["width"] >> level), max(1, info["height"] >> level)
        columns = (width + 3) // 4
        for index, (first, second, codes) in enumerate(struct.iter_unpack("<HHI", data[offset : offset + size])):
            if first > second or not (codes & (codes >> 1) & 0x55555555):
                continue
            x, y = (index % columns) * 4, (index // columns) * 4
            if any(
                (codes >> (2 * (dy * 4 + dx)) & 3) == 3
                for dy in range(min(4, height - y))
                for dx in range(min(4, width - x))
            ):
                raise ValueError(f"Transparent texel in BC1 mip {level}: {path}")
    return vtf_to_dds(data, name=path)


def _color_wrapper(folder, shaders, profile, atlas=None, *, draw_family="rgdp"):
    from sknp_instancing import INSTANCE_BUFFER, color_stages
    from shader_identity import shader_identity
    from windows_shader_compiler import compile_hlsl

    ps = shaders / "rigid-two-layer-opaque-ps.hlsl"
    vs = shaders / "rigid-two-layer-opaque-vs.hlsl"
    defines = {}
    if "layer_tints" in profile:
        for layer, tint in zip(("BASE", "SECOND"), profile["layer_tints"], strict=True):
            defines.update({f"{layer}_TINT_{channel}": value for channel, value in zip("RGB", tint, strict=True)})
        defines.update(
            OPAQUE_LAYER_TINT=1,
            OPAQUE_ADD_LAYERS=int(profile["add_layers"]),
            OPAQUE_SCREEN_SQUARE2=int(profile["secondary_screen_square"]),
        )
    for layer, effect in enumerate(profile.get('layer_effects', []), 1):
        for field, value in zip(('ENABLED', 'ALPHA', 'POWER', 'OUTER', 'INNER'), effect, strict=True):
            defines[f'OPAQUE_LAYER{layer}_{field}'] = value
    defines['OPAQUE_VIEW_SCROLL'] = int(profile.get('view_scroll', False))
    defines['OPAQUE_SECOND_CUBE'] = int(profile.get('secondary_cube', False))
    if atlas:
        defines.update(
            OPAQUE_BASE_ATLAS=1,
            BASE_FRAME_RATE=profile["base_animation_fps"],
            BASE_FRAMES=atlas["frame_count"],
            BASE_COLUMNS=atlas["columns"],
            BASE_WRAP_S=int(atlas["wrap_s"]),
            BASE_WRAP_T=int(atlas["wrap_t"]),
        )
        if atlas.get("layers"):
            defines.update(BASE_LAYERS=1, BASE_TEXELS_U=atlas["frame_width"], BASE_TEXELS_V=atlas["frame_height"])
        else:
            for field, macro in (("uv_origin", "ORIGIN"), ("uv_scale", "FRAME"), ("uv_cell_step", "STEP")):
                defines.update({f"BASE_{macro}_{axis}": value for axis, value in zip("UV", atlas[field], strict=True)})
    if profile.get('bound_sonar_input'):
        defines['OPAQUE_BOUND_SONAR'] = 1
    preamble = "".join(f"#define {key} ({value:.17g})\n" for key, value in defines.items()).encode("ascii")
    if program := profile.get('bound_sonar_program'):
        from port_vmt_visual_math import shader_defines

        preamble += b'#define OPAQUE_PROXY_PROGRAM 1\n'
        preamble += shader_defines(program).encode('ascii')
    pixel = compile_hlsl(ps, "ps_5_0", preamble=preamble)
    vertex_flags = b"#define RESOURCE_FIX_FLOATPOS 1\n" if draw_family == "rgdc" else b""
    vertex = compile_hlsl(vs, "vs_5_0", preamble=vertex_flags)
    batch_preamble = ("#define BATCHED 1\n" + INSTANCE_BUFFER).encode()
    instanced_pixel = compile_hlsl(ps, "ps_5_0", preamble=preamble + batch_preamble)
    instanced_vertex = compile_hlsl(vs, "vs_5_0", preamble=vertex_flags + batch_preamble)
    digest = shader_identity(pixel, vertex, instanced_pixel, instanced_vertex)
    guid, pixel_guid, vertex_guid = (
        int.from_bytes(sha256(f"resource:{draw_family}:opaque-vmt:{digest}:{stage}".encode()).digest()[:8], "little")
        for stage in ("set", "ps", "vs")
    )
    # POSITION type follows the owning mesh. Native batch COLOR1 adds 0x40.
    inputs = 0x02000001 if draw_family == "rgdc" else 0x02000002
    pixel_stage, vertex_stage = color_stages(
        pixel, vertex, instanced_pixel, instanced_vertex, inputs, 0x0004030002000001
    )
    header = b"MSW\x03\x01" + struct.pack(
        "<QQHHHBBII", pixel_guid, vertex_guid, 5, 0, 3, 0, 0, 37, 37 + len(pixel_stage)
    )
    path = folder / f"0x{guid:016X}.msw"
    path.write_bytes(header + pixel_stage + vertex_stage)
    return path


def _depth_wrapper(folder, native_shaders, vsm):
    from sknp_instancing import INSTANCE_BUFFER
    from shader_identity import shader_identity
    from windows_shader_compiler import compile_hlsl
    from write_shaderset import write_shaderset

    vs = SHADERS / "rigid-two-layer-opaque-depth-vs.hlsl"
    preamble = b"#define RESOURCE_VSM 1\n" if vsm else b""
    vertex = compile_hlsl(vs, "vs_5_0", preamble=preamble)
    instanced_vertex = compile_hlsl(
        vs, "vs_5_0", preamble=preamble + ("#define BATCHED 1\n" + INSTANCE_BUFFER).encode()
    )
    pixel = compile_hlsl(native_shaders / "rigid-vsm-ps.hlsl", "ps_5_0") if vsm else None
    return write_shaderset(
        folder,
        f"rgdp-opaque-vmt:{vsm}:{shader_identity(vertex, pixel)}",
        pixel,
        vertex,
        depth_inputs=2,
        instanced_vertex=instanced_vertex,
    )


def _write_json(path, value):
    path.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8")


def convert_opaque(
    source,
    destination,
    package_name,
    material_name,
    source_root,
    policy="compatible",
    *,
    emit=None,
    cancel=None,
    runtime_proxy_contract=None,
    draw_family="rgdp",
):
    import port_materials as materials

    if draw_family not in ("rgdp", "rgdc"):
        raise ValueError("Opaque two-layer models require a rigid draw family.")
    if policy != "compatible":
        raise ValueError("Strict material policy rejects the compatible opaque rigid VMT translation.")
    tool = Path(materials.__file__).resolve().parent
    for path in (tool / "shader_tool", tool / "shader_tool" / "converter-prototype"):
        if str(path) not in sys.path:
            sys.path.insert(0, str(path))
    from material_creator import publish_project, add_pass_material, save_project
    from rut_scratch import TemporaryDirectory

    source, destination = Path(source).resolve(strict=True), Path(destination).resolve()
    material_name = materials._safe_name(material_name)
    if destination.exists():
        raise ValueError("Choose a fresh opaque material output directory.")
    parsed = materials.parse_vmt(materials.shown_text(source, source_root))
    profile = inspect_opaque(parsed, runtime_proxy_contract=runtime_proxy_contract)
    if draw_family != "rgdp" and profile.get("bound_sonar_input"):
        raise ValueError("The sonar binding requires packed rigid geometry.")
    values = parsed["values"]
    sources = {
        slot: materials._texture_path(source, values[key], source_root=source_root)
        for slot, key in TEXTURE_SLOTS.items()
    }
    constants = bytearray(544)
    base, secondary = profile["scroll_constants"]
    struct.pack_into("<6f", constants, 0, *base[:2], *secondary[:2], base[2], secondary[2])
    struct.pack_into("<f", constants, 204, 1.0)

    passes = (
        ("$depthShadowMaterial", "shadow", "0x22", False),
        ("$depthPrepassMaterial", "prepass", "0x2", False),
        ("$depthVSMMaterial", "vsm", "0x2", True),
        ("$depthShadowTightMaterial", "shadow_tight", "0x42", False),
    )
    links = {key: "0x0" for key in (*[p[0] for p in passes], "$colpassMaterial", "$textureAnimation")}
    state = {
        **links,
        "shaderType": draw_family,
        "width": 0,
        "height": 0,
        "depth": 0,
        "glueFlags": "0x10000400",
        "glueFlags2": "0x0",
        "uberBufferFlags": "0x0",
        "blendStates": ["0xF0000000"] * 8,
        "blendStateMask": "0x4",
        "depthStencilFlags": "0x17",
        "rasterizerFlags": "0x2",
        "features": "0x1F5A92BD",
        "samplers": "0x1D0300",
        "surfaceProp": values.get("$surfaceprop", "default"),
        "surfaceProp2": "",
        "$textureTypes": ROLES,
        "$textures": ROLES,
    }
    destination.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix=".opaque-vmt-", dir=destination.parent) as temporary:
        scratch = Path(temporary)
        textures = {}
        base_atlas = None
        for slot, texture in sources.items():
            materials._cancel(cancel)
            path = scratch / f"layer{slot}.dds"
            with texture.open('rb') as image:
                header = image.read(28)
            cube = (
                len(header) >= 28 and header[:4] == b'VTF\0' and bool(struct.unpack_from('<I', header, 20)[0] & 0x4000)
            )
            if cube:
                if slot != '4' or struct.unpack_from('<H', header, 24)[0] != 1:
                    raise ValueError('Opaque layer cube sampling requires a single secondary cube')
                from porting_core import host_executable

                host = host_executable()
                result = subprocess.run(
                    [str(host), 'texture', str(texture), '--out', str(path)],
                    capture_output=True,
                    creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
                )
                if result.returncode:
                    raise ValueError(
                        'Native cube conversion failed: '
                        + (result.stdout + result.stderr).decode(errors='replace')[-1500:]
                    )
                profile['secondary_cube'] = True
                from batch_work_cache import made_dds

                made_dds(path, 'vtf cube', texture.read_bytes())
            elif slot == "0" and "base_animation_fps" in profile:
                from port_vtf_atlas import build_atlas

                base_atlas = build_atlas(texture, path, cancel=cancel, srgb=True)
            else:
                path.write_bytes(_static_opaque_dds(texture))
                from batch_work_cache import made_dds

                made_dds(path, 'vtf', texture.read_bytes())
            textures[slot] = path

        staged = scratch / "project"
        manifest = save_project(
            staged,
            package_name,
            material_name,
            state,
            bytes(constants),
            _color_wrapper(scratch, SHADERS, profile, base_atlas, draw_family=draw_family),
            textures,
            private=True,
        )
        build = json.loads(manifest.read_bytes())
        main = build["files"].pop()
        main_path = (staged / "assets" / main["_path"]).with_suffix(".json")
        main_material = json.loads(main_path.read_bytes())
        depth = {}
        for field, suffix, raster, vsm in passes:
            materials._cancel(cancel)
            if vsm not in depth:
                folder = scratch / f"depth-{int(vsm)}"
                if draw_family == "rgdc":
                    from import_float_rgdc import depth_wrapper

                    depth[vsm] = depth_wrapper(folder, vsm)
                else:
                    depth[vsm] = _depth_wrapper(folder, SHADERS, vsm)
            pass_state = state | {
                "glueFlags": "0x10200480" if vsm else "0x10200400",
                "glueFlags2": "0x100000",
                "blendStates": ["0xF0000000" if vsm else "0x0"] * 8,
                "rasterizerFlags": raster,
                "features": "0x599E71A8",
                "samplers": "0x300",
                "surfaceProp": "default",
                "$textureTypes": {},
                "$textures": {},
            }
            main_material[field] = add_pass_material(
                staged / "assets",
                build,
                f"{material_name}_depth_{suffix}",
                pass_state,
                bytes(544),
                depth[vsm],
                {},
            )

        companion = f"material/{material_name}_colpass_{draw_family}.rpak"
        companion_path = (staged / "assets" / companion).with_suffix(".json")
        _write_json(companion_path, main_material | {"name": f"{material_name}_colpass", "depthStencilFlags": "0x5"})
        companion_path.with_suffix(".uber").write_bytes(constants)
        main_material["$colpassMaterial"] = companion
        _write_json(main_path, main_material)
        build["files"].extend(({"_type": "matl", "_path": companion}, main))
        build.update(assetsDir=str(destination / "assets"), outputDir=str(destination / "output"))
        _write_json(manifest, build)
        receipt = {
            "route": (
                "opaque-unlittwotexture-float-rigid-model"
                if draw_family == "rgdc"
                else "opaque-unlittwotexture-packed-rigid-model"
            ),
            "source": str(source),
            "source_sha256": sha256(source.read_bytes()).hexdigest(),
            "source_values": values,
            "source_proxy_metadata": parsed["proxies"],
            "source_textures": {slot: str(texture) for slot, texture in sources.items()},
            "target_shader_set": main_material["shaderSet"],
            "blend_mode": "opaque",
            "texture_alpha": (
                "Both encoded texture alpha channels weight RGB before summing the layers."
                if profile.get("add_layers")
                else "Preserved in the packed mip chain; the opaque shader samples both RGB layers only."
            ),
            "shader_type": draw_family,
            **profile,
        }
        if base_atlas:
            receipt["base_frame_atlas"] = {key: value for key, value in base_atlas.items() if key != "path"}
        if binding := profile.get('bound_sonar_input'):
            receipt['runtime_input_contract'] = {
                'schema': runtime_proxy_contract,
                'binding': binding,
                'pixel_command_slot': 'b13',
                'command_bytes': 32,
                'pixel_instanced_rows_slot': 't127',
                'row_bytes': 16,
                'live_verified': False,
            }
        _write_json(staged / "material-conversion.json", receipt)
        materials._cancel(cancel)
        publish_project(staged, destination)
    if emit:
        for warning in profile["warnings"]:
            emit({"kind": "log", "message": warning, "verbose": False})
    return destination / "build.json"

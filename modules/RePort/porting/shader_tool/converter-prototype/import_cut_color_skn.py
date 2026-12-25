"""Convert TF|2 alpha-cut SKN color and companion graph to S3 SKNP."""

from dataclasses import replace
import json
from pathlib import Path
import re
import shutil
import struct

from import_detail_skn import detail_constants, detail_texture
from skn_detail_shader import compile_detail_pixel
from sknp_instancing import compile_variant
from windows_shader_compiler import compile_hlsl
from import_cut_depth_skn import write_cut_wrapper, ZERO_LINKS
from import_opaque_fix import (
    AO_CAVITY,
    AO_ONLY_SLOTS,
    AO_ONLY_ROLES,
    AO_ONLY_FLAGS,
    FOUR_MAP,
    texture_for_slot,
    write_json,
)
from import_opaque_skn import (
    COLOR_ROLES,
    TARGET_SLOTS,
    color_state,
    skin_color_wrapper,
    skin_constants,
    write_skin_color_wrapper,
    SkinLayout,
)
from material_creator import save_project, publish_project
from rut_scratch import TemporaryDirectory
from shader_contract import material_shader, analyze, pass_features, verified_shaderset
from source_lighting_features import source_lighting_flags

FLOAT_CUT_ROUTE = ("SKN", "RGDC", "Verified alpha-cut color for float-position geometry")


ALBEDO_CUT = SkinLayout(
    0x3E0E0404CBF57005,
    "uberCutSamp2222_skn.msw",
    frozenset({"b46539bf4cf6b21e2e16a80bcc91bd1bea40514a39eb32b6d9e3aad5ba80b745"}),
    FOUR_MAP.slots,
    FOUR_MAP.roles,
    4,
    FOUR_MAP.preamble,
    "Alpha-cut color from albedo",
)
# Native FIX sibling: identical pixel stage, textures, 224-byte constants and
# render states; only the source vertex program differs. See Legion report252.
FIX_ALBEDO_CUT = replace(
    ALBEDO_CUT,
    guid=0x512DC906D88B4D1C,
    shader='uberCutSamp2222_fix.msw',
    contracts=frozenset(
        {
            '89b52b99e62361839f55fa2a888e219b75734c58c38d7eee2996ea5cece52119',
            '4e514caef0daad89d086061b9bd356e4c5350ab7fc4646ed83ddeecee3a93b82',
        }
    ),
    label='Rigid alpha-cut color from albedo',
)
MASK_SLOT = {"13": "7"}
MASK_ROLE = {"7": "opacityMultiplyTexture"}
VERTEX_ALPHA_CUT = SkinLayout(
    0xDF8397E088F494E,
    "uberVcoltVcolaCutSamp2222_skn.msw",
    frozenset({"314b00633b3f78e5690d6aab0974640da6e86701725fa3ecb7cd0746d64d809f"}),
    FOUR_MAP.slots,
    FOUR_MAP.roles,
    4,
    b"#define RESOURCE_VERTEX_COLOR_TINT 1\n",
    "Alpha-cut color with vertex alpha and tint",
    vertex_color=True,
)
# Source FIX siblings use the same measured cutout equations as the admitted
# original color writer; complete wrapper contracts bind every permutation.
FIX_VERTEX_TINT_CUT = replace(
    ALBEDO_CUT,
    guid=0x303FA3D6A8C25F72,
    shader='uberVcoltCutSamp2222_fix.msw',
    contracts=frozenset(
        {
            '6344ea45f86c9f3f93bcb2af7112981f1c78c541fd23e72ce53a491fb59cd17d',
            'bb0a5f393f4e595df5d5aab16e2f00080a484fa8fbeecf04d2e73e60156ea97c',
        }
    ),
    flags=b"#define RESOURCE_VERTEX_COLOR_TINT 1\n",
    vertex_color=True,
    label='Rigid alpha-cut color with vertex tint',
)
FIX_VERTEX_ALPHA_CUT = replace(
    VERTEX_ALPHA_CUT,
    guid=0x3EC5290B29B05561,
    shader='uberVcoltVcolaCutSamp2222_fix.msw',
    contracts=frozenset(
        {
            '14f77123450a24652a73450c8ebcd79d20481d28703633b49e18c338356a7695',
            '7eda1aff56860a085b8429fead68dce02f765b9e9aeb8de58377d0ce45e72bb2',
        }
    ),
    label='Rigid alpha-cut color with vertex alpha and tint',
)
FIX_AO_OPACITY_CUT = replace(
    ALBEDO_CUT,
    guid=0x588DC41FD43F628D,
    shader='uberAoOpamCutSamp222222_fix.msw',
    contracts=frozenset({'f791175cebb596da2d8da4110f1e424e98fe988ca6c94d624dd7fa82fd7a5c93'}),
    slots=AO_ONLY_SLOTS | MASK_SLOT,
    roles=AO_ONLY_ROLES | MASK_ROLE,
    pixel_count=8,
    flags=AO_ONLY_FLAGS,
    label='Rigid alpha-cut color with RGB AO and opacity mask',
)
FIX_VERTEX_AO_CAVITY_CUT = replace(
    ALBEDO_CUT,
    guid=0x918CBBF534E8E5E5,
    shader='uberVcolaoCavCutSamp22222_fix.msw',
    contracts=frozenset({'be2bf33c2d39146751b61390563c112f93e0ee0f9fb03ca78d399c5b2073233b'}),
    slots=FOUR_MAP.slots | {'12': '6'},
    roles=FOUR_MAP.roles | {'6': 'cavityTexture'},
    pixel_count=7,
    flags=b"#define RESOURCE_VERTEX_COLOR_AO 1\n#define RESOURCE_COLOR_CAVITY 1\n",
    vertex_color=True,
    label='Rigid alpha-cut color with vertex AO and cavity',
)
FIX_VERTEX_ALPHA_CAVITY_CUT = replace(
    FIX_VERTEX_ALPHA_CUT,
    guid=0x057D38FB21F7BDC9,
    shader='uberVcoltVcolaCavCutSamp22222_fix.msw',
    contracts=frozenset(
        {
            '664fd3059ad262cbdc6f34cfd7d8fd31082e069bc58def8e998ed1be0e0f0aa2',
            'c67adb1ec7f6c169738a10b2151ab34870e0ea3b5d6d45b4068b966854350f31',
        }
    ),
    slots=FOUR_MAP.slots | {'12': '6'},
    roles=FOUR_MAP.roles | {'6': 'cavityTexture'},
    pixel_count=7,
    # This pinned source contract uses the TF2 uber diffuse response and 0.125
    # GGX masking floor in every admitted direct-light loop, rather than the
    # S3 approximation used by unrelated target-native lighting profiles.
    flags=b"#define RESOURCE_VERTEX_COLOR_TINT 1\n#define RESOURCE_COLOR_CAVITY 1\n#define RESOURCE_TF2_UBER_BRDF 1\n",
    label='Rigid alpha-cut color with vertex tint, vertex alpha and cavity',
)
FIX_CUT_LAYOUTS = (
    FIX_ALBEDO_CUT,
    FIX_VERTEX_TINT_CUT,
    FIX_VERTEX_ALPHA_CUT,
    FIX_AO_OPACITY_CUT,
    FIX_VERTEX_AO_CAVITY_CUT,
    FIX_VERTEX_ALPHA_CAVITY_CUT,
)
DETAIL_CUT = SkinLayout(
    0x54A73F4B898A6F1C,
    "uberAoCavEmitOpamDetovrDtmCutUV20000000010Samp2222222222_skn.msw",
    frozenset({"fd58b71f5ff29364fed2c3e2d03dfaef7e3be628e61a324c2c6ab892ba616cc3"}),
    TARGET_SLOTS | MASK_SLOT | {"14": "8", "16": "9"},
    COLOR_ROLES | MASK_ROLE | {"8": "detailTexture", "9": "detailMaskTexture"},
    10,
    b"",
    "Alpha-cut color with separate opacity and detail masks",
)
CUT_LAYOUTS = (
    ALBEDO_CUT,
    VERTEX_ALPHA_CUT,
    DETAIL_CUT,
    SkinLayout(
        0x419A9162DD42A766,
        "uberOpamCutSamp22222_skn.msw",
        frozenset({"347b303594a36a1aa30ba5b1558820f9598e3db677a00f5f5ecc1b51e9a3a93f"}),
        FOUR_MAP.slots | MASK_SLOT,
        FOUR_MAP.roles | MASK_ROLE,
        8,
        FOUR_MAP.preamble,
        "Alpha-cut color with opacity map",
    ),
    SkinLayout(
        0xFD46FEBD176DC886,
        "uberVcoltOpamCutSamp22222_skn.msw",
        frozenset({"7dc8cc5dd1a706e98dba7e1d8e0d56162b03f881d832d7e0f70f38b132e9d4b9"}),
        FOUR_MAP.slots | MASK_SLOT,
        FOUR_MAP.roles | MASK_ROLE,
        8,
        b"#define RESOURCE_VERTEX_COLOR_TINT 1\n",
        "Alpha-cut color with vertex tint and opacity map",
        vertex_color=True,
    ),
    SkinLayout(
        0xE658BF9E367E4C77,
        "uberAoCavOpamCutSamp2222222_skn.msw",
        frozenset({"383342cef5a3e3d8b2674a083ba8efe187502a7c9676d7c5ae2693987866d35f"}),
        AO_CAVITY.slots | MASK_SLOT,
        AO_CAVITY.roles | MASK_ROLE,
        8,
        b"#define RESOURCE_RIGID_AO_CAVITY 1\n#define RESOURCE_TF_RGB_AO 1\n",
        "Alpha-cut color with AO, cavity and opacity map",
    ),
    SkinLayout(
        0x681768F5FC8A15C2,
        "uberAoCavEmitOpamCutSamp22222222_skn.msw",
        frozenset({"9fca74f004d371ba5baa7d1172b871627ccfb8a02fc4b98e31cfaeae38d49c24"}),
        TARGET_SLOTS | MASK_SLOT,
        COLOR_ROLES | MASK_ROLE,
        8,
        b"#define RESOURCE_RIGID_AO_CAVITY 1\n#define RESOURCE_TF_RGB_AO 1\n#define RESOURCE_COLOR_EMISSIVE 1\n",
        "Alpha-cut color with AO, cavity, emissive and opacity map",
    ),
)
COLOR_STATES = {"0x6": ("0x56000020", "0x56000030"), "0x2": ("0x560000a0", "0x560000b0")}
DEPTH_PASSES = (
    ("$depthPrepassMaterial", "prepass", 0x00, False),
    ("$depthShadowMaterial", "shadow", 0x20, False),
    ("$depthShadowTightMaterial", "tightshadow", 0x40, False),
    ("$depthVSMMaterial", "vsm", 0x00, True),
)


def cut_color_profile(data, *, allow_state_bit2=False):
    matches = [
        result
        for layout in (CUT_LAYOUTS if data.get('shaderType') == 'skn' else FIX_CUT_LAYOUTS)
        if (result := _match_layout(data, layout, allow_state_bit2=allow_state_bit2)) is not None
    ]
    if len(matches) > 1 and getattr(data, 'interface', None):
        from shader_contract import identified_layouts, programs

        masks = {
            x['used_mask']
            for p in programs(data.interface, 'pixel')
            for x in p['inputs']
            if x['semantic'].upper() == 'TEXCOORD' and x['index'] == 3
        }
        if len(masks) <= 1:
            mask = next(iter(masks), 0)
            matches = [
                m
                for m in matches
                if m.vertex_color == bool(mask)
                and (m in (VERTEX_ALPHA_CUT, FIX_VERTEX_ALPHA_CUT, FIX_VERTEX_ALPHA_CAVITY_CUT)) == bool(mask & 8)
            ]
        matches = identified_layouts(data, matches)
    return matches[0] if len(matches) == 1 else None


def _match_layout(data, layout, *, allow_state_bit2=False):
    family = data.get("shaderType")
    if family not in ("skn", "fix"):
        return None
    try:
        guid = int(str(data.get("shaderSet")), 16)
    except ValueError:
        return None
    if layout is None:
        return None
    raster = data.get("rasterizerFlags")
    depth = data.get("depthStencilFlags")
    main_pass = depth != "0x5"
    decal = raster == "0x16" and "13" in layout.slots
    if decal and depth in ("0x5", "0x7"):
        expected_glue = "0x56000031" if main_pass else "0x56000021"
    elif raster in COLOR_STATES and depth in ("0x5", "0x17"):
        expected_glue = COLOR_STATES[raster][main_pass]
    else:
        return None
    if layout == DETAIL_CUT:
        expected_glue = f"0x{int(expected_glue, 16) | 0x40000:08x}"
    fields = {
        "glueFlags": expected_glue,
        "glueFlags2": "0x100000",
        "blendStates": ["0xF0138004"] * 3 + ["0x138004"] + ["0x0"] * 4,
        "blendStateMask": "0x4",
        "uberBufferFlags": "0x0",
        "features": "0x40D33E8F",
        "samplers": "0x1D0300",
        "$textureAnimation": "0x0",
        "$depthShadowTightMaterial": "0x0",
    }
    if allow_state_bit2 and family == 'fix' and data.get('glueFlags2') in ('0x2', '0x100002'):
        fields['glueFlags2'] = data['glueFlags2']
    textures = data.get("$textures")
    source_roles = {slot: layout.roles[target] for slot, target in layout.slots.items()}
    if (
        any(data.get(key) != value for key, value in fields.items())
        or (
            data.get("$textureTypes") != source_roles
            and not (
                layout
                in (
                    FIX_VERTEX_TINT_CUT,
                    FIX_VERTEX_ALPHA_CUT,
                    FIX_AO_OPACITY_CUT,
                    FIX_VERTEX_AO_CAVITY_CUT,
                    FIX_VERTEX_ALPHA_CAVITY_CUT,
                )
                and data.get("$textureTypes") is None
            )
        )
        or not isinstance(textures, dict)
        or textures.keys() != source_roles.keys()
    ):
        return None
    # All pass dependencies are generated from this surface by the writer.
    return layout


def pak_path_guid(path):
    """Hash the ASCII asset route using RTech's RPAK GUID convention."""
    data = path.encode("ascii").replace(b"\\", b"/")
    mask = (1 << 64) - 1
    state = 0
    for offset in range(0, len(data) + 1, 4):
        word = int.from_bytes(data[offset : offset + 4], "little") & 0xDFDFDFDF
        mix = ((0xFB8C4D96501 * word) & mask) >> 24
        total = (0x633D5F1 * state + mix) & mask
        state = total ^ (total >> 61)
    return (total - 0xAE502812AA7333 * len(data)) & mask


def cut_color_constants(source, layout=ALBEDO_CUT):
    if len(source) != 224:
        raise ValueError("Expected a 224-byte TF|2 SKN cutout Uber.")
    (threshold,) = struct.unpack_from("<f", source, 152)
    if not 0 <= threshold <= 1:
        raise ValueError("The SKN alpha cutoff must be between 0 and 1.")
    normalized = source[:152] + bytes(4) + source[156:]
    constants = bytearray(detail_constants(normalized) if layout == DETAIL_CUT else skin_constants(normalized, layout))
    constants[188:192] = source[152:156]
    return bytes(constants).ljust(544, b"\0") if "7" in layout.roles else bytes(constants)


def float_cut_profile(data, *, allow_state_bit2=False):
    layout = cut_color_profile(data, allow_state_bit2=allow_state_bit2)
    return (
        layout
        if layout is not None
        and layout != DETAIL_CUT
        and (
            not layout.vertex_color
            or layout
            in (FIX_VERTEX_TINT_CUT, FIX_VERTEX_ALPHA_CUT, FIX_VERTEX_AO_CAVITY_CUT, FIX_VERTEX_ALPHA_CAVITY_CUT)
        )
        else None
    )


def write_float_cut_wrapper(folder, *, masked, vsm, vertex_alpha=False, alpha_threshold_literal=None, surface_uv=False):
    from import_float_rgdc import float_wrapper

    here = Path(__file__).resolve().parent
    flags = b"#define RESOURCE_VSM 1\n" if vsm else b""
    if surface_uv:
        flags += b"#define RESOURCE_DEPTH_UV 1\n"
    if masked:
        flags += b"#define RESOURCE_DEPTH_MASK 1\n"
    if vertex_alpha:
        flags += b"#define RESOURCE_DEPTH_VERTEX_ALPHA 1\n"
    if alpha_threshold_literal is not None:
        value = float(alpha_threshold_literal)
        if not 0 <= value <= 1:
            raise ValueError('Diagnostic literal alpha cutoff must be finite and within 0..1')
        flags += ('#define RESOURCE_DEPTH_ALPHA_THRESHOLD_LITERAL ' + repr(value) + 'f\n').encode('ascii')
    pixel = compile_hlsl(here / "skinned-cut-depth-ps.hlsl", "ps_5_0", preamble=flags)
    vertex = compile_hlsl(
        here / "rigid-float-depth-vs.hlsl", "vs_5_0", preamble=flags + b"#define RESOURCE_DEPTH_CUT 1\n"
    )
    instance_vertex = compile_variant(
        here / 'rigid-float-depth-vs.hlsl', 'vs_5_0', preamble=flags + b'#define RESOURCE_DEPTH_CUT 1\n'
    )
    return float_wrapper(
        folder,
        pixel,
        vertex,
        8 if masked else 1,
        samplers=3,
        instanced_vertex=instance_vertex,
        cut_depth=True,
        vsm=vsm,
        pixel_flags=(0x0000030002000000 if vsm else 0x02000000) | (0x0000004000000000 if vertex_alpha else 0),
        vertex_flags=0x02000011 if vertex_alpha else 0x02000001,
    )


def import_cut_color_skn(
    data, source_json, root, destination, package_name, material_name, *, geometry_target="sknp", allow_state_bit2=False
):
    if geometry_target not in ("sknp", "rgdc"):
        raise ValueError("Cutout geometry target must be SKNP or RGDC.")
    layout = cut_color_profile(data, allow_state_bit2=allow_state_bit2)
    if data.get('shaderType') == 'fix' and geometry_target != 'rgdc':
        raise ValueError('Rigid source cutout requires the explicit RGDC geometry target.')
    if layout is None:
        raise ValueError("The TF|2 material does not match a verified SKN cutout contract.")
    if geometry_target == "rgdc" and float_cut_profile(data, allow_state_bit2=allow_state_bit2) is None:
        raise ValueError(
            "Float cutout requires a verified single-UV layout and supported vertex-color/opacity contract."
        )
    source_wrapper, _ = material_shader(root, data, layout.shader)
    lighting_flags = source_lighting_flags(source_wrapper)
    constants = cut_color_constants(source_json.with_suffix(".uber").read_bytes(), layout)
    textures = {
        layout.slots[slot]: (
            detail_texture(root, route, slot)
            if slot in ("14", "16")
            else texture_for_slot(root, route, slot, extended=True, allow_bc1_normal=True)
        )
        for slot, route in data["$textures"].items()
    }
    masked = "7" in layout.roles
    vertex_alpha = layout in (VERTEX_ALPHA_CUT, FIX_VERTEX_ALPHA_CUT, FIX_VERTEX_ALPHA_CAVITY_CUT)
    state = color_state(data, layout)
    state["shaderType"] = geometry_target
    if allow_state_bit2 and int(data["glueFlags2"], 16) & 2:
        state["glueFlags2"] = data["glueFlags2"]
    if masked:
        state.update(glueFlags=f"0x{int(state['glueFlags'], 16) | 0x400:08x}", glueFlags2="0x0")
    main_pass = state["depthStencilFlags"] != "0x5"
    equal_roles = layout.roles
    if not main_pass:
        state["$textureTypes"] = equal_roles
    clip_flag = b"RESOURCE_COLOR_OPACITY_CUT" if masked else b"RESOURCE_COLOR_ALBEDO_CUT"
    if vertex_alpha:
        clip_flag = b"RESOURCE_COLOR_VERTEX_ALPHA_CUT"
    clip_layout = replace(layout, flags=layout.flags + b"#define " + clip_flag + b" 1\n")
    destination = destination.resolve()
    if destination.exists():
        raise FileExistsError(f"Choose a new project folder: {destination}")
    destination.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix=".skn-cut-", dir=destination.parent) as temp:
        scratch = Path(temp)
        staged = scratch / "project"

        def build_color(clip):
            if geometry_target == "rgdc":
                from import_float_rgdc import compile_float_vertex, float_wrapper

                selected = clip_layout if clip else layout
                pixel = compile_hlsl(
                    Path(__file__).resolve().parent / "rigid-color-validation/rigid-color-ps.hlsl",
                    "ps_5_0",
                    preamble=selected.flags + lighting_flags,
                )
                instance_pixel = compile_variant(
                    Path(__file__).resolve().parent / 'rigid-color-validation/rigid-color-ps.hlsl',
                    'ps_5_0',
                    preamble=selected.flags + lighting_flags,
                )
                return float_wrapper(
                    scratch,
                    pixel,
                    compile_float_vertex(scratch, vertex_color=layout.vertex_color),
                    layout.pixel_count,
                    instanced_pixel=instance_pixel,
                    instanced_vertex=compile_float_vertex(scratch, vertex_color=layout.vertex_color, instanced=True),
                    pixel_flags=0x0004034002000D01 if layout.vertex_color else 0x0004030002000D01,
                    vertex_flags=0x02000211 if layout.vertex_color else 0x02000201,
                )
            if layout != DETAIL_CUT:
                return skin_color_wrapper(
                    scratch, clip_layout if clip else layout, variable_weights=True, lighting_flags=lighting_flags
                )
            flags = b"#define RESOURCE_COLOR_OPACITY_CUT 1\n" if clip else b""
            pixel_options = dict(vertex_flags=flags, mask_slot=9, combined_ao=True)
            vertex_path = Path(__file__).resolve().parent / "skinned-color-validation/skinned-color-vs.hlsl"
            vertex_flags = b"#define RESOURCE_SKIN_VARIABLE_WEIGHTS 1\n"
            pixel = compile_detail_pixel(**pixel_options)
            vertex = compile_hlsl(vertex_path, "vs_5_0", preamble=vertex_flags)
            instanced = (
                compile_detail_pixel(**pixel_options, instanced=True),
                compile_variant(vertex_path, "vs_5_0", preamble=vertex_flags),
            )
            return write_skin_color_wrapper(scratch, pixel, vertex, layout.pixel_count, instanced=instanced)

        wrapper = build_color(True)
        manifest = save_project(staged, package_name, material_name, state, constants, wrapper, textures)
        build = json.loads(manifest.read_bytes())
        main_entry = build["files"].pop()
        assets = staged / "assets"
        main_path = (assets / main_entry["_path"]).with_suffix(".json")
        main = json.loads(main_path.read_bytes())

        def depth_wrapper(vsm):
            if geometry_target == "rgdc":
                return write_float_cut_wrapper(scratch, masked=masked, vsm=vsm, vertex_alpha=vertex_alpha)
            return write_cut_wrapper(scratch, masked=masked, vsm=vsm, vertex_alpha=vertex_alpha)

        shaders = {vsm: stage_wrapper(depth_wrapper(vsm), assets, build["files"]) for vsm in (False, True)}
        raster = int(data["rasterizerFlags"], 16)
        depth_constants = bytearray(544)
        depth_constants[188:192] = constants[188:192]
        for key, suffix, modifier, vsm in DEPTH_PASSES:
            decal_prepass = raster == 0x16 and suffix == "prepass"
            target_raster = 2 if vsm else raster if decal_prepass else (raster & ~0x10) | modifier
            depth_flags = 0x10200090 if vsm or raster == 2 else 0x10200010
            if decal_prepass:
                depth_flags |= 1
            if masked:
                depth_flags |= 0x400
            depth_roles = {"0": "albedoTexture"} | (MASK_ROLE if masked else {})
            child = {
                **ZERO_LINKS,
                "shaderType": geometry_target,
                "width": 0,
                "height": 0,
                "depth": 0,
                "glueFlags": f"0x{depth_flags:08X}",
                "glueFlags2": "0x0",
                "blendStateMask": "0x4",
                "blendStates": ["0xF0000000" if vsm else "0x0"] * 8,
                "depthStencilFlags": "0x7" if decal_prepass else "0x17",
                "rasterizerFlags": f"0x{target_raster:X}",
                "uberBufferFlags": "0x0",
                "features": "0xAC1A5D6F",
                "samplers": "0x1D0300",
                "surfaceProp": "default",
                "surfaceProp2": "",
                "shaderSet": shaders[vsm],
                "$textureTypes": depth_roles,
                "$textures": {slot: main["$textures"][slot] for slot in depth_roles},
            }
            main[key] = stage_material(
                assets, build["files"], f"{material_name}_depth_{suffix}", child, depth_constants
            )
        if main_pass:
            # The colpass uses the same clip wrapper as the main pass (already staged by
            # save_project); recompiling it would stage a duplicate shader set.
            color = main | {
                "depthStencilFlags": "0x5",
                "glueFlags": f"0x{int(main['glueFlags'], 16) & ~0x10:08x}",
                "$textureTypes": equal_roles,
            }
            main["$colpassMaterial"] = stage_material(
                assets, build["files"], f"{material_name}_colpass", color, constants
            )
        write_json(main_path, main)
        build["files"].append(main_entry)
        build.update(assetsDir=str(destination / "assets"), outputDir=str(destination / "output"))
        write_json(manifest, build)
        if allow_state_bit2 and int(data['glueFlags2'], 16) & 2:
            write_json(
                staged / 'conversion.json',
                dict(
                    schema='resource-material-state-policy-v1',
                    policy='compatible',
                    source_shader=data['shaderSet'],
                    source_flags2=data['glueFlags2'],
                    target_flags2=state['glueFlags2'],
                    literal_bit2_preserved=True,
                    evidence='CMaterialGlue TF2 getter180050F20 flags2+C4 bit1; S3 getter1403B44F0 flags2+8C bit1',
                    limits='Shared raw flag domain measured; semantic name and caller equivalence unproven',
                    runtime_validation=False,
                    gpu_visual_parity=False,
                ),
            )
        publish_project(staged, destination)
    return destination / "build.json"


def stage_wrapper(wrapper, assets, files):
    guid = wrapper.stem
    route = f"shaderset/{guid}.rpak"
    shutil.copyfile(wrapper, (assets / route).with_suffix(".msw"))
    files.append({"_type": "shds", "_path": route, "$guid": guid})
    return guid


def stage_material(assets, files, name, data, constants):
    route = f"material/{name}_{data['shaderType']}.rpak"
    sidecar = (assets / route).with_suffix(".json")
    write_json(sidecar, data | {"name": name})
    sidecar.with_suffix(".uber").write_bytes(constants)
    files.append({"_type": "matl", "_path": route})
    return route

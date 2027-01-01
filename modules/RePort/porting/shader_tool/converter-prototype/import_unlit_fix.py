"""Bounded TF|2 rigid unlit distortion materials -> S3 packed rigid ABI.

Selection is by actual native shaderset contract and render-state/slot layout,
never by model/material filename. Source Uber bytes stay at their original
offsets because the authored pixel shader declares that layout explicitly.
"""

from dataclasses import dataclass
from hashlib import sha256
import math
from pathlib import Path
import struct
from rut_scratch import TemporaryDirectory

from import_wld_decal import SOURCE_BLEND, TARGET_BLEND, ZERO_LINKS
from material_creator import save_project
from shader_contract import material_shader
from shader_identity import shader_identity
from windows_shader_compiler import compile_hlsl

HERE = Path(__file__).resolve().parent
BASE_ROLES = {"0": "albedoTexture", "4": "emissiveTexture", "19": "uvDistortion2Texture"}
ADDITIVE_BLEND = ["0xF0138086", "0x138286", "0xF0008286", "0x138086"] + ["0x0"] * 4
TARGET_ADDITIVE = ["0xF0138086", "0x138286", "0xF0008286", "0xF0000000", "0xF0138086", "0x0", "0x80500002", "0x0"]


@dataclass(frozen=True)
class RigidUnlitLayout:
    guid: int
    contract: str
    label: str
    additive: bool = False
    dual_distortion: bool = False
    scrolling_albedo: bool = False
    edge: bool = False
    source_glue: str | None = None
    source_raster: str = "0x2"
    opaque: bool = False
    scrolling_mask: bool = False

    @property
    def roles(self):
        if self.scrolling_mask:
            return {"0": "albedoTexture", "4": "emissiveTexture", "13": "opacityMultiplyTexture"}
        if self.opaque:
            return {
                '0': 'albedoTexture',
                '1': 'unavailable',
                '2': 'unavailable',
                '3': 'unavailable',
                '4': 'emissiveTexture',
                '11': 'unavailable',
                '12': 'unavailable',
                '17': 'emissiveMultiplyTexture',
                '18': 'uvDistortionTexture',
            }
        if self.scrolling_albedo:
            return {"0": "albedoTexture", "2": "unavailable", "3": "unavailable", "18": "uvDistortionTexture"}
        return BASE_ROLES | (
            {"18": "uvDistortionTexture"} if self.dual_distortion else {"17": "emissiveMultiplyTexture"}
        )

    @property
    def route(self):
        return ("FIX", "RGDC" if self.opaque else "RGDP", self.label)


def rec709_mask(path):
    from shader_contract import inspect

    raw = path.read_bytes()
    weights = struct.pack('<3f', 0.2126, 0.7152, 0.0722)
    return any(
        weights in raw[e['file_offset'] : e['file_offset'] + e['bytes']]
        for stage in inspect(path)['stages']
        if stage['stage'] == 'pixel'
        for e in stage['entries']
        if e['kind'] == 'standard'
    )


LAYOUTS = (
    RigidUnlitLayout(
        0xF3F19246144B3817,
        "c0b49852f910444bfdb555720d3ec5ed1cd5f74d749516d2505359565afb8677",
        "Rigid additive scrolling emissive with opacity mask",
        additive=True,
        scrolling_mask=True,
    ),
    RigidUnlitLayout(
        0xE8E2F2A201378BF5,
        "ebe70eefcce2f7b2887db90b532c9b6498c7155c3730fade662f5f41d8b436c0",
        "Opaque rigid unlit emissive UV distortion",
        opaque=True,
    ),
    RigidUnlitLayout(
        0x30D394E6CC2C61DB,
        "71b0964d6962a03cad5bd3960bccbf3b037d9192b8f44e2ae176c97464482cdd",
        "Rigid unlit translucent screen-space distortion with edge fade",
        edge=True,
        source_glue="0x10000002",
        source_raster="0x6",
    ),
    RigidUnlitLayout(
        0xD25F8435E745CA31,
        "22f0075944bece9f317d877a52de9003bbb2d20763a5d9d9859f0c268a41edf2",
        "Rigid unlit translucent screen-space emissive distortion",
    ),
    RigidUnlitLayout(
        0xC0F45E2CF51EB06F,
        "2bd0f311ed098fa5e8aabdfc24691e411e64e9ed15a7d0b2b263869baa83c1f5",
        "Rigid unlit additive dual distortion with edge fade",
        True,
        True,
    ),
    RigidUnlitLayout(
        0x1E9648A00EA5CA64,
        "3f6a705d0fe4a8c8c894214fd566c88355808cd541cd5a70a33e0bfe18af8c91",
        "Rigid unlit additive emissive distortion with edge fade",
        True,
    ),
    RigidUnlitLayout(
        0x795BA7A4C6ABDDF0,
        "82a34a4f21b6b433cf6319bb80bbd107a04144a01bb257a06ff364ebe4908267",
        "Rigid unlit additive scrolling albedo and distortion with distance fade",
        additive=True,
        scrolling_albedo=True,
    ),
)


def unlit_fix_profile(data):
    from shader_contract import identified_layout

    matches = [result for layout in LAYOUTS if (result := _match_layout(data, layout)) is not None]
    return identified_layout(data, matches)


def _match_layout(data, layout):
    try:
        int(str(data.get("shaderSet", "")), 16)  # reject materials without a valid shaderset reference
    except (ValueError, TypeError):
        return None
    if layout.opaque:
        from import_opaque_fix import PASS_FIELDS

        expected = {
            'shaderType': 'fix',
            'glueFlags': '0x10000000',
            'glueFlags2': '0x0',
            'blendStateMask': '0x4',
            'depthStencilFlags': '0x17',
            'rasterizerFlags': '0x6',
            'uberBufferFlags': '0x0',
            'features': '0x40D33E8F',
            'samplers': '0x1D0300',
            'blendStates': ['0xF0138004'] * 3 + ['0x138004'] + ['0x0'] * 4,
        }
        if any(data.get(k) != v for k, v in expected.items()):
            return None
        if set(data.get('$textures', {})) != set(layout.roles):
            return None
        if data.get('$textureTypes', layout.roles) != layout.roles:
            return None
        if any(str(data.get(k, '0x0')).lower() != v.lower() for k, v in PASS_FIELDS.items()):
            return None
        return layout

    state = {
        "shaderType": "fix",
        "glueFlags": layout.source_glue or ("0x10000006" if layout.additive else "0x10000082"),
        "glueFlags2": "0x0",
        "blendStateMask": "0x5",
        "depthStencilFlags": "0x7",
        "rasterizerFlags": "0x6" if layout.additive else layout.source_raster,
        "uberBufferFlags": "0x0",
        "features": "0x40D33E8F",
        "samplers": "0x1D0300",
        "blendStates": ADDITIVE_BLEND if layout.additive else SOURCE_BLEND,
    }
    if layout.scrolling_mask:
        state.update(glueFlags2="0x100000")
    if layout.scrolling_albedo:
        state.update(glueFlags="0x10000086", glueFlags2="0x100000", rasterizerFlags="0x2")
    if any(data.get(k) != v for k, v in state.items()):
        return None
    if any(data.get(k, "0x0") != v for k, v in ZERO_LINKS.items()):
        return None
    if data.get("$textureTypes", layout.roles) != layout.roles:
        return None
    if not isinstance(data.get("$textures"), dict) or data["$textures"].keys() != layout.roles.keys():
        return None
    return layout


def validate_constants(source, layout):
    if len(source) != 224:
        raise ValueError("Expected the native 224-byte FIX unlit constants.")
    # Only fields actually read by these admitted source programs are numeric
    # shader inputs. Preserve unused padding/NaN sentinels without treating them
    # as meaningful controls or silently rewriting them.
    spans = [(0, 12), (80, 9), (128, 1), (160, 3), (180, 2), (192, 1)]
    if layout.scrolling_mask:
        spans = [(0, 6), (96, 5), (128, 1), (160, 3), (180, 2), (192, 1)]
    elif layout.scrolling_albedo:
        spans = [(0, 12), (72, 2), (96, 5), (128, 1), (144, 2), (180, 2), (192, 1)]
    elif layout.additive:
        spans.extend(((132, 3), (144, 2)))
    if layout.edge:
        spans.extend(((132, 3), (144, 2)))
    if layout.dual_distortion:
        spans.append((72, 2))
    for offset, count in spans:
        if not all(math.isfinite(x) for x in struct.unpack_from(f"<{count}f", source, offset)):
            raise ValueError("Rigid unlit material has non-finite shader inputs.")
    if struct.unpack_from("<I", source, 188)[0] >= 1 << 15:
        raise ValueError("Rigid unlit responsive flags exceed the supported motion field.")
    return source


def rigid_unlit_wrapper(folder, layout, *, geometry_target="rgdp", mask_rec709=False):
    if geometry_target not in ("rgdp", "rgdc"):
        raise ValueError("Rigid unlit target must be RGDP or RGDC.")
    flags = []
    if geometry_target == "rgdc":
        flags.append("RESOURCE_FIX_FLOATPOS")
    if layout.additive:
        flags.append("RESOURCE_FIX_ADDITIVE")
    if mask_rec709:
        if not layout.scrolling_mask:
            raise ValueError("Rec.709 mask requires the scrolling-mask FIX layout")
        flags.append("RESOURCE_FIX_MASK_REC709")
    if layout.scrolling_mask:
        flags.append("RESOURCE_FIX_SCROLLING_MASK")
    elif layout.scrolling_albedo:
        flags.append("RESOURCE_FIX_SCROLLING_ALBEDO")
    elif layout.additive or layout.edge:
        flags.append("RESOURCE_FIX_EDGE")
    if layout.dual_distortion:
        flags.append("RESOURCE_FIX_DUAL_DISTORTION")
    defines = "".join(f"#define {x} 1\n" for x in flags).encode("ascii")
    pixel = compile_hlsl(HERE / "rigid-unlit-distortion-ps.hlsl", "ps_5_0", preamble=defines)
    vertex = compile_hlsl(HERE / "rigid-unlit-distortion-vs.hlsl", "vs_5_0", preamble=defines)
    instanced = defines + b"#define RESOURCE_FIX_INSTANCED 1\n"
    ipixel = compile_hlsl(HERE / "rigid-unlit-distortion-ps.hlsl", "ps_5_0", preamble=instanced)
    ivertex = compile_hlsl(HERE / "rigid-unlit-distortion-vs.hlsl", "vs_5_0", preamble=instanced)
    digest = shader_identity(pixel, vertex, ipixel, ivertex)
    guid, ps, vs = (
        int.from_bytes(
            sha256(f"resource:{geometry_target}:unlit-distortion:{digest}:{x}".encode()).digest()[:8], "little"
        )
        for x in ("set", "pixel", "vertex")
    )
    interface = 0x0004034002000001 | (
        0x100 if layout.additive and not (layout.scrolling_albedo or layout.scrolling_mask) else 0
    )

    # Exact ordinary/instanced selector tables of the native
    # S3 material/fx/xo_shield_B_rgdp, shaderset 0x568D5C27E497BE1E.
    from sknp_instancing import build_stage as stage

    ph = stage(
        0x020002000100FF,
        [(pixel, interface, 0), (ipixel, interface | 0x40, 0), (None, interface, 0), (None, interface | 0x40, 0)],
    )
    vertex_flags = 0x02000211 if geometry_target == "rgdc" else 0x02000212
    vh = stage(0x000200000100FF, [(vertex, vertex_flags, interface), (ivertex, vertex_flags | 0x40, interface | 0x40)])
    header = b"MSW\x03\x01" + struct.pack("<QQHHHBBII", ps, vs, 20, 0, 3, 0, 0, 37, 37 + len(ph))
    path = Path(folder) / f"0x{guid:016X}.msw"
    path.write_bytes(header + ph + vh)
    return path


def import_unlit_fix(data, source_json, root, destination, package_name, material_name, *, geometry_target="rgdp"):
    layout = unlit_fix_profile(data)
    if layout is None:
        raise ValueError("No verified native rigid unlit distortion layout matches this material.")
    root = Path(root).resolve()
    if layout.opaque:
        return _import_opaque_unlit(
            layout, data, Path(source_json), root, destination, package_name, material_name, geometry_target
        )
    shader, digest = material_shader(root, data)
    constants = validate_constants(Path(source_json).with_suffix(".uber").read_bytes(), layout)
    textures = {
        slot: (root / route.replace("\\", "/")).with_suffix(".dds").resolve()
        for slot, route in data["$textures"].items()
    }
    if any(not p.is_relative_to(root) or not p.is_file() for p in textures.values()):
        raise ValueError("A rigid unlit texture is missing or escapes the source export root.")
    material = {
        k: data[k]
        for k in (
            "glueFlags",
            "glueFlags2",
            "blendStateMask",
            "depthStencilFlags",
            "rasterizerFlags",
            "uberBufferFlags",
            "samplers",
            "surfaceProp",
            "surfaceProp2",
        )
    }
    material.update(ZERO_LINKS)
    material.update(
        shaderType=geometry_target,
        features="0x1F5A92BD",
        width=0,
        height=0,
        depth=0,
        blendStates=TARGET_ADDITIVE if layout.additive else TARGET_BLEND,
        **{"$textures": layout.roles, "$textureTypes": layout.roles},
    )
    with TemporaryDirectory(prefix="resource-unlit-fix-") as temp:
        wrapper = rigid_unlit_wrapper(
            Path(temp),
            layout,
            geometry_target=geometry_target,
            mask_rec709=layout.scrolling_mask and rec709_mask(shader),
        )
        return save_project(destination, package_name, material_name, material, constants, wrapper, textures)


def _import_opaque_unlit(
    source_layout, data, source_json, root, destination, package_name, material_name, geometry_target
):
    from import_unlit_skn import LAYOUTS as skin_layouts, unlit_constants, unlit_texture, color_state, save_skin_graph
    import import_unlit_skn as module
    from convert_shader import SKIN_VSM_CONTRACT
    from import_float_rgdc import depth_wrapper, depth_state
    import sys

    porting_modules = str(Path(__file__).resolve().parents[2])
    if porting_modules not in sys.path:
        sys.path.insert(0, porting_modules)
    from port_vmt_basic_model import _rigid_wrapper

    layout = next(item for item in skin_layouts if b'RESOURCE_UNLIT_EMISSIVE_DISTORT' in item.flags)
    source_shader, _ = material_shader(root, data)
    constants = unlit_constants(source_json.with_suffix('.uber').read_bytes(), layout)
    textures = {
        layout.slots[slot]: unlit_texture(root, route, slot, layout) for slot, route in data['$textures'].items()
    }
    state = color_state(data, layout) | {'shaderType': geometry_target, 'glueFlags': '0x10000400', 'glueFlags2': '0x0'}
    return save_skin_graph(
        Path(destination),
        package_name,
        material_name,
        state,
        constants,
        textures,
        source_shader,
        lambda folder: _rigid_wrapper(folder, module, layout, geometry_target),
        depth_builder=lambda folder, contract: depth_wrapper(folder, contract == SKIN_VSM_CONTRACT),
        depth_material=lambda glue, raster, contract: depth_state(glue, raster, contract == SKIN_VSM_CONTRACT),
    )

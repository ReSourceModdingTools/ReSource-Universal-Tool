"""Convert the verified TF|2 weighted model decal with native instance variants."""

from hashlib import sha256
from pathlib import Path
import struct
from rut_scratch import TemporaryDirectory

from import_opaque_fix import texture_for_slot
from import_opaque_skn import write_skin_color_wrapper
from import_translucent_skn import SHARED_STATE, SOURCE_BLEND, ZERO_LINKS, translucent_constants
from import_wld_decal import TARGET_BLEND
from material_creator import OPAQUE_TEXTURE_ROLES, save_project
from shader_contract import material_shader, analyze, pass_features, contract_digest, shader_contract
from skn_translucent_shader import compile_translucent_pixel
from shader_identity import shader_identity
from windows_shader_compiler import compile_hlsl
from sknp_instancing import color_stages, compile_variant

HERE = Path(__file__).resolve().parent
SOURCE_SHADERSET = 0x8BD925B28419B370
SOURCE_WRAPPER = "uberVcolaDecalTransSamp2222_skn.msw"
SOURCE_CONTRACT = "2805fa24c4a4782e0a274e503c36abd5cfdd254fcaebbd538e66eaaa57d03177"
SKNU_ROUTE = ("SKN", "SKNU", "Weighted concrete bullet decal, float vertex frame")
SKNP_ROUTE = ("SKN", "SKNP", "Weighted concrete bullet decal, packed position and vertex frame")
SKNC_ROUTE = ("SKN", "SKNC", "Weighted concrete bullet decal, packed vertex frame")
SKINNED_DECAL_ROUTES = (SKNP_ROUTE, SKNU_ROUTE, SKNC_ROUTE)


def recognizes_skinned_decal(data):
    textures = data.get("$textures")
    return (
        data.get("shaderType") == "skn"
        and data.get("$textureTypes") == OPAQUE_TEXTURE_ROLES
        and isinstance(textures, dict)
        and textures.keys() == OPAQUE_TEXTURE_ROLES.keys()
        and data.get("blendStates") == SOURCE_BLEND
        and data.get("glueFlags") == "0x56000023"
        and data.get("features") == "0x40D33E8F"
        and data.get("rasterizerFlags") == "0x16"
        and all(data.get(key) == value for key, value in (SHARED_STATE | ZERO_LINKS).items())
    )


def write_skinned_decal(folder, family):
    """The shader set for one way to store the vertices. RePort's skinned models are SKNP; the others have float positions."""
    if family not in ("sknp", "sknu", "sknc"):
        raise ValueError("Choose the SKNP, SKNU or SKNC decal contract.")
    if family == "sknp":
        path, color = HERE / "skinned-color-validation/skinned-color-vs.hlsl", b"#define RESOURCE_SKIN_VERTEX_COLOR 1\n"
        options = dict(opacity_map=False, vertex_alpha=True)
        return write_skin_color_wrapper(
            folder,
            compile_translucent_pixel(**options),
            compile_hlsl(path, "vs_5_0", preamble=color),
            4,
            vertex_color=True,
            instanced=(compile_translucent_pixel(instanced=True, **options), compile_variant(path, "vs_5_0", preamble=color)),
            blended=True,
        )
    preamble = b"#define RESOURCE_SKNC 1\n" if family == "sknc" else b""
    vertex = compile_hlsl(HERE / "skinned-decal-vs.hlsl", "vs_5_0", preamble=preamble)
    pixel = compile_translucent_pixel(opacity_map=False, vertex_alpha=True)
    instance_vertex = compile_variant(HERE / "skinned-decal-vs.hlsl", 'vs_5_0', preamble=preamble)
    instance_pixel = compile_translucent_pixel(opacity_map=False, vertex_alpha=True, instanced=True)
    identity = shader_identity(pixel, vertex, instance_pixel, instance_vertex)
    wrapper_id, pixel_id, vertex_id = (
        int.from_bytes(sha256(f"resource-converter:{family}:{identity}:{stage}".encode()).digest()[:8], "little")
        for stage in ("set", "pixel", "vertex")
    )
    inputs = 0x02005211 if family == "sknc" else 0x02003911
    varyings = 0x0004034002000D01
    pixel_stage, vertex_stage = color_stages(
        pixel, vertex, instance_pixel, instance_vertex, inputs, varyings, blended=True
    )
    header = b"MSW\x03\x01" + struct.pack("<QQHHHBBII", pixel_id, vertex_id, 4, 0, 3, 0, 0, 37, 37 + len(pixel_stage))
    path = folder / f"0x{wrapper_id:016X}.msw"
    path.write_bytes(header + pixel_stage + vertex_stage)
    return path


def import_skinned_decal(data, source_json, root, destination, package_name, material_name, *, family="sknp"):
    if not recognizes_skinned_decal(data):
        raise ValueError("Expected the verified TF|2 concrete skinned bullet decal.")
    root = root.resolve()
    path, _ = material_shader(root, data, SOURCE_WRAPPER)
    constants = translucent_constants(source_json.with_suffix(".uber").read_bytes(), 544)
    textures = {
        slot: texture_for_slot(root, reference, slot, extended=True, allow_bc1_normal=True)
        for slot, reference in data["$textures"].items()
    }
    state = {
        **SHARED_STATE,
        **ZERO_LINKS,
        "shaderType": family,
        "width": 0,
        "height": 0,
        "depth": 0,
        "glueFlags": "0x56000023",
        "rasterizerFlags": "0x16",
        "blendStates": TARGET_BLEND,
        "features": "0x1F5A92BD",
        "surfaceProp": data.get("surfaceProp", "default"),
        "surfaceProp2": data.get("surfaceProp2", ""),
        "$textures": OPAQUE_TEXTURE_ROLES,
        "$textureTypes": OPAQUE_TEXTURE_ROLES,
    }
    with TemporaryDirectory(prefix=f"resource-{family}-") as temporary:
        wrapper = write_skinned_decal(Path(temporary), family)
        return save_project(destination, package_name, material_name, state, constants, wrapper, textures)

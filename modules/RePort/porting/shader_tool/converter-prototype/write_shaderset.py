"""Serialize the standalone PTCU conversion to a Season 3 MSW and pack manifest."""

from hashlib import sha256
import json
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[5] / 'foundation/scripts'))
import rut_job_log  # noqa: E402

from shader_identity import shader_identity
from sknp_instancing import depth_stages


@rut_job_log.tracked('shader set', name=1)
def write_shaderset(
    folder,
    identity,
    pixel,
    vertex,
    *,
    depth_inputs=None,
    particle_varyings=0x0000000472000011,
    particle_textures=1,
    instanced_vertex=None,
):
    if instanced_vertex is not None:
        if depth_inputs is None:
            raise ValueError("An instanced vertex shader requires depth input flags.")
        identity += ":instance:" + shader_identity(instanced_vertex)
    guids = [
        int.from_bytes(sha256(f"resource-converter:v2:{identity}:{stage}".encode()).digest()[:8], "little")
        for stage in ("shaderset", "pixel", "vertex")
    ]
    set_guid, ps_guid, vs_guid = guids
    # One directly indexed slot in each stage, with the native PTCU material interface flags.
    features = 0x01000000000000FF
    if instanced_vertex is not None:
        counts = (0, 0, 0, 0, 0)
        ps_stage, vs_stage = depth_stages(pixel, vertex, instanced_vertex, depth_inputs)
        pixel = vertex = b""
    elif depth_inputs is not None:
        counts = (0, 0, 0, 0, 0)
        if pixel is None:
            pixel = b""
            ps_stage = struct.pack("<QIIIIQQ", features, 0, 0, 0xFFFFFFFF, 0xFFFFFFFF, 0, 0)
            vs_outputs = 1
        else:
            vsm_varyings = 0x30000000000
            ps_stage = struct.pack("<QIIIIQQ", features, 0, 0, len(pixel), 24, vsm_varyings, 0)
            vs_outputs = vsm_varyings | 1
        vs_stage = struct.pack("<QIIIIQQ", features, 0, 0, len(vertex), 24, depth_inputs, vs_outputs)
    else:
        counts = (particle_textures, 0, 2, 0, 0)
        ps_stage = struct.pack("<QIIIIQQ", features, 0, 0, len(pixel), 24, particle_varyings, 0)
        vs_stage = struct.pack("<QIIIIQQ", features, 0, 0, len(vertex), 24, 0, particle_varyings)
    ps_header = 37
    vs_header = ps_header + len(ps_stage) + len(pixel)
    header = b"MSW\x03\x01" + struct.pack("<QQHHHBBII", ps_guid, vs_guid, *counts, ps_header, vs_header)
    route = f"shaderset/0x{set_guid:016X}.rpak"
    wrapper = (folder / "assets" / route).with_suffix(".msw")
    wrapper.parent.mkdir(parents=True)
    wrapper.write_bytes(header + ps_stage + pixel + vs_stage + vertex)
    output = folder / "output"
    output.mkdir()
    manifest = {
        "name": f"resource_{'depth' if depth_inputs is not None else 'ptcu'}_{set_guid:016x}",
        "version": 8,
        "assetsDir": str(folder / "assets"),
        "outputDir": str(output),
        "keepDevOnly": True,
        "files": [{"_type": "shds", "_path": route, "$guid": f"0x{set_guid:016X}"}],
    }
    (folder / "build.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    return wrapper

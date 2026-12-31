"""Compile the TF|2 indirect-specular equation into a caller-mapped S3 pixel slot."""

import argparse
from concurrent.futures import ThreadPoolExecutor
from hashlib import sha256
import json
from pathlib import Path
import struct
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parents[5] / 'foundation/scripts'))
from rut_scratch import TemporaryDirectory  # noqa: E402
from disassemble_material_shaders import disassemble
from inspect_msw import inspect
from windows_shader_compiler import compile_hlsl

BINDINGS = {"normal", "view", "roughness", "specular", "cube", "sampler", "cube_index", "ambient"}
CONTRACT = BINDINGS | {"slot", "anchor", "statement", "destination"}


def insert_reflection(baseline, mapping):
    if mapping.keys() - {"scale"} != CONTRACT:
        raise ValueError(f"Reflection mapping requires these keys: {', '.join(sorted(CONTRACT))}")
    for key in mapping.keys() - {"slot"}:
        if not isinstance(mapping[key], str) or not mapping[key].strip() or "\n" in mapping[key]:
            raise ValueError(f"{key} must be nonempty single-line HLSL")
    statement = mapping["statement"].strip()
    lines = baseline.splitlines(keepends=True)
    anchors = [i for i, line in enumerate(lines) if line.strip() == mapping["anchor"].strip()]
    matches = [i for i, line in enumerate(lines) if line.strip() == statement]
    if len(anchors) != 1 or len(matches) != 1 or anchors[0] >= matches[0]:
        raise ValueError("Anchor and replacement must each match one full line, with the anchor first")
    n, v, r, s, c, sampler, index, a = (
        mapping[key] for key in ("normal", "view", "roughness", "specular", "cube", "sampler", "cube_index", "ambient")
    )
    scale = f' * ({mapping["scale"]})' if "scale" in mapping else ""
    lines[anchors[0]] += f"""    float tf2Nv = dot(({n}), -({v}));
    float tf2Grazing = 1 - abs(tf2Nv);
    float tf2Grazing2 = tf2Grazing * tf2Grazing;
    float tf2GlossCeiling = (1 - ({r})) * (1 - ({r}));
    float3 tf2Fresnel = lerp(({s}), max(({s}), tf2GlossCeiling),
                            tf2Grazing2 * tf2Grazing2 * tf2Grazing);
    float3 tf2Ray = ({v}) + 2 * tf2Nv * ({n});
    float3 tf2Radiance = {c}.SampleLevel({sampler}, float4(tf2Ray, ({index})), 6 * ({r})).rgb;
    float3 tf2Indirect = tf2Radiance * tf2Fresnel * ({a}){scale};
"""
    lines[matches[0]] = f'  {mapping["destination"]} = tf2Indirect;\n'
    return "".join(lines)


def declarations(code):
    return {
        line.strip()
        for line in disassemble(code).splitlines()
        if line.lstrip().startswith(
            ("dcl_input", "dcl_output", "dcl_resource", "dcl_sampler", "dcl_constantbuffer", "dcl_uav")
        )
    }


def check_interface(reference, candidate):
    for prefix in ("dcl_input", "dcl_output"):
        if {d for d in reference if d.startswith(prefix)} != {d for d in candidate if d.startswith(prefix)}:
            raise ValueError(f"Compiled shader changed the native {prefix} declarations")
    buffers = ("dcl_constantbuffer", "dcl_resource", "dcl_sampler", "dcl_uav")
    extra = {d for d in candidate - reference if d.startswith(buffers)}
    if extra:
        raise ValueError(f"Compiled shader introduces or changes bindings: {sorted(extra)}")


def convert(target, hlsl, mapping_file, output):
    mapping = json.loads(mapping_file.read_bytes())
    if not isinstance(mapping, dict):
        raise ValueError("Reflection mapping must be a JSON object")
    slot = mapping.get("slot")
    if type(slot) is not int or slot < 0:
        raise ValueError("Specify a nonnegative physical pixel slot")
    info = inspect(target)
    pixel = next(stage for stage in info["stages"] if stage["stage"] == "pixel")
    if slot >= len(pixel["entries"]) or pixel["entries"][slot]["kind"] != "standard":
        raise ValueError("The target slot must contain its own DXBC rather than a null entry or alias")
    # Transitive closure: an alias may precede the entry it references.
    aliases, grown = {slot}, True
    while grown:
        before = len(aliases)
        aliases.update(e["index"] for e in pixel["entries"] if e.get("reference_index") in aliases)
        grown = len(aliases) != before
    if len(aliases) > 1:
        raise ValueError(f"Other logical slots share this physical program: {sorted(aliases - {slot})}")

    source = target.read_bytes()
    entry = pixel["entries"][slot]
    offset = entry["file_offset"]
    native = source[offset : offset + entry["bytes"]]
    baseline = hlsl.read_text(encoding="utf-8-sig")
    generated = insert_reflection(baseline, mapping)
    with TemporaryDirectory() as temp:
        folder = Path(temp)
        candidate = folder / "ported.hlsl"
        candidate.write_text(generated, encoding="utf-8")
        # The two compiler runs are independent; run them together.
        with ThreadPoolExecutor(2) as pool:
            baseline_job = pool.submit(compile_hlsl, hlsl, "ps_5_0")
            ported = compile_hlsl(candidate, "ps_5_0")
            rebuilt = baseline_job.result()
    native_interface = declarations(native)
    check_interface(native_interface, declarations(rebuilt))
    check_interface(native_interface, declarations(ported))
    if ported == rebuilt:
        raise ValueError("The compiler produced identical code after the reflection change")

    wrapper = bytearray(source)
    descriptor = pixel["header_offset"] + 16 + 24 * slot
    wrapper.extend(bytes(-len(wrapper) % 8))
    struct.pack_into("<II", wrapper, descriptor, len(ported), len(wrapper) - descriptor)
    wrapper.extend(ported)
    output.mkdir(parents=True, exist_ok=False)
    updated = output / target.name
    updated.write_bytes(wrapper)
    (output / "ported.dxbc").write_bytes(ported)
    other = inspect(updated)
    updated_entries = next(stage for stage in other["stages"] if stage["stage"] == "pixel")["entries"]
    assert updated_entries[slot]["bytecode_sha256"] == sha256(ported).hexdigest()
    assert (
        updated_entries[:slot] + updated_entries[slot + 1 :] == pixel["entries"][:slot] + pixel["entries"][slot + 1 :]
    )
    (output / "ported.hlsl").write_text(generated, encoding="utf-8")
    report = {
        "slot": slot,
        "source_wrapper_sha256": sha256(source).hexdigest(),
        "native_sha256": sha256(native).hexdigest(),
        "rebuilt_sha256": sha256(rebuilt).hexdigest(),
        "ported_sha256": sha256(ported).hexdigest(),
        "abi_checked": True,
        "render_verified": False,
    }
    (output / "conversion.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    return updated


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("target", "hlsl", "mapping", "output"):
        parser.add_argument(key, type=Path)
    args = parser.parse_args()
    try:
        print(convert(*(getattr(args, key).resolve() for key in ("target", "hlsl", "mapping", "output"))))
    except (
        ValueError,
        OSError,
        AssertionError,
        RuntimeError,
        StopIteration,
        struct.error,
        subprocess.CalledProcessError,
    ) as error:
        parser.exit(1, f"Conversion failed: {error}\n")


if __name__ == "__main__":
    main()

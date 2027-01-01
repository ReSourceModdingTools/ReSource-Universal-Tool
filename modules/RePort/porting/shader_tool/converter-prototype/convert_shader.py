"""Convert a supported Titanfall 2 MSW to Season 3 shader bytecode."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[5] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)
import rut_job_log  # noqa: E402


import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import shutil
import subprocess
import struct
import sys
from rut_scratch import TemporaryDirectory

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
CONTRACTS = ROOT / "conversion-contracts"
sys.path[:0] = [str(CONTRACTS / name) for name in ("glass-rgdu", "sandbags-roundtrip")]
from repair_glass_rgdu import repair as repair_glass
from repair_rgdp import repair as repair_opaque
from repair_rt3 import repair as repair_rt3

EMISSIVE_REPAIR = ROOT / "same-base-flatline/hlsl-roundtrip/emissive-restored"
sys.path.insert(0, str(EMISSIVE_REPAIR))
from repair_emissive import repair_lights as repair_emissive_lights
from convert_reflection import convert, inspect
from shader_identity import shader_identity
from windows_shader_compiler import compile_hlsl
from sknp_instancing import compile_variant
from write_shaderset import write_shaderset
from shader_contract import analyze, programs, standalone_plan, contract_digest, shader_contract
from reflection_rule import recognizes_primary_pixel


def repair_emissive(source):
    with TemporaryDirectory() as temporary:
        folder = Path(temporary)
        (folder / "apex-ps0.hlsl").write_text(source, encoding="utf-8")
        subprocess.run(
            [sys.executable, "-B", str(EMISSIVE_REPAIR.parent / "repair_baseline.py"), str(folder)], check=True
        )
        baseline = (folder / "apex-ps0-baseline.hlsl").read_text(encoding="utf-8")
    return repair_rt3(repair_emissive_lights(baseline))


GEN_SOURCE = (rut_paths.WORKSPACE / 'local-game-inputs/modules/porting/shader_tool/conversion-contracts/particle-gen-transfer/fog/tf2-unlit-fog-ptcu.hlsl')
GEN_VECTOR = (rut_paths.WORKSPACE / 'local-game-inputs/modules/porting/shader_tool/conversion-contracts/particle-gen-transfer/vector-fog/tf2-vector-fog-ptcu.hlsl')
GEN_VERTEX = HERE / "particle-height-fog-vs.hlsl"
# Internal pass identifiers, never fingerprints of a source program.
DEPTH_CONTRACT, VSM_CONTRACT = 'depth', 'vsm'
SKIN_DEPTH_CONTRACT, SKIN_VSM_CONTRACT = 'skin-depth', 'skin-vsm'


def reflection_target(report):
    """Match material resources and geometry, independent of packaging identities."""

    def interface(info):
        resources = {
            (r['name'].casefold(), r['dimension'])
            for p in programs(info, 'pixel')
            for r in p['resources']
            if r['kind'] == 2
        }
        geometry = {x['semantic'].upper() for v in programs(info, 'vertex') for x in v['inputs']}
        return resources, any(x.startswith('BLEND') for x in geometry)

    directory = Path(os.environ.get('RESOURCE_S3_SHADER_DIR', HERE / 's3-shader-cache'))
    resources, skin = interface(report)
    candidates = []
    for path in directory.glob('*.msw'):
        try:
            target = analyze(path)
            names, skinned = interface(target)
        except (ValueError, OSError):
            continue
        if skinned != skin or not resources.intersection(names):
            continue
        score = len(resources & names) / len(resources | names)
        candidates.append((score, path))
    if not candidates:
        raise FileNotFoundError(f'No compatible S3 shader exports in {directory}')
    best = max(score for score, _ in candidates)
    matches = [path for score, path in candidates if score == best]
    if len(matches) != 1:
        raise ValueError('Ambiguous S3 shader interfaces. Select a directory with one matching target.')
    return matches[0]


def find_executable(name, *fallbacks):
    candidates = [shutil.which(name), *fallbacks]
    for candidate in candidates:
        if candidate and Path(candidate).is_file():
            return Path(candidate).resolve()
    raise FileNotFoundError(f"{name} is required. Install it or add its folder to PATH.")


def compile_particle_pixel(fog):
    paths = {"height": GEN_SOURCE, "vector": GEN_VECTOR}
    if fog not in paths:
        raise ValueError("Select height or vector fog.")
    return compile_hlsl(paths[fog], "ps_5_0")


def compile_particle_vertex(clip):
    preamble = b"#define RESOURCE_CLIP 1\n" if clip else b""
    return compile_hlsl(GEN_VERTEX, "vs_5_0", preamble=preamble)


def convert_unlit(source, identity, *, output=None):
    output = output or source.with_name(source.stem + "-apex-s3")
    if output.exists():
        raise FileExistsError(f"Output already exists: {output}")
    pixels = {fog: compile_particle_pixel(fog) for fog in ("height", "vector")}
    vertices = {clip: compile_particle_vertex(clip) for clip in (False, True)}
    output.mkdir(parents=True)
    variants = []
    for fog, pixel in pixels.items():
        for clip, vertex in vertices.items():
            name = f"{fog}-fog" + ("-clip" if clip else "")
            folder = output if fog == "height" and not clip else output / name
            folder.mkdir(exist_ok=True)
            (folder / "ported-ps0.dxbc").write_bytes(pixel)
            (folder / "ported-vs0.dxbc").write_bytes(vertex)
            wrapper = write_shaderset(folder, f"unlit:{name}:{shader_identity(pixel, vertex)}", pixel, vertex)
            variant = {
                "fog": fog,
                "clip": clip,
                "source_pixel_slot": int(fog == "vector"),
                "source_vertex_slot": int(clip),
                "pixel_sha256": sha256(pixel).hexdigest(),
                "vertex_sha256": sha256(vertex).hexdigest(),
                "shaderset": str(wrapper.relative_to(output)),
                "repack_manifest": str((folder / "build.json").relative_to(output)),
            }
            if fog == "vector":
                variant["tested_domain"] = {"world_z": [-12, -0.25], "maximum_world_radius": 16}
            variants.append(variant)
    report = {
        "rule": "gen-unlit-additive-particle",
        "source": str(source),
        "tf2_shader_contract_sha256": identity,
        "target_stages": ["ps_5_0", "vs_5_0"],
        "apex_files_used": False,
        "vertex_domain": "Uniform unrotated camera-facing quads without size fade",
        "requires_material_and_runtime_bindings": True,
        "variants": variants,
    }
    (output / "conversion.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    return output


def convert_depth(source, identity, *, skinned, vsm, output=None):
    output = output or source.with_name(source.stem + "-apex-s3")
    vertex_name = "skinned-depth-vs.hlsl" if skinned else "rigid-depth-vs.hlsl"
    preamble = b"#define RESOURCE_VSM 1\n" if vsm else b""
    vertex = compile_hlsl(HERE / vertex_name, "vs_5_0", preamble=preamble)
    instanced_vertex = compile_variant(HERE / vertex_name, "vs_5_0", preamble=preamble)
    pixel = compile_hlsl(HERE / "rigid-vsm-ps.hlsl", "ps_5_0") if vsm else None
    output.mkdir(parents=True)
    (output / "ported-vs0.dxbc").write_bytes(vertex)
    if pixel is not None:
        (output / "ported-ps0.dxbc").write_bytes(pixel)
    # Named by what is written: the source game holds several builds of 1 shader set, and all of them become this one.
    wrapper = write_shaderset(
        output,
        f"depth:{skinned}:{vsm}:{shader_identity(vertex, pixel)}",
        pixel,
        vertex,
        depth_inputs=0x5002 if skinned else 2,
        instanced_vertex=instanced_vertex,
    )
    report = {
        "rule": (
            ("skn-skinned-vsm" if vsm else "skn-skinned-depth")
            if skinned
            else "fix-rigid-vsm" if vsm else "fix-rigid-depth-prepass"
        ),
        "source": str(source),
        "tf2_shader_contract_sha256": identity,
        "apex_files_used": False,
        "variants": [
            {
                "source_pixel_slot": 0,
                "source_vertex_slot": 0,
                "pixel": sha256(pixel).hexdigest() if pixel is not None else "null",
                "vertex_sha256": sha256(vertex).hexdigest(),
                "shaderset": str(wrapper.relative_to(output)),
                "repack_manifest": "build.json",
            }
        ],
        "vertex_domain": (
            "Packed-position geometry with native variable skinning weights and S3 instancing"
            if skinned
            else "Rigid packed-position geometry with native S3 instancing"
        ),
        "requires_material_and_runtime_bindings": True,
    }
    (output / "conversion.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    return output


def material_context(source, owner, target):
    from import_tf2_material import find_export_root, material_route
    from shader_contract import source_path, with_interface

    owner = Path(owner).resolve(strict=True)
    root = find_export_root(owner)
    data = json.loads(owner.read_bytes())
    if source_path(root, data) != source.resolve(strict=True):
        raise ValueError('Material references a different shader set.')
    route = material_route(with_interface(root, data), target=target, policy='compatible')
    return owner, route


def convert_owned_shader(source, owner, target, identity, output, repak):
    from import_tf2_material import import_material

    owner, route = material_context(source, owner, target)
    if output.exists():
        raise FileExistsError(output)
    if repak is not None and not repak.is_file():
        raise ValueError('Missing packer executable')
    digest = sha256(owner.read_bytes()).hexdigest()
    name = 'ported_' + sha256((identity + digest + str(target)).encode()).hexdigest()[:16]
    manifest = Path(import_material(owner, output, name, name, target=target, policy='compatible'))
    build = json.loads(manifest.read_bytes())
    assets = (manifest.parent / build['assetsDir']).resolve()
    shaders = []
    for entry in build['files']:
        if entry['_type'] != 'shds':
            continue
        path = (assets / entry['_path']).with_suffix('.msw').resolve()
        relative = path.relative_to(output)
        abi = analyze(path)
        shaders.append(dict(shaderset=str(relative), contract_sha256=abi['shader_contract_digest']))
    if not shaders:
        raise ValueError('Owner conversion did not generate any shader set.')
    receipt = dict(
        source=str(source),
        material_owner=str(owner),
        owner_sha256=digest,
        source_contract_sha256=identity,
        route=str(route),
        target=target,
        gpu_visual_parity_checked=False,
        variants=[
            dict(
                shaderset=shaders[0]['shaderset'], shadersets=shaders, repack_manifest=str(manifest.relative_to(output))
            )
        ],
    )
    (output / 'conversion.json').write_text(json.dumps(receipt, indent=2), encoding='utf-8')
    if repak is not None:
        subprocess.run([str(repak.resolve()), str(manifest)], cwd=manifest.parent, check=True)
    return output


@rut_job_log.tracked('shader conversion')
def convert_shader(source, *, workspace_reflection=False, repak=None, output=None, material_owner=None, target=None):
    source = source.resolve()
    output = output.resolve() if output is not None else source.with_name(source.stem + "-apex-s3")
    report = analyze(source)
    identity = report['shader_contract_digest']
    if material_owner is not None:
        if workspace_reflection:
            raise ValueError('Select either material context or workspace reflection.')
        return convert_owned_shader(source, material_owner, target, identity, output, repak)
    if target is not None:
        raise ValueError('Geometry selection requires material context.')
    if not workspace_reflection:
        plan = standalone_plan(report)
        if plan:
            kind, options = plan
            standalone = convert_depth if kind == 'depth' else convert_unlit
            if repak is not None:
                repak = repak.resolve(strict=True)
                if not repak.is_file():
                    raise ValueError("RePackage path must point to an executable")
            output = standalone(source, identity, output=output, **options)
            if repak is not None:
                report = json.loads((output / "conversion.json").read_bytes())
                for variant in report["variants"]:
                    manifest = output / variant["repack_manifest"]
                    subprocess.run([str(repak), str(manifest)], cwd=manifest.parent, check=True)
            return output
        raise ValueError("No standalone Season 3 translation rule exists for this TF|2 shaderset yet.")
    if not recognizes_primary_pixel(source, inspect(source)):
        raise ValueError("The primary pixel program does not match the supported TF|2 reflection sequence.")
    target = reflection_target(report)
    pixel = next(stage for stage in inspect(target)['stages'] if stage['stage'] == 'pixel')
    # Sorted so the first applicable mapping is the same on every filesystem.
    mappings = sorted(target.parent.glob(target.stem + '*.mapping.json'))
    mappings = mappings or sorted(HERE.glob('*reflection-mapping.json'))
    if output.exists():
        raise FileExistsError(output)
    converted = rebuild_reflection(target, pixel, mappings, output)
    return record_reflection(source, identity, converted, output)


def rebuild_reflection(target, pixel, mappings, output):
    from convert_reflection import insert_reflection

    decompiler = find_executable("cmd_Decompiler.exe", ROOT / "same-base-flatline/hlsl-roundtrip/cmd_Decompiler.exe")
    raw = target.read_bytes()
    errors = []
    for mapping in mappings:
        rule = json.loads(mapping.read_bytes())
        slot = rule.get('slot')
        if type(slot) is not int or not 0 <= slot < len(pixel['entries']):
            continue
        entry = pixel['entries'][slot]
        if entry['kind'] != 'standard':
            continue
        at = entry['file_offset']
        native = raw[at : at + entry['bytes']]
        with TemporaryDirectory() as temporary:
            folder = Path(temporary)
            (folder / 'native.dxbc').write_bytes(native)
            subprocess.run([str(decompiler), '-D', 'native.dxbc'], cwd=folder, check=True)
            original = (folder / 'native.hlsl').read_text(encoding='utf-8-sig')
            for repair in (str, repair_emissive, repair_opaque, repair_glass):
                try:
                    code = repair(original)
                    insert_reflection(code, rule)
                    baseline = folder / 'baseline.hlsl'
                    baseline.write_text(code, encoding='utf-8')
                    return convert(target, baseline, mapping, output)
                except (AssertionError, ValueError, RuntimeError, subprocess.CalledProcessError) as error:
                    if output.exists():
                        raise
                    errors.append(str(error))
    raise ValueError(f'No applicable reflection mapping for {target}: {errors[-3:]}')


def record_reflection(source, identity, converted, output):
    receipt = output / "conversion.json"
    report = json.loads(receipt.read_bytes())
    report.update(
        tf2_source=str(source),
        tf2_source_sha256=sha256(source.read_bytes()).hexdigest(),
        tf2_shader_contract_sha256=identity,
    )
    receipt.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    return converted


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("shader", metavar='FILE.msw', type=Path, help="Exported Titanfall 2 .msw")
    parser.add_argument("-o", "--output", metavar='FOLDER', type=Path, help="New export directory (defaults to a sibling of the input)")
    parser.add_argument('--material-owner', metavar='FILE.json', type=Path, help='Exported JSON material referencing this shader set')
    parser.add_argument('--target', help='Geometry target for the owning material')
    parser.add_argument("--inspect", action="store_true", help="Show the source contract and rule availability")
    parser.add_argument(
        "--workspace-reflection",
        action="store_true",
        help="Use the older reflection workflow with local Season 3 exports",
    )
    parser.add_argument("--repackage", "--repak", dest="repak", metavar='FILE.exe', type=Path, help="Optional RePackage executable for immediate RPAK output")
    parser.add_argument(
        "--verify-retriever",
        action="store_true",
        help="Verify generated package payloads with bundled ReSource ReSearch modules",
    )
    args = parser.parse_args()
    try:
        if args.inspect:
            contract = shader_contract(args.shader)
            key = contract_digest(contract)
            info = analyze(args.shader)
            reflection = recognizes_primary_pixel(args.shader, inspect(args.shader))
            try:
                available = reflection and bool(reflection_target(info))
            except (ValueError, OSError):
                available = False
            print(
                json.dumps(
                    {
                        "contract_sha256": key,
                        "recipe_available": standalone_plan(info) is not None,
                        "material_route": (
                            str(material_context(args.shader, args.material_owner, args.target)[1])
                            if args.material_owner
                            else None
                        ),
                        "workspace_reflection_available": available,
                        "reflection_sequence": reflection,
                        "contract": contract,
                    },
                    indent=2,
                )
            )
        else:
            if args.verify_research and args.repak is None:
                raise ValueError("Enable RPAK packing before requesting ReSource ReSearch verification")
            converted = convert_shader(
                args.shader,
                workspace_reflection=args.workspace_reflection,
                repak=args.repak,
                output=args.output,
                material_owner=args.material_owner,
                target=args.target,
            )
            if args.verify_research:
                sys.path.insert(0, str(rut_paths.ROOT))
                sys.path.insert(0, str(rut_paths.ROOT / 'foundation/scripts'))
                from universal_shader_worker import verify_shader_output

                verify_shader_output(converted, os.environ.get('RESOURCE_RESEARCH_HOST'))
            print(converted)
    except (
        OSError,
        ValueError,
        AssertionError,
        RuntimeError,
        struct.error,
        IndexError,
        subprocess.SubprocessError,
    ) as error:
        parser.exit(1, f"Conversion failed: {error}\n")


if __name__ == "__main__":
    main()

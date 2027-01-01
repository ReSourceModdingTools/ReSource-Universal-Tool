"""Dispatch a batch of verified TF|2 shader recipes to Apex Season 3 packages."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[5] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import argparse
from concurrent.futures import ThreadPoolExecutor
from hashlib import file_digest, sha256
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parent
CONTRACTS = ROOT.parent / "conversion-contracts"
GEN = CONTRACTS / "particle-gen-transfer"
PACKING = GEN / "plan-packing"
REVENGE = CONTRACTS / "revenge-rgdc-warp"
sys.path[:0] = [str(PACKING), str(REVENGE)]
sys.path.insert(0, str(ROOT.parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[5]))
sys.path.insert(0, str(rut_paths.ROOT / 'foundation/scripts'))
from shader_contract import analyze, source_path
from import_tf2_material import import_material, find_export_root
from material_creator import pack_project
from universal_shader_worker import verify_with_research
from build_flatline_shader_ingame import REPAK, RSX

SHORT_ID = re.compile(r"[a-z][a-z0-9_]*\Z")


def digest(path):
    with path.open("rb") as source:
        return file_digest(source, "sha256").hexdigest()


def write_json(path, value):
    path.write_text(json.dumps(value, indent=2, allow_nan=False) + "\n", encoding="utf-8")


def job_inputs(job, manifest_dir):
    for key in ("source_wrapper", "source_material"):
        value = job.get(key)
        if not isinstance(value, str) or not value:
            raise ValueError(f"{key} must be a file path")
    wrapper = (manifest_dir / job["source_wrapper"]).resolve()
    material = (manifest_dir / job["source_material"]).resolve()
    if not wrapper.is_file() or not material.is_file():
        raise ValueError("Source shaderset or material file was not found")
    return wrapper, material


def prepare(job, manifest_dir):
    wrapper, material = job_inputs(job, manifest_dir)
    metadata = material.with_suffix('.json')
    if not metadata.is_file():
        raise ValueError('Export the companion material JSON to resolve textures and rendering state')
    data = json.loads(metadata.read_bytes())
    root = find_export_root(metadata)
    if source_path(root, data, wrapper.name) != wrapper:
        raise ValueError('The wrapper does not match the material shader reference')
    info = analyze(wrapper)
    settings = job.get('settings', {})
    if not isinstance(settings, dict):
        raise ValueError('settings must be an object')
    if job.get('pixel', 0) or job.get('vertex', 0):
        raise ValueError('Material conversion emits the full pass set and cannot isolate a single permutation')
    return metadata, data, info, settings


def run_job(job, manifest_dir, output, *, repak, rsx, verify_rsx, pack):
    name = job['id']
    destination = output / name
    row = {'id': name}
    try:
        metadata, data, info, settings = prepare(job, manifest_dir)
        row.update(
            source=info['source'],
            wrapper_sha256=info['source_sha256'],
            material_sha256=digest(metadata),
            profile=data['shaderType'],
        )
        manifest = import_material(metadata, destination, name, data['name'], **settings)
        row.update(manifest=str(manifest), status='exported')
        if pack:
            pack_project(manifest, repak)
            build = json.loads(manifest.read_bytes())
            package = manifest.parent / build['outputDir'] / (build['name'] + '.rpak')
            row.update(status='packed', package=str(package), package_sha256=digest(package))
            if verify_rsx:
                row['verification'] = verify_with_research(package, destination)
                row['status'] = 'verified_offline'
        return row
    except (
        AssertionError,
        KeyError,
        TypeError,
        OSError,
        ValueError,
        RuntimeError,
        struct.error,
        subprocess.SubprocessError,
    ) as error:
        return row | {'status': 'failed', 'reason': str(error)}


def convert_batch(
    manifest, run_id, *, repak=REPAK, rsx=RSX, verify_rsx=True, pack=False, output=None, progress=None, workers=None
):
    if not __debug__:
        raise ValueError("Run without Python optimization so the package verification checks execute")
    if workers is not None and workers < 1:
        raise ValueError("Workers must be at least 1")
    verify_rsx = pack and verify_rsx
    if pack and not repak.is_file():
        raise ValueError(f"Choose an existing RePackage executable: {repak}")
    manifest = manifest.resolve()
    if not SHORT_ID.fullmatch(run_id):
        raise ValueError(
            "Run ID must start with a lowercase letter and contain lowercase letters, digits, or underscores"
        )
    source = manifest.read_bytes()
    document = json.loads(source.decode("utf-8-sig"))
    if not isinstance(document, dict) or document.keys() != {"target", "jobs"} or document["target"] != "apex-s3":
        raise ValueError("Manifest must declare target apex-s3 and a jobs array")
    jobs = document["jobs"]
    if not isinstance(jobs, list) or not jobs:
        raise ValueError("Manifest jobs must be a nonempty array")
    names = []
    for job in jobs:
        if not isinstance(job, dict) or not isinstance(job.get("id"), str) or not SHORT_ID.fullmatch(job["id"]):
            raise ValueError("Every job needs a lowercase ID, respecting the same rules as the run ID")
        names.append(job["id"])
    if len(set(names)) != len(names):
        raise ValueError("Job IDs must be unique within the batch")
    output = output.resolve() if output is not None else PACKING / "builds" / run_id
    output.mkdir(parents=True, exist_ok=False)
    repak = repak.resolve()

    def convert(index):
        # Optional observer: callers report each job as it starts and ends (from worker threads).
        job = jobs[index]
        if progress:
            progress(index, len(jobs), {'id': job['id'], 'status': 'converting'})
        row = run_job(job, manifest.parent, output, repak=repak, rsx=rsx, verify_rsx=verify_rsx, pack=pack)
        if progress:
            progress(index, len(jobs), row)
        return row

    # Jobs write disjoint destinations; the same import_material path already runs threaded in material_cli.
    # pool.map keeps report order identical to the manifest order.
    with ThreadPoolExecutor(max_workers=min(len(jobs), workers or os.cpu_count() or 1)) as pool:
        results = list(pool.map(convert, range(len(jobs))))
    report = {
        "target": "apex-s3",
        "manifest_sha256": sha256(source).hexdigest(),
        "jobs": results,
        "packing_requested": pack,
        "rsx_verification_requested": verify_rsx,
        "all_succeeded": all(row["status"] in ("exported", "packed", "verified_offline") for row in results),
        "all_verified_offline": all(row["status"] == "verified_offline" for row in results),
    }
    path = output / "batch-report.json"
    write_json(path, report)
    return path, report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("--run", required=True, help="Fresh run ID")
    parser.add_argument("-o", "--output", type=Path, help="New export directory for this batch")
    parser.add_argument("--pack", action="store_true", help="Build RPAKs after exporting")
    parser.add_argument("--repackage", "--repak", dest="repak", type=Path, default=REPAK, help="Path to the RePackage executable")
    parser.add_argument("--rsx", type=Path, default=RSX, help="Path to the headless RSX executable")
    parser.add_argument("--no-rsx", action="store_true", help="Skip RSX readback and GPU replay")
    parser.add_argument("--workers", type=int, help="Parallel jobs (defaults to the CPU count)")
    args = parser.parse_args()
    try:
        path, report = convert_batch(
            args.manifest,
            args.run,
            repak=args.repak,
            rsx=args.rsx,
            verify_rsx=not args.no_rsx,
            pack=args.pack,
            output=args.output,
            workers=args.workers,
        )
    except (ValueError, OSError) as error:
        parser.exit(2, f"{error}\n")
    for job in report["jobs"]:
        print(job["id"], job["status"], job.get("reason", job.get("package", "")))
    print(path)
    return 0 if report["all_succeeded"] else 1


if __name__ == "__main__":
    raise SystemExit(main())

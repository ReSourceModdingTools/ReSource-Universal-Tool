"""Create or convert Season 3 material projects from the command line."""

import argparse
import json
from pathlib import Path
import struct
from concurrent.futures import ThreadPoolExecutor
import os

from import_tf2_material import import_material
from material_creator import S3_MATERIAL_TYPES, create_custom_project, pack_project


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    batch = commands.add_parser(
        'batch', help='Convert explicit primary materials; retain successful projects for resuming'
    )
    batch.add_argument('--request', metavar='FILE.json', type=Path, required=True)
    batch.add_argument('--output', metavar='FOLDER', type=Path, required=True)
    batch.add_argument('--workers', type=int, default=os.cpu_count() or 1)
    creator = commands.add_parser("create", help="Author a material from a shaderset, Uber buffer, and render state")
    converter = commands.add_parser("convert", help="Convert a TF|2 material JSON or VMT with its original textures")
    for command in (creator, converter):
        command.add_argument("-o", "--output", metavar='FOLDER', type=Path, required=True, help="New project directory for the export")
        command.add_argument("--package", required=True, help="RPAK base name")
        command.add_argument("--material", required=True, help="Material asset name")
        command.add_argument("--pack", action="store_true", help="Also build an RPAK in the project's output directory")
        command.add_argument("--repackage", "--repak", dest="repak", metavar='FILE.exe', type=Path, help="Local RePackage executable for --pack (default: the one in RUT)")
    creator.add_argument("--type", choices=S3_MATERIAL_TYPES, required=True, help="Season 3 material type")
    creator.add_argument("--shaderset", metavar='FILE.msw', type=Path, required=True, help="Season 3 .msw file")
    creator.add_argument("--uber", metavar='FILE.uber', type=Path, required=True, help="Matching .uber file")
    creator.add_argument("--state", metavar='FILE.json', type=Path, required=True, help="Render-state JSON from the Advanced JSON editor")
    creator.add_argument(
        "--texture",
        action="append",
        nargs=3,
        default=[],
        metavar=("SLOT", "ROLE", "DDS"),
        help="Assign a DDS to a texture slot. Repeat for each slot.",
    )
    converter.add_argument("source", metavar='FILE.json|FILE.vmt', type=Path, help="TF|2 material JSON or VMT")
    converter.add_argument(
        '--normal-tangent-profile',
        choices=('packed', 'float32'),
        default='packed',
        help='Actual native model frame encoding; float32 requires an admitted matching vertex stage',
    )
    converter.add_argument("--target", choices=("rgdc", "sknp", "sknu", "sknc"), help="Override automatic geometry target")
    converter.add_argument(
        '--material-policy',
        choices=('strict', 'compatible'),
        help='Defaults to compatible for WLD and strict otherwise. Compatibility does not assert pixel equivalence.',
    )
    converter.add_argument("--fog", choices=("height", "vector"), default="height", help="GEN particle fog mode")
    converter.add_argument("--clip", action="store_true", help="Enable GEN particle clip distance")
    converter.add_argument("--albedo", metavar='FILE', type=Path, help="Replace the original albedo where the conversion permits it")
    args = parser.parse_args()
    if args.command == 'batch':
        request = json.loads(args.request.read_text(encoding='utf-8-sig'))
        if request.get('schema') != 'resource-material-batch-v1' or args.workers < 1:
            batch.error('Expected resource-material-batch-v1 and at least 1 worker')
        args.output.mkdir(parents=True, exist_ok=True)

        def convert(row):
            destination = args.output / row['id']
            try:
                manifest = destination / 'build.json'
                if not manifest.is_file():
                    manifest = import_material(
                        Path(row['source']),
                        destination,
                        request.get('package', 'converted_materials'),
                        row['material'],
                        policy=request.get('policy', 'compatible'),
                    )
                return dict(id=row['id'], source=row['source'], manifest=str(manifest), status='converted')
            except (OSError, ValueError, TypeError, AssertionError, RuntimeError, KeyError, struct.error) as error:
                return dict(id=row['id'], source=row['source'], status='blocked', error=str(error))

        with ThreadPoolExecutor(max_workers=args.workers) as pool:
            rows = list(pool.map(convert, request['materials']))
        result = dict(
            schema='resource-material-batch-result-v1',
            materials=rows,
            converted=sum(r['status'] == 'converted' for r in rows),
        )
        result['blocked'] = len(rows) - result['converted']
        (args.output / 'batch.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
        print(json.dumps(dict(converted=result['converted'], blocked=result['blocked'])))
        return
    command = creator if args.command == "create" else converter
    if args.repak is not None and not args.pack:
        command.error("--repackage requires --pack")
    repak = args.repak
    if args.pack:
        if repak is None:
            repak = Path(__file__).resolve().parents[4] / "RePackage/repackage/bin/RePackage.exe"
        if repak is None or not repak.is_file():
            command.error("--pack needs RePackage.exe: it is not in this RUT; build it or supply it with --repackage")

    try:
        if args.command == "create":
            slots = {}
            for index, role, dds in args.texture:
                slot = int(index)
                if slot in slots:
                    raise ValueError(f"Texture slot {slot} was assigned more than once.")
                slots[slot] = (role, Path(dds))
            state = json.loads(args.state.read_bytes())
            manifest = create_custom_project(
                args.output, args.package, args.material, args.type, args.shaderset, args.uber, slots, state
            )
        else:
            manifest = import_material(
                args.source,
                args.output,
                args.package,
                args.material,
                fog=args.fog,
                clip=args.clip,
                albedo=args.albedo,
                target=args.target,
                policy=args.material_policy,
                normal_tangent_profile=args.normal_tangent_profile,
            )
        print(manifest)
        if repak is not None:
            pack_project(manifest, repak)
    except (OSError, ValueError, TypeError, AssertionError, RuntimeError, KeyError, struct.error) as error:
        command.exit(1, f"Material {args.command} failed: {error or 'Malformed material or shaderset input.'}\n")


if __name__ == "__main__":
    main()

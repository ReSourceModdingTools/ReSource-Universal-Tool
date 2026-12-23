"""python -B universal_worker.py maps convert-tf2 --source map.bsp --inspect

Pass --out candidate.bsp instead of --inspect to write a fresh analysis BSP.
Repeat --stage path.json for ordered, data-only stage results. Example shape
(IDs decimal, paths relative to manifest, replace digest with inspection value):
{"name":"models","source_digest":"...","consumes":[14],
 "writes":[{"slot":14,"version":0,"file":"models.bin"}]}
Digest covers the exact 2064-byte source header then effective payloads in
slot order. The producer owns record semantics and cross-lump references.
"""

import argparse
import json
from pathlib import Path
import sys

from tfc_container import COUNT, MAX, Lump, read_source, siblings
from tfc_pipeline import RESUME_STAGES, Stage, plan


def register(sub):
    parser = sub.add_parser('convert-tf2', allow_abbrev=False, help='Convert TF|2 BSP37 to an offline S3 map package')
    parser.add_argument('--source', required=True, help='Decoded TF|2 BSP37')
    parser.add_argument('--lump-folder', help='Decoded external lumps (default beside BSP)')
    parser.add_argument('--recipe', help='Receipt route settings JSON for the --out directory')
    parser.add_argument('--resource-cpu', default='auto', help='Automatic or requested logical thread count')
    parser.add_argument('--verbose', action='store_true', help='Show receipt stage details on stderr')
    parser.add_argument('--resume', action='store_true', help='Reuse complete, unchanged recipe stages in --out')
    parser.add_argument(
        '--from-stage',
        choices=RESUME_STAGES,
        metavar='NAME',
        help='Force this stage and all later stages (use --resume for existing output). '
        'Stages in order: ' + ', '.join(RESUME_STAGES),
    )
    parser.add_argument('--stage', action='append', default=[], help='Stage result JSON (repeatable)')
    parser.add_argument('--inspect', action='store_true', help='Report mapping without writing')
    parser.add_argument('--out', help='Delivery directory or .bsp for standalone lump analysis')
    parser.add_argument(
        '--allow-partial', action='store_true', help='Allow incomplete analysis BSP with unresolved slots'
    )
    return parser


def manifests(args):
    if len(args.stage) > COUNT:
        raise ValueError('Too many stage files')
    budget = MAX
    for path in args.stage:
        path = Path(path).expanduser().resolve(strict=True)
        if path.stat().st_size > 65536:
            raise ValueError('Oversized stage manifest')
        doc = json.loads(path.read_text(encoding='utf-8-sig'))
        if (
            not isinstance(doc, dict)
            or not isinstance(doc.get('name'), str)
            or not isinstance(doc.get('consumes'), list)
            or not isinstance(doc.get('writes'), list)
            or max(len(doc['consumes']), len(doc['writes'])) > COUNT
        ):
            raise ValueError(f'Invalid stage manifest {path}')
        writes = {}
        for row in doc['writes']:
            if (
                not isinstance(row, dict)
                or type(row.get('slot')) is not int
                or not 0 <= row['slot'] < COUNT
                or row['slot'] in writes
                or type(row.get('version')) is not int
                or not isinstance(row.get('file'), str)
            ):
                raise ValueError(f'Invalid or repeated stage write in {path}')
            file = (path.parent / row['file']).resolve(strict=True)
            if not file.is_relative_to(path.parent) or not file.is_file():
                raise ValueError(f'Expected a stage payload under {path.parent}')
            size = file.stat().st_size
            budget -= size
            if budget < 0:
                raise ValueError('Stage payloads exceed 512 MiB')
            writes[row['slot']] = (file, size, row['version'])
        yield doc, writes


def stage_reader(doc, writes):
    def run(source, target):
        if doc.get('source_digest') != source.digest:
            raise ValueError(f"Source digest mismatch for {doc['name']}")
        payloads = {}
        for slot, (file, size, version) in writes.items():
            with file.open('rb') as stream:
                data = stream.read(size + 1)
            if len(data) != size:
                raise ValueError(f'Stage payload size changed at {file}')
            payloads[slot] = Lump(data, version)
        return Stage(doc['name'], tuple(doc['consumes']), payloads)

    return run


def job_inputs(argv):
    parser = argparse.ArgumentParser()
    register(parser.add_subparsers())
    args = parser.parse_args(argv)
    path = Path(args.source).expanduser().resolve()
    yield path
    if args.recipe:
        yield Path(args.recipe).expanduser().resolve(strict=True)
    yield from siblings(path, args.lump_folder).values()
    for path in args.stage:
        yield Path(path).expanduser().resolve()
    for _, writes in manifests(args):
        for file, _, _ in writes.values():
            yield file


def run(args, host=None):
    if (args.resume or args.from_stage) and (not args.recipe or not args.out):
        raise ValueError('--resume and --from-stage require --recipe and --out')
    if args.inspect == bool(args.out):
        raise ValueError('Select exactly 1 of --inspect or --out')
    if args.recipe:
        if args.stage or args.allow_partial:
            raise ValueError('Receipt conversion cannot use standalone analysis overrides')
        from tfc_route import convert

        result = convert(args, host)
        print(json.dumps(result, allow_nan=False))
        return 2 if result.get('partial') else 0
    source = read_source(args.source, args.lump_folder)
    image, report = plan(source, [stage_reader(*pair) for pair in manifests(args)])
    partial = bool(report['pending_source'] or report['missing_target'])
    report['partial'] = partial
    report['written'] = False
    blocked = not args.inspect and partial and not args.allow_partial
    if blocked:
        report['error'] = 'Unresolved slots. Supply stages or explicitly select --allow-partial.'
    elif not args.inspect:
        out = Path(args.out).expanduser().absolute()
        if out.suffix.lower() != '.bsp' or out.is_symlink() or out.exists():
            raise ValueError('Output must be a fresh .bsp file')
        out.parent.mkdir(parents=True, exist_ok=True)
        if siblings(out):
            raise ValueError('Existing external lumps would shadow internal output')
        stream = out.open('xb')
        try:
            with stream:
                if stream.write(image) != len(image):
                    raise OSError('Short BSP write')
        except BaseException:
            out.unlink(missing_ok=True)
            raise
        report.update(output=str(out.resolve()), written=True)
    print(json.dumps(report, allow_nan=False))
    return 2 if blocked else 0


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    register(parser.add_subparsers())
    try:
        sys.exit(run(parser.parse_args(['convert-tf2', *sys.argv[1:]])))
    except (ValueError, OSError) as exc:
        parser.error(str(exc))

"""Build source-equivalent conditional legacy bloom from supplied VCS programs.

Only negative cb0[1].x selects the source arithmetic; ordinary target behavior
is retained. Inputs are explicit source/target legacy VCS, not game locations.
"""

from pathlib import Path
import argparse, struct, json, hashlib, sys

PROTOTYPE = Path(__file__).resolve().parent / 'shader_tool/converter-prototype'
if str(PROTOTYPE) not in sys.path:
    sys.path.insert(0, str(PROTOTYPE))
for folder in ('foundation/scripts', 'app/scripts'):
    if (folder := str(Path(__file__).resolve().parents[3] / folder)) not in sys.path:
        sys.path.append(folder)
import rut_scratch  # noqa: E402
from dxbc_container import chunks, instructions, retail_checksum

# What makes the finished shader use the bright pass of the source: the game hands this setting to cb0[1].x.
SETTINGS = {'mat_bloom_streak_cutoff_exposure_adapt': '-1'}
BLOOM = 'shaders/fxc/downsample_bloom_ps50.vcs'


def repacked(program, tag, payload):
    """The compiled program with another payload in 1 of its chunks and a valid checksum."""
    entries = [(t, payload if t == tag else p) for t, p in chunks(program)]
    head = bytearray(program[:32])
    struct.pack_into('<I', head, 28, len(entries))
    out = head + bytes(4 * len(entries))
    for i, (t, p) in enumerate(entries):
        struct.pack_into('<I', out, 32 + 4 * i, len(out))
        out += t + struct.pack('<I', len(p)) + p
    struct.pack_into('<I', out, 24, len(out))
    out[4:20] = retail_checksum(out)
    return bytes(out)


def patch(source, target):
    if source == target:
        return target, False
    sc = dict(chunks(source))
    tc = chunks(target)
    tag = next(t for t, p in tc if t in (b'SHEX', b'SHDR'))
    sh, si = instructions(sc[tag])
    th, ti = instructions(dict(tc)[tag])
    # Unthresholded permutations are already algorithm-identical; retain bytecode.
    if [x for x in si if x[0] & 2047 < 88] == [x for x in ti if x[0] & 2047 < 88]:
        return target, False
    at = next((i for i, x in enumerate(ti) if x[0] & 2047 == 104), -1) + 1
    start = next((i for i, x in enumerate(si) if x[0] & 2047 == 104), -1) + 1
    source_ops = si[start:]
    if (
        not at
        or not start
        or not all(x[0] & 2047 in {88, 89, 90, 98, 101, 104, 106} for x in ti[:at])
        or not any(x[0] & 2047 == 89 and x[2] == 0 and x[3] >= 2 for x in ti[:at])
        or not source_ops
        or source_ops[-1][0] & 2047 != 62
    ):
        raise ValueError('Unsupported bloom program declarations or source epilogue')
    tmp = ti[at - 1][1]
    ti[at - 1][1] += 1
    # if (cb0[1].x < 0) { original TF2 instructions; return; }
    ops = (
        ti[:at]
        + [[0x08000031, 0x100012, tmp, 0x20800A, 0, 1, 0x4001, 0], [0x0304001F, 0x10000A, tmp]]
        + source_ops
        + [[0x01000015]]
        + ti[at:]
    )
    words = th + [a for x in ops for a in x]
    words[1] = len(words)
    payload = struct.pack('<%dI' % len(words), *words)
    return repacked(target, tag, payload), True


def read_vcs(path):
    b = Path(path).read_bytes()
    if len(b) < 52 or struct.unpack_from('<I', b)[0] != 6:
        raise ValueError('Expected legacy VCS format6')
    off = 48
    records = []
    while off + 4 <= len(b):
        word = struct.unpack_from('<I', b, off)[0]
        off += 4
        if word == 0xFFFFFFFF:
            break
        if not word & 0x80000000:
            raise ValueError('Supply decompressed raw-block VCS input')
        end = off + (word & 0x7FFFFFFF)
        if end > len(b):
            raise ValueError('Truncated VCS block')
        while off < end:
            if off + 8 > end:
                raise ValueError('Truncated VCS program record')
            idx, size = struct.unpack_from('<II', b, off)
            off += 8
            if off + size > end:
                raise ValueError('Truncated VCS program')
            code = b[off : off + size]
            chunks(code)
            records.append((idx, code))
            off += size
        if off != end:
            raise ValueError('VCS block boundary mismatch')
    if off != len(b) or not records or len({i for i, c in records}) != len(records):
        raise ValueError('Unsupported VCS program table')
    return b[:48], records


def write_vcs(dest, header, records):
    body = bytearray()
    block = bytearray()
    for i, code in records:
        record = struct.pack('<II', i, len(code)) + code
        if block and len(block) + len(record) > 128 * 1024:
            body += struct.pack('<I', 0x80000000 | len(block)) + block
            block = bytearray()
        block += record
    if block:
        body += struct.pack('<I', 0x80000000 | len(block)) + block
    body += struct.pack('<I', 0xFFFFFFFF)
    head = bytearray(header)
    struct.pack_into('<I', head, 40, 48 + len(body))
    dest.parent.mkdir(parents=True, exist_ok=True)
    dest.write_bytes(head + body)
    if read_vcs(dest)[1] != records:
        raise ValueError('VCS serialization changed compiled programs')
    # Disk-priority legacy shader reads also resolve split header/body companions.
    # Ship all three exactly as the working mounted data-only lighting mod does.
    payload = dest.read_bytes()
    header_part = dest.with_name(dest.name + '00000000.vcssubfile')
    body_part = dest.with_name(dest.name + '00000030.vcssubfile')
    header_part.write_bytes(payload[:48])
    body_part.write_bytes(payload[48:])
    return header_part, body_part


def build(source_vcs, target_vcs, output_dir):
    _, source = read_vcs(source_vcs)
    header, target = read_vcs(target_vcs)
    if [i for i, c in source] != [i for i, c in target]:
        raise ValueError('Source and target permutation IDs differ')
    root = Path(output_dir)
    root.mkdir(parents=True, exist_ok=True)
    programs = root / 'programs'
    programs.mkdir(exist_ok=True)
    records = []
    report = []
    for (i, s), (j, t) in zip(source, target):
        code, changed = patch(s, t)
        records.append((i, code))
        (programs / f'{i:02}.dxbc').write_bytes(code)
        report.append(
            dict(
                index=i,
                sourceBranchAdded=changed,
                sourceSha256=hashlib.sha256(s).hexdigest(),
                nativeSha256=hashlib.sha256(t).hexdigest(),
                patchedSha256=hashlib.sha256(code).hexdigest(),
            )
        )
    dest = root / 'shaders/fxc' / Path(target_vcs).name
    header_part, body_part = write_vcs(dest, header, records)
    result = dict(
        schema='resource-conditional-source-bloom-v1',
        source=str(Path(source_vcs).resolve()),
        target=str(Path(target_vcs).resolve()),
        output=str(dest.resolve()),
        companions=[str(header_part.resolve()), str(body_part.resolve())],
        programs=report,
        changed=sum(x['sourceBranchAdded'] for x in report),
        selector='negative cb0[1].x only',
        runtimeSelector='mat_bloom_streak_cutoff_exposure_adapt=-1',
        nativePathPreserved=True,
    )
    (root / 'report.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
    return result


def shader(tools, archives, folder, name=BLOOM):
    """A shader file of one game. archives: the one that counts first comes first."""
    if not (folder / name).is_file():
        found = [r['package'] for r in tools.list(archives, '--match', name) if r['name'] == name]
        if not found:
            raise ValueError(f'{name} is in none of the archives')
        if Path(found[0]).is_dir():
            return tools.extract(found[0], name, folder)
        tools._json(['export', found[0], '--match', name, '--no-auto-dependencies', '--out', folder])
    return folder / name


def target_archives(game):
    """The client archives of a Season 3 install."""
    return sorted((Path(game) / 'vpk').glob('*client_*_dir.vpk'))


def add_games(action):
    """The inputs of an action that reads its shaders from the 2 installed games."""
    action.add_argument('--target-game', metavar='FOLDER', type=Path, required=True, help='Folder of the Season 3 game')
    action.add_argument('--source-game', metavar='FOLDER', type=Path, help='Folder of the source game, found when left out')
    action.add_argument('--profile', metavar='FILE.json', type=Path, help='JSON that changes or adds source games')
    action.add_argument('--output-dir', metavar='FOLDER', type=Path, required=True)


def game_shaders(args, work, *names):
    """The named shader files of both installs, in 1 folder per game: (source, target)."""
    import universal_tf2port as tf2port

    profile = tf2port.load_profile(args.profile)
    source_id = profile['default_source']
    root = tf2port.find_source(profile, source_id, args.source_game)
    if root is None:
        label = profile['sources'][source_id]['label']
        raise ValueError(f'{label} was not found on this computer. Choose its folder in ReDeploy, or give it with --source-game.')
    archives = target_archives(args.target_game)
    if not archives:
        raise ValueError(f'No client archives in {args.target_game / "vpk"}. Choose the Season 3 game in Settings.')
    tools = tf2port.Tools()
    source = tf2port.Source(tools, profile, source_id, root).archives()
    for name in names:
        shader(tools, source, work / 'source', name)
        shader(tools, archives, work / 'target', name)
    return work / 'source', work / 'target'


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__)
    sub = p.add_subparsers(dest='action', required=True)
    a = sub.add_parser('build')
    a.add_argument('--source-vcs', metavar='FILE.vcs', type=Path, required=True)
    a.add_argument('--target-vcs', metavar='FILE.vcs', type=Path, required=True)
    a.add_argument('--output-dir', metavar='FOLDER', type=Path, required=True)
    add_games(sub.add_parser('from-games', help='Build the shader from the installed games'))
    args = p.parse_args(argv)
    if args.action == 'from-games':
        with rut_scratch.TemporaryDirectory(prefix='bloom-') as scratch:
            source, target = game_shaders(args, Path(scratch), BLOOM)
            result = build(source / BLOOM, target / BLOOM, args.output_dir)
    else:
        result = build(args.source_vcs, args.target_vcs, args.output_dir)
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()

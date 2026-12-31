"""The 1 packing backend of the RePackage page, the command line and ReBuild.

Files a ReSearch export writes must become the assets they came from: same type, same GUID, 1 atlas, no information
files. The last check builds a package when the bundled packer is present.
"""

import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
WORK = Path(tempfile.mkdtemp(prefix='rut-packing-'))
os.environ['RUT_WORKSPACE'] = str(WORK / 'workspace')  # Build logs belong to the test.
sys.path.insert(0, str(ROOT / 'modules/RePackage/packing'))
import manifest_core as packing  # noqa: E402

EXAMPLES = ROOT / 'app/tutorials/examples/repackage'
DDS = (EXAMPLES / 'links/texture/tutorial/crate_col.dds').read_bytes()


def check(value, message):
    if not value:
        raise SystemExit('FAIL ' + message)
    print('PASS', message)


def put(root, path, content):
    target = root / path
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(content if isinstance(content, bytes) else json.dumps(content).encode())
    return str(target)


def fresh(root):
    return {**packing.initial('test_pack'), 'assetsDir': str(root), 'outputDir': str(WORK / 'out')}


def added(root, files):
    return packing.run(fresh(root), {'action': 'add', 'paths': files})


try:
    root = WORK / 'named'
    material = json.loads((EXAMPLES / 'links/material/tutorial/crate.json').read_text(encoding='utf-8'))
    material['$textures'] = {'0': '0x00000000000000ab', '1': '0x0', '2': '0x00000000000000cd'}
    put(root, 'texture/0x00000000000000ab.dds', DDS)
    source = put(root, 'material/crate.json', material)
    put(root, 'material/crate.uber', (EXAMPLES / 'links/material/tutorial/crate.uber').read_bytes())
    state = added(root, [source])
    texture = [e for e in state['entries'] if e['_type'] == 'txtr']
    check(len(texture) == 1, 'a material finds the texture exported under the GUID it uses')
    check(texture[0]['fields']['$guid'] == '0x00000000000000ab', 'a file named by its GUID keeps that GUID')
    links = [x['state'] for x in state['entries'][0]['links'] if x['type'] == 'txtr']
    check(links == ['present', 'external'], 'an empty slot is no link, an absent texture is outside the package')

    root = WORK / 'renamed'
    shutil.copytree(EXAMPLES / 'links', root)
    state = added(root, [str(root / 'material/tutorial/crate.json')])
    check(not state['errors'] and not any('$source' in e['fields'] for e in state['entries']), 'a file with the name of its asset needs no more')
    row = next(e for e in state['entries'] if e['_path'].endswith('crate_col.rpak'))
    row['_path'] = 'texture/other/name.rpak'
    state = packing.run(state, {'action': 'discover'})
    check(not state['errors'] and row['fields']['$source'] == 'texture/tutorial/crate_col.dds', 'an asset with a new name keeps its file')
    links = {x['path']: x['state'] for e in state['entries'] for x in e['links'] if x['type'] == 'txtr'}
    check(links['texture/tutorial/crate_col.rpak'] == 'present', 'and what uses the old name still finds it')
    packing.run(state, {'action': 'save', 'path': str(root / 'list.json')})
    state = packing.run(fresh(root), {'action': 'open', 'path': str(root / 'list.json')})
    row = next(e for e in state['entries'] if e['_path'] == 'texture/other/name.rpak')
    check(Path(row['source']).name == 'crate_col.dds' and len(state['entries']) == 3, 'also after the list was saved and opened')
    row['_path'] = 'texture/tutorial/crate_col.rpak'
    state = packing.run(state, {'action': 'validate'})
    check('$source' not in row['fields'] and not state['errors'], 'and with the old name again it is as before')

    root = WORK / 'atlas'
    row = ['a8caddac', '', '4', '4', '0', '0', '1', '1', '0', '0', '1', '1', '0', '0', '1', '1', '0']
    names = 'hash name width height u v size_u size_v crop_left crop_top anchor_end_x anchor_end_y'
    names += ' anchor_start_x anchor_start_y ratio_x ratio_y flags'
    table = {'type': 'uimg', 'guid': '0x00000000000000ef', 'name': '0x00000000000000ef', 'columns': names.split()}
    table.update(rows=[row], dependencies=['0x00000000000000ab'])
    files = [
        put(root, 'uimg/0x00000000000000ef.json', table),
        put(root, 'uimg/0x00000000000000ef.atlas.dds', DDS),
        put(root, 'texture/0x00000000000000ab.dds', DDS),
        put(root, 'ui/preview.json', {'schema': 'resource-ui-preview-v1', 'type': 'uimg'}),
    ]
    for order in (files, files[::-1]):
        state = added(root, order)
        check(sorted(e['_type'] for e in state['entries']) == ['txtr', 'uimg'], 'an exported atlas is packed once')
        check(not state['errors'], 'an export folder is ready to pack as it is: ' + ' '.join(state['errors'])[:200])
    check(any('only holds information' in m for m in state['messages']), 'an information file is named, not packed')
    put(root, 'uimg/0x00000000000000ef.json', json.dumps(table).encode()[:200])
    state = added(root, files)
    check(any('0x00000000000000ef.json' in m for m in state['errors']), 'a damaged atlas stays in the list with its error')

    root = WORK / 'modellinks'
    skin, passes = 'material/models/case/box_sknp.rpak', 'material/models/case/box_colpass_sknp.rpak'
    slot = b'models\\case\\box_sknp\0'
    guid = packing.string_to_guid
    model = bytearray(b'IDST' + struct.pack('<i', 54) + bytes(504))
    struct.pack_into('<2i', model, 208, 2, 512)
    model += struct.pack('<iQ', 24, guid(skin)) + struct.pack('<iQ', 12, 0x1234) + slot
    struct.pack_into('<i', model, 80, len(model))
    put(root, 'mdl/case/box.rmdl', bytes(model))
    found = packing._model_materials(root / 'mdl/case/box.rmdl', None)
    check(found == [skin, '0x0000000000001234'], 'a model names the materials it is drawn with')
    check(packing._model_materials(root / 'mdl/case/box.rmdl', ['material/a.rpak'])[0] == 'material/a.rpak', 'or the ones chosen')
    material = {'name': skin, '$colpassMaterial': f'0x{guid(passes):016x}', 'shaderType': 'sknp', 'shaderSet': '0x0', '$textures': {}}
    put(root, 'material/models/case/box_colpass_sknp.json', {'name': passes, 'shaderType': 'sknp', 'shaderSet': '0x0', '$textures': {}})
    state = added(root, [put(root, 'material/models/case/box_sknp.json', material)])
    links = [x for e in state['entries'] for x in e['links'] if x['path'] == passes]
    check(links and links[0]['source'], 'a material linked by GUID is found by the name of its file')

    root = WORK / 'emptyimage'
    flat = [*row[:6], '0', '0', *row[8:12], *['nonfinite:0xff800000'] * 2, *['nonfinite:0x7f800000'] * 2, '0']
    put(root, 'uimg/0x00000000000000ef.atlas.dds', DDS)
    state = added(root, [put(root, 'uimg/0x00000000000000ef.json', {**table, 'rows': [flat]})])
    images = [e['fields']['images'][0] for e in state['entries'] if e['_type'] == 'uimg']
    check(
        images and (images[0]['startAnchorX'], images[0]['scaleRatioY']) == ('nonfinite:0xff800000', 'nonfinite:0x7f800000'),
        'an image without an area keeps its infinite anchors',
    )

    root = WORK / 'folders'
    take, picture = put(root, 'anir/0x00000000000000aa.anir', b'x'), put(root, 'texture/settings/a.dds', DDS)
    other = put(root, 'more/b.dds', DDS)
    for order in ([picture], [take, picture], [other, picture], [other, take], [other, put(root, 'c.dds', DDS)]):
        found = packing.run({**fresh(root), 'assetsDir': ''}, {'action': 'add', 'paths': order})['assetsDir']
        check(Path(found) == root.resolve(), 'the asset folder holds everything that was dropped: ' + found)

    root = WORK / 'raw'
    note = put(root, 'scripts/note.txt', b'text')
    state = packing.run(fresh(root), {'action': 'add', 'paths': [note], 'type': 'wrap'})
    check(not state['errors'] and state['entries'][0]['_type'] == 'wrap', 'any file can be added as a raw file')
    for name in ('my package', 'caf\u00e9', 'CON', 'a' * 121):  # What the packer refuses is refused before a build.
        bad = packing.run({**state, 'name': name}, {'action': 'validate'})
        check(len(bad['errors']) == 1 and 'letters' in bad['errors'][0], 'a bad package name is explained: ' + name[:12])
    two = added(root, [note, put(root, 'texture/first.dds', DDS), put(root, 'texture/last.dds', DDS)])
    kinds = [e['_type'] for e in two['entries']]
    raw = packing.run(two, {'action': 'retype', 'row': 0, 'type': 'wrap'})
    check(raw['entries'][0]['_type'] == 'wrap' and not raw['errors'], 'an asset can be packed unchanged instead')
    back = packing.run(raw, {'action': 'retype', 'row': 0, 'type': ''})
    check([e['_type'] for e in back['entries']] == kinds, 'and goes back to the type of its file, in the same place')
    broken = put(root, 'uimg/lost.json', {**table, 'name': 'lost'})
    state = added(root, [broken, put(root, 'texture/ok.dds', DDS)])
    check(len(state['entries']) == 1 and 'lost.json' in state['messages'][0], '1 broken file does not lose the others')

    state = added(EXAMPLES / 'links', [str(p) for p in (EXAMPLES / 'links').rglob('*') if p.is_file()])
    saved = WORK / 'manifest.json'
    packing.run(state, {'action': 'save', 'path': str(saved)})
    again = packing.run({}, {'action': 'open', 'path': str(saved)})
    same = [[(e['_type'], e['_path'], e['fields']) for e in s['entries']] for s in (state, again)]
    check(sorted(map(str, same[0])) == sorted(map(str, same[1])), 'a saved manifest opens with the same assets')

    here = WORK / 'movable'
    state = added(here / 'files', [put(here / 'files', 'texture/moves.dds', DDS)])
    (here / 'files/lists').mkdir()
    for at in ('list.json', 'files/list.json', 'files/lists/list.json'):
        packing.run(state, {'action': 'save', 'path': str(here / at)})
    there = here.rename(WORK / 'moved')
    for at in ('list.json', 'files/list.json', 'files/lists/list.json'):
        again = packing.run({}, {'action': 'open', 'path': str(there / at)})
        check(Path(again['entries'][0]['source']).is_file(), f'{at} still finds its files when they were moved together')
    Path(again['entries'][0]['source']).unlink()
    check(packing.problems(again)[-1].endswith('The file is not there'), 'a lost file is said in plain words')

    # 1 reference that cannot be used belongs to its asset; the rest of the list goes on.
    root = WORK / 'references'
    material = json.loads((EXAMPLES / 'links/material/tutorial/crate.json').read_text(encoding='utf-8'))
    material['$textures'] = {'0': '../outside.rpak', '1': 'texture/good.rpak'}
    source = put(root, 'material/crate.json', material)
    put(root, 'material/crate.uber', (EXAMPLES / 'links/material/tutorial/crate.uber').read_bytes())
    put(root, 'texture/good.dds', DDS)
    state = added(root, [source, put(root, 'texture/other.dds', DDS)])
    check(len(state['entries']) == 3, 'the assets around a broken reference are found')
    links = {x['path']: x['state'] for x in state['entries'][0]['links']}
    check(links.get('../outside.rpak') == 'missing', 'a broken reference is listed with its asset')
    check(any('outside.rpak' in w for w in state['entries'][0]['warnings']), 'and named in its warnings')
    state['entries'][1]['fields']['$sequences'] = None
    state = packing.run(state, {'action': 'discover'})
    check(any('$sequences must be a list' in e for e in state['errors']), 'a wrong list of links is a problem to fix')
    lost = {'name': 'lost', 'version': 8, 'assetsDir': str(root), 'outputDir': 'out'}
    lost['files'] = [{'_type': 'txtr', '_path': '../outside.rpak'}, {'_type': 'txtr', '_path': 'texture/good.rpak'}]
    state = packing.run({}, {'action': 'open', 'path': put(WORK, 'lost.json', lost)})
    check(len(state['entries']) == 2, 'a list with 1 wrong path opens')
    check([x['row'] for x in state['issues'] if x['row'] is not None] == [0], 'and says which asset is wrong')

    # What the packer takes along with an asset has to be there before a build starts. A GUID may be in another package.
    root = WORK / 'taken along'
    studio = bytearray(548)
    struct.pack_into('<4si', studio, 0, b'IDST', 54)
    struct.pack_into('<i', studio, 80, len(studio))
    rig = put(root, 'animrig/test.rrig', bytes(studio))
    put(root, 'animrig/test.references.json', {'$sequences': ['animseq/one.rseq', 'animseq/two.rseq', '0x00000000000000cd']})
    state = added(root, [rig])
    row = next((e for e in state['entries'] if e['_type'] == 'arig'), None)
    check(row is not None, 'a rig is recognised')
    row['fields']['$sequences'] = ['animseq/one.rseq', 'animseq/two.rseq', '0x00000000000000cd']
    state = packing.run(state, {'action': 'validate'})
    check(any('animseq/one.rseq and 1 more' in e for e in state['errors']), 'a rig without its sequences is not ready')
    row = next(e for e in state['entries'] if e['_type'] == 'arig')
    row['fields']['$sequences'] = ['0x00000000000000cd']
    state = packing.run(state, {'action': 'validate'})
    check(not any('without' in e for e in state['errors']), 'a sequence named by GUID may be in another package')

    # Problems stop a build, never a save.
    unfinished = added(WORK / 'references', [str(WORK / 'references/texture/good.dds')])
    unfinished.update(name='not ready', outputDir='')
    saved = WORK / 'unfinished.json'
    state = packing.run(unfinished, {'action': 'save', 'path': str(saved)})
    check(state['status'].startswith('Saved ') and state['errors'], 'a list with problems is saved and keeps them')
    again = packing.run({}, {'action': 'open', 'path': str(saved)})
    check(again['name'] == 'not ready' and len(again['entries']) == 1, 'and opens as it was')

    finished = [put(WORK / 'finished', 'done' + ext, b'RPak') for ext in ('.rpak', '.starpak', '.opt.starpak', '.starmap')]
    state = added(WORK / 'finished', finished)
    check(sum('Export its assets in ReSearch' in m for m in state['messages']) == 4, 'a finished package says where to go')
    state = added(WORK / 'finished', [put(WORK / 'finished', 'model.mdl', b'IDST')])
    check(state['messages'][0].startswith('Convert before packing'), 'another format is converted first')

    # The window asks before unsaved work is replaced: it compares what the list holds with what was saved.
    session, request = WORK / 'session.json', WORK / 'request.json'

    def worked(state, **asked):
        session.write_text(json.dumps(state), encoding='utf-8')
        request.write_text(json.dumps(asked), encoding='utf-8')
        subprocess.run([sys.executable, packing.__file__, str(session), str(request)], check=True)
        return json.loads(session.read_text(encoding='utf-8'))

    wrong = added(ready_root := WORK / 'contents', [put(WORK / 'contents', 'texture/a.dds', DDS)])
    wrong['entries'][0]['_path'] = '../a.rpak'  # A problem, so there is no preview to compare.
    saved = worked(wrong, action='save', path=str(ready_root / 'list.json'))
    check(saved['errors'] and saved['contents'] == worked(saved, action='validate')['contents'], 'a saved list is unchanged')
    opened = worked(saved, action='open', path=str(ready_root / 'list.json'))
    check(opened['contents'] == saved['contents'], 'and after it was opened')
    check(opened['manifestPath'] == saved['manifestPath'] == str(ready_root / 'list.json'), 'and the file it came from is known')
    text = worked(opened, action='open', path=put(WORK, 'text.json', (ready_root / 'list.json').read_bytes()), edit=True)
    check(text['status'].startswith('Opened') and text['manifestPath'] == saved['manifestPath'], 'also after an edit of its text')
    opened['entries'][0]['fields']['$guid'] = '0x5'
    failed = worked(opened, action='open', path=str(ready_root / 'missing.json'))
    check(failed['status'].startswith('Error') and failed['contents'] != saved['contents'], 'an edit is seen, also after a failure')
    packer = ROOT / 'modules/RePackage/repackage/bin/RePackage.exe'
    packer = Path(os.environ.get('RUT_TEST_PACKER') or packer)
    if packer.is_file():
        cut = put(WORK / 'cut', 'texture/cut.dds', DDS[:-1])
        try:
            packing.run(added(WORK / 'cut', [cut]), {'action': 'build', 'packer': str(packer)})
            check(False, 'a damaged texture stops the build')
        except ValueError as error:
            check(str(error).startswith(('The package could not', 'cut.dds')), 'a failed build says why: ' + str(error))
        check(not list((WORK / 'workspace').rglob('previous_outputs')), 'a build makes no copies of the old outputs')
        same = WORK / 'same'
        files = [put(same, f'texture/{name}.dds', DDS) for name in ('one', 'two', 'three')]
        state = {**added(same, files), 'repackageExe': str(packer)}
        check(not packing.run(state, {'action': 'validate'})['errors'], 'different names are fine')
        # A GUID in any spelling, and the GUID another path has.
        hashed = subprocess.run([str(packer), '-pakguid', 'texture/two.rpak'], capture_output=True, text=True).stdout.strip()
        for row, guid in ((0, hashed), (0, int(hashed, 16)), (2, hashed.lower())):
            state['entries'][row]['fields']['$guid'] = guid
            found = packing.run(state, {'action': 'validate'})['issues']
            check(len(found) == 1 and 'share GUID' in found[0]['message'], '2 assets with 1 GUID are found before a build')
            del state['entries'][row]['fields']['$guid']
        state['entries'][1]['fields']['$guid'] = '0x0'
        found = packing.run(state, {'action': 'validate'})['issues']
        check([x['row'] for x in found] == [1] and 'GUID zero' in found[0]['message'], 'and a GUID of 0')
        # Cancel: the window makes the file while the build runs.
        slow = WORK / 'slow'
        names = [put(slow, f'raw/{i}.bin', os.urandom(1 << 20) * 64) for i in range(4)]
        state = packing.run(fresh(slow), {'action': 'add', 'paths': names, 'type': 'wrap'})
        state['repackageExe'] = str(packer)
        out = WORK / 'out'
        out.mkdir(exist_ok=True)
        (out / 'test_pack.rpak').write_bytes(b'before')
        before = {f.name: f.read_bytes() for f in out.iterdir()}
        session, stop = WORK / 'session.json', WORK / 'cancel'
        session.write_text(json.dumps(state))
        request = put(WORK, 'request.json', {'action': 'build', 'cancel': str(stop)})
        stop.write_bytes(b'')
        worker = subprocess.run([sys.executable, packing.__file__, str(session), request], capture_output=True, text=True)
        check(worker.returncode == packing.CANCELLED, 'a cancelled build ends as cancelled ' + worker.stderr[-300:])
        check({f.name: f.read_bytes() for f in out.iterdir()} == before, 'and leaves the old outputs and nothing else')
        check(json.loads(session.read_text()) == state, 'and the list')
        stop.unlink()
        ready = added(EXAMPLES / 'assets', [str(p) for p in (EXAMPLES / 'assets').rglob('*') if p.is_file()])
        built = packing.run(ready, {'action': 'build', 'packer': str(packer)})
        check(Path(built['builtRpak']).stat().st_size and built['buildExitCode'] == 0, 'the package builds')
        check(Path(built['buildLogPath']).is_relative_to(WORK), 'build logs go to the workspace, not the tool folder')
    else:
        print('SKIP the package build: no packer in this checkout')
finally:
    shutil.rmtree(WORK, ignore_errors=True)

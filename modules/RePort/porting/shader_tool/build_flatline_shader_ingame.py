"""Build and verify isolated Flatline shader test packages."""

import argparse
import os
from hashlib import file_digest, sha256
import json
from pathlib import Path
import shutil
import struct
import subprocess

from check_flatline_shader_pack import check_package, stage_contract
from inspect_msw import inspect
from rpak_view import RpakView

PROJECT = Path(__file__).resolve().parent
PORT = PROJECT.parent / 'flatline-port'
WORKING = PORT / 'validation/tangent-frame-candidate'
TEST = PORT / 'validation/nonemissive-shader-test'
PAK_NAME = 'tf2_flatline_manifest_tool'
FILES = tuple(f'{PAK_NAME}{suffix}' for suffix in ('.rpak', '.starpak', '.opt.starpak'))
INSTALLED = Path(os.environ.get('RUT_GAME_ROOT', PORT / 'game')) / 'mods/testmod/paks/Win64'
REPAK = Path(os.environ.get('RUT_REPAK', Path(__file__).resolve().parents[3] / 'RePackage/repackage/bin/RePackage.exe'))
RSX = Path(os.environ.get('RUT_RSX', PROJECT / 'tools/rsx_alpha_nogui.exe'))
MATERIALS = ('vinson_rifle_sknp', 'vinson_rifle_colpass_sknp')
COLOR_PASS_GUID = '2AC53BC9EEB2B6F7'  # Verified in the working port dependency report.
RIFLE_GUID = 'CC9F2EFC53993F33'
ILM_GUID = 'FCEC1792D356C5B9'
ILM_DDS = Path('texture/ports/tf2/models/weapons/vinson/vinson_rifle_ilm.dds')
ILM_SHA256 = '682cb41c3b2335b03f8ff4c52df7c17c7f142d3d30cc8b79717f103d523143b6'
SAME_BASE = PROJECT / 'same-base-flatline'
SHADERS = SAME_BASE / 'hlsl-roundtrip/nonemissive'
WRAPPER_SOURCE = (
    SAME_BASE / 'shader-pack-candidate/native-capture/s3-shadersets/exported_files/shaderset' / '0xC5487C6D27B3B3F6.msw'
)
SET_GUID, PIXEL_GUID, VERTEX_GUID = (
    sha256(f'ReSource:Flatline:nonemissive:{kind}'.encode()).hexdigest()[:16].upper()
    for kind in ('set', 'pixel', 'vertex')
)
EMISSIVE_WRAPPER = SAME_BASE / 's3-native-extraction/exported_files/shaderset/0x749E1C9D82CB12BF.msw'


def checksum(path):
    with path.open('rb') as stream:
        return file_digest(stream, sha256).hexdigest()


def hash_files(directory):
    return {filename: checksum(directory / filename) for filename in FILES}


def write_json(path, obj):
    path.write_text(json.dumps(obj, indent=2) + '\n', encoding='utf-8')


def run(arguments, directory, log):
    with (directory / log).open('wb') as stream:
        subprocess.run(list(map(str, arguments)), cwd=directory, stdout=stream, stderr=subprocess.STDOUT, check=True)


def prepare_source(directory, shader, native, wrapper_source, guids, emissive):
    if directory.exists():
        raise FileExistsError(f'Choose an empty test output directory: {directory}')
    assets, output = directory / 'assets', directory / 'output'
    shutil.copytree(WORKING / 'assets', assets)
    output.mkdir()
    config = json.loads((WORKING / 'build.json').read_text(encoding="utf-8"))
    config.update(assetsDir=str(assets), outputDir=str(output))
    set_guid, pixel_guid, vertex_guid = guids
    shader_asset = f'shaderset/0x{set_guid}.rpak'
    config['files'].insert(0, {'_type': 'shds', '_path': shader_asset, '$guid': f'0x{set_guid}'})

    data = bytearray(wrapper_source.read_bytes())
    struct.pack_into('<QQ', data, 5, int(pixel_guid, 16), int(vertex_guid, 16))
    pixel = next(stage for stage in native['stages'] if stage['stage'] == 'pixel')
    if shader is not None:
        descriptor = pixel['header_offset'] + 16
        data.extend(bytes(-len(data) % 8))
        struct.pack_into('<II', data, descriptor, len(shader), len(data) - descriptor)
        data.extend(shader)
    wrapper = assets / Path(shader_asset).with_suffix('.msw')
    wrapper.parent.mkdir()
    wrapper.write_bytes(data)

    for name in MATERIALS:
        path = assets / f'material/ports/tf2/vinson/{name}.json'
        material = json.loads(path.read_text(encoding="utf-8"))
        assert material['shaderSet'] == '0x749E1C9D82CB12BF'
        material['shaderSet'] = f'0x{set_guid}'
        if not emissive:
            del material['$textures']['4']
            del material['$textureTypes']['4']
        write_json(path, material)
    write_json(directory / 'build.json', config)


def verify_asset_inventory(package, baseline, guids):
    current = RpakView(package)
    try:
        raw = {
            asset['guid']: (asset['type'], asset['version'], asset['header_size']) for asset in current.assets.values()
        }
        set_guid, pixel_guid, vertex_guid = guids
        expected = baseline | {set_guid: ('shds', 11, 64), pixel_guid: ('shdr', 12, 32), vertex_guid: ('shdr', 12, 32)}
        assert raw == expected
        return len(raw)
    finally:
        current.close()


def material_links(package):
    pak = RpakView(package)
    try:
        assert pak.assets[int(ILM_GUID, 16)]['type'] == 'txtr'
        links = {}
        for guid in (RIFLE_GUID, COLOR_PASS_GUID):
            asset = pak.assets[int(guid, 16)]
            assert asset['type'] == 'matl' and asset['version'] == 15
            header = pak.asset_header(asset)
            slots, _ = pak.resolve(header + 96, 7 * 8)
            links[guid] = dict(
                passes=[f'{value:016X}' for value in pak.read('5Q', header + 48)],
                shaderset=f"{pak.read('Q', header + 88)[0]:016X}",
                textures=[f'{value:016X}' for value in pak.read('7Q', slots)],
            )
        return links
    finally:
        pak.close()


def verify_source_pair(a, b, result, set_guid=SET_GUID):
    assert a['materials'] == b['materials']
    assert a['model_sha256'] == b['model_sha256']
    assert a['materials'][MATERIALS[0]]['$colpassMaterial'].upper() == f'0X{COLOR_PASS_GUID}'
    assert a['materials'][MATERIALS[1]]['$colpassMaterial'] == '0x0'
    paths = [Path(build['output']).parent / 'assets' for build in (a, b)]
    tree_a, tree_b = (
        {file.relative_to(path): checksum(file) for file in path.rglob('*') if file.is_file()} for path in paths
    )
    assert tree_a.keys() == tree_b.keys()
    changed = [path.as_posix() for path in tree_a if tree_a[path] != tree_b[path]]
    assert changed == [f'shaderset/0x{set_guid}.msw']
    result['changed_ab_source_paths'] = changed
    result['unchanged_ab_source_files'] = len(tree_a) - len(changed)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path)
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument('--direct-fix', action='store_true')
    modes.add_argument('--restore-emissive', action='store_true')
    modes.add_argument('--apex-reflection-control', action='store_true')
    modes.add_argument('--hybrid-reflection', action='store_true')
    args = parser.parse_args()
    compare_test_d = args.apex_reflection_control or args.hybrid_reflection
    emissive = args.restore_emissive or compare_test_d
    direct_test = TEST.with_name('nonemissive-direct-light-test')
    destination = direct_test if args.direct_fix else TEST
    if args.restore_emissive:
        destination = TEST.with_name('emissive-restored-test')
    if args.apex_reflection_control:
        destination = TEST.with_name('deep-shadow-reflection-control')
    if args.hybrid_reflection:
        destination = TEST.with_name('deep-shadow-hybrid')
    directory = (args.output or destination).resolve()
    assert directory.is_relative_to(PORT / 'validation')
    if directory.exists():
        raise FileExistsError(f'Test directory already exists: {directory}')
    original = hash_files(WORKING / 'output')
    installed = hash_files(INSTALLED)
    trials = (('A-native-nonemissive', None), ('B-tf2-reflection', 'apex-ps0-tf2-reflection.dxbc'))
    filename = 'packed-integration-results.json'
    wrapper_source = WRAPPER_SOURCE
    shaders = SHADERS
    guids = (SET_GUID, PIXEL_GUID, VERTEX_GUID)
    if emissive:
        trials = (('D-emissive-restored', 'apex-ps0-tf2-reflection-fixed.dxbc'),)
        if compare_test_d:
            test_d = json.loads((PORT / 'validation/flatline-test-d/verification.json').read_text(encoding="utf-8"))
            control = test_d['builds']['D-emissive-restored']
            assert hash_files(Path(control['output'])) == control['hashes']
            allowed_installs = [control['hashes']]
            if args.hybrid_reflection:
                apex_control_report = PORT / 'validation/deep-shadow-reflection-control/verification.json'
                apex_control = json.loads(apex_control_report.read_text(encoding="utf-8"))['builds'][
                    'apex-reflection-control'
                ]
                allowed_installs.append(apex_control['hashes'])
            assert installed in allowed_installs
            trials = (('apex-reflection-control', 'apex-ps0-baseline-fixed.dxbc'),)
        else:
            previous = [
                json.loads((test / 'verification.json').read_text(encoding="utf-8"))['builds']
                for test in (TEST, direct_test)
            ]
            assert installed in [original, *(build['hashes'] for builds in previous for build in builds.values())]
        filename = 'emissive-validation-results.json'
        wrapper_source = EMISSIVE_WRAPPER
        shaders = SHADERS.with_name('emissive-restored')
        if args.hybrid_reflection:
            trials = (('hybrid-reflection', 'terms-0011.dxbc'),)
            shaders /= 'ablation'
            filename = 'hybrid-packed-results.json'
        guids = tuple(
            sha256(f'ReSource:Flatline:emissive:{kind}'.encode()).hexdigest()[:16].upper()
            for kind in ('set', 'pixel', 'vertex')
        )
    elif args.direct_fix:
        previous = json.loads((TEST / 'verification.json').read_text(encoding="utf-8"))['builds']
        assert installed in [original, *(build['hashes'] for build in previous.values())]
        trials = (('C-direct-light-repair', 'apex-ps0-tf2-reflection-direct-fixed.dxbc'),)
        filename = 'direct-light-results.json'
    else:
        assert original == installed, 'Installed package differs from the selected A/B starting point'
    previously_verified = json.loads((WORKING / 'verification.json').read_text(encoding="utf-8"))
    assert original == {Path(entry['path']).name: entry['sha256'] for entry in previously_verified['files']}
    set_guid = guids[0]
    gate = json.loads((shaders / filename).read_text(encoding="utf-8"))
    candidate = shaders / trials[-1][1]
    assert gate['passed'] and checksum(candidate) == gate['shader_sha256'][candidate.name]
    native = inspect(wrapper_source)
    assert native['pixel_textures'] == 7
    assert native['stages'][0]['entries'][0]['bytecode_sha256'] == gate['shader_sha256']['apex-ps0.dxbc']

    baseline_pak = RpakView(WORKING / 'output' / FILES[0])
    try:
        baseline = {
            asset['guid']: (asset['type'], asset['version'], asset['header_size'])
            for asset in baseline_pak.assets.values()
        }
        assert not set(guids) & baseline.keys()
    finally:
        baseline_pak.close()

    result = dict(installed_before=installed, working=original, builds={})
    for name, shader in trials:
        replacement = (shaders / shader).read_bytes() if shader else None
        build = directory / name
        prepare_source(build, replacement, native, wrapper_source, guids, emissive)
        package = build / 'output' / FILES[0]
        commands = [
            [REPAK, build / 'build.json'],
            [
                RSX,
                '-nogui',
                '-export',
                '--exporttypes',
                'matl,shds,mdl_',
                '--exportformats',
                'matl=Uber (Raw),shds=MSW (Packed),mdl_=RMDL',
                '--exportfilter',
                ','.join((*MATERIALS, f'0x{set_guid}', 'ptpov_vinson')),
                package,
            ],
        ]
        write_json(build / 'commands.json', [list(map(str, args)) for args in commands])
        run(commands[0], build, 'build.log')
        run(commands[1], build, 'rsx-roundtrip.log')
        hashes = hash_files(build / 'output')
        assert all(hashes[key] == original[key] for key in FILES[1:])
        assert verify_asset_inventory(package, baseline, guids) == len(baseline) + 3
        packed_links = None
        if emissive:
            assert checksum(build / 'assets' / ILM_DDS) == ILM_SHA256
            packed_links = material_links(package)
            working_links = material_links(WORKING / 'output' / FILES[0])
            for guid, links in packed_links.items():
                assert links == (working_links[guid] | {'shaderset': set_guid})
                assert links['textures'][4] == ILM_GUID
        wrapped = check_package(build, FILES[0], build / 'assets/shaderset')['sets'][0]
        expected_ps = checksum(candidate) if replacement else gate['shader_sha256']['apex-ps0.dxbc']
        expected = stage_contract(native)
        pixel = expected['pixel']['entries'][0]
        if replacement:
            pixel.update(bytes=len(replacement), bytecode_sha256=expected_ps)
        assert wrapped['stages'] == expected
        exported_root = build / 'exported_files'
        observed = {}
        for material in MATERIALS:
            (location,) = (exported_root / 'material').rglob(material + '.json')
            readback = json.loads(location.read_text(encoding="utf-8"))
            source = json.loads(
                (build / f'assets/material/ports/tf2/vinson/{material}.json').read_text(encoding="utf-8")
            )
            assert readback['shaderSet'].upper() == f'0X{set_guid}'
            if emissive:
                assert Path(readback['$textures']['4']).name == 'vinson_rifle_ilm.rpak'
                assert readback['$textureTypes']['4'] == 'emissiveTexture'
            else:
                assert readback['$textures'].get('4', '0x0') == '0x0'
            for field in (
                '$depthShadowMaterial',
                '$depthPrepassMaterial',
                '$depthVSMMaterial',
                '$depthShadowTightMaterial',
                'depthStencilFlags',
                'rasterizerFlags',
            ):
                assert readback[field].lower() == source[field].lower(), (field, readback[field], source[field])
            observed[material] = readback
        model = {}
        for extension in ('rmdl', 'vg'):
            (exported,) = (exported_root / 'mdl').rglob(f'ptpov_vinson.{extension}')
            (prior,) = (WORKING / 'exported_files/mdl').rglob(f'ptpov_vinson.{extension}')
            assert checksum(exported) == checksum(prior)
            model[extension] = checksum(exported)
        result['builds'][name] = dict(
            output=str(build / 'output'), hashes=hashes, shader=wrapped, materials=observed, model_sha256=model
        )
        if packed_links is not None:
            result['builds'][name].update(packed_material_links=packed_links, ilm_dds_sha256=ILM_SHA256)
        print(f'{name} verified: {package}', flush=True)

    if args.direct_fix:
        verify_source_pair(previous['B-tf2-reflection'], result['builds']['C-direct-light-repair'], result)
        result['compared_to'] = previous['B-tf2-reflection']['hashes']
    elif compare_test_d:
        build = result['builds'][trials[0][0]]
        verify_source_pair(control, build, result, set_guid)
        assert build['packed_material_links'] == control['packed_material_links']
        candidate_stages = build['shader']['stages']
        other_stages = control['shader']['stages']
        assert candidate_stages['vertex'] == other_stages['vertex']
        candidate_entries = candidate_stages['pixel']['entries']
        other_entries = other_stages['pixel']['entries']
        assert candidate_entries[1:] == other_entries[1:]
        assert candidate_entries[0] != other_entries[0]
        result['compared_to'] = control['hashes']
    elif not emissive:
        verify_source_pair(*result['builds'].values(), result)
    result['installed_after'] = hash_files(INSTALLED)
    assert result['installed_after'] == installed and hash_files(WORKING / 'output') == original
    write_json(directory / 'verification.json', result)


if __name__ == '__main__':
    main()

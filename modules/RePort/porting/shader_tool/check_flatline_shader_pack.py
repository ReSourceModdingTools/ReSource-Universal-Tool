"""Prepare and verify a local S3 PS0 packing control and isolated candidate."""

import argparse
from hashlib import sha256
import json
from pathlib import Path
import struct

from inspect_msw import inspect
from rpak_view import RpakView

ROOT = Path(__file__).resolve().parent / 'same-base-flatline'
NATIVE = ROOT / 's3-native-extraction/exported_files/shaderset'
CONTROL = ROOT / 'shader-pack-control'
CANDIDATE = ROOT / 'shader-pack-candidate'
COLOR = '749E1C9D82CB12BF'
CLONE = 'C255FFAC931CA501'
CLONE_STAGES = ('C255FFAC931CA502', 'C255FFAC931CA503')  # pixel, vertex


def prepare():
    original = NATIVE / f'0x{COLOR}.msw'
    before = inspect(original)
    data = bytearray(original.read_bytes())
    study = ROOT / 'hlsl-roundtrip'
    pixel, vertex = before['stages']
    original_ps0 = (study / 'apex-ps0.dxbc').read_bytes()
    assert pixel['entries'][0]['bytecode_sha256'] == sha256(original_ps0).hexdigest()
    replacement = (study / 'apex-ps0-tf2-reflection.dxbc').read_bytes()
    results = json.loads((study / 'integration-results.json').read_text(encoding="utf-8"))
    assert sha256(replacement).hexdigest() == results['shader_sha256']['apex-ps0-tf2-reflection.dxbc']
    assert results['samples'] == results['unchanged_alpha_and_rt1_to_rt4'] == 2520
    struct.pack_into('<QQ', data, 5, *(int(guid, 16) for guid in CLONE_STAGES))
    descriptor = pixel['header_offset'] + 16
    data.extend(bytes(-len(data) % 8))
    struct.pack_into('<II', data, descriptor, len(replacement), len(data) - descriptor)
    data.extend(replacement)
    stage = CANDIDATE / 'assets/shaderset'
    stage.mkdir(parents=True, exist_ok=True)
    output = CANDIDATE / 'output'
    output.mkdir(exist_ok=True)
    target = stage / f'0x{CLONE}.msw'
    target.write_bytes(data)
    after = inspect(target)
    assert after['stages'][0]['entries'][0]['bytecode_sha256'] == sha256(replacement).hexdigest()
    assert after['stages'][1] == vertex
    settings = dict(
        name='flatline_shader_ps0_candidate',
        version=8,
        assetsDir=str(stage.parent),
        outputDir=str(output),
        keepDevOnly=False,
        files=[{'_type': 'shds', '_path': f'shaderset/0x{CLONE}.rpak', '$guid': f'0x{CLONE}'}],
    )
    (CANDIDATE / 'build.json').write_text(json.dumps(settings, indent=2) + '\n', encoding="utf-8")


def stage_contract(msw):
    return {
        stage['stage']: {
            'features': stage['features_hex'],
            'entries': [
                {key: value for key, value in entry.items() if key != 'file_offset'} for entry in stage['entries']
            ],
        }
        for stage in msw['stages']
    }


def check_package(directory, filename, source_folder, *, verify_rsx=True):
    package = directory / 'output' / filename
    view = RpakView(package)
    entries = []
    try:
        for path in sorted(source_folder.glob('*.msw')):
            guid = int(path.stem, 16)
            before = inspect(path)
            after = inspect(directory / 'exported_files/shaderset' / path.name) if verify_rsx else before
            for key in (
                'pixel_guid',
                'vertex_guid',
                'pixel_textures',
                'vertex_textures',
                'samplers',
                'first_resource',
                'resources',
            ):
                assert before[key] == after[key], (path.name, key, before[key], after[key])
            assert stage_contract(before) == stage_contract(after), path.name
            assert view.assets[guid]['type'] == 'shds' and view.assets[guid]['version'] == 11
            for stage in ('pixel', 'vertex'):
                asset = view.assets[int(after[stage + '_guid'], 16)]
                assert asset['type'] == 'shdr' and asset['version'] == 12
            if not verify_rsx:
                entries.append(
                    dict(set_guid=f'{guid:016X}', pixel_guid=before['pixel_guid'], vertex_guid=before['vertex_guid'])
                )
                continue
            entries.append(
                dict(
                    set_guid=f'{guid:016X}',
                    pixel_guid=after['pixel_guid'],
                    vertex_guid=after['vertex_guid'],
                    wrapper_sha256=[before['sha256'], after['sha256']],
                    stages=stage_contract(after),
                )
            )
        assert entries
    finally:
        view.close()
    return dict(package=str(package), sha256=sha256(package.read_bytes()).hexdigest(), sets=entries)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=('prepare', 'verify'))
    if parser.parse_args().action == 'prepare':
        prepare()
    else:
        control = check_package(CONTROL, 'flatline_shader_control.rpak', NATIVE)
        candidate = check_package(CANDIDATE, 'flatline_shader_ps0_candidate.rpak', CANDIDATE / 'assets/shaderset')
        assert len(control['sets']) == 3 and len(candidate['sets']) == 1
        assert all(row['wrapper_sha256'][0] == row['wrapper_sha256'][1] for row in control['sets'])
        baseline = next(row for row in control['sets'] if row['set_guid'] == COLOR)
        changed = candidate['sets'][0]
        assert baseline['stages']['vertex'] == changed['stages']['vertex']
        before_pixel, after_pixel = (row['stages']['pixel'] for row in (baseline, changed))
        assert before_pixel['features'] == after_pixel['features']
        assert before_pixel['entries'][1:] == after_pixel['entries'][1:]
        assert before_pixel['entries'][0]['input_flags'] == after_pixel['entries'][0]['input_flags']
        assert before_pixel['entries'][0]['bytecode_sha256'] != after_pixel['entries'][0]['bytecode_sha256']
        report = dict(control=control, candidate=candidate, changed_physical_slot='PS0')
        (CANDIDATE / 'verification.json').write_text(json.dumps(report, indent=2) + '\n', encoding="utf-8")
        print(f"Verified {len(control['sets'])} untouched shadersets and a separate Flatline PS0 candidate")

"""Native shader workspace requests, delegating to original backend functions."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import rut_paths
import json
import re
import sys
import subprocess
import tempfile
from pathlib import Path


def bundled_packer():
    path = (Path(__file__).resolve().parents[2] / 'modules/RePackage/repackage/bin/RePackage.exe')
    return (Path(__file__).resolve().parents[2] / 'modules/RePackage/repackage/bin/RePackage.exe')


def verify_with_research(package, directory, host=None):
    """Read packed output through our bundled native reader, never an RSX install."""
    import subprocess

    host = (Path(__file__).resolve().parents[2] / 'build/resource_universal.exe')
    directory = Path(directory)
    directory.mkdir(parents=True, exist_ok=True)
    result = subprocess.run(
        [str(host), 'validate', str(package), '--payloads'],
        capture_output=True,
        text=True,
        timeout=180,
        creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
    )
    if result.returncode:
        raise RuntimeError('ReSource ReSearch verification failed: ' + (result.stderr or result.stdout)[-2000:])
    checked = json.loads(result.stdout)
    if (
        not checked.get('passed')
        or not checked.get('assets')
        or checked.get('assetPayloadsChecked') != checked['assets']
    ):
        raise ValueError('ReSource ReSearch could not verify every packed asset payload')
    checked['verifier'] = 'ReSource ReSearch'
    checked['scope'] = 'package structure and native payload readback'
    checked['gpuVisualParityChecked'] = False
    (directory / 'verification.json').write_text(json.dumps(checked, indent=2), encoding='utf-8')
    return checked


def verify_shader_output(output, host=None):
    output = Path(output)
    directory = output if output.is_dir() else output.parent
    packages = sorted(directory.rglob('*.rpak'))
    if not packages:
        raise ValueError('ReSource ReSearch verification requires generated RPAKs')
    results = [
        verify_with_research(package, directory / 'retriever-verification' / package.stem, host)
        for package in packages
    ]
    report = dict(
        verifier='ReSource ReSearch',
        passed=True,
        scope='package structure and native payload readback',
        gpuVisualParityChecked=False,
        packages=results,
    )
    (directory / 'retriever-verification.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    return report


def main(args, host=None):
    directory = (Path(__file__).resolve().parents[2] / 'modules/RePort/porting/shader_tool/converter-prototype')
    sys.path.insert(0, str(directory))
    action, filename = args
    request = json.loads(Path(filename).read_text(encoding='utf-8-sig'))
    if action == 'compile-hlsl':
        from hashlib import sha256
        from windows_shader_compiler import compile_hlsl

        sys.path.insert(0, str(directory.parent))
        from disassemble_material_shaders import disassemble

        sources = request['sources']
        if not sources:
            raise ValueError('Supply HLSL sources')
        output = Path(request['output']).resolve()
        output.mkdir(parents=True, exist_ok=False)
        rows = []
        for index, row in enumerate(sources):
            path = Path(row['path']).resolve(strict=True)
            profile = row.get('profile', 'vs_5_0')
            preamble = row.get('preamble', '').encode('utf-8')
            if (
                not isinstance(profile, str)
                or not re.fullmatch(r'[a-z][a-z0-9]*_[0-9]+_[0-9]+(?:_[a-z0-9_]+)?', profile)
                or path.stat().st_size > 1024 * 1024
                or len(preamble) > 16384
            ):
                raise ValueError('HLSL source/profile exceeds bounded compiler input')
            code = compile_hlsl(path, profile, preamble=preamble)
            binary = output / f'{index}.dxbc'
            binary.write_bytes(code)
            assembly = disassemble(code)
            (output / f'{index}.asm').write_text(assembly, encoding='utf-8')
            rows.append(
                dict(
                    source=str(path),
                    profile=profile,
                    bytes=len(code),
                    sha256=sha256(code).hexdigest(),
                    output=str(binary),
                )
            )
        report = dict(schema='resource-hlsl-compile-v1', programs=rows, target_executed=False)
        (output / 'compilation.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
        print(json.dumps(report))
        return 0
    if action in ('design-reflect', 'design-build'):
        # ReShader designer (modules/ReShader/designer/shader_design.py); reuses the compiler, ABI planner and packer.
        sys.path.insert(0, str(directory.parent))
        sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'modules/ReShader/designer'))
        import shader_design

        if action == 'design-reflect':
            shader_design.design_reflect(request, host)
            print(json.dumps({'output': request['output']}))
            return 0
        report = shader_design.design_build(request, host, bundled_packer())
        print(json.dumps({'output': request['output'], 'errors': report['errors']}))
        return 1 if report['errors'] else 0
    if action == 'color-correction-ramp':
        from universal_map_color_correction_conversion import neutral_ramp

        print(json.dumps(neutral_ramp(request)))
        return 0
    if action == 'authored-world-blend':
        from authored_world_blend import prepare

        print(json.dumps(prepare(request, bundled_packer())))
        return 0
    if action == 'material-constants':
        import struct
        import math
        from hashlib import sha256
        from shader_abi import inspect_shader_abi

        material = Path(request['material']).resolve(strict=True)
        shader = Path(request['shader']).resolve(strict=True)
        uber = material.with_suffix('.uber').read_bytes()
        if not 1 <= len(uber) <= 65536:
            raise ValueError('Material Uber exceeds bounded constant inspection')
        abi = inspect_shader_abi(shader)
        fields = {}
        for stage in abi['stages']:
            for variant in stage['variants']:
                for buffer in variant.get('abi', {}).get('constant_buffers', []):
                    if buffer['registers'] != [{'first': 0, 'count': 1}]:
                        continue
                    for field in buffer['fields']:
                        offset, size = field['offset'], field['bytes']
                        if size > 64 or size % 4:
                            continue
                        if offset < 0 or offset + size > len(uber):
                            raise ValueError('Reflected material field exceeds actual Uber bytes')
                        raw = uber[offset : offset + size]
                        values = struct.unpack('<' + 'f' * (size // 4), raw)
                        fields[(stage['stage'], field['name'], offset, size)] = dict(
                            stage=stage['stage'],
                            name=field['name'],
                            offset=offset,
                            bytes=size,
                            raw_hex=raw.hex(),
                            float32_view=[v if math.isfinite(v) else None for v in values],
                        )
        report = dict(
            schema='resource-material-constant-inspection-v1',
            material=str(material),
            shader=str(shader),
            uber_sha256=sha256(uber).hexdigest(),
            uber_bytes=len(uber),
            fields=list(fields.values()),
            scope='Reflected b0 byte ranges and explicit float32 views; no runtime binding assertion',
        )
        if request.get('output'):
            with Path(request['output']).open('x', encoding='utf-8') as output:
                json.dump(report, output, indent=2)
            print(json.dumps({'report': request['output'], 'uber_sha256': report['uber_sha256']}))
        else:
            print(json.dumps(report))
        return 0
    if action == 'model-generator-coverage':
        from model_instancing_coverage import compile_remaining_instances

        report = compile_remaining_instances(request['output'], include_cards=request.get('include_cards', True))
        print(json.dumps(report))
        return 0
    if action == 'model-capabilities':
        from model_material_capabilities import MODEL_FAMILIES, validate_model_material_capabilities

        family = request.get('family')
        if family not in MODEL_FAMILIES:
            raise ValueError('Choose an explicitly supported model geometry family')
        report = validate_model_material_capabilities({'shaderType': family}, Path(request['source']))
        if request.get('output'):
            with Path(request['output']).open('x', encoding='utf-8') as output:
                json.dump(report, output, indent=2)
        print(json.dumps(report))
        return 0
    if action == 'plan-rgdc-revision':
        from prepare_rgdc_revision import plan

        result = plan(request)
        print(json.dumps(result))
        return 0 if result['complete'] else 1
    if action == 'prepare-rgdc-revision':
        from prepare_rgdc_revision import prepare

        result = prepare(request)
        if request.get('pack'):
            from material_creator import pack_project

            packer = bundled_packer()
            if packer is None:
                raise ValueError('Bundled RePackage is unavailable')
            pack_project(Path(result['manifest']), packer)
            result['packed'] = True
        print(json.dumps(result))
        return 0
    if action == 'validate-rgdc-instancing':
        import io
        import unittest

        if not (directory / "test_rgdc_instancing.py").is_file():
            raise ValueError("RGDC regression validation requires the developer shader test suite.")
        import test_rgdc_instancing

        output = Path(request['output']).resolve()
        output.mkdir(parents=True, exist_ok=False)
        stream = io.StringIO()
        suite = unittest.defaultTestLoader.loadTestsFromModule(test_rgdc_instancing)
        result = unittest.TextTestRunner(stream=stream, verbosity=2).run(suite)
        report = dict(
            schema='resource-rgdc-instancing-validation-v1',
            passed=result.wasSuccessful(),
            tests_run=result.testsRun,
            failures=len(result.failures),
            errors=len(result.errors),
            scope='Windows D3DCompile and independent DXBC/MSW reflection; no game execution',
            runtime_visual_parity_checked=False,
            details=stream.getvalue(),
        )
        (output / 'validation.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
        print(json.dumps(report))
        return 0 if result.wasSuccessful() else 1
    if action == 'disassemble':
        from shader_abi import disassemble_shader_abi

        report = disassemble_shader_abi(Path(request['source']))
        if request.get('output'):
            with Path(request['output']).open('x', encoding='utf-8') as output:
                json.dump(report, output, indent=2)
            print(
                json.dumps(
                    {'report': request['output'], 'source_sha256': report['source_sha256'], 'target_executed': False}
                )
            )
        else:
            print(json.dumps(report))
        return 0
    if action == 'abi-plan':
        from shader_abi_plan import plan_shader_abi

        report = plan_shader_abi(
            Path(request['source']),
            Path(request['target']),
            permutation_map=request.get('permutation_map'),
            aliases=request.get('aliases'),
            preserve_material_buffer=request.get('preserve_material_buffer', True),
        )
        if request.get('output'):
            with Path(request['output']).open('x', encoding='utf-8') as output:
                json.dump(report, output, indent=2)
            print(
                json.dumps(
                    {
                        'report': request['output'],
                        'mapping_complete': report['mapping_complete'],
                        'execution_ready': False,
                    }
                )
            )
        else:
            print(json.dumps(report))
        return 0
    if action == 'abi':
        from shader_abi import inspect_shader_abi

        report = inspect_shader_abi(Path(request['source']))
        if request.get('output'):
            with Path(request['output']).open('x', encoding='utf-8') as output:
                json.dump(report, output, indent=2)
            print(
                json.dumps(
                    {'report': request['output'], 'source_sha256': report['source_sha256'], 'target_compatible': False}
                )
            )
        else:
            print(json.dumps(report))
        return 0
    if action == 'batch':
        from convert_batch import convert_batch, REPAK

        def progress(index, count, row):
            # One event line per job transition; the host shows live per-job state from these.
            print(
                json.dumps(
                    dict(
                        schema='resource-shader-progress-v1',
                        run=request['run'],
                        index=index,
                        count=count,
                        id=row.get('id'),
                        status=row.get('status'),
                        reason=row.get('reason', ''),
                    )
                ),
                flush=True,
            )

        path, result = convert_batch(
            Path(request['manifest']),
            request['run'],
            repak=Path(request.get('repak') or bundled_packer() or REPAK),
            verify_rsx=False,
            pack=request.get('pack', False),
            output=Path(request['output']) if request.get('output') else None,
            progress=progress,
        )
        requested = bool(request.get('verify', False))
        result.pop('rsx_verification_requested', None)
        result['retriever_verification_requested'] = requested
        result['retriever_verification_scope'] = (
            'package structure and supported native payload readback; no GPU visual-parity claim'
        )
        for row in result['jobs']:
            row.pop('rsx_verified', None)
            row['retriever_verified'] = False
            if requested and request.get('pack') and row.get('status') == 'packed':
                try:
                    verify_dir = Path(path).parent / row['id'] / 'retriever-verification'
                    row['retriever_verification'] = verify_with_research(Path(row['package']), verify_dir, host)
                    row['retriever_verified'] = True
                    row['status'] = 'verified_readback'
                except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
                    row['status'] = 'failed_verification'
                    row['reason'] = str(error)
        result['all_verified_retriever'] = bool(result['jobs']) and all(
            row['retriever_verified'] for row in result['jobs']
        )
        result['all_succeeded'] = all(
            row['status'] in ('exported', 'packed', 'verified_readback') for row in result['jobs']
        )
        result['report'] = str(path)
        Path(path).write_text(json.dumps(result, indent=2), encoding='utf-8')
        print(json.dumps(result))
        return 0 if result['all_succeeded'] else 1
    from material_creator import texture_slot_requirements

    if action == 'slots':
        print(
            json.dumps(
                {
                    'slots': [
                        {'slot': slot, 'status': status}
                        for slot, status in texture_slot_requirements(Path(request['shader'])).items()
                    ]
                }
            )
        )
        return 0
    if action == 'describe':
        from import_tf2_material import describe_material_source

        route, material, textures = describe_material_source(
            Path(request['source']),
            target=request.get('target') or None,
            policy=request.get('material_policy', 'strict'),
        )
        print(json.dumps({'route': route, 'material': material, 'textures': textures}, default=str))
        return 0
    if action == 'routes':
        from import_tf2_material import SUPPORTED_MATERIAL_ROUTES

        print(json.dumps({'routes': SUPPORTED_MATERIAL_ROUTES}))
        return 0
    if action in ('validate', 'create', 'opaque'):
        from rut_scratch import own

        sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'modules/ReShader/designer'))
        from shader_design import complete_material

        with tempfile.TemporaryDirectory(prefix='rut-material-') as work:
            own(work)
            return material_request(action, complete_material(request, work, host))
    return material_request(action, request)


def material_request(action, request):
    """Check, make or pack 1 material of the designer."""
    from material_creator import create_custom_project, create_opaque_project, pack_project, validate_custom_material

    slots = {int(row['slot']): (row['role'], Path(row['dds'])) for row in request.get('textures', []) if row.get('dds')}
    if action == 'validate':
        validate_custom_material(
            request['package'],
            request['material'],
            request['type'],
            Path(request['shader']),
            Path(request['uber']),
            slots,
            request['state'],
            request.get('game_slots'),
        )
        print(json.dumps({'valid': True}))
        return 0
    if action == 'particle':
        from import_tf2_material import create_particle_material

        manifest = create_particle_material(
            Path(request['source']),
            Path(request['output']),
            request['package'],
            request['material'],
            tint=tuple(request['tint']),
            fog=request.get('fog', 'height'),
            clip=request.get('clip', False),
        )
    elif action == 'create':
        manifest = create_custom_project(
            Path(request['output']),
            request['package'],
            request['material'],
            request['type'],
            Path(request['shader']),
            Path(request['uber']),
            slots,
            request['state'],
            request.get('game_slots'),
        )
    elif action == 'opaque':
        manifest = create_opaque_project(
            Path(request['output']),
            request['package'],
            request['material'],
            Path(request['shader']),
            Path(request['uber']),
            {str(slot): path for slot, (_, path) in slots.items()},
            request['passes'],
        )
    else:
        raise ValueError('Unknown native shader request: ' + action)
    if request.get('pack'):
        packer = request.get('repak') or bundled_packer()
        if not packer:
            raise ValueError('Choose an RPak packer before packing.')
        pack_project(manifest, Path(packer))
    print(json.dumps({'manifest': str(manifest)}))
    return 0

"""One bounded compilation batch for newly implemented model shader ABIs.

Uses production generators and the production compiled-MS W capability guard.
No game assets, package export, game execution or runtime-parity assertion.
"""

import json
from pathlib import Path

from model_material_capabilities import validate_model_material_capabilities


def compile_remaining_instances(output, *, include_cards=True):
    from import_unlit_trans_skn import UNLIT_LAYOUTS, unlit_wrapper
    from import_skinned_decal import write_skinned_decal

    if type(include_cards) is not bool:
        raise ValueError('include_cards must be a boolean.')
    output = Path(output).resolve()
    if output.exists() or not output.parent.is_dir():
        raise ValueError('Model generator compilation requires a fresh output directory with an existing parent.')
    output.mkdir()
    rows = []
    # Each tuple is a distinct production preprocessor/interface combination;
    # source identities/labels and unused source texture slots do not affect it.
    seen = set()
    fields = (
        'masked',
        'fog',
        'motion',
        'focus_alpha_only',
        'crosshair',
        'additive',
        'animated',
        'vertex_alpha',
        'vertex_tint',
        'entity_tint',
        'emissive_masked',
        'smoke',
        'godray',
    )
    try:
        for layout in (UNLIT_LAYOUTS if include_cards else ()):
            key = tuple(getattr(layout, field) for field in fields)
            if key in seen:
                continue
            seen.add(key)
            folder = output / f'card-{len(seen):02d}'
            folder.mkdir()
            wrapper = unlit_wrapper(folder, layout)
            proof = validate_model_material_capabilities({'shaderType': 'sknp'}, wrapper)
            rows.append(
                dict(
                    generator='unlit_trans_skn',
                    family='sknp',
                    source_layout=f'0x{layout.guid:016X}',
                    shader=str(wrapper),
                    features=dict(zip(fields, key)),
                    capabilities=proof,
                )
            )
        for family in ('sknp', 'sknu', 'sknc'):
            folder = output / family
            folder.mkdir()
            wrapper = write_skinned_decal(folder, family)
            proof = validate_model_material_capabilities({'shaderType': family}, wrapper)
            rows.append(dict(generator='skinned_decal', family=family, shader=str(wrapper), capabilities=proof))
        result = dict(
            schema='resource-model-generator-coverage-v1',
            passed=True,
            unique_card_feature_abis=len(seen),
            compiled_profiles=len(rows),
            profiles=rows,
            scope='Production D3DCompile and production independent MSW/DXBC capability readback',
            game_assets_used=False,
            runtime_verified=False,
        )
        (output / 'coverage.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
        return result
    except Exception as error:
        (output / 'failure.json').write_text(
            json.dumps(dict(passed=False, error=str(error), completed_profiles=rows), indent=2), encoding='utf-8'
        )
        raise

"""Verify published conversion receipts without launching native applications."""

import hashlib
import json
import struct
from pathlib import Path
from .binary import FormatError
from .bundle import asset_path
from .identity import asset_guid
from .rigs import parse_skeleton
from .animations import parse_rseq
from .input_files import read_control, read_input


def _native_rig_ownership(contract, outputs, *, verify_sources):
    """Validate ordered native references separately from unique payload files."""
    proof = contract.get('external_rig_contract')
    if not isinstance(proof, dict) or proof.get('kind') != 'external-arig-sequence-contract':
        raise FormatError('Native rig requires its external ownership contract')
    owner = proof.get('owner', {})
    name = contract['rig']
    if (
        owner.get('path') != name
        or owner.get('type') != 'arig'
        or owner.get('asset_version') != 4
        or owner.get('guid') != f'0x{asset_guid(name):016X}'
        or contract.get('source_profile') != 'apex-s3-arig4'
    ):
        raise FormatError('Native rig owner identity or profile differs from its external contract')
    references = proof.get('sequences')
    if not isinstance(references, list) or len(references) > 65536:
        raise FormatError('Native rig sequence reference count exceeds its supported contract')
    for index, row in enumerate(references):
        if (
            not isinstance(row, dict)
            or row.get('source_index') != index
            or not isinstance(row.get('path'), str)
            or row.get('guid') != f"0x{asset_guid(asset_path(row['path'])):016X}"
            or row.get('asset_version') != 7
        ):
            raise FormatError('Invalid native rig ordered sequence identity/version')
    linked = contract.get('packaging_contract', {}).get('rig', {}).get('$sequences')
    if linked != [row['path'] for row in references]:
        raise FormatError('Native rig reference order differs from its authoritative contract')
    rows = contract.get('sequences')
    if not isinstance(rows, list) or len(rows) > 65536:
        raise FormatError('Native rig payload count exceeds its supported contract')
    paths = {}
    guids = {}
    for row in rows:
        if not isinstance(row, dict) or not isinstance(row.get('path'), str):
            raise FormatError('Invalid native sequence payload receipt')
        route = asset_path(row['path'])
        guid = f'0x{asset_guid(route):016X}'
        if (
            route in paths
            or guid in guids
            or row.get('guid') != guid
            or row.get('asset_version') != 7
            or route not in outputs
        ):
            raise FormatError('Invalid or duplicate native sequence payload identity')
        data = outputs[route]
        if row.get('size') != len(data) or row.get('sha256') != hashlib.sha256(data).hexdigest():
            raise FormatError('Native sequence payload differs from its source-preservation receipt')
        paths[route] = row
        guids[guid] = row
    pending = list({row['guid'] for row in references})
    queued = set(pending)
    visited = set()
    edge_count = 0
    while pending:
        guid = pending.pop()
        if guid in visited:
            continue
        visited.add(guid)
        if guid not in guids:
            raise FormatError('Native sequence payload closure is incomplete')
        layers = guids[guid].get('layer_guids')
        if not isinstance(layers, list) or len(layers) > 65536 or any(not isinstance(v, str) for v in layers):
            raise FormatError('Invalid native sequence layer identity list')
        edge_count += len(layers)
        if edge_count > 1000000:
            raise FormatError('Native sequence dependency edges exceed the validation budget')
        for child in layers:
            if child not in queued:
                pending.append(child)
                queued.add(child)
    if visited != set(guids):
        raise FormatError('Native sequence payloads contain unowned extra assets')
    report = contract.get('report', {})
    raw = outputs[name]
    if (
        report.get('raw_bytes_preserved') is not True
        or report.get('source_bytes') != len(raw)
        or report.get('source_sha256') != hashlib.sha256(raw).hexdigest()
        or report.get('source_header_include_fields') != list(struct.unpack_from('<iii', raw, 344))
    ):
        raise FormatError('Native rig bytes differ from the source-preservation contract')
    from .native_s3_rig_bundle import validate_native_sequence_indices

    validate_native_sequence_indices(raw, len(references))
    if verify_sources:
        from .rig_contracts import verify_external_rig_contract

        verify_external_rig_contract(proof)
    return paths


def _modern_external_ownership(contract, outputs, *, verify_sources):
    """Resolved external identities do not imply available converted payloads."""
    proof = contract.get('external_rig_contract')
    report = contract.get('report', {})
    if not isinstance(proof, dict) or proof.get('kind') != 'external-arig-sequence-contract':
        raise FormatError('Modern rig requires a declared external ownership contract')
    owner = proof.get('owner', {})
    name = owner.get('path')
    if (
        not isinstance(name, str)
        or owner.get('type') != 'arig'
        or owner.get('asset_version') not in (4, 5, 6, 7)
        or owner.get('guid') != f'0x{asset_guid(asset_path(name)):016X}'
    ):
        raise FormatError('Invalid modern external rig owner')
    rows = proof.get('sequences')
    order = report.get('sequence_order')
    if (
        not isinstance(rows, list)
        or len(rows) > 65536
        or not isinstance(order, list)
        or any(type(index) is not int for index in order)
        or sorted(order) != list(range(len(rows)))
    ):
        raise FormatError('Modern rig external sequence order is not a complete permutation')
    for index, row in enumerate(rows):
        if (
            not isinstance(row, dict)
            or not isinstance(row.get('path'), str)
            or row.get('source_index') != index
            or row.get('guid') != f"0x{asset_guid(asset_path(row['path'])):016X}"
        ):
            raise FormatError('Invalid modern external sequence identity')
    linked = contract.get('packaging_contract', {}).get('rig', {}).get('$sequences')
    if linked != [rows[index]['path'] for index in order]:
        raise FormatError('Modern rig links differ from its authoritative source order')
    complete = report.get('role') == 'modern-rig-project'
    payloads = {}
    if complete:
        season = report.get('output_season')
        if (
            season not in (3, 21)
            or contract.get('packaging_ready') is not (season == 3)
            or contract.get('sequence_payload_closure_verified') is not True
            or report.get('sequence_payload_closure_verified') is not True
            or contract.get('external_sequence_contract_resolved') is not True
        ):
            raise FormatError('Modern rig project is missing explicit codec/closure readiness')
        unique = contract.get('sequences')
        if not isinstance(unique, list) or len(unique) > 65536:
            raise FormatError('Modern rig project payload count exceeds its bounded profile')
        by_guid = {}
        for row in unique:
            if not isinstance(row, dict) or not isinstance(row.get('path'), str):
                raise FormatError('Invalid modern rig project payload record')
            path = asset_path(row['path'])
            guid = f'0x{asset_guid(path):016X}'
            if path not in outputs or path in payloads or guid in by_guid or row.get('guid') != guid:
                raise FormatError('Modern rig project payload identity is missing or duplicated')
            payloads[path] = row
            by_guid[guid] = row
        queue = list({row['guid'] for row in rows})
        queued = set(queue)
        seen = set()
        edges = 0
        while queue:
            guid = queue.pop()
            seen.add(guid)
            if guid not in by_guid:
                raise FormatError('Modern rig project sequence closure is incomplete')
            layers = by_guid[guid].get('layer_guids')
            if not isinstance(layers, list) or any(not isinstance(v, str) for v in layers):
                raise FormatError('Invalid modern rig project layer identity list')
            edges += len(layers)
            if edges > 1000000:
                raise FormatError('Modern rig project layer edges exceed their validation budget')
            for child in layers:
                if child not in queued:
                    queue.append(child)
                    queued.add(child)
        if seen != set(by_guid):
            raise FormatError('Modern rig project contains unowned sequence payloads')
        if season == 3:
            from .native_s3_rig_bundle import validate_native_sequence_indices

            validate_native_sequence_indices(outputs[contract['rig']], len(rows))
        else:
            from .modern_rigs import parse_modern_rig

            rig = parse_modern_rig(outputs[contract['rig']], input_season=21)
            if any(index >= len(rows) for _, links in rig.nodes for _, index in links):
                raise FormatError('Modern output rig transition exceeds authoritative sequence ownership')
    elif (
        contract.get('packaging_ready') is not False
        or report.get('sequence_payload_closure_verified') is not False
        or contract.get('sequences')
        or contract.get('external_sequence_contract_resolved') is not True
        or report.get('external_dependency_count') != len({row['guid'] for row in rows})
    ):
        raise FormatError('Modern external identities cannot stand in for converted payload closure')
    if verify_sources:
        from .rig_contracts import verify_external_rig_contract

        verify_external_rig_contract(proof)
    return payloads


def _modern_model_ownership(contract, outputs, *, verify_sources):
    """Check model-owned links without pretending their payloads were packaged."""
    proof = contract.get('external_model_contract')
    if proof is None:
        return
    if not isinstance(proof, dict) or proof.get('kind') != 'external-model-animation-contract':
        raise FormatError('Invalid external MODEL ownership contract')
    owner = proof.get('owner', {})
    owner_path = owner.get('path')
    if (
        not isinstance(owner_path, str)
        or owner.get('type') != 'mdl_'
        or owner.get('asset_version') != 12
        or owner.get('guid') != f'0x{asset_guid(asset_path(owner_path)):016X}'
    ):
        raise FormatError('Invalid external MODEL owner identity/profile')
    linked = contract.get('packaging_contract', {}).get('model', {})
    for key, field, suffix in (('rigs', '$animrigs', '.rrig'), ('sequences', '$sequences', '.rseq')):
        rows = proof.get(key)
        if not isinstance(rows, list) or len(rows) > 65536:
            raise FormatError('Invalid external MODEL dependency count')
        for index, row in enumerate(rows):
            if (
                not isinstance(row, dict)
                or not isinstance(row.get('path'), str)
                or not asset_path(row['path']).casefold().endswith(suffix)
                or row.get('source_index') != index
                or row.get('guid') != f"0x{asset_guid(row['path']):016X}"
            ):
                raise FormatError('Invalid external MODEL ordered dependency identity')
        if linked.get(field) != [row['path'] for row in rows]:
            raise FormatError('External MODEL packaging links differ from source ownership')
    if (
        contract.get('external_model_contract_resolved') is not True
        or contract.get('packaging_ready') is not False
        or contract.get('dependency_payload_closure_verified') is not False
    ):
        raise FormatError('External MODEL identities do not establish payload closure')
    name = contract.get('model')
    if (
        not isinstance(name, str)
        or name not in outputs
        or len(outputs[name]) < 356
        or struct.unpack_from('<3i', outputs[name], 344) != (-1, 0, 0)
    ):
        raise FormatError('External MODEL target include/cache fields violate the packed policy')
    if verify_sources:
        from .model_contracts import verify_external_model_contract

        verify_external_model_contract(proof)


def validate_bundle(directory, *, verify_sources=False, receipt=None):
    root = Path(directory).resolve()
    receipt = read_control(root / 'conversion.json') if receipt is None else receipt
    if not isinstance(receipt, dict):
        raise FormatError('Conversion receipt must be an object')
    if receipt.get('schema') != 1 or not isinstance(receipt.get('outputs'), dict):
        raise FormatError('Unsupported conversion receipt')
    outputs = {}
    guids = {}
    total_bytes = 0
    for name, expected in receipt['outputs'].items():
        asset_path(name)
        path = root.joinpath(*name.split('/')).resolve()
        if root not in path.parents:
            raise FormatError('Output reference escapes bundle root')
        size = expected.get('size')
        if type(size) is not int or size < 0 or size > 2 * 1024**3:
            raise FormatError('Invalid or excessive output size in receipt')
        total_bytes += size
        if total_bytes > 2 * 1024**3:
            raise FormatError('Receipt outputs exceed the 2 GiB validation budget')
        raw = read_input(path, maximum=size)
        if len(raw) != expected['size'] or hashlib.sha256(raw).hexdigest() != expected['sha256']:
            raise FormatError('Output hash/size mismatch: ' + name)
        outputs[name] = raw
        if name.endswith(('.rmdl', '.rrig', '.rseq')):
            guid = asset_guid(name)
            if guid in guids:
                raise FormatError(f'Native identity collision: {guids[guid]} and {name}')
            guids[guid] = name
    bones = receipt.get('report', {}).get('bones')
    sequence_bones = {}
    native_sequence_rows = {}
    contracts = [receipt, *receipt.get('jobs', {}).values()]
    model_reports = {
        contract.get('model'): contract.get('report', {})
        for contract in contracts
        if isinstance(contract.get('model'), str)
    }
    for contract in contracts:
        if contract.get('report', {}).get('role') == 'modern-model':
            _modern_model_ownership(contract, outputs, verify_sources=verify_sources)
        if not contract.get('rig'):
            continue
        rig_name = contract['rig']
        if rig_name not in outputs:
            raise FormatError('Receipt rig is missing from outputs')
        if contract.get('report', {}).get('output_season', 3) == 21:
            from .modern_rigs import parse_modern_rig

            rig_bones = len(parse_modern_rig(outputs[rig_name], input_season=21).bones)
        else:
            rig_bones = len(parse_skeleton(outputs[rig_name], 54).bones)
        linked = contract.get('packaging_contract', {}).get('rig', {}).get('$sequences', [])
        rows = contract.get('sequences', [])
        native = contract.get('report', {}).get('role') == 'native-animation-rig'
        modern_external = (
            contract.get('report', {}).get('role') in ('modern-animation-rig', 'modern-rig-project')
            and 'external_rig_contract' in contract
        )
        modern_project = contract.get('report', {}).get('role') == 'modern-rig-project'
        if native:
            native_sequence_rows.update(_native_rig_ownership(contract, outputs, verify_sources=verify_sources))
        elif modern_external:
            native_sequence_rows.update(_modern_external_ownership(contract, outputs, verify_sources=verify_sources))
        else:
            if linked != [row['path'] for row in rows]:
                raise FormatError('Rig sequence order disagrees with packaging contract')
            if len(set(linked)) != len(linked):
                raise FormatError('Rig sequence identities are duplicated')
        bank = contract.get('report', {}).get('animation_preservation')
        if bank:
            total = bank.get('source_global_animations')
            referenced = bank.get('referenced_global_animation_indices')
            orphaned = bank.get('preserved_unreferenced_animation_indices')
            if (
                type(total) is not int
                or not 0 <= total <= 65536
                or not isinstance(referenced, list)
                or not isinstance(orphaned, list)
                or any(type(i) is not int for i in referenced + orphaned)
                or len(set(referenced + orphaned)) != len(referenced) + len(orphaned)
                or set(referenced + orphaned) != set(range(total))
            ):
                raise FormatError('Animation preservation accounting does not cover every source global descriptor')
            orphan_rows = [row for row in rows if row.get('kind') == 'unreferenced-global-animation']
            if (
                len(orphan_rows) != len(orphaned)
                or {row.get('source_animation_index') for row in orphan_rows} != set(orphaned)
                or any(row.get('source_index') is not None for row in orphan_rows)
            ):
                raise FormatError(
                    'Unreferenced source animation identities disagree with emitted preservation wrappers'
                )
            authored = contract.get('report', {}).get('sequences_preserved')
            authored_indices = [row.get('source_index') for row in rows if row.get('kind') == 'authored-sequence']
            if (
                type(authored) is not int
                or authored < 0
                or any(type(i) is not int for i in authored_indices)
                or len(authored_indices) != authored
                or set(authored_indices) != set(range(authored))
            ):
                raise FormatError('Authored sequence preservation accounting is incomplete')
        for row in rows:
            expected_guid = ('0x' if native or modern_project else '') + f"{asset_guid(row['path']):016X}"
            if row['path'] not in outputs or row['guid'] != expected_guid:
                raise FormatError('Invalid sequence link or GUID')
            if row['path'] in sequence_bones and sequence_bones[row['path']] != rig_bones:
                raise FormatError('Shared sequence has inconsistent skeleton bone counts')
            sequence_bones[row['path']] = rig_bones
    for name, raw in outputs.items():
        if name.endswith('.vg') and name[:-3] + '.rmdl' not in outputs:
            report = receipt.get('report', {})
            if report.get('target_profile') != 's3-vg1-shared-streams':
                raise FormatError('Standalone VG requires an explicit supported geometry report')
            from .modern_geometry import validate_shared_vg1

            validate_shared_vg1(raw, bone_count=report.get('bones'), weight_profile=report.get('weight_profile'))
        elif name.endswith('.phy'):
            from .physics import inspect_physics

            inspect_physics(raw)
        elif name.endswith('.rseq'):
            count = sequence_bones.get(name, bones)
            if count is None:
                raise FormatError('Sequence validation requires bone count or rig')
            parsed = parse_rseq(raw, count, input_season=receipt.get('report', {}).get('output_season', 3))
            if name in native_sequence_rows:
                observed = [f'0x{layer.guid:016X}' for layer in parsed.layers]
                if observed != native_sequence_rows[name]['layer_guids']:
                    raise FormatError('Native sequence layer references differ from their closure receipt')
        elif name.endswith('.rmdl'):
            parse_skeleton(raw, 54)
            vg_name = name[:-5] + '.vg'
            if vg_name in outputs:
                report = model_reports.get(name, receipt.get('report', {}))
                if report.get('role') == 'modern-model':
                    from .modern_geometry import validate_shared_vg1

                    geometry = report.get('geometry', {})
                    validate_shared_vg1(
                        outputs[vg_name],
                        bone_count=len(parse_skeleton(raw, 54).bones),
                        weight_profile=geometry.get('weight_profile'),
                        metadata_profile=geometry.get('metadata_profile'),
                    )
                    count, at = struct.unpack_from('<2i', raw, 192)
                    for index in range(count):
                        parse_rseq(raw, report.get('bones'), base=at + index * 208)
                    collision_offset = struct.unpack_from('<i', raw, 532)[0]
                    if collision_offset:
                        from .bvh4_relocation import read_bvh4

                        collision = read_bvh4(raw, offset=collision_offset, profile='s3')
                        groups = len(collision.groups)
                        if any(value < -1 or value >= groups for value in struct.unpack_from('<2h', raw, 536)):
                            raise FormatError('Modern model BVH selector exceeds its group table')
                        bone_count, bone_table = struct.unpack_from('<2i', raw, 160)
                        for bone in range(bone_count):
                            binding = struct.unpack_from('<i', raw, bone_table + bone * 184 + 180)[0]
                            if not -1 <= binding < groups:
                                raise FormatError('Modern model bone collision binding exceeds its BVH groups')
                else:
                    from .geometry_validation import validate_vg

                    validate_vg(
                        outputs[vg_name],
                        len(parse_skeleton(raw, 54).bones),
                        resident_padding=bool(struct.unpack_from('<I', raw, 156)[0] & 0x10),
                        extended_weights=bool(struct.unpack_from('<I', raw, 156)[0] & 0x4000),
                        native_skin=bool(report.get('native_gpu_skin')),
                        packed_positions=report.get('position_encoding') == 's3-packed-21-21-22',
                        normal_tangent_profile=report.get('normal_tangent_profile', 'packed'),
                    )
            phy_name = name[:-5] + '.phy'
            if phy_name in outputs:
                from .physics import inspect_physics

                if not struct.unpack_from('<i', raw, 460)[0]:
                    raise FormatError('Model physics-enable gate is zero despite an attached PHY')
                if struct.unpack_from('<i', raw, 476)[0] != len(outputs[phy_name]):
                    raise FormatError('Model PHY size disagrees with the attached payload')
                inspect_physics(outputs[phy_name], expected_checksum=struct.unpack_from('<I', raw, 8)[0])
    for entry in receipt.get('packaging_entries', []):
        if entry.get('_path') not in outputs:
            raise FormatError('Packaging declaration references an absent asset')
        for field in ('$animrigs', '$sequences'):
            if any(ref not in outputs for ref in entry.get(field, [])):
                raise FormatError('Packaging declaration has a dangling ' + field + ' link')
    if verify_sources:
        for name, expected in receipt.get('inputs', {}).items():
            if hashlib.sha256(read_input(name)).hexdigest() != expected:
                raise FormatError('Source hash mismatch: ' + name)
    return {
        'outputs_verified': len(outputs),
        'source_receipts_verified': verify_sources,
        'structural_validation': 'passed',
        'runtime_validation': 'not performed',
    }

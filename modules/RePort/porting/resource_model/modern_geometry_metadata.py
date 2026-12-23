"""Original explicit-profile extraction of actual RMDL12.1 VG metadata.

This reads authored/serialized bytes; it never fabricates missing mesh records.
It does not establish whether an arbitrary RMDL and VG form a matching pair.
"""

import hashlib
import struct

from .modern_geometry import ModernGeometryError, MAX_BYTES


def extract_vg12_1_metadata(data, *, source_profile):
    if source_profile != 'apex-v12.1-rmdl':
        raise ModernGeometryError('Select explicit apex-v12.1-rmdl metadata profile; IDST54 is ambiguous')
    if not isinstance(data, (bytes, bytearray)) or not 520 <= len(data) <= MAX_BYTES:
        raise ModernGeometryError('Explicit RMDL12.1 metadata input requires its bounded520-byte header')
    data = bytes(data)
    if data[:8] != b'IDST\x36\0\0\0':
        raise ModernGeometryError('Expected IDST54 with explicitly selected RMDL12.1 layout')
    declared = struct.unpack_from('<i', data, 80)[0]
    if not 520 <= declared <= len(data):
        raise ModernGeometryError('RMDL12.1 declared byte extent is invalid')
    bones = struct.unpack_from('<i', data, 160)[0]
    meshes, mesh_relative, bone_relative, bone_states = struct.unpack_from('<4i', data, 340)
    if not 0 <= bones <= 256 or not 0 <= bone_states <= 256 or not 0 <= meshes <= 255:
        raise ModernGeometryError('RMDL12.1 metadata count exceeds the admitted skeleton/VG2 mesh profile')

    def table(field, relative, count, stride):
        if not count:
            return b'', None
        at = field + relative
        size = count * stride
        if not relative or at < 520 or at + size > declared:
            raise ModernGeometryError(f'RMDL12.1 metadata at field0x{field:x} has an invalid field-relative range')
        return data[at : at + size], at

    mesh_data, mesh_at = table(344, mesh_relative, meshes, 48)
    bone_data, bone_at = table(348, bone_relative, bone_states, 1)
    if (
        mesh_at is not None
        and bone_at is not None
        and max(mesh_at, bone_at) < min(mesh_at + len(mesh_data), bone_at + len(bone_data))
    ):
        raise ModernGeometryError('RMDL12.1 mesh metadata and bone remap ranges overlap')
    if len(set(bone_data)) != len(bone_data) or any(index >= bones for index in bone_data):
        raise ModernGeometryError('RMDL12.1 bone remap is duplicate or outside its skeleton')
    return {
        'bone_count': bones,
        'bone_remap': bone_data,
        'mesh_metadata': mesh_data,
        'metadata_source_sha256': hashlib.sha256(data).hexdigest(),
        'provenance': {
            'source_profile': source_profile,
            'declared_length': declared,
            'mesh_count': meshes,
            'mesh_offset_field': 344,
            'mesh_data_offset': mesh_at,
            'mesh_metadata_sha256': hashlib.sha256(mesh_data).hexdigest(),
            'bone_count_field': 160,
            'bone_remap_count': bone_states,
            'bone_offset_field': 348,
            'bone_remap_offset': bone_at,
            'bone_remap_sha256': hashlib.sha256(bone_data).hexdigest(),
            'mesh_metadata_all_zero': not any(mesh_data),
            'vg_pairing': 'caller-declared; no shared checksum binding is supplied by this extraction',
        },
    }

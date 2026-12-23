"""Read explicit source/S3 rig rest transforms through the verified rig parser."""

import math
import struct
from .binary import FormatError
from .rigs import parse_skeleton


def read_rest_pose(data, expected_bones):
    skeleton = parse_skeleton(data)
    if len(skeleton.bones) != expected_bones:
        raise FormatError('Rest rig bone count differs from sequence skeleton')
    result = []
    for bone in skeleton.bones:
        quaternion = struct.unpack_from('<4f', bone.target_record, 44)
        if not all(math.isfinite(value) for value in (*bone.position, *quaternion, *bone.scale)):
            raise FormatError('Rest pose contains nonfinite values')
        if sum(value * value for value in quaternion) < 1e-12:
            raise FormatError('Rest pose quaternion has zero length')
        result.append({'position': tuple(bone.position), 'quaternion': quaternion, 'scale': tuple(bone.scale)})
    return result

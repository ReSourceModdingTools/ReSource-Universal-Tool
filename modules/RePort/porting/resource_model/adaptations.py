"""Explicit semantic adaptations from the saved ReSource investigation."""

import struct
from .binary import Reader
from .animations import parse_rseq, write_rseq, adapt_s3_slide_sequences
from .format_profiles import studio, studio_shift_from


def append_viewmodel_slide(data, sequences, labels, bones):
    version = struct.unpack_from('<i', data, 4)[0]
    reader = Reader(data)
    node_field = studio('node_pair', version)
    count, unused, table = reader.unpack('3i', node_field)
    if not 0 <= count <= 4096:
        raise ValueError('Invalid transition node count for slide adaptation')
    nodes = [reader.cstring(reader.i32(table + i * 4)) for i in range(count)]
    decoded = [parse_rseq(sequences[label + '.rseq'], bones) for label in labels]
    adapted = adapt_s3_slide_sequences(decoded, nodes, viewmodel=True)
    result = dict(sequences)
    all_labels = list(labels)
    for seq in adapted[len(decoded) :]:
        result[seq.name + '.rseq'] = write_rseq(seq)
        all_labels.append(seq.name)
    return result, all_labels

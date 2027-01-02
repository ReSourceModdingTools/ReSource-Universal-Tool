"""Rebuild argument hash buckets when crossing classic RUI format versions."""

import struct


def argument_hash(name, discriminator, multiplier, addend, retail):
    value = discriminator
    for byte in name.encode('ascii'):
        previous = value
        value = (byte + multiplier * value + addend) & 0xFFFFFFFF
        if not retail:
            # S3 folds the PREVIOUS accumulator on
            # each character, rather than only after hashing the name.
            value ^= previous >> 20
    # Retail folds the completed polynomial. Both keep bits 4..19 as
    # the descriptor fingerprint; their bucket hashes are not interchangeable.
    return value ^ (value >> 4) if retail else value


def _free_places(entries, size):
    """The first (multiplier, addend, {place: descriptor}) that gives each argument a place of its own, or None.

    Nearly all factors fail. So this only counts places, short names first, as far as the first 2 arguments with 1 place."""
    last, names = size - 1, sorted(((d[1], name.encode('ascii')) for name, d in entries), key=lambda row: len(row[1]))
    for addend in range(256):
        for multiplier in range(1, 256):
            taken = 0
            for value, name in names:  # argument_hash with retail=False, written out
                for byte in name:
                    value = (byte + multiplier * value + addend & 0xFFFFFFFF) ^ value >> 20
                place = 1 << (value & last)
                if taken & place:
                    break
                taken |= place
            else:
                positions = {}
                for name, descriptor in entries:
                    hashed = argument_hash(name, descriptor[1], multiplier, addend, False)
                    positions[hashed & last] = (*descriptor[:4], (hashed >> 4) & 65535)
                return multiplier, addend, positions
    return None


def convert_argument_tables(slots, clusters, names, count, *, extra_arguments=()):
    """Preserve names, types and data offsets while producing S3-perfect buckets."""
    source_slots = list(struct.iter_unpack('<BBHHH', slots))
    output = []
    target_clusters = bytearray(clusters)
    changes = []
    for index in range(count):
        at = index * 18
        first, buckets, old_mul, old_add = struct.unpack_from('<HHBB', clusters, at)
        entries = []
        for descriptor in source_slots[first : first + buckets]:
            kind, discriminator, offset, name_at, fingerprint = descriptor
            if not kind:
                continue
            if name_at >= len(names) or b'\0' not in names[name_at:]:
                raise ValueError('Retail argument descriptor lacks a terminated source name.')
            name = names[name_at : names.index(0, name_at)].decode('ascii')
            original = argument_hash(name, discriminator, old_mul, old_add, True)
            if (original >> 4) & 65535 != fingerprint:
                raise ValueError('Retail argument fingerprint does not match the v30 hash profile.')
            # S3 inserts UIHandle before the retail Image/Font/Array kinds.
            target_kind = kind + 1 if kind >= 11 else kind
            entries.append((name, (target_kind, *descriptor[1:])))
        if index == 0:
            entries.extend((name, (kind, 0, offset, name_at, 0)) for name, kind, offset, name_at in extra_arguments)
            if extra_arguments:
                buckets = max(buckets, 1 << (len(entries) - 1).bit_length())
        if not buckets:
            struct.pack_into('<H', target_clusters, at, len(output))
            continue
        size = buckets
        chosen = None
        while size <= 32768 and chosen is None:
            if (chosen := _free_places(entries, size)) is None:
                size *= 2
        if chosen is None or len(output) + size > 65535:
            raise ValueError('The S3 argument bucket table exceeds its 16-bit capacity.')
        multiplier, addend, positions = chosen
        struct.pack_into('<HHBB', target_clusters, at, len(output), size, multiplier, addend)
        output.extend(positions.get(slot, (0, 0, 0, 0, 0)) for slot in range(size))
        changes.append(
            dict(
                cluster=index,
                source_buckets=buckets,
                target_buckets=size,
                source_multiplier=old_mul,
                target_multiplier=multiplier,
                source_addend=old_add,
                target_addend=addend,
            )
        )
    return b''.join(struct.pack('<BBHHH', *row) for row in output), bytes(target_clusters), changes

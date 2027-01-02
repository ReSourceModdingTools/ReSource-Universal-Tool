"""Bink Audio streamed_float decoder ABI (formats/profiles/formats/bink-audio.json; shipped by Titanfall 2)."""

import ctypes as c
from array import array
import struct
import wave


def packet_frames(data, rate):
    """Frames the source's packets hold. It can be fewer than the header declares."""
    full = 480 if rate < 22050 else 960 if rate < 44100 else 1920
    cursor = 24 + 2 * struct.unpack_from('<H', data, 20)[0]
    total = 0
    while cursor + 4 <= len(data):
        sync, size = struct.unpack_from('<HH', data, cursor)
        header, held = 4, full
        if size == 0xFFFF and cursor + 8 <= len(data):
            size, held = struct.unpack_from('<HH', data, cursor + 4)
            header = 8
        if sync != 0x9999 or not size or cursor + header + size > len(data):
            raise ValueError(f'Titanfall 2 Bink packet at byte {cursor} is invalid.')
        cursor += header + size
        total += held
    return total


def decode(codec, table, data, target, frames, rate, channels, *, frame_limit):
    from reaudition_multichannel import mix_planes

    P, U, H = c.c_void_p, c.c_uint32, c.c_uint16
    read_type = c.WINFUNCTYPE(c.c_int32, P, P, U, c.POINTER(U))
    descriptor = codec._handle + table

    def fn(slot, result, *args):
        return c.WINFUNCTYPE(result, *args)(P.from_address(descriptor + slot).value)

    metadata = fn(8, c.c_int32, P, U, c.POINTER(H), c.POINTER(U), c.POINTER(U), c.POINTER(U))
    channel_count, sample_rate, declared, state_bytes = H(), U(), U(), U()
    if (
        metadata(
            c.create_string_buffer(data[:24]),
            24,
            c.byref(channel_count),
            c.byref(sample_rate),
            c.byref(declared),
            c.byref(state_bytes),
        )
        != 1
    ):
        raise ValueError('Titanfall 2 Bink rejected the source header.')
    if (channel_count.value, sample_rate.value, declared.value) != (
        channels,
        rate,
        frames,
    ) or not 0 < state_bytes.value <= 500 * 1024 * 1024:
        raise ValueError('Titanfall 2 Bink reported incompatible source metadata.')
    state = c.create_string_buffer(state_bytes.value + 63)
    state_ptr = (c.addressof(state) + 63) & ~63
    cursor = 0

    @read_type
    def read(user, destination, size, end):
        nonlocal cursor
        part = data[cursor : cursor + size]
        if part:
            c.memmove(destination, part, len(part))
        cursor += len(part)
        if end:
            end[0] = int(cursor >= len(data))
        return len(part)

    open_stream = fn(0x10, c.c_int32, P, P, P, read_type)
    if open_stream(None, state_ptr, None, read) != 1:
        raise ValueError('Titanfall 2 Bink could not open the source.')
    pull = fn(0x18, U, P, P, P, U, read_type)
    block_frames = 1024
    output = c.create_string_buffer(block_frames * channels * 4 + 63)
    output_ptr = (c.addressof(output) + 63) & ~63
    # Asking the decoder for frames past the last packet never returns, so those stay silent.
    remaining = min(frame_limit, packet_frames(data, rate))
    silent = frame_limit - remaining
    with wave.open(str(target), 'wb') as wav:
        wav.setparams((min(channels, 2), 2, rate, frame_limit, 'NONE', 'not compressed'))
        while remaining:
            request = min(remaining, block_frames)
            count = pull(None, state_ptr, output_ptr, request, read)
            if not 0 < count <= request:
                raise ValueError('Titanfall 2 Bink ended before all declared source frames were decoded.')
            floats = array('f', c.string_at(output_ptr, count * channels * 4))
            try:
                pcm = array('h', map(round, map((32768.0).__mul__, floats)))
            except OverflowError:  # a sample beyond full scale
                pcm = array('h', (max(-32768, min(32767, round(v * 32768))) for v in floats))
            planes = [pcm[channel::channels] for channel in range(channels)]
            wav.writeframesraw(mix_planes(planes, count))
            remaining -= count
        wav.writeframesraw(bytes(silent * min(channels, 2) * 2))

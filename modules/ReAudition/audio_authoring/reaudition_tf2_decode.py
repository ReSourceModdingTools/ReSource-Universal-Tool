"""Bink Audio streamed_float decoder ABI (formats/profiles/formats/bink-audio.json; shipped by Titanfall 2)."""

import ctypes as c
from array import array
import wave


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
    remaining = frame_limit
    with wave.open(str(target), 'wb') as wav:
        wav.setparams((min(channels, 2), 2, rate, frame_limit, 'NONE', 'not compressed'))
        while remaining:
            request = min(remaining, block_frames)
            count = pull(None, state_ptr, output_ptr, request, read)
            if not 0 < count <= request:
                raise ValueError('Titanfall 2 Bink ended before all declared source frames were decoded.')
            floats = array('f', c.string_at(output_ptr, count * channels * 4))
            pcm = array('h', (max(-32768, min(32767, round(v * 32768))) for v in floats))
            planes = [pcm[channel::channels] for channel in range(channels)]
            wav.writeframesraw(mix_planes(planes, count))
            remaining -= count

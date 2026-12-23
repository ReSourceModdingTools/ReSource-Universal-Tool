"""Bake a PCM WAV into the installed S3 Miles project IR format."""

import ctypes
import os
from pathlib import Path
import struct
import subprocess
import sys
import wave


import audio_profiles
from miles_s3_mod import require_exports

IR_RATE = audio_profiles.bank_format()["ir_rate"]
# Mono or stereo: the Miles convolution reverb's impulse layouts. Length is bounded by the baked blob size.
IR_CHANNELS = tuple(audio_profiles.bank_format()["ir_channels"])
MAX_BAKED_BYTES = (1 << 24) - 1
REQUEST_HEADER = struct.Struct("<II")


def _read_pcm(wav_path):
    with wave.open(str(wav_path), "rb") as audio:
        channels = audio.getnchannels()
        frames = audio.getnframes()
        if (audio.getframerate(), audio.getsampwidth(), audio.getcomptype()) != (IR_RATE, 2, "NONE"):
            raise ValueError("Impulse responses must be 48 kHz signed 16-bit PCM WAV files")
        if channels not in IR_CHANNELS or not frames:
            raise ValueError(
                f"Impulse responses must have {' or '.join(map(str, IR_CHANNELS))} channels and at least 1 frame"
            )
        data = audio.readframes(frames)
    if len(data) != frames * channels * 2:
        raise ValueError("Impulse response WAV has incomplete PCM frames")
    return frames, channels, data


def _prepare_pcm(frames, channels, data):
    if channels not in IR_CHANNELS or not frames:
        raise ValueError("Invalid impulse response frame count or channel count")
    if len(data) != frames * channels * 2:
        raise ValueError("Impulse response WAV has incomplete PCM frames")
    samples = struct.unpack(f"<{frames * channels}h", data)
    if channels == 1:
        if not any(samples):
            raise ValueError("Impulse response is silent")
    else:
        peaks = [next((index for index in range(frames - 1, -1, -1) if samples[index * 2 + ch]), -1) for ch in range(2)]
        if min(peaks) < 0:
            raise ValueError("Stereo impulse responses need a nonzero signal in both channels")
        # Remove trailing silence ourselves. Miles' stereo trim inspects two right samples.
        frames = max(peaks) + 1
        data = data[: frames * 4]
        if peaks[0] > peaks[1] + 1:
            swapped = bytearray(len(data))
            for dest, sample in enumerate(zip(samples[1 : frames * 2 : 2], samples[: frames * 2 : 2])):
                struct.pack_into("<hh", swapped, 4 * dest, *sample)
            return frames, swapped, True
    return frames, data, False


def _validate_blob(blob, channels):
    if not 0 < len(blob) <= MAX_BAKED_BYTES:
        raise ValueError("Baked impulse response cannot fit the project IR entry")
    offset = 0
    expected_tables = 1 if channels == 1 else 3
    offsets = []
    for table in range(expected_tables):
        if offset + 32 > len(blob) or blob[offset] != 1:
            raise ValueError("Miles returned an invalid impulse response header")
        first = blob[offset + 1]
        tail = struct.unpack_from("<H", blob, offset + 2)[0]
        role, terminal = struct.unpack_from("<II", blob, offset + 4)
        decimated = struct.unpack_from("<H", blob, offset + 16)[0]
        parts = first + 16 * (tail + decimated)
        if not 1 <= first <= 16 or role != table or terminal != int(table == expected_tables - 1):
            raise ValueError("Miles returned an invalid impulse response table")
        offsets.append(offset)
        offset += 32 + parts * 512
    if offset != len(blob):
        raise ValueError("Baked impulse response byte count does not match its partitions")
    return offsets


def _bake_native(miles_dll_path, frames, channels, data):
    if os.name != "nt" or ctypes.sizeof(ctypes.c_void_p) != 8:
        raise ValueError("Impulse response baking requires 64-bit Python on Windows")
    dll_path = Path(miles_dll_path).resolve(strict=True)
    require_exports(
        dll_path,
        ("MilesSetStartupParameters", "MilesStartup", "MilesBakeImpulseResponse", "MilesFreeEx", "MilesShutdown"),
        "Miles",
    )
    frames, data, swapped = _prepare_pcm(frames, channels, data)
    # This function only runs inside an isolated worker process.
    set_error_mode = ctypes.WinDLL("kernel32", winmode=0x800).SetErrorMode
    set_error_mode.argtypes = [ctypes.c_uint32]
    set_error_mode.restype = ctypes.c_uint32
    set_error_mode(0x8003)
    miles = ctypes.WinDLL(str(dll_path), winmode=0x900)
    diagnostic_type = ctypes.WINFUNCTYPE(None, ctypes.c_uint32, ctypes.c_char_p)
    messages = []

    @diagnostic_type
    def diagnostic(_, message):
        if message and len(messages) < 8:
            messages.append(message.decode("utf-8", "replace"))

    set_parameters = miles.MilesSetStartupParameters
    set_parameters.argtypes = [ctypes.POINTER(ctypes.c_uint32)]
    set_parameters.restype = None
    set_parameters(ctypes.byref(ctypes.c_uint32(1)))
    startup = miles.MilesStartup
    startup.argtypes = [diagnostic_type]
    startup.restype = ctypes.c_uint32
    if startup(diagnostic) != 1:
        raise ValueError("Miles startup failed during IR baking")
    baked = ctypes.c_void_p()
    size = ctypes.c_uint32()
    pcm = (ctypes.c_int16 * (frames * channels)).from_buffer_copy(data)
    bake = miles.MilesBakeImpulseResponse
    bake.argtypes = [
        ctypes.POINTER(ctypes.c_int16),
        ctypes.c_uint32,
        ctypes.c_uint32,
        ctypes.c_uint32,
        ctypes.c_int32,
        ctypes.POINTER(ctypes.c_void_p),
        ctypes.POINTER(ctypes.c_uint32),
    ]
    bake.restype = ctypes.c_uint32
    free = miles.MilesFreeEx
    free.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_char_p, ctypes.c_uint32]
    free.restype = ctypes.c_void_p
    try:
        result = bake(pcm, frames, channels - 1, 0, 0, ctypes.byref(baked), ctypes.byref(size))
        if result != 1 or not baked.value or not 0 < size.value <= MAX_BAKED_BYTES:
            raise ValueError(messages[-1] if messages else "Miles could not bake the impulse response")
        blob = ctypes.string_at(baked, size.value)
    finally:
        if baked.value:
            free(baked, None, b"miles_v40_ir.py", 0)
        shutdown = miles.MilesShutdown
        shutdown.argtypes = []
        shutdown.restype = None
        shutdown()
    offsets = _validate_blob(blob, channels)
    if swapped:
        # Undo the temporary channel flip. Each stereo table starts with a role word.
        _, second, mix = offsets
        corrected = bytearray(blob[second:mix] + blob[:second] + blob[mix:])
        struct.pack_into("<I", corrected, 4, 0)
        struct.pack_into("<I", corrected, mix - second + 4, 1)
        blob = bytes(corrected)
    return blob


def bake_ir(wav_path, miles_dll_path):
    """Return one complete project IR blob. Append it at a 32-byte-aligned offset."""
    frames, channels, data = _read_pcm(wav_path)
    if os.name != "nt":
        raise ValueError("Impulse response baking requires Windows")
    try:
        worker = subprocess.run(
            [sys.executable, "-B", str(Path(__file__).resolve()), "--bake-worker", str(Path(miles_dll_path).resolve())],
            input=REQUEST_HEADER.pack(frames, channels) + data,
            capture_output=True,
            creationflags=subprocess.CREATE_NO_WINDOW,
            timeout=audio_profiles.worker_timeout("ir_bake", len(data)),
            check=False,
        )
    except subprocess.TimeoutExpired as error:
        raise ValueError("The native impulse response bake timed out") from error
    if worker.returncode:
        details = worker.stderr.decode("utf-8", "replace").strip()
        raise ValueError(details or f"Native impulse response bake failed (status {worker.returncode:#x})")
    _validate_blob(worker.stdout, channels)
    return worker.stdout


def _main():
    if len(sys.argv) != 3 or sys.argv[1] != "--bake-worker":
        raise SystemExit("Use bake_ir(wav_path, miles_dll_path) to bake a WAV")
    try:
        source = sys.stdin.buffer
        frames, channels = REQUEST_HEADER.unpack(source.read(REQUEST_HEADER.size))
        if channels not in IR_CHANNELS or not frames:
            raise ValueError("Invalid impulse response frame count or channel count")
        data = source.read(frames * channels * 2 + 1)
        if len(data) != frames * channels * 2:
            raise ValueError("Invalid impulse response PCM payload size")
        sys.stdout.buffer.write(_bake_native(sys.argv[2], frames, channels, data))
    except (OSError, ValueError, struct.error) as error:
        print(str(error), file=sys.stderr)
        raise SystemExit(1) from error


if __name__ == "__main__":
    _main()

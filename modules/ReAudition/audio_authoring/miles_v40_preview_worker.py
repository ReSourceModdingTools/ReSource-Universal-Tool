"""Play an S3 Miles bank in an isolated, windowless preview worker.

The GUI sends JSON commands on stdin and reads readiness, transport, and error
messages on stdout. All calls into Miles run on the worker's main thread.
"""

import argparse
from array import array
from base64 import b64encode
from collections import deque
import ctypes as c
import json
import math
import os
from pathlib import Path
from queue import Empty, Queue
import struct
import sys
from threading import Thread
import time

from miles_s3_mod import bink_decoder, library_function, miles_runtime
from miles_v40_event_controls import EventQueue
from reaudition_layer_native import LayerGates
from miles_v40_pack import checked_event_name, checked_name
from reaudition_loudness import LoudnessMeter
from reaudition_preview import BANK_PREVIEW_CACHE_BYTES, MAX_PREVIEW_TRIM_DB, MIN_PREVIEW_TRIM_DB
from reaudition_stock_monitor import ANALYSIS_FLOOR, StockMonitor, StockMonitorOutput
from reaudition_stock_context import stock_volume_defaults
from reaudition_audio_settings import checked_settings

PTR, STR, U32, I32, U64, F32 = c.c_void_p, c.c_char_p, c.c_uint32, c.c_int32, c.c_uint64, c.c_float
import audio_profiles

PREVIEW_GAIN = 0.125
STOCK_LEVEL_DEFAULT_DB = -18
STOCK_LEVEL_MIN_DB = -60
STOCK_LEVEL_MAX_DB = 12
STOCK_OUTPUT_MAX_DB = 12
ROOMS = {"dry": (0, 0), "small_room": (2, 40), "large_room": (6, 40)}
ROOM_LABELS = {"dry": "Dry", "small_room": "Small Room", "large_room": "Large Room"}
LINE_LIMIT = 64 * 1024
METER_INTERVAL = 0.05
SNAPSHOT_CHUNK_BYTES = 256 * 1024
CAPTURE = c.WINFUNCTYPE(None, PTR, PTR, c.c_uint8, PTR)
# Runtime rows of the running Miles build come from formats/profiles/formats/miles-runtime.json
# (self.runtime). Names in the compiled file need not be in Miles' public lookup
# table, and a parallel path's gain lives on its sum.


from reaudition_preview_messages import PreviewMessages

_preview_messages = None


def emit(kind, **fields):
    # Initialization/errors before playback remain synchronous. Once the worker
    # is live, JSON serialization and pipe backpressure belong to the writer.
    if _preview_messages is None:
        print(json.dumps({"type": kind, **fields}, ensure_ascii=True), flush=True)
    else:
        _preview_messages.send(kind, **fields)


class SnapshotBuffer:
    def __init__(self, rate, channels):
        self.rate = rate
        self.frame_size = channels * 2
        self.samples = bytearray()
        self.size = 0
        self.overflowed = False

    @property
    def rendered_frames(self):
        return self.size // self.frame_size

    def write(self, data):
        if self.size + len(data) > BANK_PREVIEW_CACHE_BYTES:
            self.overflowed = True
            return
        self.samples.extend(data)
        self.size += len(data)

    def send(self, preview_id):
        if self.samples:
            emit("snapshot_pcm", preview_id=preview_id, pcm=b64encode(self.samples).decode("ascii"))
            self.samples.clear()


class WaveformSnapshot:
    """Collect a bounded envelope directly from native float audio, without PCM copies."""

    def __init__(self, rate, channels):
        self.sink = self
        self.rate, self.channels = rate, channels
        self.rendered_frames = 0
        self.bin_frames = max(1, rate // 100)
        self.points = {}
        self.overflowed = False
        self.samples = ()
        self.next_progress = 0

    def submit(self, planes, frames, trim_db, **kwargs):
        offset = 0
        while offset < frames:
            index, within = divmod(self.rendered_frames + offset, self.bin_frames)
            count = min(frames - offset, self.bin_frames - within)
            low = min(min(plane[offset : offset + count], default=0) for plane in planes)
            high = max(max(plane[offset : offset + count], default=0) for plane in planes)
            if math.isfinite(low) and math.isfinite(high):
                old = self.points.get(index, (low, high))
                self.points[index] = min(old[0], low), max(old[1], high)
            offset += count
        self.rendered_frames += frames
        while len(self.points) > 8192:
            reduced = {}
            for index, pair in self.points.items():
                previous = reduced.get(index // 2, pair)
                reduced[index // 2] = min(previous[0], pair[0]), max(previous[1], pair[1])
            self.points = reduced
            self.bin_frames *= 2
        self.overflowed = self.rendered_frames * self.channels * 2 > BANK_PREVIEW_CACHE_BYTES

    def finish(self):
        pass

    def send(self, preview_id):
        emit(
            'snapshot_waveform',
            preview_id=preview_id,
            sample_rate=self.rate,
            rendered_frames=self.rendered_frames,
            bin_frames=self.bin_frames,
            waveform=sorted(self.points.items()),
        )


def controller(name, value):
    if not isinstance(name, str) or not name or len(name) > 127 or not name.isascii() or not name.isprintable():
        raise ValueError("Choose a valid Miles controller name.")
    if type(value) not in (int, float) or not math.isfinite(value) or abs(value) > 1e9:
        raise ValueError("Enter a finite controller value.")
    return name.encode("ascii"), value


class NativePreview:
    def __init__(
        self, sdk, ship, bank, silent, *, project_file=None, bank_file=None, language="english", stream_pairs=()
    ):
        self.bank = checked_name(bank)
        self.stock = project_file is not None
        self.language = language.encode("ascii")
        self.project_file = project_file if self.stock else ship / "audio.mprj"
        self.bank_file = bank_file if self.stock else ship / f"{self.bank}.mbnk"
        self.stream_pairs = (
            stream_pairs if self.stock else ((ship / f"{self.bank}_stream.mstr", ship / f"{self.bank}_english.mstr"),)
        )
        self.event_name = None
        self.preview_id = None
        self.handle = self.pause_token = None
        self.room = "dry"
        self.distance = 32
        self.pan = 0.0
        self.silent = silent
        self.stock_monitor = None
        self.stock_draining = False
        self.snapshot = None
        self.normalize_stock = False
        self.level_db = STOCK_LEVEL_DEFAULT_DB
        self.trim_db = 0
        self.event_peak = 0.0
        self.event_frames = 0
        self.event_duration = None
        self.driver = self.queue = None
        self.layer_gates = None
        self.mix_buses = {}
        self.bus_peaks = {}
        self.next_meter = 0
        self.capture_buffers = deque(maxlen=32)

        kernel = c.WinDLL("kernel32", winmode=0x800)
        kernel.SetErrorMode.argtypes = [U32]
        kernel.SetErrorMode(0x8003)
        miles_path = (sdk / "mileswin64.dll").resolve()
        self.miles_path = miles_path
        self.miles = c.WinDLL(str(miles_path), winmode=0x900)
        self.runtime = miles_runtime(self.miles, miles_path)
        self.api("SetStartupParameters", None, c.POINTER(U32))(c.byref(U32(1)))
        self.api("AsyncSetCallbacks", None, *([PTR] * 7))(*([None] * 7))
        if self.api("Startup", I32, PTR)(None) != 1:
            raise ValueError("Miles preview startup failed.")
        try:
            self.open_output(True)
            self.load_bank(sdk)
            if not getattr(self, "legacy", False):
                self.layer_gates = LayerGates(self.miles, self.driver, self.runtime)
                self.layer_gates.install()
            if not silent:
                self.stock_monitor = StockMonitor(StockMonitorOutput(self.channels, self.sample_rate))
                self.output_name = "Windows preview"
                self.configure_mix({"": 0})
        except Exception:
            self.close()
            raise

    def api(self, name, result, *args):
        function = library_function(self.miles, self.miles_path, "Miles" + name)
        function.restype, function.argtypes = result, args
        return function

    def open_output(self, silent):
        rate = U32(audio_profiles.bank_format()["mix_rate"])
        channels = U32(audio_profiles.bank_format()["authoring_channels"])
        if silent:
            factory = self.api("OutputGetNull", PTR)()
        else:
            default_output = self.api("OutputGetDefault", PTR, c.POINTER(U32), c.POINTER(U32))
            factory = default_output(c.byref(rate), c.byref(channels))
        if not factory or not channels.value or not rate.value:
            raise ValueError("No compatible Windows audio output is available for preview.")
        config = (U64 * 8)()
        config[0] = factory
        config[2] = rate.value << 32 | channels.value
        self.driver = self.api("DriverCreate", PTR, PTR)(config)
        if not self.driver:
            raise ValueError("Miles could not open the preview audio output.")
        self.master = self.api("DriverSetMasterVolume", None, PTR, F32)
        self.master(self.driver, 0)
        output = self.api("DriverGetOutput", PTR, PTR, U32)(self.driver, 0)
        name = self.api("OutputGetName", STR, PTR)(output) if output else None
        if not name or silent != (b"null" in name.lower()):
            raise ValueError("Miles created an unexpected preview audio output.")
        self.output_name = name.decode("ascii", "replace")
        self.service = self.api("ServiceDrivers", U32)
        self.output = output
        self.sample_rate = rate.value
        self.channels = channels.value
        self.loudness = LoudnessMeter(rate.value, self.channels) if self.channels in (1, 2) else None
        self.master_peaks = [0.0] * self.channels
        self.capture_callback = CAPTURE(self.capture_mix)
        self.set_capture = self.api("OutputSetCaptureFn", None, PTR, CAPTURE, PTR)

    def load_bank(self, sdk):
        bink_path = (sdk / "binkawin64.dll").resolve()
        bink_problem = "Stock bank preview requires a Bink Audio codec (binkawin64.dll) beside the Miles DLL."
        try:
            if bink_path.is_file():
                bink_decoder(bink_path)
        except ValueError as error:
            bink_problem, bink_path = str(error), None
        if bink_path is not None and bink_path.is_file():
            self.bink = c.WinDLL(str(bink_path), winmode=0x900)
            register = library_function(self.bink, bink_path, "MilesDriverRegisterBinkAudio", "Bink Audio codec")
            register.restype, register.argtypes = None, (PTR,)
            register(self.driver)
        elif self.stock:
            raise ValueError(bink_problem)
        self.api("EventSetStreamingCacheLimit", None, PTR, U64)(self.driver, 32 * 1024 * 1024)
        self.api("ServiceDriverStartup", None, PTR)(self.driver)

        def encode_path(path):
            return os.fsencode(path) if path is not None else None

        load_project = self.api("ProjectLoad", I32, PTR, STR, STR, STR)
        if load_project(self.driver, encode_path(self.project_file), self.language, b"audio") != 1:
            raise ValueError("Miles rejected the preview project.")
        project_status = self.api("ProjectGetStatus", I32, PTR)
        self.wait(lambda: project_status(self.driver), "project")
        base, *patches = self.stream_pairs
        bank = self.api("BankLoad", PTR, PTR, STR, STR, STR, STR)(
            self.driver, encode_path(self.bank_file), *map(encode_path, base), self.bank.encode("ascii")
        )
        if not bank:
            raise ValueError("Miles rejected the preview bank.")
        if patches:
            patch = self.api("BankPatch", I32, PTR, STR, STR)
            for index, paths in enumerate(patches, 1):
                if patch(bank, *map(encode_path, paths)) != 1:
                    raise ValueError(f"Miles rejected preview stream patch {index}.")
        bank_status = self.api("BankGetStatus", I32, PTR, c.POINTER(I32))
        patch_count = I32()
        self.wait(lambda: bank_status(bank, c.byref(patch_count)), "bank")
        if patch_count.value != len(patches):
            raise ValueError(f"Miles expected {patch_count.value} preview stream patches but received {len(patches)}.")
        self.api("EventInfoQueueEnable", None, PTR)(self.driver)
        self.enum_info = self.api("EventInfoQueueEnum", U32, PTR, c.POINTER(PTR))
        self.set_global = self.api("QueueControllerValue", U64, PTR, STR, F32)
        self.set_initial = self.api("QueueEventControllerValue", U64, PTR, STR, F32)
        self.set_live = self.api("QueueUpdateEventControllerValue", U64, PTR, U64, STR, F32)
        self.set_start_position = self.api("QueueEvent3DPosition", U64, PTR, F32, F32, F32)
        self.set_live_position = self.api("QueueUpdateEvent3DPosition", U64, PTR, U64, F32, F32, F32)
        self.queue = self.api("QueueCreate", PTR, PTR)(self.driver)
        if not self.queue:
            raise ValueError("Miles could not open the preview command queue.")
        self.events = EventQueue(self.miles, self.queue)
        self.miles_submit = self.api("QueueSubmit", U32, PTR)
        if self.stock:
            for name, value in stock_volume_defaults(self.project_file).items():
                encoded, number = controller(name, value)
                if not self.set_global(self.queue, encoded, number):
                    raise RuntimeError(f"Miles could not initialize the {name} audition volume.")
            self.submit()

    def wait(self, read, what):
        deadline = time.monotonic() + (20 if self.stock else 8)
        while time.monotonic() < deadline:
            self.service()
            value = read()
            if value == 1:
                return
            if value < 0:
                raise ValueError(f"Miles could not load the preview {what} (status {value}).")
            time.sleep(0.002)
        raise TimeoutError(f"Miles timed out loading the preview {what}.")

    def submit(self):
        deadline = time.monotonic() + 0.25
        while not self.miles_submit(self.queue):
            if time.monotonic() >= deadline:
                raise RuntimeError("The Miles preview command queue is unavailable.")
            self.service()
            time.sleep(0.002)

    def send_room(self, room):
        if not isinstance(room, str) or room not in ROOMS:
            raise ValueError("Choose dry, small_room, or large_room for the preview.")
        impulse, send = ROOMS[room]
        for name, value in ((b"ConvolutionPreset1P", impulse), (b"ConvolutionSend1P", send)):
            if not self.set_global(self.queue, name, value):
                raise RuntimeError("Miles could not update the preview room.")
        self.room = room

    def state(self, name, **details):
        if self.stock or self.stock_monitor:
            details.update(self.stock_render_progress())
        emit("state", state=name, event=self.event_name, room=self.room, **details)

    def stock_render_progress(self):
        if self.stock_monitor:
            sink = self.stock_monitor.sink
            played = round(sink.played_seconds() * self.sample_rate)
            rendered = sink.rendered_frames
            buffered_from = sink.history_start // sink.block_align
        else:
            played = rendered = self.event_frames
            buffered_from = 0
        return {
            "preview_id": self.preview_id,
            "played_frames": min(rendered, played),
            "rendered_frames": rendered,
            "sample_rate": self.sample_rate,
            "buffered_from": buffered_from,
            "peak": self.event_peak,
            "duration_seconds": self.event_duration,
            "signalled_frames": self.stock_monitor.signalled_frames if self.stock_monitor else None,
            "output_underruns": sink.underruns if self.stock_monitor else 0,
            "output_buffer_ms": (
                round(sink.start_bytes * 1000 / (sink.rate * sink.block_align)) if self.stock_monitor else 0
            ),
        }

    def set_level(self, db, *, live=True):
        if type(db) not in (int, float) or not STOCK_LEVEL_MIN_DB <= db <= STOCK_LEVEL_MAX_DB:
            raise ValueError(f"Preview level must be between {STOCK_LEVEL_MIN_DB} and {STOCK_LEVEL_MAX_DB} dB.")
        self.level_db = db
        if live and self.handle:
            self.apply_master_gain()

    def apply_master_gain(self):
        if self.stock_monitor:
            gain = 1.0
        elif self.stock:
            gain = 10 ** (min(STOCK_OUTPUT_MAX_DB, self.level_db + self.trim_db) / 20)
        else:
            gain = PREVIEW_GAIN * 10 ** (self.trim_db / 20)
        self.master(self.driver, 0 if self.silent else gain)

    def set_trim(self, db, *, live=True):
        if type(db) not in (int, float) or not MIN_PREVIEW_TRIM_DB <= db <= MAX_PREVIEW_TRIM_DB:
            raise ValueError(f"Preview trim must be between {MIN_PREVIEW_TRIM_DB} and {MAX_PREVIEW_TRIM_DB} dB.")
        self.trim_db = db
        if live and self.handle:
            self.apply_master_gain()

    def configure_mix(self, ids):
        if not isinstance(ids, dict) or ids.get("") != 0:
            raise ValueError("Invalid preview mixer bus layout.")
        project = PTR.from_address(self.driver + self.runtime["driver_project"]).value
        table = PTR.from_address(project + self.runtime["project_bus_rows"]).value if project else None
        count = U32.from_address(project + self.runtime["project_bus_count"]).value if project else 0
        if not table or not count:
            raise ValueError("The preview project has no active mixer buses.")
        if len(ids) > count + 1:
            raise ValueError("Meter bus layout exceeds the native project bus count.")
        want_peak = self.want_bus_peak = self.api("BusWantMaxSignalLevel", None, PTR)
        self.get_peak = self.api("BusGetMaxSignalLevel", F32, PTR)
        self.set_gain = self.api("BusSetVolumeLevel", None, PTR, F32)
        layout = {}
        for name, index in ids.items():
            if name:
                checked_name(name)
            if type(index) is not int or not 0 <= index < count:
                raise ValueError("A preview mixer bus is outside the compiled project.")
            handle = PTR.from_address(table + self.runtime["bus_row_size"] * index + self.runtime["bus_handle"]).value
            if not handle and not name.startswith('meter_bus_'):
                raise ValueError("A preview mixer bus is unavailable.")
            layout[name] = handle
            if name and handle:
                want_peak(handle)
        self.meter_bus_ids = {name: index for name, index in ids.items() if name.startswith('meter_bus_')}
        self.mix_buses = layout
        self.set_capture(self.output, self.capture_callback, None)

    def mix_gains(self, gains):
        if not isinstance(gains, dict):
            raise ValueError("Preview gains must map bus names to decibels.")
        for name, value in gains.items():
            if name not in self.mix_buses or not self.mix_buses[name]:
                continue
            upper = 12 if name else 0
            if type(value) not in (int, float) or not -96 <= value <= upper:
                raise ValueError(f"Preview gain must be between -96 and {upper} dB.")
            self.set_gain(self.mix_buses[name], 0 if value <= -94 else 10 ** (value / 20))

    def capture_mix(self, logical, buffer, blocks, _):
        if logical == self.output and buffer and 0 < blocks <= 128 and self.handle and not self.pause_token:
            self.capture_buffers.append((blocks * 64, c.string_at(buffer, blocks * 64 * self.channels * 4)))

    def reset_loudness(self):
        self.capture_buffers.clear()
        self.bus_peaks.clear()
        self.master_peaks = [0.0] * self.channels
        if self.loudness:
            self.loudness.reset()

    def publish_meter(self):
        if not self.mix_buses:
            return
        if self.stock and not (self.handle or self.capture_buffers or self.stock_draining):
            return
        if self.handle and not self.pause_token:
            # Some native buses allocate their processing handle only when used.
            # Resolve each subscribed stage independently; never substitute master.
            project = PTR.from_address(self.driver + self.runtime["driver_project"]).value
            table = PTR.from_address(project + self.runtime["project_bus_rows"]).value if project else None
            for name, index in getattr(self, 'meter_bus_ids', {}).items():
                handle = (
                    PTR.from_address(table + self.runtime["bus_row_size"] * index + self.runtime["bus_handle"]).value
                    if table
                    else None
                )
                if handle and handle != self.mix_buses.get(name):
                    self.want_bus_peak(handle)
                self.mix_buses[name] = handle
            for name, bus in self.mix_buses.items():
                if name:
                    if bus:
                        value = self.get_peak(bus)
                        self.bus_peaks[name] = (
                            max(self.bus_peaks.get(name) or 0, value) if math.isfinite(value) else None
                        )
                    else:
                        self.bus_peaks[name] = None
        else:
            self.bus_peaks.clear()
        while self.capture_buffers:
            frames, data = self.capture_buffers.popleft()
            self.event_frames += frames
            pcm = array("f")
            pcm.frombytes(data)
            planes = [pcm[index * frames : (index + 1) * frames] for index in range(self.channels)]
            if self.snapshot:
                self.snapshot.submit(planes, frames, 0, level_db=self.level_db, normalize=self.normalize_stock)
                continue
            if self.stock_monitor and self.handle and not self.pause_token:
                peaks, monitored = self.stock_monitor.submit(
                    planes, frames, self.trim_db, level_db=self.level_db, normalize=self.normalize_stock
                )
                if self.loudness:
                    self.loudness.push(array("f", (sample / 32768 for sample in monitored)))
            elif not self.stock_monitor:
                peaks = [max(map(abs, plane), default=0.0) for plane in planes]
                if self.loudness:
                    self.loudness.push(pcm, planar=True)
            else:
                continue
            self.accept_monitor_peaks(peaks)
        now = time.monotonic()
        if self.snapshot is None and now >= self.next_meter:
            self.next_meter = now + METER_INTERVAL
            progress = (
                {"event": self.event_name, **self.stock_render_progress()} if (self.stock or self.stock_monitor) else {}
            )
            if self.stock_monitor:
                progress["waveform"] = self.stock_monitor.take_waveform()
            emit(
                "meter",
                buses=self.bus_peaks,
                master=self.master_peaks,
                loudness=self.loudness.values() if self.loudness else {},
                **progress,
            )
            self.bus_peaks.clear()
            self.master_peaks = [0.0] * self.channels

    def accept_monitor_peaks(self, peaks):
        for index, peak in enumerate(peaks):
            if math.isfinite(peak):
                self.master_peaks[index] = max(self.master_peaks[index], peak)
                self.event_peak = max(self.event_peak, peak)

    def play(self, event, parameters, room, distance, *, preview_id=None):
        if self.stock:
            if (
                not isinstance(event, str)
                or not 1 <= len(event) <= 1024
                or not event.isascii()
                or not event.isprintable()
                or ":" in event
            ):
                raise ValueError("Choose one named event from the stock bank.")
        else:
            event = checked_event_name(event)
        name = f"/{self.bank}/{event}".encode("ascii")
        template = U64()
        if not self.api("EventResolveName", U32, PTR, STR, c.POINTER(U64))(self.driver, name, c.byref(template)):
            raise ValueError(f"The preview bank has no event named {event}.")
        if not isinstance(parameters, dict) or len(parameters) > 255:
            raise ValueError("Preview accepts up to 255 real-time parameters.")
        self.seek_parameters = dict(parameters)
        supplied = [controller(key, value) for key, value in parameters.items()]
        self.set_distance(distance, apply_live=False)
        self.stop(report=False)
        self.reset_loudness()
        self.event_peak = 0.0
        self.event_frames = 0
        if self.stock:
            duration = F32()
            get_details = self.api(
                "EventGetDetails",
                U32,
                PTR,
                c.POINTER(U64),
                c.POINTER(STR),
                c.POINTER(U32),
                c.POINTER(F32),
                c.POINTER(F32),
                PTR,
            )
            found = get_details(self.driver, c.byref(template), None, None, None, c.byref(duration), None)
            self.event_duration = (
                duration.value if found and math.isfinite(duration.value) and duration.value > 0 else None
            )
        if room is not None:
            self.send_room(room)
        self.api('QueueListener3DPosition', U64, PTR, U32, F32, F32, F32)(self.queue, 0, 0.0, 0.0, 0.0)
        self.api('QueueListener3DOrientation', U64, PTR, U32, F32, F32, F32, F32, F32, F32)(
            self.queue, 0, 0.0, 0.0, 1.0, 0.0, 1.0, 0.0
        )
        self.set_start_position(self.queue, *self.emitter_position())
        for key, value in supplied:
            if not self.set_initial(self.queue, key, value):
                raise RuntimeError("Miles could not enqueue an initial preview controller.")
        self.api("QueueEventInfoMask", U64, PTR, U32)(self.queue, 1)
        self.handle = self.events.play(
            (template.value & 0xFFFFFFFF, template.value >> 32) if self.stock else name.decode("ascii")
        )
        self.submit()
        self.event_name = event
        self.preview_id = preview_id
        self.apply_master_gain()
        self.state("playing")

    def seek_native_event(self, seconds):
        sink = self.stock_monitor.sink
        paused = sink.paused_by_user
        if not self.handle:
            if not self.event_name:
                return
            self.play(self.event_name, self.seek_parameters, None, self.distance, preview_id=self.preview_id)
        project = PTR.from_address(self.driver + self.runtime["driver_project"]).value
        if not project:
            raise RuntimeError("The Miles project is unavailable for seeking.")
        # Native authored-control processor of the running build (miles-runtime.json authored_control_seek).
        # The temporary bank context supplies only its string table at +0x80.
        target = c.create_string_buffer(f"{self.bank}/{self.event_name}".encode("ascii"))
        context = c.create_string_buffer(0x88)
        struct.pack_into("<Q", context, 0x80, c.addressof(target))
        record = c.create_string_buffer(struct.pack("<BBHIBBhIff", 2, 2, 6, 0, 0x40, 0, 0, 3, seconds * 1000.0, 0.0))
        filters = c.create_string_buffer(0x28)
        struct.pack_into("<Q", filters, 0, self.handle)
        struct.pack_into("<I", filters, 0x24, 1)
        native_seek = c.WINFUNCTYPE(None, PTR, PTR, PTR, PTR, U64)(
            self.miles._handle + self.runtime["authored_control_seek"]
        )
        native_seek(project, context, record, filters, 0)
        self.stock_monitor.reset()
        offset = round(seconds * sink.rate) * sink.block_align
        sink.history_start = sink.write_cursor = sink.position_origin = offset
        sink.paused_by_user = paused
        self.stock_draining = False
        self.reset_loudness()
        self.event_peak = 0.0
        self.event_frames = round(seconds * self.sample_rate)
        if paused and not self.pause_token:
            self.pause_token = self.events.pause(self.handle)
            self.submit()
        self.state("paused" if paused else "playing", seeked=True)

    def stop(self, report=True):
        if self.layer_gates:
            self.layer_gates.reset()
        self.snapshot = None
        if self.stock_monitor:
            self.stock_monitor.reset()
        self.stock_draining = False
        if self.handle:
            self.master(self.driver, 0)
            self.events.stop_now(self.handle)
            self.submit()
            self.handle = self.pause_token = None
        if report:
            self.state("stopped")

    def emitter_position(self):
        angle = self.pan * math.pi / 200.0
        return -math.sin(angle) * self.distance, 0.0, math.cos(angle) * self.distance

    def set_pan(self, value, *, apply_live=True):
        if type(value) not in (int, float) or not math.isfinite(value) or not -100 <= value <= 100:
            raise ValueError('3D pan must be between -100 (left) and 100 (right).')
        self.pan = float(value)
        if apply_live and self.handle:
            if not self.set_live_position(self.queue, self.handle, *self.emitter_position()):
                raise RuntimeError('Miles could not move the preview emitter.')
            self.submit()

    def set_distance(self, distance, *, apply_live=True):
        if type(distance) not in (int, float) or not 0 <= distance <= 1_000_000:
            raise ValueError("Enter a nonnegative preview distance in game units.")
        self.distance = distance
        if apply_live and self.handle:
            if not self.set_live_position(self.queue, self.handle, *self.emitter_position()):
                raise RuntimeError("Miles could not move the preview emitter.")
            self.submit()

    def configure_audio(self, values):
        values = checked_settings(values)
        if self.stock_monitor:
            self.stock_monitor.configure_audio(values)
        if self.snapshot:
            self.snapshot.configure_audio(values)

    def command(self, message):
        action = message.get("action")
        if action == "probe":
            self.probe_stock_event(message.get("event"))
        elif action == "snapshot":
            if not (self.stock and self.silent and self.mix_buses):
                raise ValueError("Snapshots require the stock Null Output worker.")
            self.set_normalization(message.get("normalize"), live=False)
            self.set_level(message.get("level_db"), live=False)
            self.play(message.get("event"), {}, None, 32, preview_id=message.get("preview_id"))
            self.snapshot = (
                WaveformSnapshot(self.sample_rate, self.channels)
                if message.get('waveform_only')
                else StockMonitor(SnapshotBuffer(self.sample_rate, self.channels), record_waveform=False)
            )
            self.master(self.driver, 1)
        elif action in ("play", "start"):
            self.set_pan(message.get("pan", 0), apply_live=False)
            if self.stock_monitor:
                self.stock_monitor.sink.set_pan(message.get("output_pan", 0))
            self.layer_gates.configure(message.get("audition_mix", []))
            if 'audio_settings' in message:
                self.configure_audio(message['audio_settings'])
            parameters = message.get("parameters", {})
            if not isinstance(parameters, dict):
                raise ValueError("Preview parameters must be an object.")
            if "value" in message:
                parameters = {**parameters, message.get("controller", "CodeValue"): message["value"]}
            if "level_db" in message:
                self.set_level(message["level_db"], live=False)
            if "trim_db" in message:
                self.set_trim(message["trim_db"], live=False)
            if "normalize" in message:
                self.set_normalization(message["normalize"], live=False)
            globals_ = message.get('global_parameters', {})
            if not isinstance(globals_, dict) or len(globals_) > 255:
                raise ValueError('Invalid project controller values.')
            for key, value in globals_.items():
                name, number = controller(key, value)
                if not self.set_global(self.queue, name, number):
                    raise RuntimeError('Miles could not enqueue a project controller.')
            if globals_:
                self.submit()
            self.play(
                message.get("event", message.get("name")),
                parameters,
                message.get("room", None if self.stock else self.room),
                message.get("distance", self.distance),
                preview_id=message.get("preview_id"),
            )
        elif action == 'audio_settings':
            self.configure_audio(message.get('settings'))
        elif action == "level":
            self.set_level(message.get("db"))
        elif action == "trim":
            self.set_trim(message.get("db"))
        elif action == "normalize":
            self.set_normalization(message.get("enabled"))
        elif action == "room":
            self.send_room(message.get("room"))
            self.submit()
            emit("room", room=self.room)
        elif action == "set":
            name, value = controller(message.get("controller", "CodeValue"), message.get("value"))
            scope = message.get("scope", "event")
            if scope == "global":
                accepted = self.set_global(self.queue, name, value)
            elif scope == "event":
                if not self.handle:
                    return
                accepted = self.set_live(self.queue, self.handle, name, value)
            else:
                raise ValueError("Choose event or global for the controller scope.")
            if not accepted:
                raise RuntimeError("Miles could not update the preview controller.")
            self.submit()
        elif action == "balance":
            if self.stock_monitor:
                self.stock_monitor.sink.set_pan(message.get("value", 0))
            elif not self.silent:
                raise ValueError("Stereo pan requires the monitored preview output.")
        elif action == "pan":
            self.set_pan(message.get("value"))
        elif action == "position":
            self.set_distance(message.get("distance"))
        elif action == "configure_mix":
            self.configure_mix(message.get("buses"))
        elif action == "audition_mix":
            self.layer_gates.configure(message.get("rows", []))
        elif action == "mix_gains":
            self.mix_gains(message.get("gains"))
        elif action == "reset_loudness":
            self.reset_loudness()
        elif action == "seek":
            seconds = message.get("seconds")
            if (
                self.stock_monitor
                and message.get("preview_id") == self.preview_id
                and type(seconds) in (float, int)
                and math.isfinite(seconds)
            ):
                sink = self.stock_monitor.sink
                seconds = max(0.0, seconds)
                if self.event_duration:
                    seconds = min(seconds, max(0.0, self.event_duration - 1 / self.sample_rate))
                low = sink.history_start / (sink.rate * sink.block_align)
                high = sink.rendered_frames / sink.rate
                if low <= seconds < high:
                    sink.seek(seconds)
                    self.stock_draining = sink.finished
                    self.state("paused" if sink.paused_by_user else "playing", seeked=True)
                else:
                    self.seek_native_event(seconds)
        elif action == "pause":
            if self.handle and not self.pause_token:
                self.pause_token = self.events.pause(self.handle)
                self.submit()
            if self.stock_monitor and (self.handle or self.stock_draining):
                self.stock_monitor.sink.pause()
            if self.pause_token or self.stock_draining:
                self.state("paused")
        elif action == "resume":
            if self.pause_token:
                self.events.resume(self.pause_token)
                self.submit()
                self.pause_token = None
                if self.stock_monitor:
                    self.stock_monitor.sink.resume()
                self.state("playing")
            elif self.stock_draining:
                self.stock_monitor.sink.resume()
                self.state("playing")
        elif action == "stop":
            self.stop()
        else:
            raise ValueError(f"Unknown Miles preview command: {action!r}")

    def probe_stock_event(self, event):
        if not (self.stock and self.silent):
            raise ValueError("Background audition checks require the stock Null Output worker.")
        self.play(event, {}, None, 32)
        # This worker has no Windows audio output. Unity gain lets the
        # capture distinguish an authored signal from the mixer noise floor.
        self.master(self.driver, 1)
        target_frames = self.sample_rate // 2
        deadline = time.monotonic() + 1.5
        try:
            while self.handle and self.event_frames < target_frames and self.event_peak < ANALYSIS_FLOOR:
                if time.monotonic() >= deadline:
                    break
                self.pump()
                time.sleep(0.00035)
            quiet = self.event_peak < ANALYSIS_FLOOR and (not self.handle or self.event_frames >= target_frames)
            emit("probe", event=event, quiet=quiet)
        finally:
            self.stop(report=False)

    def set_normalization(self, enabled, *, live=True):
        if type(enabled) is not bool:
            raise ValueError("Preview normalization requires a boolean setting.")
        changed = self.normalize_stock != enabled
        self.normalize_stock = enabled
        if changed and live and self.stock_monitor and self.handle:
            self.stock_monitor.source_peak = 0
            self.stock_monitor.signalled_frames = 0
            self.reset_loudness()
            self.event_peak = 0

    def pump(self):
        if self.layer_gates:
            self.layer_gates.apply()
            if getattr(self.layer_gates, "mapping_failed", False):
                self.layer_gates.mapping_failed = False
                emit(
                    "error",
                    preview_id=self.preview_id,
                    message="A native voice could not be mapped to its audition layer.",
                )
        sink = self.stock_monitor.sink if self.stock_monitor else None
        if sink:
            sink.refill()
        if not (sink and self.handle) or sink.can_render:
            self.service()
        self.publish_meter()
        record = PTR()
        while self.enum_info(self.driver, c.byref(record)):
            kind, words = struct.unpack("<HH", c.string_at(record, 4))
            if kind == 3 and words == 3:
                (retired,) = struct.unpack("<Q", c.string_at(record.value + 4, 8))
                if retired == self.handle:
                    self.handle = self.pause_token = None
                    if self.stock_monitor:
                        peaks, pcm = self.stock_monitor.finish()
                        self.accept_monitor_peaks(peaks)
                        if self.loudness and pcm:
                            self.loudness.push(array('f', (sample / 32768 for sample in pcm)))
                        sink.finish()
                        self.stock_draining = True
                    else:
                        self.state("stopped", complete=True)
        if self.snapshot:
            snapshot = self.snapshot
            rendered = snapshot.sink
            if rendered.overflowed:
                self.stop(report=False)
                emit("error", preview_id=self.preview_id, message="The event exceeds the bank preview cache.")
            elif not self.handle:
                snapshot.finish()
                self.stop(report=False)
                rendered.send(self.preview_id)
                emit("snapshot", preview_id=self.preview_id, channels=self.channels, sample_rate=self.sample_rate)
            elif isinstance(snapshot, WaveformSnapshot):
                now = time.monotonic()
                if now >= snapshot.next_progress:
                    snapshot.next_progress = now + 0.25
                    emit(
                        'snapshot_progress',
                        preview_id=self.preview_id,
                        rendered_frames=rendered.rendered_frames,
                        sample_rate=self.sample_rate,
                    )
            elif len(rendered.samples) >= SNAPSHOT_CHUNK_BYTES:
                rendered.send(self.preview_id)
        if self.stock_draining and sink.drained:
            self.stock_draining = False
            self.state("stopped", complete=True, waveform=self.stock_monitor.take_waveform())

    def close(self):
        if self.layer_gates:
            self.layer_gates.close()
            self.layer_gates = None
        if self.stock_monitor:
            self.stock_monitor.sink.close()
            self.stock_monitor = None
        if self.driver:
            self.master(self.driver, 0)
            if self.mix_buses:
                self.set_capture(self.output, CAPTURE(), None)
            if self.queue:
                self.api("QueueDestroy", None, PTR)(self.queue)
                self.queue = None
            self.api("DriverDestroy", None, PTR)(self.driver)
            self.driver = None
        self.api("Shutdown", None)()


def read_commands(messages):
    buffered = b""
    try:
        while chunk := os.read(sys.stdin.fileno(), LINE_LIMIT):
            buffered += chunk
            while b"\n" in buffered:
                line, buffered = buffered.split(b"\n", 1)
                messages.put(line if len(line) <= LINE_LIMIT else b"{}")
            if len(buffered) > LINE_LIMIT:
                messages.put(b"{}")
                return
        if buffered:
            messages.put(buffered)
    except OSError:
        pass
    finally:
        messages.put(None)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sdk", type=Path)
    parser.add_argument("ship", type=Path)
    parser.add_argument("bank")
    parser.add_argument(
        "--silent", action="store_true", help="Render to Miles Null Output and keep master gain at zero."
    )
    parser.add_argument("--project-file", type=Path)
    parser.add_argument("--bank-file", type=Path)
    parser.add_argument("--language", default="english")
    parser.add_argument("--stream-pair", nargs=2, action="append", default=[], metavar=("BASE", "LOCALIZED"))
    args = parser.parse_args()
    if any((args.project_file, args.bank_file, args.stream_pair)) and not all(
        (args.project_file, args.bank_file, args.stream_pair)
    ):
        parser.error("Provide the project, bank and at least one base stream pair together.")
    stream_pairs = tuple(tuple(Path(name).resolve() if name else None for name in pair) for pair in args.stream_pair)
    messages = Queue(maxsize=256)
    Thread(target=read_commands, args=(messages,), daemon=True).start()
    try:
        preview_class = NativePreview
        if args.project_file:
            from reaudition_tf2 import version

            if version(args.project_file) == 13:
                from reaudition_tf2_native import TitanfallPreview

                preview_class = TitanfallPreview
        preview = preview_class(
            args.sdk.resolve(),
            args.ship.resolve(),
            args.bank,
            args.silent,
            project_file=args.project_file,
            bank_file=args.bank_file,
            language=args.language,
            stream_pairs=stream_pairs,
        )
    except (OSError, RuntimeError, ValueError) as error:
        emit("error", message=str(error))
        return 1
    global _preview_messages
    _preview_messages = PreviewMessages()
    from reaudition_audio_scheduling import AudioThreadScheduling

    audio_scheduling = AudioThreadScheduling()
    try:
        emit(
            "ready",
            output=preview.output_name,
            rooms=list(ROOMS),
            sample_rate=preview.sample_rate,
            **({"level_db": preview.level_db} if preview.stock else {}),
        )
        while True:
            preview.pump()
            monitor_active = preview.snapshot or (
                preview.stock_monitor
                and preview.handle
                and not preview.pause_token
                and preview.stock_monitor.sink.can_render
            )
            try:
                line = messages.get_nowait() if monitor_active else messages.get(timeout=0.005)
            except Empty:
                if monitor_active:
                    # Null Output mixes in 64-frame quanta and needs service
                    # before each quantum to keep the Windows queue fed.
                    time.sleep(0.00035)
                continue
            if line is None:
                return 0
            message = None
            try:
                message = json.loads(line)
                if not isinstance(message, dict):
                    raise ValueError("Preview commands must be JSON objects.")
                if message.get("action") in ("close", "quit"):
                    return 0
                preview.command(message)
            except (ValueError, RuntimeError) as error:
                preview_id = message.get("preview_id", preview.preview_id) if isinstance(message, dict) else None
                emit("error", message=str(error), preview_id=preview_id)
    finally:
        try:
            preview.close()
        finally:
            audio_scheduling.close()
            _preview_messages.close()


if __name__ == "__main__":
    sys.exit(main())

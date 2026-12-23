"""Original Titanfall 2 Miles host; shares ReAudition's monitored transport."""

import ctypes as c
import os
import struct
from pathlib import Path
import miles_v40_preview_worker as host
from miles_v40_event_controls import EventQueue
from miles_s3_mod import bink_decoder, library_function
from reaudition_stock_context import stock_volume_defaults

P, S, U32, U64, F = host.PTR, host.STR, host.U32, host.U64, host.F32
CAPTURE = c.WINFUNCTYPE(None, P, P, P)


class TitanfallPreview(host.NativePreview):
    def __init__(self, *args, **kwargs):
        self.legacy = True
        super().__init__(*args, **kwargs)
        from reaudition_tf2_gates import TitanfallGates

        self.layer_gates = TitanfallGates(self.miles, self.driver, self.runtime)
        self.layer_gates.install()

    def open_output(self, silent):
        super().open_output(silent)
        self.capture_callback = CAPTURE(lambda logical, buffer, user: self.capture_mix(logical, buffer, 1, user))
        self.set_capture = self.api('OutputSetCaptureFn', None, P, CAPTURE, P)

    def api(self, name, result, *args):
        if name == 'EventGetDetails':
            native = super().api(
                name, U32, P, c.POINTER(U64), F, c.POINTER(S), c.POINTER(U32), c.POINTER(F), c.POINTER(F)
            )
            return lambda driver, event, title, flags, low, high, meta: native(
                driver, event, 0.0, title, flags, low, high
            )
        aliases = {
            'QueueUpdateEventControllerValue': 'QueueActiveEventControllerValue',
            'QueueUpdateEvent3DPosition': 'QueueActiveEvent3DPosition',
        }
        return super().api(aliases.get(name, name), result, *args)

    def load_bank(self, sdk):
        path = Path(sdk) / 'binkawin64.dll'
        bink_decoder(path)
        self.bink = c.WinDLL(str(path.resolve()), winmode=0x900)
        register = library_function(self.bink, path, 'MilesDriverRegisterBinkAudio', 'Bink Audio codec')
        register.argtypes = [P]
        register.restype = None
        register(self.driver)
        self.api('ServiceDriverStartup', None, P)(self.driver)
        encode = lambda p: os.fsencode(p) if p else None
        if (
            self.api('ProjectLoad', c.c_int32, P, S, S, S)(
                self.driver, encode(self.project_file), self.language, b'audio'
            )
            != 1
        ):
            raise ValueError('Titanfall 2 Miles rejected the project.')
        status = self.api('ProjectGetStatus', c.c_int32, P)
        self.wait(lambda: status(self.driver), 'project')
        base, *patches = self.stream_pairs
        self.native_bank = self.api('BankLoad', P, P, S, S, S, U32, S)(
            self.driver, encode(self.bank_file), encode(base[0]), encode(base[1]), 1, self.bank.encode('ascii')
        )
        if not self.native_bank:
            raise ValueError('Titanfall 2 Miles rejected the bank.')
        patch = self.api('BankPatch', c.c_int32, P, S, S)
        for pair in patches:
            if patch(self.native_bank, encode(pair[0]), encode(pair[1])) != 1:
                raise ValueError('Titanfall 2 Miles rejected a stream patch.')
        self.api('BankCommitPatches', None, P)(self.native_bank)
        status = self.api('BankGetStatus', c.c_int32, P)
        self.wait(lambda: status(self.native_bank), 'bank')
        self.api('EventInfoQueueEnable', None, P)(self.driver)
        self.enum_info = self.api('EventInfoQueueEnum', U32, P, c.POINTER(P))
        self.set_global = self.api('QueueControllerValue', U64, P, S, F)
        self.set_initial = self.api('QueueEventControllerValue', U64, P, S, F)
        self.set_live = self.api('QueueUpdateEventControllerValue', U64, P, U64, S, F)
        self.set_start_position = self.api('QueueEvent3DPosition', U64, P, F, F, F)
        self.set_live_position = self.api('QueueUpdateEvent3DPosition', U64, P, U64, F, F, F)
        self.queue = self.api('QueueCreate', P, P)(self.driver)
        if not self.queue:
            raise ValueError('Titanfall 2 Miles could not create the audition queue.')
        self.events = EventQueue(self.miles, self.queue)
        self.miles_submit = self.api('QueueSubmit', U32, P)
        for name, value in stock_volume_defaults(self.project_file).items():
            self.set_global(self.queue, name.encode('ascii'), value)
        self.submit()

    def send_room(self, room):
        if room == 'dry':
            self.room = 'dry'
            return
        raise ValueError('Titanfall 2 retains its native event and bus DSP; Apex room presets are not applied.')

    def close(self):
        host.CAPTURE = CAPTURE
        super().close()

    def seek_native_event(self, seconds):
        sink = self.stock_monitor.sink
        paused = sink.paused_by_user
        if not self.handle:
            self.play(self.event_name, self.seek_parameters, None, self.distance, preview_id=self.preview_id)
        core = P.from_address(self.driver + 0xC0).value
        target = c.create_string_buffer(f'{self.bank}/{self.event_name}'.encode('ascii'))
        context = c.create_string_buffer(0x78)
        struct.pack_into('<Q', context, 0x70, c.addressof(target))
        record = c.create_string_buffer(
            struct.pack('<BBBBIBBhIff', 2, 6, 2, 0, 0, 0x40, 0, 0, 3, seconds * 1000.0, 0.0)
        )
        filters = c.create_string_buffer(0x28)
        struct.pack_into('<Q', filters, 0, self.handle)
        struct.pack_into('<I', filters, 0x24, 1)
        seek = c.WINFUNCTYPE(None, P, P, P, P, U64)(self.miles._handle + self.runtime['authored_control_seek'])
        seek(core, context, record, filters, 0)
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
        self.state('paused' if paused else 'playing', seeked=True)

"""Titanfall 2 native Play-layer gates, independent of random source selection."""

import ctypes as c
import struct
from reaudition_layer_native import LayerGates

P = c.c_void_p
U32 = c.c_uint32
U64 = c.c_uint64
F = c.c_float
PLAY = c.WINFUNCTYPE(U64, P, P, P, c.c_uint8, P, U64, c.c_int32, P)


class TitanfallGates(LayerGates):
    def __init__(self, miles, driver, runtime):
        super().__init__(miles, driver, runtime)
        self.original = PLAY(miles._handle + runtime['layer_gate_function'])
        self.callback = PLAY(self.play)
        self.baselines = {}
        self.event_tables = {}

    def install(self):
        if self.installed:
            return
        call, function = self.runtime['layer_gate_call'], self.runtime['layer_gate_function']
        self.site = self.miles._handle + call
        self.saved = c.string_at(self.site, 5)
        expected = b'\xe8' + struct.pack('<i', function - (call + 5))
        if self.saved != expected:
            raise RuntimeError(
                'The Titanfall 2 Play call is not at the address miles-runtime.json gives for this build.'
            )
        base = self.miles._handle & ~0xFFFF
        for distance in range(0x10000, 0x70000000, 0x10000):
            for address in (base + distance, base - distance):
                if address < 0x10000:
                    continue
                self.stub = self.kernel.VirtualAlloc(address, 4096, 0x3000, 0x40)
                if self.stub:
                    break
            if self.stub:
                break
        if not self.stub:
            raise OSError('Could not allocate the Titanfall 2 layer audition bridge.')
        code = b'\xff\x25\0\0\0\0' + struct.pack('<Q', c.cast(self.callback, P).value)
        c.memmove(self.stub, code, len(code))
        self.patch(b'\xe8' + struct.pack('<i', self.stub - self.site - 5))
        self.installed = True

    def play(self, *args):
        result = self.original(*args)
        try:
            self.apply()
        except Exception:
            self.mapping_failed = True
        return result

    def reset(self):
        self.baselines.clear()

    def apply(self):
        if not self.rows and not self.baselines:
            return
        core = P.from_address(self.driver + 0xC0).value
        if not core:
            return
        voice = P.from_address(core + 0x9E8).value
        live = set()
        seen = set()
        while voice and voice not in seen:
            seen.add(voice)
            following = P.from_address(voice + 0xD0).value
            flags = U32.from_address(voice + 0x38).value
            bank = P.from_address(voice + 8).value
            record = P.from_address(voice + 0x10).value
            title = P.from_address(voice + 0x30).value
            if bank and record and title and not flags & 0x400:
                name = c.string_at(title).decode('ascii')
                directory = P.from_address(bank + 0x60).value
                strings = P.from_address(bank + 0x70).value
                if bank not in self.event_tables:
                    self.event_tables[bank] = {
                        c.string_at(strings + U32.from_address(directory + i * 8).value)
                        .decode('ascii'): U32.from_address(directory + i * 8 + 4)
                        .value
                        for i in range(U32.from_address(bank + 0xA8).value)
                    }
                event_offset = self.event_tables[bank].get(name)
                if event_offset is not None:
                    start = P.from_address(bank + 0x68).value + event_offset
                    key = [name, record - start, 0, 0, None]
                    lanes = P.from_address(voice).value
                    count = c.c_uint8.from_address(voice + 0x3C).value
                    event_id = U64.from_address(voice + 0x70).value
                    for j in range(count):
                        lane = lanes + 0x60 * j
                        descriptor = P.from_address(lane + 0x40).value
                        if not descriptor:
                            continue
                        source_bank = P.from_address(descriptor).value
                        source_name = c.string_at(
                            P.from_address(source_bank + 0x70).value + U32.from_address(descriptor + 0x10).value
                        ).decode('ascii')
                        identity = (voice, event_id, record, j, descriptor)
                        live.add(identity)
                        field = F.from_address(lane + 0x50)
                        original, previous = self.baselines.get(identity, (field.value, False))
                        if not previous or field.value != 0.0:
                            original = field.value
                        muted = not self.audible(key, source_name)
                        field.value = 0.0 if muted else original
                        if muted != previous:
                            dirty = U32.from_address(voice + 0x38)
                            dirty.value |= 4
                        self.baselines[identity] = (original, muted)
            voice = following
        self.baselines = {k: v for k, v in self.baselines.items() if k in live} if self.rows else {}

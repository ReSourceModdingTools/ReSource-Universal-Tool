"""Per-layer/source gates at the native voice input, before routes and effects."""

import ctypes as c
import math
import struct

P = c.c_void_p
U16 = c.c_uint16
U32 = c.c_uint32
U64 = c.c_uint64
F = c.c_float
ALLOC = c.WINFUNCTYPE(P, P, P, P, P, U32, P, P, c.c_uint8, F, U32, c.c_uint8, U64, F)


def layer_key(event, offset, group, layer, source=None):
    return [event, int(offset), int(group), int(layer), source]


class LayerGates:
    def __init__(self, miles, driver, runtime):
        # runtime: the running build's rows from formats/profiles/formats/miles-runtime.json.
        self.miles = miles
        self.driver = driver
        self.runtime = runtime
        self.rows = {}
        self.voices = {}
        self.installed = False
        self.original = ALLOC(miles._handle + runtime['layer_gate_function'])
        self.callback = ALLOC(self.allocate)
        self.kernel = c.WinDLL('kernel32', winmode=0x800)
        self.kernel.VirtualAlloc.argtypes = [P, c.c_size_t, U32, U32]
        self.kernel.VirtualAlloc.restype = P
        self.kernel.VirtualFree.argtypes = [P, c.c_size_t, U32]
        self.kernel.VirtualProtect.argtypes = [P, c.c_size_t, U32, c.POINTER(U32)]
        self.kernel.FlushInstructionCache.argtypes = [P, P, c.c_size_t]
        self.kernel.GetCurrentProcess.restype = P
        self.stub = None

    def install(self):
        if self.installed:
            return
        call, function = self.runtime['layer_gate_call'], self.runtime['layer_gate_function']
        self.site = self.miles._handle + call
        self.saved = c.string_at(self.site, 5)
        if self.saved != b'\xe8' + struct.pack('<i', function - (call + 5)):
            raise RuntimeError(
                'The Miles layer allocation call is not at the address miles-runtime.json gives for this build.'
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
            raise OSError('Could not allocate the native layer audition bridge.')
        # A near CALL reaches this absolute JMP without moving native instructions.
        code = b'\xff\x25\0\0\0\0' + struct.pack('<Q', c.cast(self.callback, P).value)
        c.memmove(self.stub, code, len(code))
        self.patch(b'\xe8' + struct.pack('<i', self.stub - self.site - 5))
        self.installed = True

    def patch(self, data):
        old = U32()
        if not self.kernel.VirtualProtect(self.site, 5, 0x40, c.byref(old)):
            raise OSError('Could not enable native layer audition controls.')
        c.memmove(self.site, data, 5)
        restored = U32()
        self.kernel.VirtualProtect(self.site, 5, old.value, c.byref(restored))
        self.kernel.FlushInstructionCache(self.kernel.GetCurrentProcess(), self.site, 5)

    def reset(self):
        self.voices.clear()

    def close(self):
        if self.installed:
            self.patch(self.saved)
            self.installed = False
        if self.stub:
            self.kernel.VirtualFree(self.stub, 0, 0x8000)
            self.stub = None
        self.voices.clear()

    def configure(self, rows):
        if not isinstance(rows, list) or len(rows) > 16384:
            raise ValueError('Invalid layer audition controls.')
        checked = {}
        for row in rows:
            key = row.get('key')
            mute = row.get('mute')
            solo = row.get('solo')
            if not isinstance(key, list) or len(key) not in (2, 5) or type(mute) is not bool or type(solo) is not bool:
                raise ValueError('Invalid layer/source mute or solo value.')
            if len(key) == 2:
                if key[0] != 'source' or not isinstance(key[1], str):
                    raise ValueError('Invalid source control.')
            elif (
                not isinstance(key[0], str)
                or not all(type(v) is int and v >= 0 for v in key[1:4])
                or key[4] is not None
                and not isinstance(key[4], str)
            ):
                raise ValueError('Invalid native layer identity.')
            checked[tuple(key)] = (mute, solo)
        self.rows = checked
        if checked:
            self.install()
        self.apply()

    def audible(self, key, source):
        if not self.rows:
            return True
        parent = tuple(key[:4]) + (None,)
        child = tuple(key[:4]) + (source,)
        global_source = ('source', source)
        layer_state = self.rows.get(parent, (False, False))
        source_state = self.rows.get(child, (False, False))
        global_state = self.rows.get(global_source, (False, False))
        if layer_state[0] or source_state[0] or global_state[0]:
            return False
        # Any soloed child admits its containing layer; source solo remains local
        # to its random container, without forcing a different random choice.
        layer_solos = {k[:4] for k, v in self.rows.items() if len(k) == 5 and v[1]}
        global_solos = {k[1] for k, v in self.rows.items() if len(k) == 2 and v[1]}
        if layer_solos and tuple(key[:4]) not in layer_solos:
            return False
        child_solos = {
            k[4] for k, v in self.rows.items() if len(k) == 5 and k[:4] == tuple(key[:4]) and k[4] is not None and v[1]
        }
        if child_solos and source not in child_solos:
            return False
        if global_solos and source not in global_solos:
            return False
        return True

    def identity(self, core, voice, group, source, layer):
        event_index = U16.from_address(voice + 0xB2).value
        metadata = P.from_address(core + self.runtime['core_event_rows']).value + event_index * 0x20
        count = U64.from_address(metadata).value
        streams = P.from_address(metadata + 8).value
        action = P.from_address(voice + 0x10).value
        for index in range(min(count, 4096)):
            stream = P.from_address(streams + 8 * index).value
            if not stream:
                continue
            start = stream + 12
            if not start <= action < start + 65536:
                continue
            cursor = start
            while cursor < action:
                flags = c.c_uint8.from_address(cursor).value
                if flags & 0x10:
                    break
                size = 4 if flags & 15 == 10 else U16.from_address(cursor + 2).value * 4
                if size < 4:
                    break
                cursor += size
            if cursor == action:
                name = c.string_at(P.from_address(stream).value).decode('ascii')
                slot = c.c_uint8.from_address(source + 0x13).value
                bank = P.from_address(P.from_address(core + self.runtime['core_banks']).value + 8 * slot).value
                reference = U32.from_address(source).value
                if reference & 0x80000000:
                    return None
                source_name = c.string_at(P.from_address(bank + 0x80).value + reference).decode('ascii')
                group_index = c.c_uint8.from_address(group + 0x44).value
                return layer_key(name, action - start, group_index, layer), source_name
        return None

    def allocate(self, core, voice, group, source, p5, p6, p7, layer, p9, p10, p11, p12, p13):
        result = self.original(core, voice, group, source, p5, p6, p7, layer, p9, p10, p11, p12, p13)
        if result:
            try:
                identity = self.identity(core, voice, group, source, layer)
                if identity:
                    key, name = identity
                    serial = U32.from_address(result + 0x3C).value
                    record = (
                        core,
                        U16.from_address(voice + 0xAE).value,
                        source,
                        serial,
                        key,
                        name,
                        F.from_address(result + 0x30).value,
                    )
                    self.voices[U16.from_address(result + 0x2E).value] = record
                    self.gate(result, record)
                elif self.rows:
                    self.mapping_failed = True
            except Exception:
                # Callback exceptions must never unwind into Miles.
                self.mapping_failed = True
        return result

    def gate(self, pointer, record):
        core, voice_index, source, serial, key, name, original = record
        voice = P.from_address(core + 0x720).value + voice_index * 0x190
        gain = original if self.audible(key, name) else 0.0
        value = F.from_address(pointer + 0x30)
        if value.value != gain:
            value.value = gain
            flags = U32.from_address(voice + 0x40)
            flags.value |= 0x10000000

    def apply(self):
        for index, record in list(self.voices.items()):
            pointer = P.from_address(record[0] + 0x750).value + index * 0xA0
            if (
                c.c_uint8.from_address(pointer + 0x51).value
                or P.from_address(pointer + 0x20).value != record[2]
                or U32.from_address(pointer + 0x3C).value != record[3]
            ):
                self.voices.pop(index, None)
                continue
            self.gate(pointer, record)

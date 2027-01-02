"""Copies of version 40 events for another bank.

An event may only start events of its own bank: MilesEventGetDetails reads a started event with the texts of the bank of
the first event (mileswin64 0x2f160), so in an event of another bank it finds no source and the game ends at its start.
A copy brings the records with their texts, curves, filters and states. Its recordings stay in the bank that has them,
so the copy names them with that bank: Miles looks a plain name up in the bank of the event only, and /bank/name in all
loaded banks (0x524b0).
"""

import mmap
import struct
from pathlib import Path

from bank_states import GROUP, GROUP_CURVES, LAYER_CURVES, fitted_play, layout_of, state_size
from miles_records import expand_event, u16, u32
from miles_v40_occlusion import NONE, expression, filter_chain, pack_expression, pack_filter_chain, text

PLAY, CHILD, INPUTS, SETTINGS = 0, 8, 11, 13
# Bit -> the field that holds a curve instead of a number.
# 0x400: the curve picks the voice class from a table in the record (0x42262).
PLAY_CURVES = {1: 0x3C, 4: 0x38, 32: 0x50, 64: 0x40, 128: 0x44, 512: 0x48, 0x400: 0x4C}


def _known(flags, fields, what):
    if unknown := flags & ~sum(fields):
        raise ValueError(f'{what} has the unknown setting {unknown:#x}')
    return flags


class EventCopies:
    """Copies events of 1 bank file. intern(text) -> reference; append(section, bytes, step) -> its place there."""

    def __init__(self, path, intern, expressions, chains, append):
        with open(path, 'rb') as file:
            self.data = mmap.mmap(file.fileno(), 0, access=mmap.ACCESS_READ)
        self.intern, self.expressions, self.chains, self.append = intern, expressions, chains, append
        self.bank, self.states = Path(path).stem, {}
        self.layout = layout_of(path)  # the plays of this bank are copied into a bank that is written as RUT writes them
        strings, directory = u32(self.data, 0x80), u32(self.data, 0x68)
        rows = struct.iter_unpack('<2I', self.data[directory : directory + 8 * u32(self.data, 0xB0)])
        self.rows = {text(self.data, strings + name).casefold(): at for name, at in rows}

    def text(self, ref):
        return text(self.data, u32(self.data, 0x80) + ref)

    def records(self, name):
        at = u32(self.data, 0x70) + self.rows[name.casefold()]
        size, packed = struct.unpack_from('<HH', self.data, at)
        raw = self.data[at + 4 : at + 4 + packed]
        if packed != size:
            raw = expand_event(raw, size)
        at = 0
        while at + 4 <= len(raw):
            length = 4 * u16(raw, at + 2)
            if length < 4 or at + length > len(raw):
                raise ValueError(f'{name}: a record of the event has a wrong length')
            yield bytearray(raw[at : at + length])
            at += length

    def _name(self, record, at):
        if (ref := u32(record, at)) != NONE:
            struct.pack_into('<I', record, at, self.intern(self.text(ref)))

    def _recording(self, record, at):
        if (ref := u32(record, at)) != NONE:
            names = self.text(ref).split(':')   # alternatives, tried in this order
            name = ':'.join(name if name.startswith('/') else f'/{self.bank}/{name}' for name in names)
            struct.pack_into('<I', record, at, self.intern(name))

    def _curve(self, record, at):
        if (ref := u32(record, at)) != NONE:
            value = expression(self.data, ref)
            struct.pack_into('<I', record, at, pack_expression(value, self.intern, self.expressions, self.append))

    def _curves(self, record, base, flags, fields):
        for bit, at in fields.items():
            if flags & bit:
                self._curve(record, base + at)

    def _state(self, record, at, words, next_state):
        """Pools that share a state in the bank share it in the copy too."""
        ref = u32(record, at)
        if ref not in self.states:
            self.states[ref] = next_state
            next_state += words
        struct.pack_into('<I', record, at, self.states[ref])
        return next_state

    def _play(self, play, next_state):
        if play[0x61] != 1:
            raise ValueError('it changes between groups of sounds')
        next_state = self._state(play, 0x64, state_size(), next_state)
        for at in (0x1C, 0x20, 0x24, 0x28, 0x68):
            self._curve(play, at)
        self._curves(play, 0, _known(u32(play, 0x7C), PLAY_CURVES, 'a sound'), PLAY_CURVES)
        self._name(play, 0x54)
        chain = filter_chain(self.data, u32(play, 0x30))
        struct.pack_into('<I', play, 0x30, pack_filter_chain(chain, self.intern, self.expressions, self.chains, self.append))
        group = 4 * u16(play, 0x72) + 4 * u16(play, 4 * u16(play, 0x7A))
        self._name(play, group)
        self._curves(play, group, _known(u16(play, group + 0x12), GROUP_CURVES, 'a group'), GROUP_CURVES)
        if play[group + 0x70] & 0x20:
            self._curve(play, group + 0x78)
        if u32(play, group + 0x2C) != NONE:
            raise ValueError('a group has an unknown reference')
        seen = set()
        for i in range(play[group + 4]):
            layer = 4 * u16(play, 0x74) + 4 * play[group + 6] + 0x20 * i
            self._curves(play, layer, _known(u16(play, layer + 4), LAYER_CURVES, 'a layer'), LAYER_CURVES)
            self._curve(play, layer + 0x18)
            if u32(play, layer) != NONE:
                first = 4 * u16(play, 0x76) + 4 * u32(play, layer)
                next_state = self._sources(play, first, first, seen, next_state)
        at = 4 * u16(play, 0x6E)
        for _ in range((play[6] & 15) + 1):
            bits = u16(play, at + 2)
            if bits & 0x8000:
                self._curve(play, at + 8)
            if bits & 0x1000:
                self._curve(play, at + 12)
            at += 16 + 8 * (bits & 0xFFF)
        return next_state

    def _sources(self, play, at, first, seen, next_state):
        if at in seen:
            return next_state
        seen.add(at)
        mode, count = play[at], u16(play, at + 2)
        if not mode & 7:
            self._recording(play, at + 4)
            return next_state
        if mode & 7 == 5:
            self._curve(play, at + 4)
        else:
            next_state = self._state(play, at + 8, state_size(mode & 7, count), next_state)
        table = at + (16 if mode & 0x80 else 12)
        for i in range(count):
            next_state = self._sources(play, first + 4 * u16(play, table + 2 * i), first, seen, next_state)
        return next_state

    def copy(self, name, local, next_state):
        """(records, events it starts, the next free state) of an event. local(event) -> the reference to its copy."""
        records, children = [], []
        for record in self.records(name):
            kind = record[0] & 15
            if kind == PLAY:
                try:
                    record = bytearray(fitted_play(record, self.layout, GROUP))
                    next_state = self._play(record, next_state)
                except ValueError as error:
                    raise ValueError(f'{name} cannot be copied: {error}') from error
            elif kind == CHILD:
                for at in range(12, 12 + 4 * record[4], 4):
                    child = self.text(u32(record, at)).rsplit('/', 1)[-1]
                    children.append(child)
                    struct.pack_into('<I', record, at, local(child))
            elif kind == INPUTS:
                for at in range(4, 4 + 4 * record[1], 4):
                    self._name(record, at)
            elif kind != SETTINGS:
                raise ValueError(f'{name} cannot be copied: it has an action of kind {kind}')
            records.append(bytes(record))
        return records, children, next_state

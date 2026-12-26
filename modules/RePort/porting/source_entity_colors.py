"""The colours that a source game gives its entities, read from its own client.

A material can multiply its emission by the colour of the entity: the visor of a Pilot does. Both games parse the same settings
(red, green, blue, intensity) and raise the product to the power of 2.2, but the intensity of a team is 8 in Titanfall 2 and 3 in
Season 3, so every such ported material glows 8.65 times too weak until the game has the settings of the source."""

import re
import struct

GROUP = re.compile(r'idcolor_\w+')
VALUE = re.compile(r'(?:[\d.]+ ){3}[\d.]+')
# A setting is registered with its default in r8 and its name in rdx, both by address relative to the instruction.
REGISTERED = re.compile(rb'\x4c\x8d\x05(.{4})\x48\x8d\x15(.{4})', re.S)


def setting_defaults(data):
    """{setting: default} of the settings that a client library registers."""
    pe = struct.unpack_from('<I', data, 60)[0]
    count, options = struct.unpack_from('<H', data, pe + 6)[0], struct.unpack_from('<H', data, pe + 20)[0]
    # virtual address, raw size, file offset
    sections = [struct.unpack_from('<III', data, pe + 24 + options + i * 40 + 12) for i in range(count)]

    def text(address):
        at = next((raw + address - start for start, size, raw in sections if start <= address < start + size), None)
        return None if at is None else data[at : data.find(b'\0', at)].decode('ascii', 'replace')

    found = {}
    for start, size, raw in sections:
        for match in REGISTERED.finditer(data, raw, raw + size):
            here = start + match.start() - raw
            default, name = (struct.unpack('<i', part)[0] for part in match.groups())
            if name := text(here + 14 + name):
                found.setdefault(name, text(here + 7 + default))
    return found


def entity_colors(client, game):
    """{setting: value} for the target game. client: the client library of the source, game: the program of the target."""
    target = game.read_bytes()
    colors = {name: value for name, value in setting_defaults(client.read_bytes()).items()
              if GROUP.fullmatch(name) and VALUE.fullmatch(value or '') and b'\0' + name.encode() + b'\0' in target}
    if not colors:
        raise ValueError(f'{client.name} and {game.name} share no entity colours')
    return dict(sorted(colors.items()))

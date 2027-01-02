# SPDX-License-Identifier: GPL-3.0-or-later
"""Materials for exported models.

A Blender material with the name of a game material uses the game's own. Any other one is made from the
images and values of its Principled BSDF node, on a plain skinned material of the installed game.
"""
import json
import os
import re
import shutil
import struct
import tempfile
from collections import namedtuple

import numpy as np

from . import game_rigs

INDEX = os.path.join(game_rigs.STORE, 'materials.json')
SKINNED = '_sknp'
COLOUR_PASS = '_colpass'
PASSES = re.compile(r'_(colpass|depth_shadow|depth_prepass|depth_vsm|depth_shadow_tight|depth_tight)$')
EMISSIVE_TINT = 372         # 3 floats in the constants of a Season 3 skinned material
BC4, BC5, BC7, BC7_SRGB = 80, 83, 98, 99
SLOTS = {str(slot) for slot in range(7)}     # the textures make() writes

Known = namedtuple('Known', 'name guid pack')


def colour_pass(name):
    return name.removesuffix(SKINNED) + COLOUR_PASS + SKINNED


class Library:
    def __init__(self, tool, folder, skipped=()):
        self.tool, self.folder = tool, folder
        self.names = {}
        stock = os.path.join(folder, 'paks').replace('\\', '/').lower()

        def order(path):
            # Packs that are always loaded come first, then mods, then packs of single levels.
            common = path.lower().startswith(stock)
            return (0 if common and os.path.basename(path).lower().startswith('common') else 2 if common else 1), path
        packs = game_rigs.assets(tool, folder, 'matl', INDEX, skipped)
        # The pack for template(): of those that are always loaded, the one with the most materials that fit.
        fitting = {}
        for path in sorted(packs, key=order):
            if order(path)[0] == 0:
                held = {name.lower().removesuffix('.rpak') for name, _ in packs[path][1]}
                fitting[path] = sum(name.endswith(SKINNED) and colour_pass(name) in held for name in held)
        self.plain_pack = max(fitting, key=fitting.get, default=None)
        if not self.plain_pack or not fitting[self.plain_pack]:
            self.plain_pack = None
        self.plain_stamp = packs[self.plain_pack][0] if self.plain_pack else None
        for path in sorted(packs, key=order):
            for name, guid in packs[path][1]:
                base = name.lower().replace('\\', '/').removesuffix('.rpak').removeprefix('material/')
                if base.endswith(SKINNED):
                    base = base.removesuffix(SKINNED)
                    if not PASSES.search(base):
                        self.names.setdefault(base.rsplit('/', 1)[-1], []).append(Known(base, guid, order(path)))

    def find(self, name):
        """The game's material for the name of a Blender material, or None."""
        wanted = re.sub(r'\.\d{3}$', '', name).replace('\\', '/').lower().strip('/')
        wanted = wanted.removesuffix('.rpak').removesuffix('.vmt').removeprefix('material/').removeprefix('materials/')
        wanted = wanted.removesuffix(SKINNED)
        path, _, tail = wanted.rpartition('/')
        for ending in ('', '_skn'):
            found = self.names.get(tail + ending, [])
            if found:
                same = [known for known in found if path and (known.name.endswith('/' + wanted + ending)
                                                              or known.name == wanted + ending)]
                return (same or found)[0]
        return None


# Textures

def to_linear(values):
    return np.where(values <= 0.04045, values / 12.92, ((np.maximum(values, 0) + 0.055) / 1.055) ** 2.4)


def to_srgb(values):
    values = np.clip(values, 0, 1)
    return np.where(values <= 0.0031308, values * 12.92, 1.055 * values ** (1 / 2.4) - 0.055)


def resized(pixels, width, height):
    """Bilinear, only used for sizes the game cannot take and for maps of different sizes."""
    if pixels.shape[:2] == (height, width):
        return pixels
    for axis, size in ((0, height), (1, width)):
        old = pixels.shape[axis]
        at = np.clip((np.arange(size) + 0.5) * old / size - 0.5, 0, old - 1)
        low = np.floor(at).astype(int)
        high = np.minimum(low + 1, old - 1)
        part = (at - low).reshape((-1, 1, 1) if axis == 0 else (1, -1, 1)).astype(np.float32)
        pixels = pixels.take(low, axis) * (1 - part) + pixels.take(high, axis) * part
    return pixels


def blocks(pixels):
    """(block, 16 pixels, channel); the smallest mips repeat their edge."""
    height, width, channels = pixels.shape
    pixels = np.pad(pixels, ((0, -height % 4), (0, -width % 4), (0, 0)), 'edge')
    height, width = pixels.shape[:2]
    return pixels.reshape(height // 4, 4, width // 4, 4, channels).swapaxes(1, 2).reshape(-1, 16, channels)


def encode_bc4(values):
    """values: (block, 16) in 0..1."""
    values = values * 255
    high = np.rint(values.max(1)).astype(np.uint8)
    low = np.rint(values.min(1)).astype(np.uint8)
    span = np.maximum(high.astype(np.float32) - low, 1)
    step = np.rint(np.clip((high[:, None] - values) / span[:, None], 0, 1) * 7).astype(np.uint64)
    # 0 = high end, 1 = low end, 2..7 = the steps between them.
    index = np.where(step == 0, 0, np.where(step == 7, 1, step + 1)).astype(np.uint64)
    index[high == low] = 0
    bits = high.astype(np.uint64) | low.astype(np.uint64) << np.uint64(8)
    for pixel in range(16):
        bits |= index[:, pixel] << np.uint64(16 + 3 * pixel)
    return bits.astype('<u8').view(np.uint8).reshape(-1, 8)


def encode_bc7(colors):
    """Mode 6 (1 line of 16 colours per block). colors: (block, 16, 3) in 0..1, opaque."""
    colors = colors.astype(np.float32) * 255
    middle = colors.mean(1, keepdims=True)
    spread = colors - middle
    matrix = np.einsum('bpi,bpj->bij', spread, spread)
    axis = np.ptp(colors, axis=1) + 1e-3
    for _ in range(6):
        axis = np.einsum('bij,bj->bi', matrix, axis) + axis * 1e-3
        axis /= np.maximum(np.linalg.norm(axis, axis=1, keepdims=True), 1e-20)
    along = np.einsum('bpi,bi->bp', spread, axis)
    ends = [np.clip(middle[:, 0] + axis * reach[:, None], 0, 255) for reach in (along.min(1), along.max(1))]
    # 7 bits and a shared low bit of 1, so that alpha is exactly 255.
    ends = [np.clip(np.rint((end - 1) / 2), 0, 127).astype(np.int32) for end in ends]
    first, last = [end * 2 + 1 for end in ends]
    line = (last - first).astype(np.float32)
    along = np.einsum('bpi,bi->bp', colors - first[:, None], line) / np.maximum((line * line).sum(1), 1)[:, None]
    weights = np.array([0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64], np.float32) / 64
    index = np.abs(np.clip(along, 0, 1)[:, :, None] - weights).argmin(2)
    # The first index is stored without its high bit, so it has to lie in the first half.
    swap = index[:, 0] > 7
    index[swap] = 15 - index[swap]
    first, last = np.where(swap[:, None], ends[1], ends[0]), np.where(swap[:, None], ends[0], ends[1])
    low = np.full(len(colors), 1 << 6, np.uint64)
    for channel in range(3):
        low |= first[:, channel].astype(np.uint64) << np.uint64(7 + 14 * channel)
        low |= last[:, channel].astype(np.uint64) << np.uint64(14 + 14 * channel)
    low |= np.uint64(127) << np.uint64(49) | np.uint64(127) << np.uint64(56) | np.uint64(1) << np.uint64(63)
    high = np.ones(len(colors), np.uint64) | index[:, 0].astype(np.uint64) << np.uint64(1)
    for pixel in range(1, 16):
        high |= index[:, pixel].astype(np.uint64) << np.uint64(4 * pixel)
    return np.stack([low, high], 1).astype('<u8').view(np.uint8).reshape(-1, 16)


def encode(pixels, form):
    result = []
    split = blocks(pixels)
    for start in range(0, len(split), 1 << 17):
        part = split[start:start + (1 << 17)]
        if form == BC4:
            result.append(encode_bc4(part[:, :, 0]))
        elif form == BC5:
            result.append(np.concatenate([encode_bc4(part[:, :, 0]), encode_bc4(part[:, :, 1])], 1))
        else:
            result.append(encode_bc7(part[:, :, :3]))
    return np.concatenate(result).tobytes()


def halved(pixels, width, height):
    if pixels.shape[0] > height:
        pixels = (pixels[0::2] + pixels[1::2]) / 2
    if pixels.shape[1] > width:
        pixels = (pixels[:, 0::2] + pixels[:, 1::2]) / 2
    return pixels


def write_dds(path, pixels, form):
    """pixels: (height, width, channels), top row first, sizes in powers of 2. Colours are linear for sRGB."""
    height, width = pixels.shape[:2]
    data, count = [], max(width, height).bit_length()
    level = pixels.astype(np.float32)
    for mip in range(count):
        level = halved(level, max(1, width >> mip), max(1, height >> mip))
        if form == BC5:
            # Averaged directions get shorter; bring them back to length 1.
            slope = level * 2 - 1
            length = np.sqrt((slope ** 2).sum(2, keepdims=True))
            level = np.where(length > 0, slope / np.maximum(length, 1e-6), slope) / 2 + 0.5
        shown = to_srgb(level) if form == BC7_SRGB else np.clip(level, 0, 1)
        data.append(encode(shown[:, :, :2] if form == BC5 else shown, form))
    header = struct.pack('<4s7I44x', b'DDS ', 124, 0xA1007, height, width, len(data[0]), 1, count)
    header += struct.pack('<2I4s5I', 32, 4, b'DX10', 0, 0, 0, 0, 0) + struct.pack('<5I', 0x401008, 0, 0, 0, 0)
    header += struct.pack('<5I', form, 3, 0, 1, 0)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as stream:
        stream.write(header + b''.join(data))


# Blender materials

def image_behind(socket, seen=None):
    """(image, was the way there direct) of the first image that feeds a socket. The image file can be missing."""
    seen = set() if seen is None else seen
    if not socket.is_linked:
        return None, True
    node = socket.links[0].from_node
    if node in seen:
        return None, False
    seen.add(node)
    if node.type == 'TEX_IMAGE':
        return node.image, node.image is not None
    if node.type == 'NORMAL_MAP':
        return image_behind(node.inputs['Color'], seen)
    if node.type == 'REROUTE':
        return image_behind(node.inputs[0], seen)
    for source in node.inputs:
        image, _ = image_behind(source, seen)
        if image:
            return image, False
    return None, False


def read_image(image, color):
    """(height, width, 3), top row first; colours as linear light."""
    width, height = image.size
    pixels = np.empty(width * height * image.channels, np.float32)
    image.pixels.foreach_get(pixels)
    pixels = pixels.reshape(height, width, image.channels)[::-1]
    pixels = pixels[:, :, :3] if image.channels >= 3 else np.repeat(pixels[:, :, :1], 3, 2)
    if color and not image.is_float and image.colorspace_settings.name != 'Non-Color':
        pixels = to_linear(pixels)
    return pixels


class Look:
    """The maps of a Blender material, and what could not be taken over as shown."""

    def __init__(self, material):
        self.approximate, self.missing = [], []
        node = None
        if material is not None and material.node_tree:
            node = next((node for node in material.node_tree.nodes if node.type == 'BSDF_PRINCIPLED'), None)
        self.node = node
        base = self.map('Base Color', True)
        if base is None:
            color = (0.5, 0.5, 0.5) if material is None else material.diffuse_color[:3]
            base = np.full((4, 4, 3), color, np.float32)
        rough, metal = self.map('Roughness', False), self.map('Metallic', False)
        rough = np.full((4, 4, 3), 0.5, np.float32) if rough is None else rough
        metal = np.zeros((4, 4, 3), np.float32) if metal is None else metal
        self.gloss = 1 - rough[:, :, :1]
        if metal.max() > 0:
            height, width = max(base.shape[0], metal.shape[0]), max(base.shape[1], metal.shape[1])
            base, metal = resized(base, width, height), resized(metal, width, height)
        self.albedo = base * (1 - metal) if metal.max() > 0 else base
        self.specular = 0.04 * (1 - metal) + base * metal if metal.max() > 0 else np.full((4, 4, 3), 0.04, np.float32)
        self.normal = self.map('Normal', False)
        if self.normal is None:
            self.normal = np.full((4, 4, 3), (0.5, 0.5, 1), np.float32)
        else:
            self.normal = self.normal.copy()
            if self.green_up(node):
                self.normal[:, :, 1] = 1 - self.normal[:, :, 1]     # the game's green points down
            # Respawn's normal maps have 2 channels; blue is always what is left of the length 1.
            slope = self.normal[:, :, :2] * 2 - 1
            self.normal[:, :, 2] = np.sqrt(np.maximum(1 - (slope ** 2).sum(2), 0)) / 2 + 0.5
        self.strength = float(node.inputs['Emission Strength'].default_value) if node else 0.0
        glow = self.map('Emission Color', True) if self.strength > 0 else None
        self.emissive = np.zeros((4, 4, 3), np.float32) if glow is None else glow

    @staticmethod
    def green_up(node):
        links = node.inputs['Normal'].links
        return not links or getattr(links[0].from_node, 'convention', 'OPENGL') != 'DIRECTX'

    def map(self, name, color):
        if self.node is None:
            return None
        socket = self.node.inputs[name]
        image, direct = image_behind(socket)
        if not direct:
            self.approximate.append(name)
        if image and image.size[0]:
            return read_image(image, color)
        if image:
            self.missing.append(image.name)
        if name == 'Normal' or socket.is_linked:
            return None
        value = socket.default_value
        value = value[:3] if hasattr(value, '__len__') else (value, value, value)
        return np.full((4, 4, 3), tuple(value), np.float32)


def plain_form(stem):
    """What a skinned material draws with: (state, constants), or None when it is not one make() can fill."""
    try:
        with open(stem + '.json', encoding='utf-8') as stream:
            data = json.load(stream)
        with open(stem + '.uber', 'rb') as stream:
            constants = stream.read()
    except (OSError, ValueError):
        return None
    if set(data['$textures']) != SLOTS or not int(data['$colpassMaterial'], 16):
        return None
    if len(constants) < EMISSIVE_TINT + 12:
        return None
    # Its names, textures, size and surface are replaced, and so is its glow.
    own = {'name', 'width', 'height', 'surfaceProp', 'surfaceProp2', 'nativeHeaderHex', 'headerBytes'}
    state = {key: value for key, value in data.items() if key not in own and not key.startswith('$')}
    return json.dumps(state, sort_keys=True), constants[:EMISSIVE_TINT] + constants[EMISSIVE_TINT + 12:]


def template(library):
    """The plain skinned material of the game: (json, constants) for itself and its colour pass.

    Plain is the form that most skinned materials of the game share: first the same shader and states, then the same
    constants. It is kept with the pack it was read from.
    """
    pack = library.plain_pack
    if not pack:
        raise game_rigs.GameError('This game has no skinned material with a colour pass in the packs it always loads')
    place = os.path.join(game_rigs.STORE, 'material-template')
    source = {'pack': pack, 'stamp': library.plain_stamp}
    stems = os.path.join(place, 'plain'), os.path.join(place, 'colpass')
    if game_rigs.load(os.path.join(place, 'source.json'), {}) != source:
        shutil.rmtree(place, ignore_errors=True)
        with tempfile.TemporaryDirectory(prefix='resource_template_') as temporary:
            output = os.path.join(temporary, 'out')
            game_rigs.run(library.tool, 'export', pack, '--type', 'matl', '--match', '*' + SKINNED + '.rpak',
                          '--no-auto-dependencies', '--out', output)
            forms = {}
            for root, _, files in os.walk(output):
                for file in files:
                    stem = os.path.join(root, file).removesuffix('.json')
                    if not file.lower().endswith(SKINNED + '.json') or not os.path.isfile(colour_pass(stem) + '.uber'):
                        continue
                    form = plain_form(stem)
                    if form:
                        forms.setdefault(form[0], {}).setdefault(form[1], []).append(stem)
            if not forms:
                raise game_rigs.GameError(f'No plain skinned material could be read from {os.path.basename(pack)}')

            def count(states):
                return sum(map(len, states.values()))
            state = min(forms, key=lambda key: (-count(forms[key]), key))
            alike = min(forms[state].values(), key=lambda found: (-len(found), min(found)))
            chosen = min(alike)
            os.makedirs(place, exist_ok=True)
            for origin, target in zip((chosen, colour_pass(chosen)), stems):
                for ending in ('.json', '.uber'):
                    shutil.copyfile(origin + ending, target + ending)
        game_rigs.save(os.path.join(place, 'source.json'), source)
    result = []
    for name in stems:
        try:
            with open(name + '.json', encoding='utf-8') as stream:
                data = json.load(stream)
            with open(name + '.uber', 'rb') as stream:
                result.append((data, stream.read()))
        except (OSError, ValueError) as error:
            raise game_rigs.GameError(f'The plain material of {os.path.basename(pack)} could not be read') from error
    return result


def power_of_two(size):
    return 1 << max(2, (size - 1).bit_length())


def make(material, name, assets, library):
    """Writes a new material under assets. name: models/blender/mod/material. Returns its Look."""
    look = Look(material)
    maps = (('col', look.albedo, BC7_SRGB), ('nml', look.normal, BC5), ('gls', look.gloss, BC4),
            ('spc', look.specular, BC7_SRGB), ('ilm', look.emissive, BC7_SRGB),
            ('ao', np.ones((4, 4, 1), np.float32), BC4), ('cav', np.ones((4, 4, 1), np.float32), BC4))
    slots, largest = {}, [4, 4]
    for slot, (ending, pixels, form) in enumerate(maps):
        width, height = power_of_two(pixels.shape[1]), power_of_two(pixels.shape[0])
        largest = [max(largest[0], width), max(largest[1], height)]
        texture = f'texture/{name}_{ending}'
        write_dds(os.path.join(assets, *texture.split('/')) + '.dds', resized(pixels, width, height), form)
        slots[str(slot)] = texture + '.rpak'
    passes = f'{name}_colpass'
    for (data, constants), title in zip(template(library), (name, passes)):
        data = {key: value for key, value in data.items() if key not in ('nativeHeaderHex', 'headerBytes')}
        data.update({'name': title, 'width': largest[0], 'height': largest[1], 'surfaceProp': 'default', '$textures': slots})
        if title == name:
            data['$colpassMaterial'] = f'material/{passes}{SKINNED}.rpak'
        constants = bytearray(constants)
        struct.pack_into('<3f', constants, EMISSIVE_TINT, *[look.strength] * 3)
        path = os.path.join(assets, 'material', *title.split('/')) + SKINNED
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path + '.json', 'w', encoding='utf-8', newline='\n') as stream:
            json.dump(data, stream)
        with open(path + '.uber', 'wb') as stream:
            stream.write(constants)
    return look

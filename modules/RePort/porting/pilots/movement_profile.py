"""Titanfall 2 pilot movement as Season 3 player settings, read from the user's own Titanfall 2.

Order of values: defaults in server.dll, then pilot_base.set, then the files based on it. Season 3 field names decide what
is taken; a Titanfall 2 value without a Season 3 field is returned in "missing".
"""

from pathlib import Path
import re
import struct

import weapon_config

SETS = 'scripts/players/mp/'
POSES = ('stand', 'crouch', 'dead', 'observe')
NUMBER = re.compile(r'[+-]?(?:\d+(?:\.\d*)?|\.\d+)')
WORDS = {'wallrunadstype': {'none': 0, 'wallhang': 1, 'ads': 2}, 'armortype': {'normal': 0}}

# Field families that make up movement. The rest of a class (health, models, camera effects) stays as it is in Season 3.
FAMILIES = re.compile(
    r'^(?:air|automantle|boost|climb|crouch|dash|dodge|doublejump|glide|grapple|gravity|hover|jetpack|jump|landslowdown|'
    r'localgravity|mantle|mountzipline|physics|player_slide|pushback|slide|slip|speedscale|sprint|stepheight|'
    r'superjump|usezipline|verticalgain|wallrun|zipline|impactspeed|damageimpulse|viewkickfall|cockpitsway|'
    r'viewmodelduckoffset|fov$|viewmodelfov$|chasecam|fx_jetwash_|fx_hover_)', re.I)
SOUNDS = re.compile(r'^sound_(?:superjump$|jumpjet_|jetwash_|hover_|wallrun(?:impact|slip))', re.I)
# Season 3 plays these from the view of the pilot and from outside; Titanfall 2 has 1 name.
SPLIT_SOUNDS = {'sound_crouchtostand': 'sound_crouchtostand_{}', 'sound_standtocrouch': 'sound_standtocrouch_{}', 'sound_wallrunimpact': 'sound_wallrunimpact_{}'}

# Server console variables in Titanfall 2, class fields in Season 3.
FORMER_CONVARS = {
    'wallrunGravityRampUpTime': 1, 'wallrunAllowedWallDistance': 13, 'wallrunAllowedWallDistanceWallHang': 18,
    'wallrunSameWallHeight': 0, 'wallrunUpWallBoost': 250, 'player_slideBoostCooldown': 2,
}
# Season 3 limits that Titanfall 2 does not have; these values switch them off.
WITHOUT_LIMITS = {
    'antiMultiJumpHeightFrac': 1, 'verticalGainCutoff_doubleJump': -1, 'verticalGainCutoff_wallrun': 12100,
    'canJumpWhileCrouched': False,
}
# Season 3 fields for a sound that Titanfall 2 does not play by name.
NEW_SOUNDS = {'sound_wallrunFall_1p': 'Jumpjet_Wallrun_Fall_1P', 'sound_wallrunFall_3p': 'Jumpjet_Wallrun_Fall_3P'}


def extract_sets(tools, source):
    """Reader for the .set files of the user's Titanfall 2: read(name, folder) -> text. read.names are their names."""
    rows = {}
    for package in source.archives():
        if package.is_dir() or any(p in package.name for p in source.data.get('shared_archives', ())):
            for r in tools.list([package], '--match', SETS):
                rows.setdefault(r['name'].replace('\\', '/').casefold(), (package, r['name']))
    kept = {}

    def read(name, folder):
        key = SETS + name.casefold()
        if key not in rows:
            raise ValueError(f'{name} is not in the {source.data["label"]} files that RUT was given')
        if key not in kept:
            kept[key] = tools.extract(*rows[key], Path(folder)).read_text(encoding='utf-8-sig')
        return kept[key]

    read.names = sorted(key.removeprefix(SETS) for key in rows)
    return read


def _values(nodes):
    return {n.key.value.lower(): _values(n.children) if n.value is None else n.value.value for n in nodes}


def lineage(read, name):
    """The settings blocks of a class, the oldest base first."""
    chain = []
    while name:
        text = read(name)
        base = re.search(r'^\s*#base\s+"([^"\r\n]+)"', text, re.M)
        text = re.sub(r'^\s*#base\s+[^\r\n]+', '', text, flags=re.M)
        chain.insert(0, (name, next(iter(_values(weapon_config.parse_keyvalues(text).nodes).values()))))
        name = base and base[1]
    return chain


def merged(chain, block):
    out = {}
    for _, layer in chain:
        out.update({k: v for k, v in layer.get(block, {}).items() if isinstance(v, str)})
    return out


class Image:
    """The settings tables of server.dll: rows of name, default and help pointers, type and field offset."""

    ROW = struct.Struct('<QQQII16x')

    def __init__(self, path):
        self.data = Path(path).read_bytes()
        pe = struct.unpack_from('<I', self.data, 60)[0]
        count, options = struct.unpack_from('<H', self.data, pe + 6)[0], struct.unpack_from('<H', self.data, pe + 20)[0]
        self.base = struct.unpack_from('<Q', self.data, pe + 48)[0]
        # virtual address, raw size, file offset
        self.sections = [struct.unpack_from('<III', self.data, pe + 24 + options + i * 40 + 12) for i in range(count)]

    def _offset(self, address):
        at = address - self.base
        return next((raw + at - start for start, size, raw in self.sections if start <= at < start + size), None)

    def _address(self, offset):
        return next((self.base + start + offset - raw for start, size, raw in self.sections if raw <= offset < raw + size), None)

    def _text(self, pointer):
        at = self._offset(pointer) if pointer else None
        return None if at is None else self.data[at : self.data.find(b'\0', at)].decode('ascii', 'replace')

    def _row(self, offset):
        if offset < 0 or offset + self.ROW.size > len(self.data):
            return None
        name, default, _, kind, _ = self.ROW.unpack_from(self.data, offset)
        key = self._text(name)
        if not key or kind > 0xFFFF or not re.fullmatch(r'[A-Za-z]\w*(?:\[\d+\])?', key):
            return None
        return key.lower(), kind, self._text(default)

    def table(self, names):
        """{field: default} of the table that holds the most of these names. Only plain numbers count as defaults."""
        return {name: default for name, kind, default in self.rows(names) if kind in (1, 4) and default and NUMBER.fullmatch(default)}

    def rows(self, names):
        """[(field, kind, default)] of the table that holds the most of these names."""
        best, seen = [], set()
        for name in names:
            if name.lower() in seen:
                continue
            at = -1
            while (at := self.data.find(b'\0' + name.encode() + b'\0', at + 1)) >= 0:
                pointer = struct.pack('<Q', self._address(at + 1) or 0)
                spot = -1
                while (spot := self.data.find(pointer, spot + 1)) >= 0:
                    if not self._row(spot):
                        continue
                    first = spot
                    while self._row(first - self.ROW.size):
                        first -= self.ROW.size
                    rows = []
                    while row := self._row(first + len(rows) * self.ROW.size):
                        rows.append(row)
                    hits = {r[0] for r in rows}
                    if sum(n.lower() in hits for n in names) > sum(n.lower() in {r[0] for r in best} for n in names):
                        best = rows
                        seen = hits
        return best


def native_defaults(server, fields):
    """Defaults of the class fields and of the pose fields."""
    image = Image(server)
    poses = next(f for f in fields if f['name'] == 'poseSettings')['value'][0]
    return image.table([f['name'] for f in fields]), image.table([f['name'] for f in poses])


def convert(value, kind, name):
    value = WORDS.get(name.lower(), {}).get(value.lower(), value) if isinstance(value, str) else value
    if kind == 'bool':
        return value if isinstance(value, bool) else {'true': True, 'false': False}.get(str(value).lower()) if str(value).lower() in ('true', 'false') else bool(float(value))
    if kind == 'float3':
        return [float(v) for v in str(value).split()]
    return int(float(value)) if kind == 'int32' else float(value) if kind == 'float' else str(value)


def convertible(value, kind, name):
    if kind == 'float3':
        return len(value.split()) == 3 and all(map(NUMBER.fullmatch, value.split()))
    if kind in ('string', 'asset_path', 'string7'):
        return True
    return bool(NUMBER.fullmatch(value) or value.lower() in ('true', 'false') or value.lower() in WORDS.get(name.lower(), {}))


def split_sounds(source, own):
    """The fields of a class with the sounds that Season 3 has 2 fields for under both of them."""
    return {**source, **{new.format(view): source[old] for old, new in SPLIT_SOUNDS.items() for view in ('1p', '3p')
                         if old in source and new.format(view) in own}}


def profile(fields, chain, native):
    """({field: value}, {field: value} for each pose, names without a Season 3 field) for 1 class."""
    defaults, pose_defaults = native
    own = {f['name'].lower(): f for f in fields}
    source = split_sounds({**defaults, **merged(chain, 'global')}, own)
    values, missing = {}, sorted(k for k in source if FAMILIES.match(k) and k not in own)
    for key, field in own.items():
        if key in source and (FAMILIES.match(key) or SOUNDS.match(key)) and convertible(source[key], field['type'], key):
            values[field['name']] = convert(source[key], field['type'], key)
    fixed = {**FORMER_CONVARS, **WITHOUT_LIMITS, **NEW_SOUNDS}
    values.update({own[k.lower()]['name']: convert(v, own[k.lower()]['type'], k) for k, v in fixed.items() if k.lower() in own})
    poses = []
    for index, pose in enumerate(POSES):
        there = {**pose_defaults, **merged(chain, pose)}
        rows = own['posesettings']['value'][index]
        poses.append({f['name']: convert(there[f['name'].lower()], f['type'], f['name']) for f in rows
                      if f['name'].lower() in there and convertible(there[f['name'].lower()], f['type'], f['name'])})
    return values, poses, missing

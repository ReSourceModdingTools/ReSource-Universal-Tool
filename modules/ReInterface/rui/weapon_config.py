"""Transfer authored weapon KeyValues while preserving RUI Args and mod switches."""

from dataclasses import dataclass, field
import re
from typing import Mapping


@dataclass
class Token:
    value: str
    start: int
    end: int
    quoted: bool = False


@dataclass
class Node:
    key: Token
    value: Token | None = None
    children: list["Node"] = field(default_factory=list)
    close: int | None = None


@dataclass
class WeaponConfig:
    text: str
    nodes: list[Node]

    @property
    def weapon(self):
        found = [n for n in self.nodes if n.key.value.casefold() == "weapondata"]
        if len(found) != 1 or found[0].close is None:
            raise ValueError("Expected one WeaponData block.")
        return found[0]


def _tokens(text):
    offset = 0
    while offset < len(text):
        if text[offset].isspace() or text[offset] == "\ufeff":
            offset += 1
            continue
        if text.startswith("//", offset):
            end = text.find("\n", offset)
            offset = len(text) if end < 0 else end + 1
            continue
        if text.startswith("/*", offset):
            end = text.find("*/", offset + 2)
            if end < 0:
                raise ValueError("Unterminated KeyValues block comment.")
            offset = end + 2
            continue
        start = offset
        if text[offset] in "{}":
            offset += 1
            yield Token(text[start:offset], start, offset)
        elif text[offset] == '"':
            offset += 1
            content = offset
            while offset < len(text):
                if text[offset] == "\\" and offset + 1 < len(text):
                    offset += 2
                elif text[offset] == '"':
                    value = re.sub(r'\\(["\\])', r'\1', text[content:offset])
                    offset += 1
                    yield Token(value, start, offset, quoted=True)
                    break
                else:
                    offset += 1
            else:
                raise ValueError("Unterminated KeyValues string.")
        else:
            while offset < len(text) and not text[offset].isspace() and text[offset] not in "{}":
                offset += 1
            yield Token(text[start:offset], start, offset)


def parse_keyvalues(text: str) -> WeaponConfig:
    """Any KeyValues file with its source positions; no WeaponData block needed."""
    tokens = list(_tokens(text))
    cursor = 0

    def skip_condition():
        nonlocal cursor
        if cursor < len(tokens) and not tokens[cursor].quoted and tokens[cursor].value.startswith("["):
            if not tokens[cursor].value.endswith("]"):
                raise ValueError("Unsupported split KeyValues condition.")
            cursor += 1

    def block(nested):
        nonlocal cursor
        nodes = []
        while cursor < len(tokens):
            key = tokens[cursor]
            cursor += 1
            if key.value == "}" and not key.quoted:
                if not nested:
                    raise ValueError("Unexpected KeyValues closing brace.")
                return nodes, key.start
            # The engine takes a condition after the key (always so for a block) or after the value.
            skip_condition()
            if (key.value == "{" and not key.quoted) or cursor >= len(tokens):
                raise ValueError("KeyValues key has no value.")
            value = tokens[cursor]
            cursor += 1
            if value.value == "{" and not value.quoted:
                children, close = block(True)
                node = Node(key, children=children, close=close)
            elif value.value == "}" and not value.quoted:
                raise ValueError("KeyValues scalar value is missing.")
            else:
                node = Node(key, value=value)
            skip_condition()
            nodes.append(node)
        if nested:
            raise ValueError("Unterminated KeyValues block.")
        return nodes, None

    nodes, _ = block(False)
    return WeaponConfig(text, nodes)


def parse_weapon_config(text: str) -> WeaponConfig:
    result = parse_keyvalues(text)
    result.weapon
    return result


def adapt_s3_fire_modes(text: str) -> str:
    """Translate authored TF2 modes to S3's native mode/trigger fields."""
    document = parse_weapon_config(text)
    aliases = {
        'auto': 'automatic',
        'semi-auto': 'automatic',
        'offhand_instant': 'offhandInstant',
        'offhand_hybrid': 'offhandHybrid',
        'offhand_melee': 'offhandMelee',
        'offhand_melee_hybrid': 'offhandMeleeHybrid',
    }
    native = {'automatic', 'offhand', *(name.casefold() for name in aliases.values())}
    edits = []

    def visit(nodes, close):
        semi = False
        for node in nodes:
            if node.value is not None and node.key.value.casefold() == 'fire_mode':
                original = node.value.value.casefold()
                if original in aliases:
                    edits.append((node.value.start, node.value.end, '"' + aliases[original] + '"'))
                    semi = semi or original == 'semi-auto'
                elif original not in native:
                    # S3 ends the game when it reads a mode that it doesn't know.
                    raise ValueError(f'Season 3 has no fire mode for "{node.value.value}"')
            if node.children:
                visit(node.children, node.close)
        if semi:
            fields = [node for node in nodes if node.value is not None and node.key.value.casefold() == 'is_semi_auto']
            if fields:
                edits.extend((node.value.start, node.value.end, '"1"') for node in fields)
            else:
                edits.append((close, close, '\n    "is_semi_auto" "1"\n'))

    visit(document.weapon.children, document.weapon.close)
    for start, end, value in sorted(edits, reverse=True):
        text = text[:start] + value + text[end:]
    return text


def adapt_s3_npc_mod_settings(text: str) -> str:
    """Use S3's native no-leading flag for TF2's zero lead-time override."""
    document = parse_weapon_config(text)
    edits = []
    for block in document.weapon.children:
        if block.key.value.casefold() != 'mods':
            continue
        for mod in block.children:
            for node in mod.children:
                if node.value is None or node.key.value.casefold() != 'npc_lead_time_scale':
                    continue
                if float(node.value.value) != 0.0:
                    raise ValueError('Nonzero TF2 NPC lead-time mods require an explicit S3 prediction mapping')
                edits.append((node.key.start, node.key.end, '"npc_lead_projectiles"'))
                edits.append((node.value.start, node.value.end, '"0"'))
    for start, end, value in sorted(edits, reverse=True):
        text = text[:start] + value + text[end:]
    return text


def adapt_s3_ricochet_mod_settings(text: str) -> str:
    """Map the TF2 zero-loss ricochet override to S3's native field."""
    edits = []
    for block in parse_weapon_config(text).weapon.children:
        if block.key.value.casefold() != 'mods':
            continue
        for mod in block.children:
            for node in mod.children:
                if node.value is None or node.key.value.casefold() != 'projectile_damage_reduction_per_bounce':
                    continue
                if float(node.value.value) != 0.0:
                    raise ValueError('Nonzero TF2 bounce damage reduction needs an explicit S3 semantic mapping')
                edits.append((node.key.start, node.key.end, '"projectile_bounce_damage_reduction_scale"'))
    for start, end, value in sorted(edits, reverse=True):
        text = text[:start] + value + text[end:]
    return text


def adapt_s3_trail_mod_settings(text: str) -> str:
    """Use S3's shared trail slot when both authored views use the same effect."""
    edits = []
    for block in parse_weapon_config(text).weapon.children:
        if block.key.value.casefold() != 'mods':
            continue
        for mod in block.children:
            entries = {n.key.value.casefold(): n for n in mod.children if n.value is not None}
            for slot in range(5):
                key = f'projectile_trail_effect_{slot}'
                first, third = entries.get(key + '_1p'), entries.get(key + '_3p')
                if first is None and third is None:
                    continue
                if first is None or third is None or first.value.value != third.value.value:
                    raise ValueError('Split-view trail overrides require an explicit native rendering implementation')
                native = entries.get(key)
                if native and native.value.value != first.value.value:
                    raise ValueError('Conflicting shared and split-view projectile trails')
                if native:
                    edits.append((first.key.start, first.value.end, ''))
                else:
                    edits.append((first.key.start, first.key.end, '"' + key + '"'))
                edits.append((third.key.start, third.value.end, ''))
    for start, end, value in sorted(edits, reverse=True):
        text = text[:start] + value + text[end:]
    return text


def adapt_s3_toss_flags(text: str) -> str:
    """Translate TF2's toss marker to S3's native grenade animation contract."""
    settings = {
        n.key.value.casefold(): n.value.value for n in parse_weapon_config(text).weapon.children if n.value is not None
    }
    if settings.get('offhand_toss') != '1' and settings.get('is_toss_weapon') != '1':
        return text
    values = {'is_toss_weapon': '1'}
    if 'activitymodifier' not in settings:
        values['activitymodifier'] = 'ordnance'
    return rewrite_weapon_config(text, settings=values)


def adapt_s3_ui_sources(text: str) -> str:
    """Use native S3 ammo-counter bindings in authored weapon RUI Args."""
    aliases = {'weapon_stockpileclipcount': 'weapon_ammoClipCount'}
    edits = []

    def visit(nodes):
        for node in nodes:
            if node.key.value.casefold() in {'args', 'defaultargs'}:
                for arg in node.children:
                    if arg.value is not None and arg.value.value.casefold() in aliases:
                        value = aliases[arg.value.value.casefold()]
                        edits.append((arg.value.start, arg.value.end, '"' + value + '"' if arg.value.quoted else value))
            visit(node.children)

    visit(parse_weapon_config(text).weapon.children)
    for start, end, value in sorted(edits, reverse=True):
        text = text[:start] + value + text[end:]
    return text


def adapt_s3_lifetime_shots(text: str) -> str:
    """Author S3's unlimited lifetime (-1) where TF2 omits lifetime_shots_default.

    This matches native S3 configs and GetLifetimeShotsRemaining() != -1 checks.
    RUI_TRACK_WEAPON_LIFETIME_SHOTS still reports it unsigned (65535); HUD
    scripts need script_lifetime_shots.adapt.
    """
    if 'lifetime_shots_default' in {k.casefold() for k in scalar_settings(text)}:
        return text
    return rewrite_weapon_config(text, settings={'lifetime_shots_default': '-1'})


def adapt_s3_shot_type(text: str) -> str:
    """Say that a weapon without a projectile fires bullets, as every such weapon does in TF2.

    S3 has 1 setting for the shot the engine fires by itself and for FireWeapon_Default. Without it the shot is a
    projectile, and a weapon without a projectile model then stops the match with a script error.
    """
    document = parse_weapon_config(text)
    settings = {k.casefold() for k in scalar_settings(text)}
    if settings & {'ballistic_type', 'projectilemodel'} or re.search(r'(?im)^\s*"?#base\b', text[: document.weapon.key.start]):
        return text
    return rewrite_weapon_config(text, settings={'ballistic_type': 'hitscan'})


def adapt_s3_burst_ammo(text: str) -> str:
    """Let a burst weapon fire the last burst of its clip to the end.

    S3 compares ammo_min_to_fire with the clip before every shot of a burst, not only before the first one. With the
    TF2 value, the length of the burst, the last burst stops after 1 shot. The S3 versions of these weapons say 1.
    """
    settings = {k.casefold(): v for k, v in scalar_settings(text).items()}
    try:
        burst, needed = (int(settings.get(key, 0)) for key in ('burst_fire_count', 'ammo_min_to_fire'))
    except ValueError:
        return text
    return rewrite_weapon_config(text, settings={'ammo_min_to_fire': '1'}) if burst > 1 and needed > 1 else text


# The name TF2 gives the lock-on display of a smart ammo weapon -> the same display in S3. TF2's "default" has no twin.
S3_LOCK_DISPLAYS = {
    'pilot_pistol': 'smart_pistol',
    'pilot_launcher': 'rocket_launcher',
    'titan_missile': 'homing_rockets',
    'titan_target_missile': 'shoulder_rockets',
}


def adapt_s3_lock_display(text: str) -> str:
    """Name the lock-on display, the screen of the Archer among them, under the key S3 reads.

    S3 has the displays of TF2 but picks one by smart_ammo_hud_type. Without that key it goes by the class name of
    TF2's own weapons, so a weapon with another class name gets an empty screen.
    """
    settings = {k.casefold(): v for k, v in scalar_settings(text).items()}
    display = S3_LOCK_DISPLAYS.get(settings.get('smart_ammo_hud_lock_style', '').casefold())
    if not display or 'smart_ammo_hud_type' in settings:
        return text
    return rewrite_weapon_config(text, settings={'smart_ammo_hud_type': display})


def adapt_s3_kick_scale(text: str) -> str:
    """Give both axes the range over which TF2 scales the view kick.

    TF2 has 1 start and 1 end, S3 has them for pitch and yaw apart. S3 skips the TF2 names in the weapon itself, so the
    kick would not grow, and ends the game when a mod has a setting that it doesn't know.
    """
    document = parse_weapon_config(text)
    edits = []
    groups = [document.weapon.children]
    groups += [mod.children for b in document.weapon.children if b.key.value.casefold() == 'mods' for mod in b.children]
    for nodes in groups:
        present = {n.key.value.casefold() for n in nodes if n.value is not None}
        for node in nodes:
            end = re.fullmatch(r'viewkick_scale_valueLerp(Start|End)', node.key.value, re.I) if node.value is not None else None
            if not end:
                continue
            names = [f'viewkick_scale_{axis}_valueLerp{end[1].capitalize()}' for axis in ('pitch', 'yaw')]
            value = _quoted(node.value.value)
            lines = [f'{_quoted(name)} {value}' for name in names if name.casefold() not in present]
            edits.append((node.key.start, node.value.end, '\n'.join(lines)))
    for start, end, value in sorted(edits, reverse=True):
        text = text[:start] + value + text[end:]
    return text


def adapt_s3_sustained_fire(text: str) -> str:
    """Let an automatic weapon that needs several rounds to start firing, the L-STAR, empty its clip.

    TF2 asks for ammo_min_to_fire when the trigger is pulled. S3 asks before every shot, so the clip stops short of 0
    and the reload or burnout of an empty clip never starts. rapid_fire_overrides_min_ammo gives S3 the rule of TF2.
    """
    settings = {k.casefold(): v for k, v in scalar_settings(text).items()}
    try:
        needed, spent = int(settings.get('ammo_min_to_fire', 0)), int(settings.get('ammo_per_shot', 1))
    except ValueError:
        return text
    if settings.get('fire_mode', '').casefold() not in ('auto', 'automatic') or needed <= spent:
        return text
    return rewrite_weapon_config(text, settings={'rapid_fire_overrides_min_ammo': '1'})


BONE_MERGE = 'bone_merge_world_model'

# The distances within which the view model is blurred, from the hip and aiming. 0 and 0 is no blur in both games.
S3_NEAR_BLUR = ('dof_nearDepthStart', 'dof_nearDepthEnd', 'dof_zoom_nearDepthStart', 'dof_zoom_nearDepthEnd')


def adapt_s3_near_blur(text: str) -> str:
    """Keep the weapon in the player's hands sharp.

    The distances of TF2 blur more of the weapon than those of the guns S3 uses, and S3 blurs with its own distances
    where a weapon gives none. So the weapon states 0 and its mods, which replace or scale that, do too.
    """
    names = {name.casefold() for name in S3_NEAR_BLUR}
    document = parse_weapon_config(text)
    if re.search(r'(?im)^\s*"?#base\b', text[: document.weapon.key.start]):
        return text
    nodes = [
        node
        for block in document.weapon.children
        if block.key.value.casefold() == 'mods'
        for mod in block.children
        for node in mod.children
        if node.value is not None and node.key.value.casefold() in names
    ]
    for node in sorted(nodes, key=lambda n: n.value.start, reverse=True):
        text = text[: node.value.start] + _quoted('0') + text[node.value.end :]
    return rewrite_weapon_config(text, settings={name: '0' for name in S3_NEAR_BLUR})


def merges_world_model(settings: Mapping[str, str]) -> bool:
    """Whether TF2 merges the bones of this weapon in the world with those of its owner. settings: those of the source game.

    TF2 always does, unless the weapon is held by the attachment of a hand. The root bone of its models is then the one
    of the body, and what their own sequences do with it is never seen: some stand far from the hand there.
    """
    settings = {key.casefold(): value for key, value in settings.items()}

    def is_on(name):
        return bool(re.match(r'\s*[+-]?0*[1-9]', settings.get(name, '')))

    return bool(settings.get('playermodel', '').strip()) and not is_on('projectile_adjust_to_hand')


def adapt_s3_world_model(text: str) -> str:
    """Hold the weapon in the world by the bones of its owner. S3 only does that for a weapon that asks for it."""
    if re.search(r'(?im)^\s*"?#base\b', text[: parse_weapon_config(text).weapon.key.start]):
        return text  # The other file can name the model and the hand.
    settings = scalar_settings(text)
    if any(key.casefold() == BONE_MERGE for key in settings) or not merges_world_model(settings):
        return text
    return rewrite_weapon_config(text, settings={BONE_MERGE: '1'})


def adapt_s3_weapon_config(text: str) -> str:
    text = adapt_s3_world_model(text)
    text = adapt_s3_near_blur(adapt_s3_sustained_fire(adapt_s3_kick_scale(text)))
    text = adapt_s3_burst_ammo(adapt_s3_lock_display(adapt_s3_shot_type(text)))
    return adapt_s3_lifetime_shots(
        adapt_s3_toss_flags(
            adapt_s3_ui_sources(
                adapt_s3_trail_mod_settings(
                    adapt_s3_ricochet_mod_settings(adapt_s3_npc_mod_settings(adapt_s3_fire_modes(text)))
                )
            )
        )
    )


def scalar_settings(text: str) -> dict[str, str]:
    """Return root scalars using native KeyValues FindKey's first-match lookup."""
    result = {}
    seen = set()
    for node in parse_weapon_config(text).weapon.children:
        key = node.key.value.casefold()
        if node.value is not None and key not in seen:
            result[node.key.value] = node.value.value
            seen.add(key)
    return result


def config_mods(text: str) -> dict[str, dict[str, str]]:
    """Return scalar overrides in authored weapon mods."""
    result = {}
    for block in parse_weapon_config(text).weapon.children:
        if block.key.value.casefold() != "mods":
            continue
        for mod in block.children:
            result[mod.key.value] = {n.key.value: n.value.value for n in mod.children if n.value is not None}
    return result


def _quoted(value):
    value = str(value)
    if any(char in value for char in "\0\r\n"):
        raise ValueError("A KeyValues scalar cannot contain NUL or line breaks.")
    return '"' + value.replace("\\", "\\\\").replace('"', '\\"') + '"'


def _route_map(routes):
    result = {}
    for source, target in routes.items():
        source, target = str(source), str(target)
        result[source.casefold()] = target
        if source.casefold().startswith("ui/") and not source.casefold().endswith(".rpak"):
            result[(source + ".rpak").casefold()] = target if target.casefold().endswith(".rpak") else target + ".rpak"
    return result


def rewrite_weapon_config(
    text: str,
    *,
    routes: Mapping[str, str] | None = None,
    slot_map: Mapping[int, int] | None = None,
    settings: Mapping[str, object] | None = None,
    mods: Mapping[str, Mapping[str, object]] | None = None,
    callbacks: Mapping[str, str] | None = None,
) -> str:
    """Remap exact scalar routes, RUI slots and callbacks in authored weapon KV.

    Routes apply to all scalar values, supporting models, effects, audio and UI.
    Existing Args, mod blocks, directives, comments and conditions survive.
    Settings apply to WeaponData and mods apply to its Mods block. Mod setting
    keys use destination slot numbers after the source slot mapping.
    """
    document = parse_weapon_config(text)
    routes = _route_map(routes or {})
    callbacks = {key.casefold(): value for key, value in (callbacks or {}).items()}
    slots = {int(source): int(target) for source, target in (slot_map or {}).items()}
    if any(source < 1 or target < 1 for source, target in slots.items()):
        raise ValueError("RUI slot numbers must be positive.")
    newline = "\r\n" if "\r\n" in text else "\n"
    edits = {}

    def replace(token, value):
        edits[(token.start, token.end)] = _quoted(value)

    def insert(position, value):
        edits[(position, position)] = edits.get((position, position), "") + value

    def slot_key(key):
        match = re.fullmatch(r"(UiData)(\d+)|(ui)(\d+)(_.*)", key, re.IGNORECASE)
        if match:
            source = int(match[2] or match[4])
            if source in slots:
                return f"UiData{slots[source]}" if match[1] else f"ui{slots[source]}{match[5]}"
        return key

    def remap(nodes):
        mapped_blocks = set()
        for node in nodes:
            key = slot_key(node.key.value)
            if key != node.key.value:
                replace(node.key, key)
            if node.close is not None and re.fullmatch(r"uidata\d+", key, re.IGNORECASE):
                if key.casefold() in mapped_blocks:
                    raise ValueError("RUI slot mapping merges authored UiData blocks.")
                mapped_blocks.add(key.casefold())
            if node.value is not None:
                value = node.value.value
                replacement = routes.get(value.casefold(), callbacks.get(value.casefold()))
                if replacement is not None:
                    replace(node.value, replacement)
            remap(node.children)

    def update(nodes, close, values, indent):
        found = set()
        folded = {str(key).casefold(): (str(key), value) for key, value in values.items()}
        for node in nodes:
            key = slot_key(node.key.value).casefold()
            if key in folded:
                if node.value is None:
                    raise ValueError("Cannot replace a KeyValues block with a scalar.")
                replace(node.value, folded[key][1])
                found.add(key)
        additions = [
            indent + _quoted(key) + " " + _quoted(value) + newline
            for folded_key, (key, value) in folded.items()
            if folded_key not in found
        ]
        if additions:
            insert(close, newline + "".join(additions))

    remap(document.nodes)
    root = document.weapon
    update(root.children, root.close, settings or {}, "    ")
    if mods:
        blocks = [n for n in root.children if n.key.value.casefold() == "mods"]
        if len(blocks) > 1:
            raise ValueError("Expected at most one Mods block.")
        if blocks:
            mod_block = blocks[0]
            if mod_block.close is None:
                raise ValueError("Mods must be a block.")
            existing = {n.key.value.casefold(): n for n in mod_block.children}
            new_mods = []
            for name, values in mods.items():
                node = existing.get(name.casefold())
                if node:
                    if node.close is None:
                        raise ValueError("A weapon mod must be a block.")
                    update(node.children, node.close, values, "            ")
                else:
                    new_mods.append(_mod_text(name, values, newline))
            if new_mods:
                insert(mod_block.close, newline + "".join(new_mods))
        else:
            insert(
                root.close,
                newline
                + "    Mods"
                + newline
                + "    {"
                + newline
                + "".join(_mod_text(name, values, newline) for name, values in mods.items())
                + "    }"
                + newline,
            )
    result = text
    for (start, end), replacement in sorted(edits.items(), reverse=True):
        result = result[:start] + replacement + result[end:]
    parse_weapon_config(result)
    return result


def _mod_text(name, settings, newline):
    return (
        "        "
        + _quoted(name)
        + newline
        + "        {"
        + newline
        + "".join("            " + _quoted(key) + " " + _quoted(value) + newline for key, value in settings.items())
        + "        }"
        + newline
    )

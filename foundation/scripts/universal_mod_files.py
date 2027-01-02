"""Shared writers for R5Valkyrie (S3 SDK) mod files: mod.vdf, scripts.rson and localization.

Ground truth is the SDK mod system shipped with the game
(DEVSDKBUILD/r5sdkbuildstuff/src/pluginsystem/modsystem.cpp, localize/localize.cpp,
game/shared/pluginsystem/modsystem.cpp, vscript/vscript.cpp):
- mod.vdf requires non-empty "author", "name", "id", "description" and "version";
  a mod missing any of them is skipped.
- The id needs at least MIN_MOD_ID_LENGTH (4) characters from letters, "." and "_".
- "LocalizationFiles" subkey names are paths relative to the mod folder, passed to
  CLocalize::AddFile(path, "GAME").
- scripts/vscripts/scripts.rson is appended to each VM's compile list; the VM then calls
  <prefix>_<id with "." replaced by "_">_ModInit(), prefix CodeCallback (SERVER),
  ClientCodeCallback (CLIENT) or UICodeCallback (UI).
- Stock localization files (platform/resource/localization/*_english.txt) are UTF-16 LE
  with a BOM and CRLF line ends, shaped "lang" { "Language" "<lang>" "Tokens" { ... } }.
- New mods are enabled automatically when mods/mods.vdf has no entry for their id.
"""

from pathlib import Path
import re

from script_text import active_text, condition, strip_comments

MOD_ID_CHARS = re.compile(r'[A-Za-z._]+')
MOD_ID_MIN_LENGTH = 4
REQUIRED_KEYS = ('author', 'name', 'id', 'description', 'version')
SCRIPT_ROOT = 'scripts/vscripts'
CALLBACK_PREFIX = {'SERVER': 'CodeCallback', 'CLIENT': 'ClientCodeCallback', 'UI': 'UICodeCallback'}


def mod_id_error(mod_id):
    """None when the SDK accepts the id, else the reason it would skip the mod."""
    if not isinstance(mod_id, str) or len(mod_id) < MOD_ID_MIN_LENGTH:
        return f'Mod id needs at least {MOD_ID_MIN_LENGTH} characters'
    if not MOD_ID_CHARS.fullmatch(mod_id):
        return 'Mod id may contain only letters, "." and "_"'
    return None


def mod_id_of(name):
    """An id the SDK accepts for a name that may have digits: each digit is a letter after a dot, so 2 names never give 1 id."""
    return ''.join('.' + chr(ord('a') + int(char)) if char in '0123456789' else char for char in name)


def normalized_mod_id(mod_id):
    return mod_id.replace('.', '_')


def mod_init_callback(mod_id, context):
    return f'{CALLBACK_PREFIX[context]}_{normalized_mod_id(mod_id)}_ModInit'


def kv_quote(value):
    """Quote a KeyValues string; the SDK KeyValues reader honours \\" and \\n escapes."""
    text = str(value)
    if '\0' in text:
        raise ValueError('KeyValues text cannot contain NUL')
    return '"' + text.replace('"', '\\"').replace('\r\n', '\\n').replace('\n', '\\n').replace('\r', '\\n') + '"'


def mod_vdf(fields, *, localization_files=(), indent='    '):
    """mod.vdf text. fields: ordered mapping of top-level keys (order is kept)."""
    missing = [key for key in REQUIRED_KEYS if not str(fields.get(key) or '').strip()]
    if missing:
        raise ValueError('mod.vdf is missing required keys: ' + ', '.join(missing))
    error = mod_id_error(fields['id'])
    if error:
        raise ValueError(error)
    lines = ['"Mod"', '{']
    lines += [f'{indent}{kv_quote(key)} {kv_quote(value)}' for key, value in fields.items()]
    if localization_files:
        lines += ['', f'{indent}"LocalizationFiles"', f'{indent}{{']
        lines += [f'{indent * 2}{kv_quote(path)} "1"' for path in localization_files]
        lines.append(f'{indent}}}')
    lines.append('}')
    return '\n'.join(lines) + '\n'


def scripts_rson(blocks, *, indent='    ', separator=''):
    """scripts.rson text from [(when, [script paths relative to scripts/vscripts])]."""
    out = []
    for when, scripts in blocks:
        scripts = list(scripts)
        if not scripts:
            continue
        for name in scripts:
            if not name or any(ch in name for ch in '"\r\n[]') or name.startswith('/') or '..' in Path(name).parts:
                raise ValueError('Unsafe script path in scripts.rson: ' + repr(name))
        out.append(f'When: "{when}"\nScripts:\n[\n' + ''.join(f'{indent}{name}\n' for name in scripts) + ']\n')
    return separator.join(out)


def listed_scripts(rson, side):
    """The scripts that a scripts.rson text lists for 1 side (SERVER, CLIENT or UI), in order."""
    blocks = re.findall(r'When\s*:\s*"([^"]*)"\s*Scripts\s*:\s*\[([^\]]*)\]', strip_comments(rson), re.I)
    return [name for when, names in blocks if condition(when, {side: True}) for name in names.split()]


def start_functions(mod_id, rson, read):
    """What a mod with this scripts.rson text needs to have the start function of every side.

    read(script) gives the text of a listed script, or None. Returns (names, {path under scripts/vscripts: text}).
    The SDK keeps 1 "has scripts" flag per mod for all 3 sides and looks for the function on each, also on a side for
    which the mod lists no script. Without it the console gets "has precompiled scripts, but entry point ... was not found".
    """
    missing = {}
    for side in CALLBACK_PREFIX:
        name = mod_init_callback(mod_id, side)
        defined = re.compile(r'\bfunction\s+' + name + r'\s*\(')
        sources = [text for text in map(read, listed_scripts(rson, side)) if text is not None]
        # A function behind another #if, such as DEV, counts too: a 2nd one would not compile.
        if not any(defined.search(active_text(s, {side: True, 'DEV': dev})) for s in sources for dev in (False, True)):
            missing[side] = name
    if not missing:
        return [], {}
    script = f'resource_start_{normalized_mod_id(mod_id).casefold()}.gnut'
    listed = any(script in listed_scripts(rson, side) for side in CALLBACK_PREFIX)
    lines = [((read(script) if listed else None) or
              '// The game looks for a start function of this mod on every side. The ones it lacked are here.').rstrip('\n')]
    for side, name in missing.items():
        lines += [f'#if {side}', f'global function {name}', f'void function {name}()', '{', '}', '#endif']
    sides = [side for side in missing if script not in listed_scripts(rson, side)]
    rson = rson.replace('\r\n', '\n').rstrip('\n') + '\n' + (scripts_rson([(' || '.join(sides), [script])]) if sides else '')
    return list(missing.values()), {script: '\n'.join(lines) + '\n', 'scripts.rson': rson}


def add_start_functions(mod_folder):
    """Give a mod with scripts the start function of every side that has none; returns the files written."""
    root = Path(mod_folder) / SCRIPT_ROOT
    mod_id = read_mod_id(Path(mod_folder) / 'mod.vdf')
    if not mod_id or not (root / 'scripts.rson').is_file():
        return []

    def read(script):
        path = root / script
        return path.read_text(encoding='utf-8-sig', errors='replace') if path.is_file() else None

    _, files = start_functions(mod_id, read('scripts.rson'), read)
    for name, text in files.items():
        (root / name).write_text(text, encoding='utf-8', newline='\n')
    return [root / name for name in files]


def localization_text(tokens, language='english'):
    """Localization file text (decoded). tokens: ordered mapping token -> text."""
    lines = ['"lang"', '{', f'\t"Language" {kv_quote(language)}', '\t"Tokens"', '\t{']
    for token, text in tokens.items():
        if not re.fullmatch(r'[A-Za-z0-9_]+', token):
            raise ValueError('Invalid localization token name: ' + repr(token))
        lines.append(f'\t\t{kv_quote(token)} {kv_quote(text)}')
    lines += ['\t}', '}']
    return '\r\n'.join(lines) + '\r\n'


def localization_bytes(text):
    """Encode like the stock files: UTF-16 LE with BOM, CRLF line ends."""
    text = text.replace('\r\n', '\n').replace('\n', '\r\n')
    return b'\xff\xfe' + text.encode('utf-16-le')


def file_bytes(path, text):
    """Bytes for a generated mod file; localization files under resource/ use the stock encoding."""
    if Path(path).parts[:1] == ('resource',) and path.endswith('.txt'):
        return localization_bytes(text)
    return text.encode('utf-8')


def write_tree(root, files):
    """Write {relative path: text} under root, refusing paths that escape it. Returns written paths.

    A mod whose script list is among them gets the start functions it lacks.
    """
    root = Path(root).resolve()
    written = []
    for relative, text in files.items():
        target = (root / relative).resolve()
        if not target.is_relative_to(root) or target == root:
            raise ValueError('Mod file escapes the mod folder: ' + relative)
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(file_bytes(relative, text))
        written.append(str(target))
    if str(root / SCRIPT_ROOT / 'scripts.rson') in written:
        written += [path for path in map(str, add_start_functions(root)) if path not in written]
    return written


def read_mod_value(mod_vdf_path, key):
    """The value of a top-level key of an existing mod.vdf (None when absent or unreadable)."""
    try:
        raw = Path(mod_vdf_path).read_bytes()
    except OSError:
        return None
    text = raw.decode('utf-16') if raw[:2] in (b'\xff\xfe', b'\xfe\xff') else raw.decode('utf-8', 'replace')
    match = re.search(rf'"{re.escape(key)}"\s+"((?:[^"\\]|\\.)*)"', text, re.I)
    return re.sub(r'\\(.)', lambda m: '\n' if m[1] == 'n' else m[1], match[1]) if match else None


def read_mod_id(mod_vdf_path):
    """The "id" value of an existing mod.vdf (None when absent or unreadable)."""
    return read_mod_value(mod_vdf_path, 'id')


def mod_status(game_root, mod_id):
    """True/False from mods/mods.vdf, None when the id is not listed (the SDK then enables it)."""
    import rut_paths  # noqa: F401  (finds every scripts folder)
    import universal_mod_packs as packs

    try:
        text = (packs.status(game_root) or b'').decode('utf-8', 'replace')
    except OSError:
        return None
    match = re.search(r'"' + re.escape(mod_id) + r'"\s+"([^"]*)"', text)
    if not match:
        return None
    return match.group(1).strip() not in ('0', 'false', '')

"""ReLocalize: load, edit, merge, compare and check localization for TF|2 and Apex S3.

Sources
  * Loose Source/Respawn language files (KeyValues: "lang" { "Language" .. "Tokens" { .. } }),
    any encoding (UTF-16 LE/BE with or without BOM, UTF-8 with or without BOM, single-byte fallback).
  * LOCL assets as exported by RUT (`resource_universal.exe export --type locl`): `.locl` KeyValues text
    or the `.json` table, and `.rpak` packages (exported through RUT, never written).
  * Fonts for glyph coverage: RUT FONT `.json` exports, `.rpak` FONT containers (through RUT export),
    and TrueType/OpenType `.ttf/.otf/.ttc` cmaps.

Every command prints 1 JSON object {"ok", "errors", "warnings", ...}. Writes always go to a new path; inputs
are never modified. Unknown content (comments, conditionals, unknown blocks, spacing, line endings,
encoding and BOM) is preserved byte-for-byte; only edited values and added entries change.
"""

from __future__ import annotations

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import rut_paths
import rut_scratch
import argparse
import json
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import unicodedata

ROOT = Path(__file__).resolve().parents[3]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))
from formats.localization.language_text import LocError, decode_bytes, string_to_guid  # noqa: E402

# Format data (block names, encodings, suffixes, patterns, font tables): formats/profiles/formats/localization.json.
FORMAT = json.loads((Path(__file__).resolve().parents[3] / 'formats/profiles/formats/localization.json').read_text(encoding='utf-8'))
KV, SRC, LOCL, FONT = (FORMAT[k] for k in ('keyvalues', 'sources', 'locl', 'fonts'))
DECODER = ROOT / FORMAT['decoder']
TOKEN_REF = re.compile(FORMAT['references']['token_pattern'])
HASH_KEY = re.compile(LOCL['hash_key_pattern'])
CMAP_ENCODINGS = {tuple(pair) for pair in FONT['cmap_encodings']}


def newline_of(text):
    crlf, lf = text.count('\r\n'), text.count('\n')
    return '\r\n' if crlf and crlf * 2 >= lf else '\n'


# ---------------------------------------------------------------- KeyValues (lossless)


def unescape(raw):
    out, i = [], 0
    while i < len(raw):
        c = raw[i]
        if c == '\\' and i + 1 < len(raw):
            nxt = raw[i + 1]
            mapped = {'n': '\n', 't': '\t', '"': '"', '\\': '\\'}.get(nxt)
            if mapped is not None:
                out.append(mapped)
                i += 2
                continue
        out.append(c)
        i += 1
    return ''.join(out)


def escape(value):
    return value.replace('\\', '\\\\').replace('"', '\\"').replace('\r', '').replace('\n', '\\n').replace('\t', '\\t')


def tokenize(text):
    tokens, i, n = [], 0, len(text)
    while i < n:
        c = text[i]
        if c.isspace() or c == '\ufeff':
            i += 1
        elif text.startswith('//', i):
            j = text.find('\n', i)
            i = n if j < 0 else j
        elif c in '{}':
            tokens.append((c, i, i + 1, c))
            i += 1
        elif c == '"':
            j = i + 1
            while j < n and text[j] != '"':
                j += 2 if text[j] == '\\' and j + 1 < n else 1
            if j >= n:
                raise LocError(f'Unterminated string at line {text.count(chr(10), 0, i) + 1}')
            tokens.append(('str', i, j + 1, text[i + 1 : j]))
            i = j + 1
        else:
            j = i
            while j < n and not text[j].isspace() and text[j] not in '{}"' and not text.startswith('//', j):
                j += 1
            tokens.append(('word', i, j, text[i:j]))
            i = j
    return tokens


def _conditional(tok):
    return tok and tok[0] == 'word' and tok[3].startswith('[') and tok[3].endswith(']')


def parse_block(tokens, k, text):
    """Parse items until '}' or end. Returns (items, index after block, close token or None)."""
    items = []
    while k < len(tokens):
        tok = tokens[k]
        if tok[0] == '}':
            return items, k + 1, tok
        if tok[0] == '{':
            raise LocError(f'Unexpected "{{" at line {text.count(chr(10), 0, tok[1]) + 1}')
        k += 1
        if k >= len(tokens):
            raise LocError(f'Key "{tok[3]}" has no value')
        nxt = tokens[k]
        if nxt[0] == '{':
            children, k, close = parse_block(tokens, k + 1, text)
            if close is None:
                raise LocError(f'Block "{tok[3]}" is not closed')
            items.append({'key': tok, 'children': children, 'open': nxt, 'close': close})
            continue
        if nxt[0] == '}':
            raise LocError(f'Key "{tok[3]}" has no value at line {text.count(chr(10), 0, nxt[1]) + 1}')
        k += 1
        cond = tokens[k] if k < len(tokens) and _conditional(tokens[k]) else None
        if cond is not None:
            k += 1
        items.append({'key': tok, 'value': nxt, 'cond': cond})
    return items, k, None


def split_name(stem):
    """`r1_english` -> ('r1', 'english'); `localization_english` -> ('localization', 'english')."""
    head, sep, tail = stem.rpartition('_')
    return (head, tail.lower()) if sep and head and tail.isalpha() else (stem, '')


class Source:
    """1 localization document with enough layout to rewrite it losslessly."""

    def __init__(self, path, data=None, label=None):
        self.path = Path(path)
        self.label = label or str(self.path)
        data = self.path.read_bytes() if data is None else data
        self.text, self.codec, self.bom, self.lossless = decode_bytes(data)
        self.newline = newline_of(self.text)
        tokens = tokenize(self.text)
        items, _, close = parse_block(tokens, 0, self.text)
        if close is not None:
            raise LocError('Unbalanced "}" at top level')
        roots = [item for item in items if 'children' in item]
        if not roots:
            raise LocError('This is not a language file: it has no block of texts')
        root = roots[0]
        self.root_name = unescape(root['key'][3])
        family, language = split_name(self.path.stem)
        self.family = family
        tokens_block = next(
            (it for it in root['children'] if 'children' in it and it['key'][3].lower() == KV['tokens_block'].lower()), None
        )
        lang_item = next(
            (it for it in root['children'] if 'value' in it and it['key'][3].lower() == KV['language_key'].lower()), None
        )
        if tokens_block is not None:
            self.format = 'lang'
            self.block = tokens_block
            self.language = (unescape(lang_item['value'][3]) if lang_item else language).lower()
        else:
            scalars = [it for it in root['children'] if 'value' in it]
            if not scalars or not all(HASH_KEY.fullmatch(it['key'][3]) for it in scalars):
                raise LocError('This is not a language file: it has no "Tokens" block and no text table')
            self.format = 'locl'
            self.block = root
            self.family, root_language = split_name(self.root_name)
            self.language = (root_language or language).lower()
        self.key_kind = 'hash' if self.format == 'locl' else 'token'
        self.entries = {}  # folded key -> entry
        self.duplicates = []
        for it in self.block['children']:
            if 'value' not in it:
                continue
            key = unescape(it['key'][3])
            entry = {
                'key': key,
                'value': unescape(it['value'][3]),
                'line': self.text.count('\n', 0, it['key'][1]) + 1,
                'cond': it['cond'][3] if it['cond'] else None,
                'item': it,
                # LOCL keys are RTech string GUIDs of the token name (case-insensitive), so token
                # files and LOCL tables share 1 key space.
                'hash': key.lower() if self.key_kind == 'hash' else f'{string_to_guid(key):016x}',
                'named': self.key_kind == 'token',
            }
            # Conditional variants ("KEY" "a" [$X360]) are separate entries of the same token.
            fold = entry_key(key, entry['cond'], self.key_kind)
            if fold in self.entries:
                self.duplicates.append({'key': key, 'lines': [self.entries[fold]['line'], entry['line']]})
            self.entries[fold] = entry

    def reference_entry(self, fold):
        # `[english]TOKEN` lines are the English originals kept beside translations; they are not tokens.
        return fold.startswith(KV['reference_entry_prefix'])

    def tokens(self):
        return {k: e for k, e in self.entries.items() if not self.reference_entry(k)}

    def summary(self):
        return {
            'path': self.label,
            'format': self.format,
            'key_kind': self.key_kind,
            'language': self.language,
            'family': self.family,
            'root': self.root_name,
            'encoding': self.codec,
            'bom': bool(self.bom),
            'newline': 'crlf' if self.newline == '\r\n' else 'lf',
            'lossless': self.lossless,
            'entries': len(self.tokens()),
            'reference_entries': len(self.entries) - len(self.tokens()),
            'duplicates': self.duplicates,
        }

    # ---------------------------------------------------------------- write

    def render(self, sets, removes):
        """Apply {key: value} sets and removal keys; return encoded bytes."""
        text, edits = self.text, []
        folded_sets = {split_key(k, self.key_kind)[2]: (k, v) for k, v in sets.items()}
        folded_removes = {split_key(k, self.key_kind)[2] for k in removes}
        if folded_sets.keys() & folded_removes:
            raise LocError(f'Keys both set and removed: {sorted(folded_sets.keys() & folded_removes)}')
        for fold in folded_removes:
            entry = self.entries.get(fold)
            if entry is None:
                raise LocError(f'Cannot remove missing key "{fold}"')
            it = entry['item']
            end = (it['cond'] or it['value'])[2]
            start = it['key'][1]
            line_start = text.rfind('\n', 0, start) + 1
            line_end = text.find('\n', end)
            line_end = len(text) if line_end < 0 else line_end + 1
            if not text[line_start:start].strip() and not text[end:line_end].strip():
                start, end = line_start, line_end
            edits.append((start, end, ''))
        appended = []
        for fold, (key, value) in folded_sets.items():
            entry = self.entries.get(fold)
            if entry is not None:
                if entry['value'] != value:
                    tok = entry['item']['value']
                    edits.append((tok[1], tok[2], '"' + escape(value) + '"'))
            else:
                appended.append((key, value))
        if appended:
            edits.append((self._insert_point(), self._insert_point(), self._new_lines(appended)))
        for start, end, repl in sorted(edits, key=lambda e: (e[0], e[1]), reverse=True):
            text = text[:start] + repl + text[end:]
        try:
            return self.bom + text.encode(self.codec)
        except UnicodeEncodeError as exc:
            bad = sorted({c for c in text[exc.start : exc.end]})
            raise LocError(f'{self.codec} cannot encode {bad}; choose a Unicode source file as template') from exc

    def _insert_point(self):
        close = self.block['close'][1]
        line_start = self.text.rfind('\n', 0, close) + 1
        return line_start if not self.text[line_start:close].strip() else close

    def _new_lines(self, pairs):
        scalars = [it for it in self.block['children'] if 'value' in it]
        if scalars:
            last = scalars[-1]
            line_start = self.text.rfind('\n', 0, last['key'][1]) + 1
            indent = self.text[line_start : last['key'][1]]
            gap = self.text[last['key'][2] : last['value'][1]] or '\t'
        else:
            close_line = self.text.rfind('\n', 0, self.block['close'][1]) + 1
            indent = self.text[close_line : self.block['close'][1]] + '\t'
            gap = '\t'
        lines = ''
        for k, v in pairs:
            key, cond, _ = split_key(k, self.key_kind)
            lines += f'{indent}"{escape(key)}"{gap}"{escape(v)}"' + (f'{gap}{cond}' if cond else '') + self.newline
        point = self._insert_point()
        if point == self.block['close'][1]:
            lines = self.newline + lines
        return lines


def fold_key(key, kind):
    return key.lower() if kind == 'hash' else key.casefold()


def entry_key(key, cond, kind):
    return fold_key(key, kind) + (' ' + cond.lower() if cond else '')


def split_key(text, kind):
    """`TOKEN [$X360]` -> ('TOKEN', '[$X360]', folded entry key); a plain key has no conditional."""
    key, _, cond = text.strip().partition(' ')
    cond = cond.strip() or None
    if cond and not (cond.startswith(KV['conditional_open']) and cond.endswith(KV['conditional_close'])):
        raise LocError(f'Key "{text}" has spaces; only a trailing [$CONDITIONAL] may follow the token')
    return key, cond, entry_key(key, cond, kind)


def source_from_json_table(path, table):
    """RUT LOCL `.json` table -> Source via its equivalent `.locl` KeyValues text."""
    cols = table.get('columns', [])
    if cols[: len(LOCL['table_columns'])] != LOCL['table_columns']:
        raise LocError(f'{path}: this text table has no hash and text columns')
    body = ''.join(f'\t"{escape(r[0])}" "{escape(r[1])}"\n' for r in table.get('rows', []))
    text = f'"{escape(table.get("name") or Path(path).stem)}"\n{{\n{body}}}\n'
    src = Source(path, text.encode('utf-8'), label=str(path))
    src.origin = LOCL['table_type'] + '-json'
    return src


# ---------------------------------------------------------------- loading


def rut_export(package, asset_type, decoder, workdir):
    out = Path(workdir) / f'{Path(package).stem}-{asset_type}'
    result = subprocess.run(
        [str(decoder), 'export', str(package), '--type', asset_type, '--out', str(out)],
        capture_output=True,
        text=True,
        errors='replace',
    )
    if result.returncode != 0 or not out.is_dir():
        return None, (result.stderr or result.stdout).strip().splitlines()[-1:] or ['export failed']
    return out, []


def expand(paths, explicit=True):
    """Yield (file, explicit); files found inside directories are candidates, listed files are required."""
    for p in paths:
        p = Path(p)
        if p.is_dir():
            yield from ((x, False) for x in sorted(p.rglob('*')) if x.is_file())
        elif p.is_file():
            yield p, explicit
        else:
            raise LocError(f'Not found: {p}')


def load_sources(paths, decoder=DECODER, workdir=None, warnings=None, explicit=True):
    sources, warnings = [], warnings if warnings is not None else []
    files = list(expand(paths, explicit))
    locl_text = {f.with_suffix('') for f, _ in files if f.suffix.lower() == SRC['locl_suffix']}
    for f, required in files:
        suffix = f.suffix.lower()
        try:
            if suffix == SRC['package_suffix']:
                if not Path(decoder).is_file():
                    warnings.append(f'{f}: the texts of this package cannot be read because {decoder} is missing')
                    continue
                folder = workdir or rut_scratch.folder(FORMAT['workdir_prefix'])
                out, why = rut_export(f, SRC['export_type'], decoder, folder)
                if out is None:
                    warnings.append(f'{f}: no texts could be read from this package ({why[0]})')
                    continue
                for s in load_sources([out], decoder, workdir, warnings, explicit=False):
                    s.label = f'{f}::{s.path.name}'
                    sources.append(s)
            elif suffix == SRC['table_suffix']:
                table = json.loads(f.read_text(encoding='utf-8-sig'))
                if isinstance(table, dict) and table.get('type') == LOCL['table_type'] and f.with_suffix('') not in locl_text:
                    sources.append(source_from_json_table(f, table))
                elif required:
                    raise LocError('This file is not a text table from RUT')
            elif suffix in SRC['text_suffixes'] or required:
                sources.append(Source(f))
        except (LocError, UnicodeDecodeError, json.JSONDecodeError) as exc:
            if required:
                raise LocError(f'{f}: {exc}') from exc
            if suffix == SRC['locl_suffix']:
                warnings.append(f'{f}: {exc}')
            # Other text in a scanned folder that is not a language file is skipped by design.
    return sources


# ---------------------------------------------------------------- analysis


def by_language(sources):
    groups = {}
    for s in sources:
        groups.setdefault(s.language, []).append(s)
    return groups


def key_space(sources):
    """Token names when every source has them; RTech hashes as soon as a LOCL table is involved."""
    return 'hash' if any(s.key_kind == 'hash' for s in sources) else 'token'


def canonical(entry, space):
    if space == 'token':
        return entry_key(entry['key'], entry['cond'], 'token')
    return entry['hash'] + (' ' + entry['cond'].lower() if entry['cond'] else '')


def names_of(sources, extra=()):
    """hash -> token name from every token file plus extra token names (e.g. script references)."""
    names = {}
    for s in sources:
        for e in s.tokens().values():
            if e['named']:
                names.setdefault(e['hash'], e['key'])
    for token in extra:
        names.setdefault(f'{string_to_guid(token):016x}', token)
    return names


def union(sources, space):
    merged = {}
    for s in sources:
        for e in s.tokens().values():
            merged.setdefault(canonical(e, space), (e, s))
    return merged


def shown(entry, names):
    key = entry['key'] if entry['named'] else names.get(entry['hash'], entry['key'])
    return key + (' ' + entry['cond'] if entry['cond'] else '')


def compare(sources, reference, names):
    space = key_space(sources)
    langs = {lang: union(g, space) for lang, g in by_language(sources).items()}
    if not langs:
        return []
    default = FORMAT['compare']['default_reference_language'].lower()
    ref = reference.lower() if reference else (default if default in langs else sorted(langs)[0])
    if ref not in langs:
        return [{'reference': ref, 'error': 'reference language not loaded'}]
    base, report = langs[ref], []
    for lang, entries in sorted(langs.items()):
        if lang == ref:
            continue
        report.append(
            {
                'reference': ref,
                'language': lang,
                'key_space': space,
                'reference_count': len(base),
                'count': len(entries),
                'missing': [shown(base[k][0], names) for k in base if k not in entries],
                'extra': [shown(entries[k][0], names) for k in entries if k not in base],
                'untranslated': [
                    shown(base[k][0], names)
                    for k in base
                    if k in entries
                    and entries[k][0]['value'] == base[k][0]['value']
                    and any(ch.isalpha() for ch in base[k][0]['value'])
                ],
            }
        )
    return report


def resolution_key(text, space):
    """User key (`TOKEN`, `TOKEN [$COND]` or a LOCL hash) -> canonical key in the merge key space."""
    key, cond, folded = split_key(text, 'token')
    if space == 'token':
        return folded
    base = key.lower() if HASH_KEY.fullmatch(key.lower()) else f'{string_to_guid(key):016x}'
    return base + (' ' + cond.lower() if cond else '')


def find_source(sources, ref):
    """A source by 1-based position in merge order, exact label or path."""
    if ref.isdigit() and 1 <= int(ref) <= len(sources):
        return sources[int(ref) - 1]
    hits = [s for s in sources if ref == s.label or (Path(ref).exists() and Path(ref).resolve() == s.path.resolve())]
    if len(hits) != 1:
        raise LocError(f'Source "{ref}" matches {len(hits)} merge sources; use its label or 1-based position')
    return hits[0]


def merge(sources, prefer='last', resolutions=None):
    """Later sources override earlier ones (engine AddFile order) unless prefer='first'.

    resolutions: {user key: ('source', source ref) | ('value', text)} overrides the default per token.
    """
    space = key_space(sources)
    order = sources if prefer == 'last' else list(reversed(sources))
    names = names_of(sources)
    values, conflicts, winners = {}, [], {}
    for s in order:
        for e in s.tokens().values():
            values.setdefault(canonical(e, space), []).append((s, e))
    chosen = {}
    for text, (mode, ref) in (resolutions or {}).items():
        key = resolution_key(text, space)
        if key not in values:
            raise LocError(f'Resolution for "{text}": no merge source defines it')
        if key in chosen:
            raise LocError(f'Several resolutions for "{text}"')
        if mode == 'source':
            src = find_source(sources, ref)
            hit = next((h for h in values[key] if h[0] is src), None)
            if hit is None:
                raise LocError(f'Resolution for "{text}": {src.label} does not define it')
            chosen[key] = (hit, 'source')
        elif mode == 'value':
            s, e = values[key][-1]
            chosen[key] = ((s, {**e, 'value': ref, 'line': None}), 'value')
        else:
            raise LocError(f'Unknown resolution mode {mode}')
    for key, hits in values.items():
        winner, how = chosen.get(key, (hits[-1], 'prefer'))
        winners[key] = winner
        if len({e['value'] for _, e in hits}) > 1 or how != 'prefer':
            conflicts.append(
                {
                    'key': shown(hits[-1][1], names),
                    'chosen': None if how == 'value' else winner[0].label,
                    'value': winner[1]['value'],
                    'resolved_by': how,
                    'values': [{'source': s.label, 'line': e['line'], 'value': e['value']} for s, e in hits],
                }
            )
    return winners, conflicts, names


def parse_resolutions(o):
    """--pick KEY=SOURCE, --value KEY=TEXT and --resolutions JSON {KEY: {"source": ref} | {"value": text}}."""
    out = {}

    def add(key, mode, ref):
        if key in out:
            raise LocError(f'Several resolutions for "{key}"')
        out[key] = (mode, ref)

    if o.resolutions:
        spec = json.loads(Path(o.resolutions).read_text(encoding='utf-8-sig'))
        for key, item in spec.items():
            if not isinstance(item, dict) or len(item.keys() & {'source', 'value'}) != 1:
                raise LocError(f'Resolution for "{key}" needs exactly 1 of "source" or "value"')
            mode = 'source' if 'source' in item else 'value'
            add(key, mode, str(item[mode]))
    for mode, items in (('source', o.pick or []), ('value', o.value or [])):
        for item in items:
            key, sep, ref = item.partition('=')
            if not sep:
                raise LocError(f'Expected KEY=... : {item}')
            add(key, mode, ref)
    return out


def scan_references(paths, exclude, inputs=None):
    """References of every scanned file; `inputs` gets 1 row per given path (a file found under 2 paths counts once)."""
    refs, seen = {}, set(exclude)
    for p in paths:
        row = {'path': str(p), 'files': 0, 'references': 0, 'tokens': set()}
        for f, _ in expand([p]):
            if f.resolve() in seen:
                continue
            seen.add(f.resolve())
            try:
                text, *_ = decode_bytes(f.read_bytes())
            except LocError:
                continue
            if '\0' in text:
                continue  # binary data
            row['files'] += 1
            for m in TOKEN_REF.finditer(text):
                row['references'] += 1
                row['tokens'].add(m.group(1).casefold())
                refs.setdefault(m.group(1).casefold(), {'token': m.group(1), 'uses': []})['uses'].append(
                    {'file': str(f), 'line': text.count('\n', 0, m.start()) + 1}
                )
        if inputs is not None:
            inputs.append({**row, 'tokens': len(row['tokens'])})
    return refs


def unresolved(sources, scan):
    """Script/RUI "#TOKEN" references that no source of a language defines (matched by case-insensitive hash)."""
    inputs = []
    refs = scan_references(scan, {s.path.resolve() for s in sources}, inputs)
    report = []
    for lang, group in sorted(by_language(sources).items()):
        known = {e['hash'] for s in group for e in s.tokens().values()}
        missing = [r for _, r in sorted(refs.items()) if f'{string_to_guid(r["token"]):016x}' not in known]
        report.append({'language': lang, 'referenced': len(refs), 'unresolved': missing})
    return report, refs, inputs


# ---------------------------------------------------------------- fonts


def ttf_codepoints(data, offset=0):
    if data[offset : offset + 4] == b'ttcf':
        count = struct.unpack_from('>I', data, offset + 8)[0]
        cps = set()
        for i in range(count):
            cps |= ttf_codepoints(data, struct.unpack_from('>I', data, offset + 12 + 4 * i)[0])
        return cps
    tables = struct.unpack_from('>H', data, offset + 4)[0]
    cmap = None
    for i in range(tables):
        tag, _, at, _ = struct.unpack_from('>4sIII', data, offset + 12 + 16 * i)
        if tag == b'cmap':
            cmap = at
    if cmap is None:
        raise LocError('This font does not list its characters')
    cps = set()
    for i in range(struct.unpack_from('>H', data, cmap + 2)[0]):
        platform, encoding, sub = struct.unpack_from('>HHI', data, cmap + 4 + 8 * i)
        if (platform, encoding) not in CMAP_ENCODINGS:
            continue
        cps |= cmap_subtable(data, cmap + sub)
    return cps


def cmap_subtable(data, at):
    fmt = struct.unpack_from('>H', data, at)[0]
    cps = set()
    if fmt == 0:
        glyphs = data[at + 6 : at + 262]
        cps = {i for i, g in enumerate(glyphs) if g}
    elif fmt == 4:
        segs = struct.unpack_from('>H', data, at + 6)[0] // 2
        ends = struct.unpack_from(f'>{segs}H', data, at + 14)
        starts = struct.unpack_from(f'>{segs}H', data, at + 16 + 2 * segs)
        deltas = struct.unpack_from(f'>{segs}h', data, at + 16 + 4 * segs)
        ro_at = at + 16 + 6 * segs
        offsets = struct.unpack_from(f'>{segs}H', data, ro_at)
        for s in range(segs):
            for c in range(starts[s], ends[s] + 1):
                if c == 0xFFFF:
                    continue
                if offsets[s]:
                    g = struct.unpack_from('>H', data, ro_at + 2 * s + offsets[s] + 2 * (c - starts[s]))[0]
                    g = (g + deltas[s]) & 0xFFFF if g else 0
                else:
                    g = (c + deltas[s]) & 0xFFFF
                if g:
                    cps.add(c)
    elif fmt == 6:
        first, count = struct.unpack_from('>HH', data, at + 6)
        glyphs = struct.unpack_from(f'>{count}H', data, at + 10)
        cps = {first + i for i, g in enumerate(glyphs) if g}
    elif fmt in (12, 13):
        groups = struct.unpack_from('>I', data, at + 12)[0]
        for i in range(groups):
            start, end, glyph = struct.unpack_from('>III', data, at + 16 + 12 * i)
            if fmt == 13 and not glyph:
                continue
            # Format 12 maps start..end to glyph..; only a code mapped to glyph 0 (.notdef) is absent.
            cps.update(range(start + (fmt == 12 and glyph == 0), end + 1))
    return cps


def font_inputs(paths, fonts):
    """1 row per given --font path: the faces it gave and the codepoints they cover together."""
    rows = []
    for p in paths:
        mine = [f for f in fonts if f['input'] == str(p)]
        rows.append({'path': str(p), 'fonts': len(mine), 'codepoints': len(set().union(*(f['codepoints'] for f in mine)))})
    return rows


def load_fonts(paths, decoder, workdir, warnings):
    fonts = []
    for p in paths:
        for item in _load_fonts([p], decoder, workdir, warnings):
            item['input'] = str(p)
            fonts.append(item)
    return fonts


def _load_fonts(paths, decoder, workdir, warnings):
    fonts = []
    for f, _ in expand(paths):
        suffix = f.suffix.lower()
        if suffix in FONT['file_suffixes']:
            fonts.append({'font': str(f), 'codepoints': ttf_codepoints(f.read_bytes())})
        elif suffix == SRC['table_suffix']:
            table = json.loads(f.read_text(encoding='utf-8-sig'))
            if not isinstance(table, dict) or table.get('type') != FONT['table_type']:
                continue
            cols, uc, fc = table.get('columns', []), FONT['unicode_column'], FONT['face_column']
            if uc not in cols:
                raise LocError(f'{f}: FONT table has no {uc} column')
            ui, fi = cols.index(uc), cols.index(fc) if fc in cols else None
            faces = {}
            for row in table.get('rows', []):
                if row[ui] != '':
                    faces.setdefault(row[fi] if fi is not None else table.get('name'), set()).add(int(row[ui]))
            fonts.extend({'font': f'{f}::{name}', 'codepoints': cps} for name, cps in faces.items())
        elif suffix == SRC['package_suffix']:
            if not Path(decoder).is_file():
                warnings.append(f'{f}: the font of this package cannot be read because {decoder} is missing')
                continue
            folder = workdir or rut_scratch.folder(FORMAT['workdir_prefix'])
            out, why = rut_export(f, FONT['export_type'], decoder, folder)
            if out is None:
                warnings.append(f'{f}: no font could be read from this package ({why[0]})')
                continue
            for item in _load_fonts([out], decoder, workdir, warnings):
                item['font'] = f'{f}::{item["font"].split("::", 1)[-1]}'
                fonts.append(item)
    return fonts


def glyph_report(sources, fonts, names, language=None):
    covered = set().union(*(f['codepoints'] for f in fonts)) if fonts else set()
    space, report = key_space(sources), []
    for lang, group in sorted(by_language(sources).items()):
        if language and lang != language.lower():
            continue
        missing = {}
        for entry, _ in union(group, space).values():
            for ch in entry['value']:
                cp = ord(ch)
                if unicodedata.category(ch) == 'Cc' or cp in covered:
                    continue
                item = missing.setdefault(
                    cp, {'codepoint': f'U+{cp:04X}', 'character': ch, 'name': unicodedata.name(ch, ''), 'keys': []}
                )
                if shown(entry, names) not in item['keys']:
                    item['keys'].append(shown(entry, names))
        report.append({'language': lang, 'missing': [missing[k] for k in sorted(missing)]})
    return report


# ---------------------------------------------------------------- output


def write_new(path, data):
    path = Path(path)
    if path.exists():
        raise LocError(f'This file exists already. Choose a new name: {path}')
    path.parent.mkdir(parents=True, exist_ok=True)
    with open(path, 'xb') as handle:
        handle.write(data)


def output_info(src, path):
    info = {'path': str(path), 'format': src.format, 'encoding': src.codec, 'bom': bool(src.bom),
            'newline': 'crlf' if src.newline == '\r\n' else 'lf'}
    if src.format == 'locl':
        info['installable'] = bool(LOCL['installable'])
        if not info['installable']:
            info['blocker'] = LOCL['install_blocker']
    else:
        info['installable'] = True
    return info


def guard_inputs(out, sources):
    target = Path(out).resolve()
    if any(target == s.path.resolve() for s in sources):
        raise LocError('The new file is one of the loaded files. Choose another name; loaded files are never changed')


def pick_language(sources, language):
    groups = by_language(sources)
    if language:
        group = groups.get(language.lower(), [])
    elif len(groups) == 1:
        group = next(iter(groups.values()))
    else:
        raise LocError(f'Several languages loaded ({sorted(groups)}); pass --language')
    if not group:
        raise LocError(f'No source for language {language}')
    return group


def cmd_load(o, warn):
    sources = load_sources(o.paths, o.decoder, None, warn)
    result = {'sources': [s.summary() for s in sources]}
    if o.entries:
        result['entries'] = [
            {'source': s.label, 'key': e['key'], 'value': e['value'], 'line': e['line'], 'conditional': e['cond']}
            for s in sources
            for e in s.entries.values()
        ]
    return result


def cmd_compare(o, warn):
    sources = load_sources(o.paths, o.decoder, None, warn)
    return {'sources': [s.summary() for s in sources], 'languages': compare(sources, o.reference, names_of(sources))}


def cmd_merge(o, warn):
    sources = pick_language(load_sources(o.paths, o.decoder, None, warn), o.language)
    winners, conflicts, names = merge(sources, o.prefer, parse_resolutions(o))
    result = {'language': sources[0].language, 'sources': [s.label for s in sources], 'tokens': len(winners), 'conflicts': conflicts}
    if o.out:
        guard_inputs(o.out, sources)
        template, sets, unnamed = sources[0], {}, []
        for _, e in winners.values():
            # A token file needs the token name; LOCL rows are named only when some source names their hash.
            name = e['hash'] if template.key_kind == 'hash' else (e['key'] if e['named'] else names.get(e['hash']))
            if name is None:
                unnamed.append(e['key'])
                continue
            sets[name + (' ' + e['cond'] if e['cond'] else '')] = e['value']
        if unnamed:
            warn.append(f'{len(unnamed)} texts are known only by a code, not by a name, and were left out of the new file')
        write_new(o.out, template.render(sets, []))
        result['output'] = output_info(template, o.out)
        result['unnamed'] = unnamed
    return result


def cmd_edit(o, warn):
    src = load_sources([o.file], o.decoder, None, warn)
    if len(src) != 1:
        raise LocError('edit takes 1 language file or LOCL text')
    src = src[0]
    sets, removes = {}, list(o.remove or [])
    for item in o.set or []:
        key, sep, value = item.partition('=')
        if not sep:
            raise LocError(f'--set needs KEY=VALUE: {item}')
        sets[key] = value
    if o.edits:
        spec = json.loads(Path(o.edits).read_text(encoding='utf-8-sig'))
        sets.update(spec.get('set', {}))
        removes += spec.get('remove', [])
    if not sets and not removes:
        raise LocError('Nothing to edit; pass --set, --remove or --edits')
    if src.key_kind == 'hash':
        # LOCL tables are keyed by hash; token names given by the user are hashed the same way the game does.
        hashed = lambda k: k if HASH_KEY.fullmatch(split_key(k, 'hash')[0].lower()) else f'{string_to_guid(split_key(k, "hash")[0]):016x}'
        sets = {hashed(k): v for k, v in sets.items()}
        removes = [hashed(k) for k in removes]
    guard_inputs(o.out, [src])
    write_new(o.out, src.render(sets, removes))
    return {'source': src.summary(), 'set': len(sets), 'removed': len(removes), 'output': output_info(src, o.out)}


def cmd_refs(o, warn):
    sources = load_sources(o.paths, o.decoder, None, warn)
    report, refs, inputs = unresolved(sources, o.scan)
    return {'referenced': len(refs), 'scans': inputs, 'languages': report}


def cmd_glyphs(o, warn):
    sources = load_sources(o.paths, o.decoder, None, warn)
    fonts = load_fonts(o.font, o.decoder, None, warn)
    if not fonts:
        raise LocError('No fonts loaded from --font')
    return {
        'fonts': [{'font': f['font'], 'input': f['input'], 'codepoints': len(f['codepoints'])} for f in fonts],
        'font_inputs': font_inputs(o.font, fonts),
        'languages': glyph_report(sources, fonts, names_of(sources), o.language),
    }


def cmd_check(o, warn):
    sources = load_sources(o.paths, o.decoder, None, warn)
    refs = {}
    result = {'sources': [s.summary() for s in sources]}
    if o.scan:
        result['references'], refs, result['scans'] = unresolved(sources, o.scan)
        result['referenced'] = len(refs)
    # Script references also name LOCL hashes, so reports show tokens instead of bare hashes where possible.
    names = names_of(sources, [r['token'] for r in refs.values()])
    result['compare'] = compare(sources, o.reference, names)
    if o.font:
        fonts = load_fonts(o.font, o.decoder, None, warn)
        result['fonts'] = [{'font': f['font'], 'input': f['input'], 'codepoints': len(f['codepoints'])} for f in fonts]
        result['font_inputs'] = font_inputs(o.font, fonts)
        result['glyphs'] = glyph_report(sources, fonts, names, o.language)
    return result


def parser():
    p = argparse.ArgumentParser(prog='relocalize', description='ReLocalize: localization for TF|2 and Apex S3')
    p.add_argument('--decoder', default=str(DECODER), help='resource_universal.exe used to export LOCL/FONT from .rpak')
    sub = p.add_subparsers(dest='command', required=True)
    s = sub.add_parser('load', help='Load sources and report format, encoding and entries')
    s.add_argument('paths', nargs='+')
    s.add_argument('--entries', action='store_true', help='Include every entry')
    s = sub.add_parser('compare', help='Compare languages against a reference language')
    s.add_argument('paths', nargs='+')
    s.add_argument('--reference', help=f"Reference language (default {FORMAT['compare']['default_reference_language']} when loaded)")
    s = sub.add_parser('merge', help='Merge sources of 1 language with conflict reporting')
    s.add_argument('paths', nargs='+')
    s.add_argument('--language')
    s.add_argument('--prefer', choices=('last', 'first'), default='last', help='Which source wins a conflict')
    s.add_argument('--out', help='New file; the first source is the layout/encoding template')
    s.add_argument('--pick', action='append', metavar='KEY=SOURCE', help='Take KEY from SOURCE (label, path or 1-based position)')
    s.add_argument('--value', action='append', metavar='KEY=TEXT', help='Use TEXT for KEY')
    s.add_argument('--resolutions', metavar='JSON', help='{KEY: {"source": SOURCE} | {"value": TEXT}}')
    s = sub.add_parser('edit', help='Set or remove entries and write a new file')
    s.add_argument('file')
    s.add_argument('--set', action='append', metavar='KEY=VALUE')
    s.add_argument('--remove', action='append', metavar='KEY')
    s.add_argument('--edits', help='JSON {"set": {key: value}, "remove": [key]}')
    s.add_argument('--out', required=True)
    s = sub.add_parser('refs', help='Find "#TOKEN" references in scripts/RUI data missing from each language')
    s.add_argument('paths', nargs='+')
    s.add_argument('--scan', nargs='+', required=True)
    s = sub.add_parser('glyphs', help='Find characters the target fonts cannot draw')
    s.add_argument('paths', nargs='+')
    s.add_argument('--font', nargs='+', required=True)
    s.add_argument('--language')
    s = sub.add_parser('check', help='compare + refs + glyphs in 1 report')
    s.add_argument('paths', nargs='+')
    s.add_argument('--reference')
    s.add_argument('--scan', nargs='+')
    s.add_argument('--font', nargs='+')
    s.add_argument('--language')
    return p


COMMANDS = {
    'load': cmd_load,
    'compare': cmd_compare,
    'merge': cmd_merge,
    'edit': cmd_edit,
    'refs': cmd_refs,
    'glyphs': cmd_glyphs,
    'check': cmd_check,
}


def main(args):
    o = parser().parse_args(args)
    warnings = []
    try:
        result = {'ok': True, 'command': o.command, **COMMANDS[o.command](o, warnings)}
        result['errors'] = []
    except (LocError, OSError, struct.error, json.JSONDecodeError) as exc:
        result = {'ok': False, 'command': o.command, 'errors': [str(exc)]}
    for s in result.get('sources', []) if isinstance(result.get('sources'), list) else []:
        if isinstance(s, dict) and not s.get('lossless', True):
            warnings.append(f'{s["path"]}: this file cannot be written back exactly as it is stored')
    result['warnings'] = warnings
    print(json.dumps(result, ensure_ascii=True))
    return 0 if result['ok'] else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))

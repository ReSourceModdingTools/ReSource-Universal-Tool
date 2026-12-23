"""Engine evidence for the sequence creator: registered Squirrel API, native
entity catalog, optional code constants, and the RUT package asset locator.

Nothing here names an engine API or class; every fact is read from the evidence
files. Paths come from arguments, RESOURCE_SEQUENCE_EVIDENCE, or the retained
reference root, and each loaded file is identified by SHA-256 in reports.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import rut_paths
import hashlib
import json
import os
import re
import subprocess
from pathlib import Path

DEFAULT_ROOT = Path.home() / '.claude/skills/resource/references'
SYMBOLS = 'squirrel-registered-api/symbols.jsonl'
CATALOG = 's3-entity-catalog-2026-12-07/catalog.json'
_CONST = re.compile(r'^\s*global\s+const\s+\w+\s+([A-Za-z_]\w*)\s*=\s*(.+?)\s*$')


def _sha(path):
    digest = hashlib.sha256()
    with open(path, 'rb') as handle:
        for block in iter(lambda: handle.read(1 << 20), b''):
            digest.update(block)
    return digest.hexdigest()


def _strip_names(text):
    """'void functionref( entity a ) cb' style entries count as one argument each."""
    depth, out = 0, []
    for ch in text or '':
        depth += ch == '('
        depth -= ch == ')'
        out.append(ch if depth == 0 or ch in '()' else '')
    return ''.join(out)


def _arity(text):
    text = (text or '').strip()
    if not text or text == 'void':
        return None
    return len([part for part in text.split(',') if part.strip()])


class Evidence:
    def __init__(self, symbols, catalog, constants=None, sources=None):
        self.apis = {}
        for row in symbols:
            self.apis.setdefault(row['name'], []).append(row)
        self.classes = {}
        for row in catalog.get('rows', []):
            names = row.get('aliases_same_native_class') or [row['classname']]
            if isinstance(names, str):
                names = json.loads(names.replace("'", '"'))
            for name in {row['classname'], *names}:
                self.classes[name] = {
                    'classname': name,
                    'native_class': row.get('native_class'),
                    'category': row.get('category'),
                    'evidence': row.get('evidence'),
                }
        self.constants = constants
        self.sources = sources or []
        self.scripts = None  # ScriptIndex of the installed game scripts, when a game folder is given

    def api(self, name):
        """Verification facts for one API name: a registered native, else a function the
        installed game scripts define. Argument counts the game scripts actually pass are
        evidence too (some registered declarations disagree with real calls)."""
        rows = self.apis.get(name)
        script = self.scripts.function(name) if self.scripts else None
        if not rows and script:
            return {
                'name': name,
                'verified': True,
                'variants': len(script['files']),
                'arities': script['arities'],
                'documented_parameters': script['parameters'],
                'native_names': [],
                'script_files': script['files'],
                'vm_hint': [],
            }
        # Code-registered functions missing from the symbol list still count when the game's own scripts call them.
        called = sorted(self.scripts.call_arities(name)) if self.scripts and not rows else []
        if called:
            return {
                'name': name,
                'verified': True,
                'variants': 1,
                'arities': called,
                'documented_parameters': [],
                'native_names': [],
                'called_by_scripts': True,
                'vm_hint': [],
            }
        if not rows:
            reason = 'Not in registered Squirrel API evidence'
            if not self.scripts:
                reason += ' and no game scripts were given to check it against'
            # 'unchecked': not proof that it is missing, only that nothing here can tell.
            return {'name': name, 'verified': False, 'unchecked': not self.scripts, 'reason': reason}
        usable = [r for r in rows if not r.get('source_marks_unimplemented')]
        if not usable:
            return {'name': name, 'verified': False, 'reason': 'Every registered variant is marked unimplemented'}
        natives = sorted({r.get('native_name') or '' for r in usable})
        return {
            'name': name,
            'verified': True,
            'variants': len(usable),
            # Both the declaration and the documented signature are evidence; accept either arity.
            'arities': sorted(
                {
                    a
                    for r in usable
                    for a in (_arity(r.get('parameters')), _arity(_strip_names(r.get('documented_parameters'))))
                    if a is not None
                }
            ),
            'documented_parameters': sorted({r.get('documented_parameters') or '' for r in usable}),
            'native_names': natives,
            'vm_hint': sorted({vm for n in natives for vm in ('server', 'client') if vm in n.lower()}),
        }

    def accepts(self, name, count):
        """True when `count` arguments are valid for `name`: declared, documented, or used by
        real calls in the installed game scripts (some registered declarations disagree with them)."""
        fact = self.api(name)
        if not fact['verified']:
            return False
        if not fact['arities'] or count in fact['arities']:
            return True
        return bool(self.scripts) and count in self.scripts.call_arities(name)

    def handler_signature(self, name):
        """Parameter list of the functionref callback `name` takes (native docs, else game scripts)."""
        texts = list(self.api(name).get('documented_parameters') or [])
        for text in texts:
            match = re.search(r'functionref\s*\(([^)]*)\)', text)
            if match:
                return match.group(1).strip()
        return None

    def entity_class(self, name):
        return self.classes.get(name)

    def constant(self, name):
        """True when code constants or game scripts define it; False only when the code constants file
        was given and neither has it (engine constants live there, not in scripts); else None."""
        found = (self.constants is not None and name in self.constants) or bool(
            self.scripts and self.scripts.constant(name)
        )
        if found:
            return True
        return False if self.constants is not None else None


_COMMENT = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"', re.S)
_DEFINE = re.compile(r'\bfunction\s+([A-Za-z_]\w*)\s*\(')
SCRIPT_FOLDERS = ('platform/scripts/vscripts', 'scripts/vscripts')


def _args(text, start):
    """(argument count, parameter text) of the bracketed list opening just before `start`."""
    depth, vec, count, seen = 0, 0, 0, False
    prev = '('
    for index in range(start, min(len(text), start + 4000)):
        ch = text[index]
        if ch in '([{':
            depth += 1
        elif ch == '<' and prev in '(,=':
            vec += 1
        elif ch == '>' and vec:
            vec -= 1
        elif ch in ')]}':
            if depth == 0:
                return (count + 1 if seen else 0), text[start:index]
            depth -= 1
        elif ch == ',' and depth == 0 and not vec:
            count += 1
        if not ch.isspace():
            seen = True
            prev = ch
    return None, ''


class ScriptIndex:
    """Functions the installed game scripts define, and argument counts their real calls use."""

    def __init__(self, folders):
        self.folders = [str(f) for f in folders]
        parts, self.defined = [], {}
        for folder in folders:
            for path in sorted(Path(folder).rglob('*')):
                if path.suffix not in ('.nut', '.gnut') or not path.is_file():
                    continue
                code = _COMMENT.sub(lambda m: '""' if m.group(0).startswith('"') else ' ', path.read_text(encoding='utf-8', errors='replace'))
                for match in _DEFINE.finditer(code):
                    count, params = _args(code, match.end())
                    if count is None:
                        continue
                    row = self.defined.setdefault(match.group(1), {'files': [], 'arities': [], 'parameters': []})
                    row['files'].append(str(path.relative_to(folder)))
                    row['parameters'].append(' '.join(params.split()))
                    # Defaults make trailing parameters optional: every count from required to all is callable.
                    required = len([p for p in params.split(',') if p.strip() and '=' not in p]) if count else 0
                    row['arities'] = sorted(set(row['arities']) | set(range(required, count + 1)))
                parts.append(code)
        self.text = '\n'.join(parts)
        # Enum members are script constants too.
        self.enums = {
            m
            for body in re.findall(r'\benum\s+\w+\s*\{([^}]*)\}', self.text)
            for m in re.findall(r'^\s*([A-Za-z_]\w*)', body, re.M)
        }
        self._calls = {}

    def function(self, name):
        return self.defined.get(name)

    def constant(self, name):
        return bool(re.search(r'\bconst\s+(?:\w+\s+)?' + re.escape(name) + r'\s*=', self.text)) or name in self.enums


    def call_arities(self, name):
        if name not in self._calls:
            found = set()
            for match in re.finditer(r'(?<![\w])' + re.escape(name) + r'\s*\(', self.text):
                head = self.text[max(0, match.start() - 12) : match.start()]
                if re.search(r'function\s*$', head):
                    continue  # a definition, not a call
                count, _ = _args(self.text, match.end())
                if count is not None:
                    found.add(count)
            self._calls[name] = found
        return self._calls[name]


def script_folders(game_roots):
    """Game script folders under the given game folders (the folder itself when it is one)."""
    out = []
    for root in game_roots or ():
        root = Path(root)
        for candidate in [root] + [root / sub for sub in SCRIPT_FOLDERS]:
            if candidate.is_dir() and candidate.name == 'vscripts':
                out.append(candidate)
                break
    return out


def load(root=None, *, symbols=None, catalog=None, code_constants=None, game_roots=()):
    root = Path(root or os.environ.get('RESOURCE_SEQUENCE_EVIDENCE') or DEFAULT_ROOT)
    symbols = Path(symbols or root / SYMBOLS)
    catalog = Path(catalog or root / CATALOG)
    for path in (symbols, catalog):
        if not path.is_file():
            raise ValueError('ReDirect data is missing. Reinstall RUT.')
    rows = [json.loads(line) for line in symbols.read_text(encoding='utf-8').splitlines() if line.strip()]
    sources = [
        {'role': 'squirrel_api', 'path': str(symbols), 'sha256': _sha(symbols)},
        {'role': 'entity_catalog', 'path': str(catalog), 'sha256': _sha(catalog)},
    ]
    constants = None
    code_constants = code_constants or os.environ.get('RESOURCE_SEQUENCE_CODECONSTS')
    if code_constants:
        path = Path(code_constants)
        if not path.is_file():
            raise ValueError('The game constants file could not be found. Check the file chosen in Settings.')
        constants = {}
        for line in path.read_text(encoding='utf-8', errors='replace').splitlines():
            match = _CONST.match(line)
            if match:
                constants[match.group(1)] = match.group(2)
        sources.append({'role': 'code_constants', 'path': str(path), 'sha256': _sha(path)})
    evidence = Evidence(rows, json.loads(catalog.read_text(encoding='utf-8')), constants, sources)
    folders = script_folders(game_roots)
    if folders:
        evidence.scripts = ScriptIndex(folders)
        sources += [{'role': 'game_scripts', 'path': str(f)} for f in folders]
    return evidence


def host_executable():
    """The RUT native host published by the worker, else this install's build."""
    configured = os.environ.get('RESOURCE_RESEARCH_HOST')
    return (Path(__file__).resolve().parents[2] / 'build/resource_universal.exe')


def locate_names(names, *, cache=None, host=None):
    """Exact-name lookup through the existing `R locate` asset locator."""
    names = sorted(set(names))
    if not names:
        return {'status': 'ok', 'results': {}}
    host = Path(host) if host else host_executable()
    if not host.is_file():
        return {'status': 'unavailable', 'reason': 'Game files were not checked: part of RUT is missing. Reinstall RUT.', 'detail': 'native host not found: ' + str(host), 'results': {}}
    cache = Path(cache) if cache else host.parent / 'resource-assets.cache'
    # The host makes the index of the installed game itself when it is missing or old.
    command = [str(host), 'locate', '--cache', str(cache)]
    for name in names:
        command += ['--name-exact', name]
    done = subprocess.run(command, capture_output=True, text=True, encoding='utf-8', errors='replace')
    if done.returncode:
        return {
            'status': 'failed',
            'reason': 'Game files could not be checked. See the job log.',
            'detail': (done.stderr or done.stdout).strip()[-2000:],
            'results': {},
        }
    text = done.stdout
    report = json.loads(text[text.index('{') :])
    results = {
        row['query']: {
            'resolved': bool(row.get('candidates')),
            'ambiguous': row.get('ambiguous', False),
            'candidates': row.get('candidates', []),
        }
        for row in report.get('queries', [])
    }
    return {'status': 'ok', 'cache': str(cache), 'results': results}

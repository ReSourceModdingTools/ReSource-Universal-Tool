"""Which converted widgets end themselves although the widget they replace does not.

A RUI callback ends its own instance through service 0 of the RUI service table (its first argument). After that every
RuiSet* on the handle is a script error, so a script that keeps the handle needs a new instance per update. The answer
is read from the native callbacks, not from a list of names.
"""

import os
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402,F401  (finds every scripts folder and the workspace)
import rut_scratch  # noqa: E402

VOLATILE = {'rax', 'rcx', 'rdx', 'r8', 'r9', 'r10', 'r11'}
INSTRUCTION = re.compile(r'\s*[0-9a-fx]+:\s+[0-9a-f]+\s+(\w+)\s*(.*)')


def ends_itself(listing):
    """Whether a callback listing uses service 0 of the table in its first argument."""
    services = {'rcx'}
    for line in listing.splitlines():
        if not (found := INSTRUCTION.match(line)):
            continue
        mnemonic, operands = found[1], found[2].strip()
        read = re.search(r'qword ptr \[(\w+)\]$', operands)
        if read and read[1] in services and mnemonic in ('mov', 'call', 'jmp'):
            return True
        copy = re.match(r'(r\w+), (r\w+)$', operands)
        if mnemonic == 'mov' and copy:
            if copy[2] in services:
                services.add(copy[1])
            else:
                services.discard(copy[1])
        if mnemonic == 'call':
            services -= VOLATILE
    return False


def _listings(wanted):
    """{(module, name): listing} for [(module path, names)], decoded in 1 run."""
    from native_analysis import Image, isolated_decode, wheel_default
    from rui_preview_bindings import _callback_span

    jobs, keys = [], []
    for path, names in wanted:
        image = Image(path)
        inventory = image.inventory()
        exports = {row['name']: row['rva'] for row in inventory['exports'] if not row['forwarder']}
        for name in names & exports.keys():
            rva = exports[name]
            code = image.pe.read(rva, _callback_span(image, inventory, rva))
            jobs.append((image.sha[:16], f'callback_{len(jobs)}', image.pe.image_base + rva, code, image.sha))
            keys.append((path, name))
    if not jobs:
        return {}
    with rut_scratch.TemporaryDirectory(prefix='resource-rui-lifetime-') as scratch:
        rows = isolated_decode(jobs, Path(scratch), wheel_default(), os.cpu_count() or 1)
        return {key: (Path(scratch) / row['assembly']).read_text(encoding='ascii') for key, row in zip(keys, rows, strict=True)}


def restarted_sources(replacements, retail_module, native_modules):
    """Of {native widget route: Titanfall 2 widget route}, the native ones that live on while the replacement ends itself."""
    names = {source: (Path(source).stem, Path(widget).stem) for source, widget in replacements.items()}
    native = {name for name, _ in names.values()}
    found = _listings([(retail_module, {name for _, name in names.values()}), *((path, native) for path in native_modules)])
    result = []
    for source, (own, replacement) in sorted(names.items()):
        listing = next((found[path, own] for path in native_modules if (path, own) in found), None)
        if listing is None or (retail_module, replacement) not in found:
            continue
        if ends_itself(found[retail_module, replacement]) and not ends_itself(listing):
            result.append(source)
    return result

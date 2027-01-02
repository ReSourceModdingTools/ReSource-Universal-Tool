"""Resolve static classic-v39 callback bindings through ReSource Native Analysis."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)
import rut_scratch  # noqa: E402


import json
from functools import lru_cache
from collections import Counter, defaultdict
from pathlib import Path
import math
import os
import re
import struct
import sys
from tempfile import NamedTemporaryFile, gettempdir

_INSTRUCTION = re.compile(r'^([0-9a-f]+):\s+([0-9a-f]+)\s+(\S+)(?:\s+(.*))?$')
_MEMORY = re.compile(r'(?:\w+ ptr )?\[([a-z0-9]+)(?: \+ (0x[0-9a-f]+|[0-9]+))?\]$')
_INTEGER_FORMAT = re.compile(r'%([diu])')
_SINGLE_STRING_FORMAT = re.compile(r'(?:[^%]|%%)*%s(?:[^%]|%%)*')
_ALIASES = {}
for root, dword in zip(
    ('rax', 'rbx', 'rcx', 'rdx', 'rsi', 'rdi', 'rbp', 'rsp'), ('eax', 'ebx', 'ecx', 'edx', 'esi', 'edi', 'ebp', 'esp')
):
    _ALIASES[root] = _ALIASES[dword] = root
for index in range(8, 16):
    _ALIASES[f'r{index}'] = _ALIASES[f'r{index}d'] = f'r{index}'
_VOLATILE = ('rax', 'rcx', 'rdx', 'r8', 'r9', 'r10', 'r11')


def _memory(operand, registers):
    match = _MEMORY.fullmatch(operand)
    if not match:
        return None, 0
    return registers.get(_ALIASES.get(match[1])), int(match[2] or '0', 0)


def _env_value(name, default):
    """Environment switches resolve through the worker so names from before the rsr rename still apply."""
    root = str(Path(__file__).resolve().parents[3])
    for entry in (root, str(rut_paths.ROOT / 'foundation/scripts')):
        if entry not in sys.path:
            sys.path.insert(0, entry)
    from universal_worker import env_value

    return env_value(name, default)


@lru_cache(maxsize=None)
def _language_text(folder, label, missing):
    """Language text of the mod and install a package folder belongs to; missing is part of the key so a token without
    text is searched for in the packages once."""
    from formats.localization import language_sources

    return language_sources.load(language_sources.owner_roots(folder / '_'), label, missing, search=bool(missing))


def _language_tokens(source, wanted):
    """{token without #, lower case: text} of the wanted tokens that have text."""
    label = _env_value('RSR_RUI_PREVIEW_LANGUAGE', 'english')
    wanted = {x.lstrip('#').casefold() for x in wanted}
    if not wanted:
        return {}
    text = _language_text(source.parent, label, ())
    if missing := tuple(sorted(x for x in wanted if text.get(x) is None)):
        text = _language_text(source.parent, label, missing)
    return {x: found for x in wanted if (found := text.get(x)) is not None}


def _defaults_strings(sections, report):
    location = report.get('section_locations', {}).get('defaults')
    values = sections.get('defaults', b'')
    if not location:
        return {}
    base = location['offset']
    strings = {}
    for link in report['relocations']:
        start, end = link['source_offset'] - base, link['target_offset'] - base
        if (
            link['source_page'] == link['target_page'] == location['page']
            and 0 <= start < report['counts']['defaults_bytes']
            and 0 <= end < len(values)
        ):
            stop = values.find(b'\0', end)
            if stop != -1:
                strings[start] = values[end:stop].decode('utf-8', 'replace')
    return strings


def _callback_span(binary, inventory, start):
    """Include contiguous x64 chained unwind fragments owned by this export."""
    functions = {row['rva']: row for row in inventory['functions']}
    following = min((row['rva'] for row in inventory['exports'] if row['rva'] > start), default=start + 65536)
    root = functions.get(start)
    if root is None:
        return min(following - start, 128)
    end = start + root['bytes']
    owners = {(start, end, root['unwind'])}
    while end < following:
        fragment = functions.get(end)
        if fragment is None:
            break
        try:
            at = binary.offset(fragment['unwind'], 4)
            version_flags, _, codes, _ = struct.unpack_from('<4B', binary.data, at)
            if version_flags >> 3 != 4 or version_flags & 7 not in (1, 2):
                break
            chain = fragment['unwind'] + 4 + ((codes + 1) & ~1) * 2
            owner = struct.unpack_from('<III', binary.data, binary.offset(chain, 12))
        except (ValueError, struct.error):
            break
        next_end = end + fragment['bytes']
        if owner not in owners or next_end > following:
            break
        owners.add((end, next_end, fragment['unwind']))
        end = next_end
    return end - start


def _integer_value(offset, defaults, overrides):
    default = struct.unpack_from('<i', defaults, offset)[0] if offset + 4 <= len(defaults) else None
    value = overrides.get(str(offset), default)
    return value if type(value) is int and -(1 << 31) <= value < (1 << 31) else default


def _with_values(defaults, values):
    data = bytearray(defaults)
    for offset, value in values.items():
        data[offset : offset + len(value)] = value
    return bytes(data)


def _forward_target(operand):
    return int(operand, 16) if re.fullmatch(r'0x[0-9a-f]+', operand) else 0


class _DimensionTrace:
    """Track only proven stores to the callback's 16-byte dimension entries."""

    def __init__(self, size_input):
        self.vectors = {}
        self.entries = {}
        self.size_input = size_input

    def instruction(self, operation, operands, registers, numeric, binary, next_address):
        if len(operands) < 2:
            return
        dest, source = operands[:2]
        base, offset = _memory(dest, registers)
        if base == ('dimensions',) and operation in ('movaps', 'movups') and offset % 16 == 0:
            value = self.vectors.get(source)
            if value and offset >= 0:
                self.entries[offset // 16] = value
        if not dest.startswith('xmm'):
            return
        previous = self.vectors.pop(dest, None)
        value = previous if dest == source else self.vectors.get(source)
        relative = _MEMORY.fullmatch(source)
        if operation in ('movaps', 'movups', 'movss', 'mulss', 'divss') and relative and relative[1] == 'rip':
            rva = next_address + int(relative[2] or '0', 0) - binary.pe.image_base
            size = 16 if operation in ('movaps', 'movups') else 4
            try:
                at = binary.offset(rva, size)
                values = struct.unpack_from('<4f' if size == 16 else '<f', binary.data, at)
                value = ('vector', values)
            except (ValueError, struct.error):
                value = None
        if operation in ('xorps', 'pxor') and dest == source:
            self.vectors[dest] = ('vector', (0.0, 0.0, 0.0, 0.0))
        elif operation in ('movaps', 'movups', 'movss') and value:
            self.vectors[dest] = value
        elif operation in ('cvtdq2ps', 'movd') and numeric.get(dest) is not None:
            self.vectors[dest] = ('vector', (float(numeric[dest]),))
        elif operation == 'movq' and self.size_input:
            slot, pixels = self.size_input
            if _memory(source, registers) == (('instance',), slot):
                self.vectors[dest] = ('vector', (*pixels, 0.0, 0.0))
        elif operation == 'pshufd' and len(operands) == 3 and value and value[0] == 'vector' and len(value[1]) == 4:
            selector = int(operands[2], 0)
            if 0 <= selector <= 255:
                self.vectors[dest] = ('vector', tuple(value[1][(selector >> (2 * i)) & 3] for i in range(4)))
        elif operation in ('mulss', 'divss') and previous and value and previous[0] == value[0] == 'vector':
            a, b = previous[1][0], value[1][0]
            if operation == 'mulss' or b:
                self.vectors[dest] = ('vector', (a * b if operation == 'mulss' else a / b,))
        elif (
            operation == 'shufps'
            and operands[2:] == ['0']
            and previous
            and value
            and previous[0] == value[0] == 'vector'
        ):
            self.vectors[dest] = ('vector', (previous[1][0],) * 2 + (value[1][0],) * 2)

    def call(self, slot, registers):
        for index in range(6):
            self.vectors.pop(f'xmm{index}', None)
        offsets = [registers.get(name) for name in ('rdx', 'r8', 'r9')]
        if slot == 0x20 and offsets[0] and offsets[0][0] == 'immediate':
            self.vectors['xmm0'] = ('text_job', offsets[0][1])
        elif slot == 0x28 and all(arg and arg[0] == 'immediate' for arg in offsets):
            self.vectors['xmm0'] = ('bounds', tuple(arg[1] for arg in offsets))

    def export(self):
        result = {}
        for index, (tag, value) in self.entries.items():
            if tag == 'vector':
                if len(value) != 4 or not all(math.isfinite(x) and 0 <= x for x in value):
                    continue
                result[index] = {'size': [value[0], value[2]]}
            else:
                result[index] = {tag: value}
        return result


# Text producers whose result the native API accepts as another call's input.
_TEXT_EXPRESSIONS = ('localize', 'uppercase', 'format_string')


def _bindings(lines, binary, strings, arguments, integer, size_input=None, retail=False, text_outputs=()):
    """Trace typed producers through the native callback's supported API calls."""
    registers = {'rcx': ('api',), 'r9': ('instance',), 'rsp': ('stack',)}
    stack = {}
    bindings = defaultdict(set)
    decoded = [match.groups() for line in lines.splitlines() if (match := _INSTRUCTION.match(line))]
    prior = {int(row[0], 16): previous for previous, row in zip(decoded, decoded[1:])}
    numeric = {}
    dimensions = _DimensionTrace(size_input)
    comparison = None
    skip_until = 0
    branch_exit = None
    forward = {}
    unreachable = False
    positions = {int(row[0], 16): index for index, row in enumerate(decoded)}
    for address, raw, operation, operands in decoded:
        pc = int(address, 16)
        if unreachable:
            incoming = forward.get(pc)
            if incoming is None:
                continue
            registers, stack = incoming
            numeric.clear()
            unreachable = False
        if pc < skip_until:
            continue
        operands = (operands or '').split(', ')
        destination = operands[0]
        register = _ALIASES.get(destination)
        if operation == 'ret' or (operation == 'jmp' and register):
            unreachable = True
            continue
        if operation.startswith('j') and operation != 'jmp':
            target = _forward_target(destination)
            if target > pc:
                forward.setdefault(target, (dict(registers), dict(stack)))
        if operation == 'jmp' and (target := _forward_target(destination)) > pc and target in positions:
            # A common epilogue may store a localized value calculated in a
            # branch whose straight-line successor carries another expression.
            for _, _, op, args in decoded[positions[target] : positions[target] + 2]:
                fields = (args or '').split(', ')
                if op != 'mov' or len(fields) != 2:
                    break
                dest, source = fields
                owner, offset = _memory(dest, registers)
                result = registers.get(_ALIASES.get(source))
                if (
                    owner == ('instance',)
                    and dest.startswith('qword ptr ')
                    and result
                    and result[0] in ('localize', 'uppercase')
                ):
                    bindings['text', offset].add(result)
                    break
                if _ALIASES.get(dest) != 'rcx':
                    break
        if operation == 'ucomiss' and len(operands) == 2:
            left, right = (numeric.get(operand) for operand in operands)
            comparison = left == right if left is not None and right is not None else None
            continue
        if operation in ('je', 'jne') and comparison is not None:
            target = _forward_target(destination)
            # A forward conditional over an unconditional branch is an if/else.
            previous = prior.get(target)
            join = _forward_target(previous[3]) if previous and previous[2] == 'jmp' else 0
            if pc < target < join and join in prior:
                if comparison == (operation == 'je'):
                    skip_until = target
                else:
                    # Follow the else edge when its terminating jump is encountered.
                    branch_exit = (int(previous[0], 16), join)
            comparison = None
            continue
        if operation == 'jmp' and branch_exit and branch_exit[0] == pc:
            _, skip_until = branch_exit
            branch_exit = None
            continue
        if operation in ('cmp', 'test', 'call'):
            comparison = None
        if destination.startswith('xmm'):
            if operation in ('xorps', 'pxor') and len(operands) == 2 and operands[1] == destination:
                numeric[destination] = 0
            elif operation == 'movd' and len(operands) == 2:
                base, offset = _memory(operands[1], registers)
                if base == ('instance',) and arguments.get(offset, {}).get('kind') in (3, 4):
                    numeric[destination] = integer(offset)
                else:
                    numeric.pop(destination, None)
            elif operation == 'cvtdq2ps' and len(operands) == 2:
                if operands[1] in numeric:
                    numeric[destination] = numeric[operands[1]]
                else:
                    numeric.pop(destination, None)
            else:
                numeric.pop(destination, None)
        dimensions.instruction(operation, operands, registers, numeric, binary, pc + len(raw) // 2)
        if operation in ('call', 'jmp'):
            base, slot = _memory(destination, registers)
            arg = registers.get('rdx')
            result = None
            if base == ('api',) and slot == 0x18:
                result = ('dimensions',)
            if base == ('api',) and arg:
                if slot == (0x78 if retail else 0x90) and arg[0] in ('string', 'argument'):
                    result = ('image', arg)
                elif not retail and slot == 0x40 and arg[0] == 'string' and _INTEGER_FORMAT.fullmatch(arg[1]):
                    number = registers.get('r8')
                    if number and number[0] == 'integer':
                        result = ('number', arg[1][-1], number)
                elif not retail and slot == 0x40 and arg[0] == 'string' and _SINGLE_STRING_FORMAT.fullmatch(arg[1]):
                    value = registers.get('r8')
                    if value and value[0] in ('localize', 'uppercase'):
                        result = ('format_string', arg[1], value)
                elif not retail and slot == 0x48 and arg[0] in ('string', 'argument') + _TEXT_EXPRESSIONS:
                    format_args = tuple(registers.get(reg) for reg in ('r8', 'r9')) + tuple(
                        stack.get(at) for at in (0x20, 0x28, 0x30)
                    )
                    result = ('localize', arg, format_args)
                elif not retail and slot == 0x50 and arg[0] == 'localize':
                    result = ('uppercase', arg)
            if operation == 'jmp':
                continue
            dimensions.call(slot if base == ('api',) else None, registers)
            for volatile in _VOLATILE:
                registers.pop(volatile, None)
            stack.clear()
            for index in range(6):
                numeric.pop(f'xmm{index}', None)
            if result:
                registers['rax'] = result
        elif operation in ('mov', 'lea') and len(operands) == 2:
            source = operands[1]
            source_value = registers.get(_ALIASES.get(source))
            source_base, source_offset = _memory(source, registers)
            dest_base, dest_offset = _memory(destination, registers)
            if operation == 'mov' and dest_base == ('instance',) and source_value:
                kind = source_value[0]
                if kind == 'image' and destination.startswith('dword ptr '):
                    bindings['images', dest_offset].add(source_value[1])
                elif destination.startswith('qword ptr '):
                    if kind in ('localize', 'uppercase', 'format_string'):
                        bindings['text', dest_offset].add(source_value)
                    elif dest_offset in text_outputs and kind in ('number', 'argument', 'string'):
                        bindings['text', dest_offset].add(('localize', source_value, (None,) * 5))
            if operation == 'mov' and dest_base == ('stack',):
                stack[dest_offset] = source_value
            if register is None:
                continue
            relative = _MEMORY.fullmatch(source)
            if operation == 'lea' and relative and relative[1] == 'rip':
                rva = int(address, 16) + len(raw) // 2 + source_offset - binary.pe.image_base
                try:
                    value = binary.cstring(rva)
                    if not any(ord(c) < 32 for c in value):
                        source_value = ('string', value)
                except (ValueError, UnicodeError):
                    pass
            elif operation == 'mov' and re.fullmatch(r'0x[0-9a-f]+|[0-9]+', source):
                source_value = ('immediate', int(source, 0))
            elif operation == 'lea' and source_base and source_base[0] == 'immediate':
                source_value = ('immediate', source_base[1] + source_offset)
            elif operation == 'mov' and source_base == ('instance',):
                kind = arguments.get(source_offset, {}).get('kind')
                if source.startswith('qword ptr '):
                    if kind in (1, 2, 12):
                        source_value = ('argument', source_offset)
                    elif source_offset in strings:
                        source_value = ('string', strings[source_offset])
                elif source.startswith('dword ptr ') and kind in (3, 4):
                    source_value = ('integer', source_offset)
            registers.pop(register, None)
            if source_value:
                registers[register] = source_value
        elif (
            register
            and register != 'rsp'
            and operation not in ('cmp', 'test', 'push')
            and not operation.startswith('j')
        ):
            registers.pop(register, None)
    return (
        {(kind, offset): next(iter(values)) for (kind, offset), values in bindings.items() if len(values) == 1},
        dimensions.export(),
        bindings,
    )


def _named_images(lines, binary, strings, retail=False):
    """Every picture name that can reach the image lookup on any path through the callback.

    `_bindings` follows 1 path, so at a place where paths meet it keeps 1 of the names. Here each lookup is traced back
    over all paths that lead to it: a widget that picks its picture in an `if` or a `switch` names them all.
    """
    decoded = [match.groups() for line in lines.splitlines() if (match := _INSTRUCTION.match(line))]
    positions = {int(row[0], 16): at for at, row in enumerate(decoded)}
    before = [[] for _ in decoded]
    tables = []
    for at, (_, _, operation, operands) in enumerate(decoded):
        if at + 1 < len(decoded) and operation not in ('jmp', 'ret', 'int3', 'ud2'):
            before[at + 1].append(at)
        if operation.startswith('j'):
            target = positions.get(_forward_target(operands or ''))
            if target is not None:
                before[target].append(at)
            elif operation == 'jmp':
                tables.append(at)
    # The blocks of a jump table are reached from its jump, which does not name them.
    for at in range(1, len(decoded)):
        before[at] = before[at] or tables

    def place(operand):
        """A register, or a slot of the stack frame that keeps one."""
        if operand in _ALIASES:
            return _ALIASES[operand]
        memory = _MEMORY.fullmatch(operand)
        return ('stack', int(memory[2] or '0', 0)) if memory and _ALIASES.get(memory[1]) == 'rsp' else None

    def reaching(at, wanted):
        """What `wanted` can hold when instruction `at` starts."""
        found, seen = set(), set()
        todo = [(previous, wanted) for previous in before[at]]
        if not at:
            found.add(('entry', wanted))
        while todo:
            step = todo.pop()
            if step in seen:
                continue
            seen.add(step)
            index, name = step
            address, raw, operation, operands = decoded[index]
            operands = (operands or '').split(', ')
            keeps = True
            if operation == 'call':
                keeps = name not in _VOLATILE
            elif operation not in ('cmp', 'test', 'push') and not operation.startswith('j') and place(operands[0]) == name:
                keeps = operation.startswith('cmov')
                if len(operands) == 2 and (keeps or operation in ('mov', 'lea')):
                    source = operands[1]
                    memory = _MEMORY.fullmatch(source)
                    if operation == 'lea':
                        if memory and memory[1] == 'rip':
                            end = int(address, 16) + len(raw) // 2
                            try:
                                found.add(('string', binary.cstring(end + int(memory[2] or '0', 0) - binary.pe.image_base)))
                            except (ValueError, UnicodeError):
                                pass
                    elif (other := place(source)) is not None:
                        todo.extend((previous, other) for previous in before[index])
                        if not index:
                            found.add(('entry', other))
                    elif memory and memory[1] in _ALIASES:
                        found.add(('field', index, _ALIASES[memory[1]], int(memory[2] or '0', 0)))
            if keeps:
                todo.extend((previous, name) for previous in before[index])
                if not index:
                    found.add(('entry', name))
        return found

    lookup = 0x78 if retail else 0x90
    names = set()
    for at, (_, _, operation, operands) in enumerate(decoded):
        memory = _MEMORY.fullmatch(operands or '')
        if operation not in ('call', 'jmp') or not memory or int(memory[2] or '0', 0) != lookup:
            continue
        found = reaching(at, 'rdx')
        # Slot numbers repeat in other tables; only the widget's own engine interface has pictures here.
        if not found or ('entry', 'rcx') not in reaching(at, _ALIASES.get(memory[1])):
            continue
        for kind, *value in found:
            if kind == 'string':
                names.add(value[0])
            elif kind == 'field' and ('entry', 'r9') in reaching(value[0], value[1]):
                names.add(strings.get(value[2], ''))
    return {name for name in names if name and not any(ord(c) < 32 for c in name)}


def _evaluate(bindings, discovered, source, argument_rows, strings, defaults, overrides):
    inputs = {}

    def argument(offset, purpose):
        row = argument_rows[offset]
        key = str(offset)
        number = row['kind'] in (3, 4)
        if number:
            value = _integer_value(offset, defaults, overrides)
        else:
            default = strings.get(offset, '')
            value = overrides.get(key, default)
            value = value if isinstance(value, str) else default
        inputs[offset] = {'slot': row['slot'], 'kind': purpose, 'value': value}
        return value

    def plain(expr, purpose):
        if not expr:
            return None
        kind, *items = expr
        if kind == 'string':
            return items[0]
        if kind == 'argument':
            return argument(items[0], purpose)
        if kind == 'number':
            number = argument(items[1][1], 'Integer')
            if number is not None:
                return str(number & 0xFFFFFFFF if items[0] == 'u' else number)
        return None

    def text_parts(expr):
        # The callback can wrap a localized string in a native printf %s.
        template = None
        if expr[0] == 'format_string':
            _, template, expr = expr
        upper = expr[0] == 'uppercase'
        _, token, substitutions = expr[1] if upper else expr
        return token, substitutions, upper, template

    def leaf_token(expr, wanted_keys):
        # Visit every producer in a nested chain so its inputs and keys are known.
        token, substitutions, _, _ = text_parts(expr)
        if token[0] in _TEXT_EXPRESSIONS:
            leaf_token(token, wanted_keys)
        else:
            value = plain(token, 'Text or localization token')
            if value:
                wanted_keys.add(value)
        for substitution in substitutions:
            if substitution and substitution[0] == 'number':
                plain(substitution, 'Integer')

    images, texts, unbound_images = {}, {}, []
    pending = {}
    wanted = {value for value in strings.values() if value.startswith('#')}
    for (kind, _), expr in discovered.items():
        if kind == 'images':
            plain(expr, 'Image asset')
        else:
            leaf_token(expr, set())
    for (kind, offset), expr in bindings.items():
        if kind == 'images':
            value = plain(expr, 'Image asset')
            if value:
                images[offset] = value
            elif expr[0] == 'argument':
                unbound_images.append(offset)
        else:
            leaf_token(expr, wanted)
            pending[offset] = expr
    tokens = _language_tokens(source, wanted)
    # `%&name%` shows a key inside the language's own "press" or "hold" sentence.
    if any('%&' in text for text in (*strings.values(), *tokens.values())):
        tokens |= _language_tokens(source, {'#INPUT_PRESS', '#INPUT_HOLD'})

    def render(expr):
        token, substitutions, upper, template = text_parts(expr)
        key = render(token) if token[0] in _TEXT_EXPRESSIONS else plain(token, 'Text or localization token')
        if not key:
            return None
        localized = tokens.get(key[1:].casefold()) if key.startswith('#') else key
        if localized is None:
            return None
        pieces = re.split(r'(%%|%s[1-5])', localized)
        for index in range(1, len(pieces), 2):
            symbol = pieces[index]
            pieces[index] = '%' if symbol == '%%' else plain(substitutions[int(symbol[-1]) - 1], 'Text')
            if pieces[index] is None:
                return None
        value = ''.join(pieces)
        value = value.upper() if upper else value
        return template % value if template else value

    for offset, expr in pending.items():
        value = render(expr)
        if value is not None:
            texts[offset] = value
    return images, texts, tokens, inputs, sorted(unbound_images)


def _zeroed_ratio_arguments(listing, arguments, defaults):
    """Find a unique numerator/denominator pair read from typed instance arguments."""
    registers = {'r9': ('instance',)}
    lanes = {}
    ratios = Counter()
    live_at = defaultdict(dict)
    for line in listing.splitlines():
        match = _INSTRUCTION.match(line)
        if not match:
            continue
        address, _, opcode, operands = match.groups()
        pc = int(address, 16)
        for register, offset in live_at.pop(pc, {}).items():
            lanes.setdefault(register, offset)
        destination, *sources = (operands or '').split(', ')
        source = sources[0] if sources else ''
        alias = _ALIASES.get(destination)
        if opcode.startswith('j') and opcode != 'jmp':
            target = _forward_target(destination)
            if target > pc:
                live_at[target].update(lanes)
        if opcode == 'call':
            for reg in _VOLATILE:
                registers.pop(reg, None)
            for index in range(6):
                lanes.pop(f'xmm{index}', None)
        elif alias and opcode in {'mov', 'lea', 'xor', 'add', 'sub', 'pop'}:
            registers.pop(alias, None)
            if opcode == 'mov' and alias == destination and source in registers:
                registers[alias] = registers[source]
        elif destination.startswith('xmm') and opcode not in {'comiss', 'ucomiss'}:
            left = lanes.get(destination)
            right = lanes.get(source)
            if opcode in {'movd', 'cvtsi2ss'}:
                owner, offset = _memory(source, registers)
                if owner == ('instance',) and arguments.get(offset, {}).get('kind') == 4:
                    right = offset
            if opcode == 'divss' and left is not None and right is not None and left != right:
                ratios[left, right] += 1
            if opcode in {'minss', 'maxss'}:
                right = left if right is None or right == left else None
            if opcode not in {'movd', 'movaps', 'movss', 'cvtdq2ps', 'cvtsi2ss', 'minss', 'maxss'} or right is None:
                lanes.pop(destination, None)
            else:
                lanes[destination] = right
    ranked = ratios.most_common(2)
    if ranked and (len(ranked) == 1 or ranked[0][1] > ranked[1][1]):
        pair = ranked[0][0]
        if all(_integer_value(offset, defaults, {}) == 0 for offset in pair):
            return pair
    return None


def _formatted_integers(expr):
    """Find typed arguments that flow into native integer format calls."""
    if isinstance(expr, tuple) and expr:
        if expr[0] == 'number':
            yield expr[2][1]
        else:
            for child in expr:
                yield from _formatted_integers(child)


def _sample_numeric_replay(report, arguments, defaults, reads, numeric, replay, baseline):
    """Try a single missing input only when replay exposes a drawable job or geometry."""
    styles = report.get('layout', {}).get('style_words', ())
    style_words = (3, 22, 13, 13, 22, 5)
    jobs, direct_inputs = [], set()
    for job in report.get('render_jobs', {}).get('jobs', ()):
        words, kind = job['words'], job['type']
        if not 0 <= kind < len(style_words) or style_words[kind] >= len(words):
            continue
        style = words[style_words[kind]] & 0xFF
        if style >= len(styles) or len(styles[style]) <= 4:
            continue
        rgb = tuple(styles[style][1:4]) if kind == 1 else ()
        opacity = styles[style][4]
        clip = tuple(words[5:9]) if kind == 1 else ()
        jobs.append((opacity, rgb, clip))
        direct_inputs.update((opacity, *rgb, *clip))

    def visible(result):
        scalars, _, geometry = result

        def value(offset, fallback):
            if offset in scalars:
                return scalars[offset]
            if offset + 4 <= len(defaults):
                value = struct.unpack_from('<f', defaults, offset)[0]
                if math.isfinite(value):
                    return value
            return fallback

        def draws(opacity, rgb, clip):
            if value(opacity, 1.0) <= 0.0 or rgb and not any(value(at, 1.0) > 0.0 for at in rgb):
                return False
            if clip:
                x0, y0, x1, y1 = [
                    max(0.0, min(1.0, value(at, fallback))) for at, fallback in zip(clip, (0.0, 0.0, 1.0, 1.0))
                ]
                return x0 < x1 and y0 < y1
            return True

        return {('job', index) for index, parameters in enumerate(jobs) if draws(*parameters)} | {
            # A record the renderer has to measure has no size yet; it is compared by presence.
            ('dimensions', index) if 'size' in row else ('measured', index)
            for index, row in geometry.items()
            if 'size' not in row or all(value > 0.0 for value in row['size'])
        }

    existing = visible(baseline)
    candidates = []
    for offset in sorted((reads | direct_inputs) & (arguments.keys() - numeric.keys())):
        row = arguments[offset]
        kind, default = row['kind'], row.get('default')
        if kind == 9 and (default is None or default < -1e20):
            candidates.append((offset, 0.0, 'Game time'))
        elif kind == 5 and default in (None, 0.0):
            candidates.append((offset, 1.0, 'Float'))
        elif kind == 3 and offset in reads and default in (None, False):
            candidates.append((offset, True, 'Boolean'))
        elif kind in (7, 8) and (default is None or isinstance(default, list) and not any(default)):
            candidates.append((offset, [1.0] * (3 if kind == 7 else 4), 'Color sample'))
        elif kind == 4 and default is None:
            candidates.append((offset, 1, 'Integer'))
    from itertools import combinations, product
    from rui_native_layout import encode_default

    def probe(group):
        encoded = {offset: encode_default(arguments[offset]['kind'], value) for offset, value, _ in group}
        result = replay({**numeric, **encoded})
        return visible(result), group, result

    # Start with one change. When the complete preview is hidden, also try a
    # bounded set of two-input combinations for opacity and progress gates.
    primary = [probe([candidate]) for candidate in candidates[:8]]
    ranked = [row for row in primary if existing < row[0]]
    if not any(kind == 'job' for kind, _ in existing) and not any(
        kind == 'job' for gained, _, _ in ranked for kind, _ in gained
    ):

        def alternatives(candidate):
            offset, value, label = candidate
            return (candidate, (offset, 0.5, label)) if arguments[offset]['kind'] == 5 else (candidate,)

        for left, right in combinations(candidates[:4], 2):
            for pair in product(alternatives(left), alternatives(right)):
                gained, group, result = probe(pair)
                if existing < gained and any(kind == 'job' for kind, _ in gained):
                    ranked.append((gained, group, result))
    if not ranked:
        return {}, baseline

    def score(row):
        return sum(kind == 'job' for kind, _ in row[0]), len(row[0]), -len(row[1])

    ranked.sort(key=score, reverse=True)
    strongest = ranked[0]
    equivalent = {}
    for row in ranked:
        if score(row) == score(strongest):
            signature = frozenset(row[0]), tuple(offset for offset, _, _ in row[1])
            equivalent.setdefault(signature, row)
    tied = list(equivalent.values())
    # Prefer the neutral color sample over flipping a mode for the same jobs.
    colors = [row for row in tied if any(isinstance(value, list) for _, value, _ in row[1])]
    if len(colors) == 1 and all(row[0] == colors[0][0] for row in tied):
        tied = colors
    result = tied[0][2]
    selected = tied[0][1]
    if len(tied) > 1:
        gains = [row[0] - existing for row in tied]
        combined = [item for _, group, _ in tied for item in group]
        if len(set.union(*gains)) != sum(map(len, gains)) or len({item[0] for item in combined}) != len(combined):
            return {}, baseline
        gained, selected, result = probe(combined)
        if not set.union(*(row[0] for row in tied)) <= gained:
            return {}, baseline
    samples = {
        offset: {'value': int(value) if isinstance(value, bool) else value, 'kind': label}
        for offset, value, label in selected
    }
    return samples, result


_LISTINGS = {}


def _compared_floats(listing, binary):
    """Numbers on each side of the float constants a callback compares with."""
    from rui_static_callback import _Replay

    held = set()
    for at, (length, op, operands) in _Replay._parse(listing).items():
        found = re.fullmatch(r'dword ptr \[rip ([-+]) (0x[0-9a-f]+|\d+)\]', operands[-1])
        if found and re.fullmatch(r'u?comiss|cmp\w*ss|m(?:in|ax)ss', op):
            address = at + length + int(found[1] + found[2], 0)
            offset = binary.offset(address - binary.pe.image_base, 4)
            value = struct.unpack_from('<f', binary.data, offset)[0]
            if math.isfinite(value) and abs(value) < 1e9:  # beyond lies the engine's "never"
                held.add(value)
    edges = sorted(held)
    return [
        value
        for value in (
            *(edges[:1] and [edges[0] - 1.0]),
            *((a + b) / 2 for a, b in zip(edges, edges[1:])),
            *(edges[-1:] and [edges[-1] + 1.0]),
        )
    ]


def _compared_numbers(listing):
    """Whole numbers a callback tests its inputs against: compared constants and single flag bits."""
    out = set()
    for line in listing.splitlines():
        if found := re.search(r'\b(cmp|test|bt|shr|sar)\s+[^;]*,\s*(0x[0-9a-f]+|\d+)\s*$', line):
            value = int(found[2], 0)
            out.add(value if found[1] in ('cmp', 'test') else 1 << (value & 31))
    return sorted(value for value in out if 0 < value < 1 << 31)


def preview_schemas():
    """The binding schemas the preview reads, the one written now first. The preview reads the same file."""
    return json.loads(Path(__file__).with_name('preview_bindings_schemas.json').read_text(encoding='utf-8'))


def text_images(data):
    """The images that texts name themselves, as in '`1%$rui/image%`0 '."""
    return {name.decode() for name in re.findall(rb'%\$([!-$&-~]+)%', data)}


def _program_strings(binary, listing):
    """Every text whose address the listed code takes, in whichever branch."""
    found = b''
    for row in map(_INSTRUCTION.match, listing.splitlines()):
        if row and row[3] == 'lea' and (place := re.search(r'\[rip ([+-]) (0x[0-9a-f]+|[0-9]+)\]', row[4] or '')):
            distance = int(place[2], 0) * (1 if place[1] == '+' else -1)
            try:
                at = binary.offset(int(row[1], 16) + len(row[2]) // 2 + distance - binary.pe.image_base, 1)
            except ValueError:
                continue
            found += binary.data[at : binary.data.index(b'\0', at) + 1]
    return found


@lru_cache(maxsize=None)
def _program(path, state):
    """All widgets of a package have their callbacks in 1 program: read it and list what is in it once."""
    from native_analysis import Image

    binary = Image(path)
    return binary, binary.inventory()


def _callback_listing(binary, start, span):
    """Each frame of an animation replays the same code: read and check it once per run."""
    key = binary.sha, start, span
    if key not in _LISTINGS:
        _LISTINGS[key] = _stored_listing(binary, start, span)
    return _LISTINGS[key]


def _stored_listing(binary, start, span):
    """Reuse the isolated decoder's output for repeated edits of identical native code."""
    from native_analysis import isolated_decode, wheel_default

    cache = Path(gettempdir()) / 'ReSource' / 'rui-callback-disassembly-v1'
    path = cache / f'{binary.sha}-{start:x}-{span:x}.asm'
    max_bytes = span * 256
    try:
        if not path.is_symlink() and 0 < path.stat().st_size <= max_bytes:
            with path.open(encoding='ascii') as stream:
                listing = stream.read(max_bytes + 1)
            if len(listing) <= max_bytes and all(_INSTRUCTION.match(line) for line in listing.splitlines()):
                return listing
    except (OSError, UnicodeError):
        pass
    with rut_scratch.TemporaryDirectory(prefix='resource-rui-bindings-') as scratch:
        out = Path(scratch)
        job = (binary.sha[:16], 'rui_callback', binary.pe.image_base + start, binary.pe.read(start, span), binary.sha)
        (body,) = isolated_decode([job], out, wheel_default(), 1)
        listing = (out / body['assembly']).read_text(encoding='ascii')
    temporary = None
    try:
        cache.mkdir(parents=True, exist_ok=True)
        with NamedTemporaryFile(mode='w', encoding='ascii', dir=cache, delete=False) as output:
            temporary = Path(output.name)
            output.write(listing)
        rut_scratch.replace(temporary, path, patience=2)
    except OSError:
        pass
    finally:
        if temporary is not None:
            try:
                temporary.unlink(missing_ok=True)
            except OSError:
                pass
    return listing


def collect_preview_bindings(
    source,
    sections,
    report,
    overrides=None,
    numeric_samples=True,
    sample_numbers=None,
    counter_samples=None,
    game_times=None,
    simulation=None,
    time_step=None,
    measures=None,
):
    """Analyse the exported callback in the RPak's adjacent DLL as data.

    `simulation`, when a dict, receives 'frames': a function (times, step, measures)
    that keeps simulating the same live instance, so a resident caller animates
    without analysing the callback again.
    """
    from rui_static_callback import replay_parameters, shown_geometry, viewport_slot
    from rui_preview_inputs import game_palette
    from rui_native_layout import ARGUMENT_TYPES, NUMBER_DEFAULTS, STRING_DEFAULTS, encode_default

    result = {'schema': preview_schemas()[0], 'images': {}, 'text': {}}
    in_text = set()
    retail = report.get('native_version') == 30
    layout = report.get('layout', {})
    if not retail and layout.get('width') == layout.get('height') == 1:
        from rui_menu_viewport import menu_viewport

        result['menu_viewport'] = menu_viewport(source, report['name'])
    strings = _defaults_strings(sections, report)
    defaults = bytearray(sections.get('defaults', b'')[: report['counts']['defaults_bytes']])
    arguments = {row['offset']: row for row in report.get('argument_descriptors', [])}
    for offset, row in arguments.items():
        if row.get('kind') in STRING_DEFAULTS and isinstance(row.get('default'), str):
            strings.setdefault(offset, row['default'])
    edits = report.get('default_edits', {}) | report.get('image_defaults', {})
    for key, value in edits.items():
        offset = int(key)
        kind = arguments.get(offset, {}).get('kind')
        if kind in STRING_DEFAULTS and isinstance(value, str):
            strings[offset] = value
        elif kind in NUMBER_DEFAULTS:
            encoded = encode_default(kind, value)
            if 0 <= offset <= len(defaults) - len(encoded):
                defaults[offset : offset + len(encoded)] = encoded
    defaults = bytes(defaults)
    viewport = result.get('menu_viewport')
    slot = viewport_slot(arguments, defaults) if viewport else None
    size_input = (slot, viewport) if slot is not None else None
    values = overrides if overrides is not None else report.get('preview_arguments', {})
    if not isinstance(values, dict):
        values = {}
    allow_samples = (
        numeric_samples and not retail and sample_numbers is None and overrides is None and not values and not edits
    )
    samples_by_offset = {}
    if numeric_samples and not retail and sample_numbers:
        for raw_offset, value in sample_numbers.items():
            if not isinstance(raw_offset, str) or not re.fullmatch(r'[0-9]+', raw_offset):
                continue
            offset = int(raw_offset)
            kind = arguments.get(offset, {}).get('kind')
            if kind not in (3, 4, 5, 7, 8, 9) or raw_offset in values or raw_offset in edits:
                continue
            if kind == 3 and type(value) is int and value in (0, 1):
                value = bool(value)
            try:
                encode_default(kind, value)
            except ValueError:
                continue
            samples_by_offset[offset] = {
                'value': int(value) if isinstance(value, bool) else value,
                'kind': 'Boolean' if kind == 3 else ARGUMENT_TYPES[kind],
            }
        values = {**{str(offset): row['value'] for offset, row in samples_by_offset.items()}, **values}

    def integer(offset):
        return _integer_value(offset, defaults, values)

    dll = source.with_suffix('.dll')
    if dll.is_file():
        info = dll.stat()
        binary, inventory = _program(dll, (info.st_size, info.st_mtime_ns))
        export = next((e for e in inventory['exports'] if e['name'] == report['name'] and not e['forwarder']), None)
        if export:
            start = export['rva']
            span = _callback_span(binary, inventory, start)
            if span > 0:
                listing = _callback_listing(binary, start, span)
                text_word = 4 if retail else 5
                text_outputs = {
                    job['words'][text_word]
                    for job in report.get('render_jobs', {}).get('jobs', [])
                    if job['type'] == 0 and len(job['words']) > text_word
                }
                bindings, geometry, _ = _bindings(
                    listing, binary, strings, arguments, integer, size_input, retail, text_outputs
                )
                discovered, _, alternatives = _bindings(
                    listing, binary, strings, arguments, lambda offset: None, retail=retail, text_outputs=text_outputs
                )
                # Asset conversion needs every statically named image, including
                # paths used only by another state or branch of the callback.
                result['image_dependencies'] = sorted(
                    {
                        expr[1]
                        for (kind, _), expressions in alternatives.items()
                        if kind == 'images'
                        for expr in expressions
                        if expr and expr[0] == 'string' and expr[1]
                    }
                    | _named_images(listing, binary, strings, retail)
                )
                in_text = text_images(_program_strings(binary, listing))
                if allow_samples or samples_by_offset:
                    pair = _zeroed_ratio_arguments(listing, arguments, defaults)
                    if pair:
                        for offset, fallback, label, role in zip(
                            pair, (12, 24), ('Current count', 'Capacity'), ('current', 'capacity')
                        ):
                            if offset not in samples_by_offset and not allow_samples:
                                continue
                            shared = (counter_samples or {}).get(role)
                            if type(shared) is not int or not -(1 << 31) <= shared < (1 << 31):
                                shared = fallback
                            row = samples_by_offset.setdefault(offset, {'value': shared})
                            row.update(kind=label, role=role)
                if allow_samples:
                    for (kind, output), expressions in alternatives.items():
                        if kind != 'text' or output not in text_outputs:
                            continue
                        for expression in expressions:
                            for offset in _formatted_integers(expression):
                                if _integer_value(offset, defaults, {}) in (None, 0):
                                    samples_by_offset.setdefault(offset, {'value': 12, 'kind': 'Integer'})
                    if samples_by_offset:
                        values = {str(offset): sample['value'] for offset, sample in samples_by_offset.items()}
                        bindings, geometry, _ = _bindings(
                            listing, binary, strings, arguments, integer, size_input, retail, text_outputs
                        )
                size = report['counts']['instance_bytes']

                def encoded_values(values):
                    encoded = {}
                    for offset, row in arguments.items():
                        kind, key = row['kind'], str(offset)
                        if kind in NUMBER_DEFAULTS and key in values:
                            value = values[key]
                            if kind == 3 and type(value) is int and value in (0, 1):
                                value = bool(value)
                            try:
                                encoded[offset] = encode_default(kind, value)
                            except ValueError:
                                continue
                    return encoded

                def held_strings(values):
                    return strings | {
                        offset: values[str(offset)]
                        for offset, row in arguments.items()
                        if row.get('kind') in STRING_DEFAULTS and isinstance(values.get(str(offset)), str)
                    }

                numeric = encoded_values(values)
                spoken = {}

                def language(key):
                    if key not in spoken:
                        spoken[key] = _language_tokens(source, (key,)).get(key[1:].casefold())
                    return spoken[key]


                palette = set() if numeric_samples and overrides is None and not retail else None

                def callees(address):
                    target = address - binary.pe.image_base
                    size_of = _callback_span(binary, inventory, target)
                    if size_of <= 0:
                        raise ValueError('Direct callback call leaves the native code')
                    return _callback_listing(binary, target, size_of)

                # The design size; a normalised menu widget takes the menu viewport. The
                # display is taken to be the same size until the caller names one.
                canvas = viewport or tuple(
                    float(layout.get(side) or 0) for side in ('width', 'height')
                )
                if not all(side > 0 for side in canvas):
                    canvas = None
                live_strings = held_strings(values)
                colours = None if retail or not source else game_palette(source, os.environ.get('RESOURCE_RETRIEVER_HOST'))

                def replay(encoded, reads=None, palette_hits=None, game_time=None, state=None):
                    scalars, images, geometry = replay_parameters(
                        listing,
                        binary,
                        defaults,
                        size,
                        size_input,
                        encoded,
                        report.get('mapping_records', ()),
                        reads,
                        palette_hits,
                        callees,
                        game_time,
                        state,
                        30 if retail else 39,
                        canvas,
                        canvas,
                        live_strings,
                        language,
                        colours,
                    )
                    # Some style inputs are read directly by the draw job and
                    # never written by the callback.
                    for offset, raw in encoded.items():
                        if arguments[offset]['kind'] in (5, 7, 8, 9):
                            for index, (channel,) in enumerate(struct.iter_unpack('<f', raw)):
                                scalars.setdefault(offset + index * 4, channel)
                    return scalars, images, geometry

                reads = set()
                baseline = replay(numeric, reads if allow_samples else None, palette)
                if allow_samples:
                    new_samples, baseline = _sample_numeric_replay(
                        report,
                        arguments,
                        defaults,
                        reads,
                        numeric,
                        lambda values: replay(values, palette_hits=set() if palette is not None else None),
                        baseline,
                    )
                    samples_by_offset.update(new_samples)
                    if new_samples and palette is not None and not palette:
                        encoded_samples = {
                            offset: encode_default(
                                arguments[offset]['kind'],
                                bool(row['value']) if arguments[offset]['kind'] == 3 else row['value'],
                            )
                            for offset, row in new_samples.items()
                        }
                        baseline = replay({**numeric, **encoded_samples}, palette_hits=palette)
                if game_times or simulation is not None:
                    from rui_static_callback import Simulation

                    def variant(values):
                        """A new live instance of this RUI with these arguments set."""
                        return Simulation(
                            listing,
                            binary,
                            defaults,
                            size,
                            size_input,
                            encoded_values(values),
                            report.get('mapping_records', ()),
                            callees,
                            30 if retail else 39,
                            canvas,
                            canvas,
                            strings=held_strings(values),
                            language=language,
                            colours=colours,
                        )

                    def traced(values):
                        """Instance words the typed tracer fills with an image and with text."""
                        images, texts, *_ = _evaluate(
                            bindings, discovered, source, arguments, strings, defaults, values
                        )
                        return set(images), {at for at, text in texts.items() if text}

                    live = variant(values)
                    # Some style inputs are read directly by the draw job and
                    # never written by the callback.
                    style = {
                        offset + index * 4: channel
                        for offset, raw in numeric.items()
                        if arguments[offset]['kind'] in (5, 7, 8, 9)
                        for index, (channel,) in enumerate(struct.iter_unpack('<f', raw))
                    }

                    def frames(times, step=None, fed=None):
                        """The live instance at each game time; frames in between are simulated too."""
                        timeline = []
                        for game_time in times:
                            frame = live.frame(game_time, step, fed)
                            if frame['evaluated']:
                                # A hidden frame has no values.
                                frame = dict(frame, scalars={**style, **frame.get('scalars', {})})
                            timeline.append(frame)
                        return timeline

                    def changes(rows):
                        """Script sets over time: [(game time, {instance offset: value})]."""
                        encoded = []
                        for at, sets in rows:
                            packed = {}
                            for key, value in sets.items():
                                row = arguments.get(int(key)) if str(key).isdigit() else None
                                if not row or row['kind'] not in NUMBER_DEFAULTS:
                                    continue
                                if row['kind'] == 3 and type(value) is int and value in (0, 1):
                                    value = bool(value)
                                try:
                                    packed[int(key)] = encode_default(row['kind'], value)
                                except ValueError:
                                    continue
                            encoded.append((at, packed))
                        live.set_changes(encoded)

                    if simulation is not None:
                        simulation.update(
                            frames=frames, changes=changes, live=live, variant=variant, strings=strings, traced=traced,
                            numbers=[*_compared_numbers(listing), *_compared_floats(listing, binary)]
                        )
                    if game_times:
                        result['timeline'] = frames(game_times, time_step, measures)
                if palette:
                    result['sample_palette'] = colours is None
                if samples_by_offset:
                    result['numeric_samples'] = samples_by_offset
                scalars, replay_images, replay_geometry = baseline
                if not replay_geometry:  # hidden with these values
                    shown = {offset: value for offset, value in numeric.items() if offset + len(value) <= len(defaults)}
                    replay_geometry = shown_geometry(
                        listing, binary, _with_values(defaults, shown), size, report.get('mapping_records', ()),
                        callees, 30 if retail else 39, canvas, live_strings,
                    )
                bindings = {
                    (kind, offset): expr
                    for (kind, offset), expr in bindings.items()
                    if offset + (4 if kind == 'images' else 8) <= size
                }
                for key, candidates in alternatives.items():
                    # Branches can use different arguments with the same authored text.
                    if key[0] != 'text' or key in bindings or not candidates:
                        continue
                    if all(expr[0] == 'localize' and expr[1][0] == 'argument' for expr in candidates):
                        defaults_text = {
                            values.get(str(expr[1][1]), strings.get(expr[1][1], '')) for expr in candidates
                        }
                        if len(defaults_text) == 1 and next(iter(defaults_text)):
                            bindings[key] = sorted(candidates, key=repr)[0]
                images, texts, tokens, inputs, unbound_images = _evaluate(
                    bindings, discovered, source, arguments, strings, defaults, values
                )
                if not retail and overrides is None and not report.get('preview_arguments') and not edits:
                    keys_by_offset = {}
                    for offset in text_outputs - texts.keys():
                        keys = set()
                        for expression in alternatives.get(('text', offset), ()):
                            if expression[0] == 'format_string':
                                expression = expression[2]
                            while expression[0] in _TEXT_EXPRESSIONS:
                                expression = expression[1]
                            token = expression
                            if token[0] == 'string' and token[1].startswith('#'):
                                keys.add(token[1])
                        if keys:
                            keys_by_offset[offset] = sorted(keys)
                    samples = _language_tokens(source, (key for keys in keys_by_offset.values() for key in keys))
                    sample_text = {}
                    for offset, keys in keys_by_offset.items():
                        for key in keys:
                            localized = samples.get(key[1:].casefold())
                            if localized:
                                plain = re.sub(r"^(`[0-3])+", "", localized)
                                plain = re.sub(r"%&?([a-zA-Z_][a-zA-Z0-9_]*)%", r"[\g<1>]", plain)
                                if plain and "%" not in plain and chr(96) not in plain:
                                    sample_text[offset] = plain
                                    break
                    if sample_text:
                        result['sample_text'] = sample_text
                for offset, image in replay_images.items():
                    if image and offset not in unbound_images:
                        images.setdefault(offset, image)
                # String arguments are read straight from the instance by text
                # jobs, so supplied values must reach them like computed text.
                for key, value in values.items():
                    if (
                        str(key).isdigit()
                        and isinstance(value, str)
                        and arguments.get(int(key), {}).get('kind') in STRING_DEFAULTS
                    ):
                        texts[str(key)] = value
                result.update(
                    images=images,
                    text=texts,
                    tokens=tokens,
                    inputs=inputs,
                    unbound_images=unbound_images,
                    geometry={**geometry, **replay_geometry},
                    scalars=scalars,
                    callback_sha256=binary.sha,
                )
    if 'tokens' not in result:
        result['tokens'] = _language_tokens(source, (v for v in strings.values() if v.startswith('#')))
    in_text |= text_images('\0'.join((*strings.values(), *result['tokens'].values())).encode())
    if in_text:
        result['text_images'] = sorted(in_text)
        result['image_dependencies'] = sorted({*result.get('image_dependencies', []), *in_text})
    return result


def resolve_argument_keys(manifest, values):
    """Accept source argument names beside instance byte offsets."""
    from rui_argument_hash import argument_hash

    result = {}
    retail = manifest.get('native_version') == 30
    for key, value in values.items():
        if key.isdigit():
            result[key] = value
            continue
        for cluster in manifest.get('argument_clusters', []):
            rows = manifest.get('argument_descriptors', [])[cluster['first'] : cluster['first'] + cluster['count']]
            found = next(
                (
                    row
                    for row in rows
                    if row.get('kind')
                    and row.get('hash')
                    and int(row['hash'], 16)
                    == (argument_hash(key, row.get('flags', 0), cluster['multiplier'], cluster['addend'], retail) >> 4)
                    & 0xFFFF
                ),
                None,
            )
            if found:
                result[str(found['offset'])] = value
                break
    return result


def analyze_saved_project(
    path,
    arguments_json=None,
    draft_defaults_json=None,
    numeric_samples=True,
    sample_numbers_json=None,
    counter_samples_json=None,
    game_times_json=None,
    simulation=None,
    time_step=None,
    measures=None,
):
    """Refresh bindings for an existing decompile without rewriting its files."""
    import json

    manifest = json.loads(path.read_text(encoding='utf-8-sig'))
    version = manifest.get('native_version')
    if version not in (30, 39) or manifest.get('project_format') != f'classic-rui-v{version}':
        raise ValueError('Expected a classic v30 or v39 native control.json')
    source = manifest.get('source')
    if not isinstance(source, str) or not source:
        raise ValueError('Native control has no source package')
    section = manifest['sections'].get('defaults', {}).get('file')
    defaults = b''
    if section:
        file = (path.parent / section).resolve()
        if Path(section).name != section or file.parent != path.parent.resolve():
            raise ValueError('Invalid native defaults section')
        defaults = file.read_bytes()
    try:
        declared = manifest.get('preview_arguments', {})
        explicit = json.loads(arguments_json) if arguments_json else {}
        if not isinstance(declared, dict) or not isinstance(explicit, dict):
            raise ValueError('Expected preview arguments keyed by instance byte offset')
        declared = resolve_argument_keys(manifest, declared)
        if declared:
            manifest['preview_arguments'] = declared
        explicit = resolve_argument_keys(manifest, explicit)
        if draft_defaults_json is not None:
            draft = json.loads(draft_defaults_json)
            if not isinstance(draft, dict):
                raise ValueError('Expected draft defaults keyed by instance byte offset')
            manifest['default_edits'] = draft
            manifest.pop('image_defaults', None)
        overrides = {**declared, **explicit} if arguments_json is not None else None
        sample_numbers = json.loads(sample_numbers_json) if sample_numbers_json is not None else None
        if sample_numbers is not None and not isinstance(sample_numbers, dict):
            raise ValueError('Expected sample numbers keyed by instance byte offset')
        counter_samples = json.loads(counter_samples_json) if counter_samples_json is not None else None
        if counter_samples is not None and (
            not isinstance(counter_samples, dict) or counter_samples.keys() - {'current', 'capacity'}
        ):
            raise ValueError('Expected shared count and capacity')
        if game_times_json is not None and not game_times_json.lstrip().startswith('['):
            game_times_json = Path(game_times_json).read_text(encoding='utf-8')
        game_times = json.loads(game_times_json) if game_times_json is not None else None
        if game_times is not None and (
            not isinstance(game_times, list)
            or any(type(v) not in (int, float) or not math.isfinite(v) for v in game_times)
        ):
            raise ValueError('Expected a list of finite game times')
        return collect_preview_bindings(
            Path(source),
            {'defaults': defaults},
            manifest,
            overrides,
            numeric_samples,
            sample_numbers,
            counter_samples,
            game_times,
            simulation,
            time_step,
            measures,
        )
    except (ImportError, OSError, ValueError) as error:
        return {'valid': False, 'error': str(error)}

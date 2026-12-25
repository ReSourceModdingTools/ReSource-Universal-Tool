"""Original bounded DXBC ABI inspection for existing shader recipes.

This inspects serialized bytecode as data. It neither executes a source shader
nor declares matching resource shapes to be equivalent engine behavior.
"""

from collections import OrderedDict
from hashlib import sha256
from pathlib import Path
import pickle
import struct
import sys
import threading

from convert_reflection import inspect
from shader_contract import binding_chunks, shader_contract, contract_digest


class Reader:
    def __init__(self, data):
        self.data = data

    def span(self, at, size):
        if at < 0 or size < 0 or at > len(self.data) or size > len(self.data) - at:
            raise ValueError('Shader ABI field exceeds its declared chunk.')
        return self.data[at : at + size]

    def unpack(self, fmt, at):
        return struct.unpack(fmt, self.span(at, struct.calcsize(fmt)))

    def text(self, at):
        self.span(at, 1)
        end = self.data.find(b'\0', at)
        if end < 0:
            raise ValueError('Shader ABI string lacks a bounded terminator.')
        return self.data[at:end].decode('ascii', errors='strict')


def chunks(code):
    binding_chunks(code)  # Existing strict container/executable-chunk validator.
    r = Reader(code)
    (count,) = r.unpack('<I', 28)
    result = {}
    for i in range(count):
        (at,) = r.unpack('<I', 32 + i * 4)
        name, size = r.unpack('<4sI', at)
        result[name.decode('ascii')] = r.span(at + 8, size)
    return result


def signature(data, tag='ISGN'):
    r = Reader(data)
    count, start = r.unpack('<2I', 0)
    if start < 8:
        raise ValueError('Shader signature overlaps its header.')
    stream_word = tag in ('ISG1', 'OSG1', 'OSG5', 'PSG1')
    precision_word = tag.endswith('1')
    stride = 24 + 4 * (stream_word + precision_word)
    r.span(start, count * stride)
    rows = []
    for i in range(count):
        name, index, system, kind, register, mask, used, _ = r.unpack('<5IBBH', start + i * stride + 4 * stream_word)
        if mask & ~15 or used & ~15:
            raise ValueError('Shader signature component mask is invalid.')
        rows.append(
            dict(
                semantic=r.text(name),
                index=index,
                system_value=system,
                component_type=kind,
                register=register,
                mask=mask,
                used_mask=used,
            )
        )
        if stream_word:
            rows[-1]['stream'] = r.unpack('<I', start + i * stride)[0]
        if precision_word:
            rows[-1]['minimum_precision'] = r.unpack('<I', start + (i + 1) * stride - 4)[0]
    return rows


def resources(data):
    r = Reader(data)
    cb_count, cb_table, count, table = r.unpack('<4I', 0)
    r.span(table, count * 32)
    r.span(cb_table, cb_count * 24)
    bindings = []
    for i in range(count):
        name, kind, returns, dimension, samples, first, length, flags = r.unpack('<8I', table + i * 32)
        if not length or first + length > 1 << 32:
            raise ValueError('Shader resource register interval exceeds bounds.')
        bindings.append(
            dict(
                name=r.text(name),
                kind=kind,
                return_type=returns,
                dimension=dimension,
                samples=samples,
                first=first,
                count=length,
                flags=flags,
            )
        )

    types = {}

    def field_type(at, stack=()):
        if at in stack:
            raise ValueError('Cyclic shader type table')
        if at in types:
            return types[at]
        shape, kind, rows, columns, elements, members, table = r.unpack('<6HI', at)
        r.span(table, members * 12)
        values = []
        for i in range(members):
            name, child, offset = r.unpack('<3I', table + i * 12)
            values.append(dict(name=r.text(name), offset=offset, type=field_type(child, (*stack, at))))
        types[at] = dict(shape=shape, scalar_type=kind, rows=rows, columns=columns, elements=elements, members=values)
        return types[at]

    buffers = []
    for i in range(cb_count):
        name, fields, field_table, size, flags, kind = r.unpack('<6I', cb_table + i * 24)
        if kind == 0 and size > 65536:
            raise ValueError('Shader constant buffer exceeds bounds.')
        r.span(field_table, fields * 40)
        values = []
        for j in range(fields):
            label, start, length, fflags, type_at = r.unpack('<5I', field_table + j * 40)
            layout = field_type(type_at)
            field = dict(name=r.text(label), offset=start, bytes=length, used=bool(fflags & 2), type=layout)
            if start > size or length > size - start:
                # The compiler can retain trailing fields or a full
                # struct definition beyond the bound constant buffer. Report
                # the logical layout and available bytes independently.
                if start + length > 1 << 32 or (kind == 0 and start + length > 65536):
                    raise ValueError('Shader field exceeds the addressable ABI extent.')
                field.update(available_bytes=max(0, size - start), exceeds_buffer=True, requires_layout_resolution=True)
            values.append(field)
        label = r.text(name)
        registers = [
            dict(first=b['first'], count=b['count']) for b in bindings if b['kind'] == 0 and b['name'] == label
        ]
        buffers.append(dict(name=label, bytes=size, kind=kind, flags=flags, registers=registers, fields=values))
    return bindings, buffers


def bytecode_abi(code):
    parts = chunks(code)

    def semantic_rows(prefix):
        matches = [tag for tag in parts if tag.startswith(prefix) and tag[-1] in 'N15']
        if len(matches) > 1:
            raise ValueError('Ambiguous shader signature tables.')
        return signature(parts[matches[0]], matches[0]) if matches else []

    if 'RDEF' not in parts:
        raise ValueError('Shader lacks retained resource reflection for ABI admission.')
    bindings, buffers = resources(parts['RDEF'])
    return dict(
        bytecode_sha256=sha256(code).hexdigest(),
        inputs=semantic_rows('ISG'),
        outputs=semantic_rows('OSG'),
        resources=bindings,
        constant_buffers=buffers,
    )


_REPORTS = OrderedDict()
_REPORT_LOCK = threading.Lock()


def inspect_shader_abi(path):
    """The report of a shader. Its nested parts are shared by everyone who asks: read them, do not change them.

    Many materials use 1 shader, so each distinct shader is analyzed 1 time per process.
    """
    path = Path(path)
    if not path.is_file():
        raise ValueError('Shader ABI input requires a file.')
    data = path.read_bytes()
    digest = sha256(data).hexdigest()
    # The analysis is pure Python: a second thread could not work on another shader meanwhile anyway.
    with _REPORT_LOCK:
        if digest in _REPORTS:
            _REPORTS.move_to_end(digest)
        else:
            report = _inspect_shader_abi(path, data, digest)
            _REPORTS[digest] = report, len(pickle.dumps(report))
            # Each worker process keeps its own reports. The oldest go when memory runs short.
            while len(_REPORTS) > 1 and not _fits_in_memory(sum(size for _, size in _REPORTS.values()) * _workers()):
                _REPORTS.popitem(last=False)
        return {**_REPORTS[digest][0], 'source': str(path)}


def _workers():
    from resource_model.concurrency import available_workers

    return available_workers()


def _inspect_shader_abi(path, data, digest):
    layout = inspect(path)
    stages = []
    for stage in layout['stages']:
        if len(stage['entries']) > 255:
            raise ValueError('Shader permutation count exceeds bounds.')
        variants = []
        for entry in stage['entries']:
            row = dict(index=entry['index'], kind=entry['kind'], input_flags=entry['input_flags'])
            if entry['kind'] == 'standard':
                start = entry['file_offset']
                row['abi'] = bytecode_abi(Reader(data).span(start, entry['bytes']))
            elif entry['kind'] == 'reference':
                row['reference'] = entry['reference_index']
            variants.append(row)
        stages.append(dict(stage=stage['stage'], variants=variants))
    contract = shader_contract(path)
    return dict(
        schema='resource-shader-abi-v1',
        source=str(path),
        shader_contract=contract,
        shader_contract_digest=contract_digest(contract),
        source_sha256=digest,
        target_compatible=False,
        semantics=(
            'Binding/layout evidence only; engine resource meanings and runtime values require a declared target '
            'contract.'
        ),
        stages=stages,
    )


def _fits_in_memory(byte_count):
    """Shared RAM-allowance check from porting_core (modules/RePort/porting)."""
    porting = str(Path(__file__).resolve().parents[2])
    if porting not in sys.path:
        sys.path.append(porting)
    from porting_core import fits_in_memory

    return fits_in_memory(byte_count)


def disassemble_shader_abi(path):
    """Existing system D3D disassembler, bounded by the measured RAM allowance."""
    from disassemble_material_shaders import disassemble

    path = Path(path)
    if not path.is_file():
        raise ValueError('Shader disassembly input requires a file.')
    if not _fits_in_memory(path.stat().st_size):
        raise ValueError('Shader disassembly input does not fit in available memory.')
    data = path.read_bytes()
    layout = inspect(path)
    stages, retained = [], 0
    for stage in layout['stages']:
        rows = []
        for entry in stage['entries']:
            row = dict(index=entry['index'], kind=entry['kind'], input_flags=entry['input_flags'])
            if entry['kind'] == 'standard':
                code = Reader(data).span(entry['file_offset'], entry['bytes'])
                binding_chunks(code)
                assembly = disassemble(code)
                retained += len(assembly.encode('utf-8'))
                if not _fits_in_memory(retained):
                    raise ValueError('Shader disassembly text does not fit in available memory.')
                row.update(bytecode_sha256=sha256(code).hexdigest(), assembly=assembly)
            elif entry['kind'] == 'reference':
                row['reference'] = entry['reference_index']
            rows.append(row)
        stages.append(dict(stage=stage['stage'], variants=rows))
    return dict(
        schema='resource-shader-disassembly-v1',
        source=str(path),
        source_sha256=sha256(data).hexdigest(),
        stages=stages,
        target_executed=False,
        disassembler='System D3DDisassemble',
    )

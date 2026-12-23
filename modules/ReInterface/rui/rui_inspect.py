"""Read-only inspection of RSX UI text exports and Season 3 v39 job streams.

The text reader follows the format emitted by RSX (r-ex and contributors).
The job sizes and leading uint16 type come from the S3 DEVSDKBUILD
renderer and its stride table.
"""

from __future__ import annotations

import math
from pathlib import Path
import re
import struct

V39_JOB_SIZES = (22, 46, 28, 28, 46, 12)
_JOB_TYPE = struct.Struct("<H")
_CLUSTER = re.compile(r"// ArgCluster ([0-9]+) Hash Consts: ([0-9]+)/([0-9]+)")
_SHADER_SIZE = re.compile(r"// Shader Data Size: ([0-9]+)")
_ARGUMENT = re.compile(r"(\S+) ([^\s@]+)@([0-9]+)[ \t]+(.*)")
_SHORT_HASH = re.compile(r"[0-9a-fA-F]{1,4}")
_STRING_ESCAPE = re.compile(r'\\(x[0-9a-fA-F]{2}|[tnr"\\])')
_ESCAPED_CHARACTERS = {"t": "\t", "n": "\n", "r": "\r", '"': '"', "\\": "\\"}
_VECTOR_LENGTHS = {"float2": 2, "float3": 3, "Color": 4}


class RuiFormatError(ValueError):
    """An export does not contain a readable RSX UI argument listing."""


def _unescape(match: re.Match[str]) -> str:
    escape = match[1]
    if escape.startswith("x"):
        return chr(int(escape[1:], 16))
    return _ESCAPED_CHARACTERS[escape]


def _float_value(text: str) -> float | str:
    number = float(text)
    return number if math.isfinite(number) else text.strip()


def _decode_default(arg_type: str, raw: str) -> object:
    if arg_type == "string" and raw.startswith('"') and raw.endswith('"') and len(raw) >= 2:
        return _STRING_ESCAPE.sub(_unescape, raw[1:-1])
    if arg_type in {"asset", "Image", "UIHandle"} and raw.startswith('$"') and raw.endswith('"') and len(raw) >= 3:
        # RSX prints these references without the escaping used for string defaults.
        return raw[2:-1]
    if arg_type == "bool":
        if raw not in {"true", "false"}:
            raise ValueError("expected true or false")
        return raw == "true"
    if arg_type in {"int", "WallTime"}:
        return int(raw, 10)
    if arg_type in {"float", "GameTime"}:
        return _float_value(raw)
    if arg_type in _VECTOR_LENGTHS:
        components = raw.split(",")
        if len(components) != _VECTOR_LENGTHS[arg_type]:
            raise ValueError(f"expected {_VECTOR_LENGTHS[arg_type]} components")
        return [_float_value(component) for component in components]
    if raw == "UNSUPPORTED":
        return None
    if arg_type in {"string", "asset", "Image", "UIHandle"}:
        raise ValueError("expected a quoted default")
    return raw


def parse_rsx_text(text: str) -> dict:
    """Parse argument metadata without deduplicating hashes or sorting rows.

    RSX writes cluster constants first, then one flat list of arguments. It
    omits cluster ranges, so membership is only available for a single cluster.
    A hex-shaped identifier is interpreted as a short hash and its exact text
    is preserved because the export does not distinguish it from a literal name.
    """
    clusters = []
    indices = set()
    arguments = []
    shader_data_size = None

    for line_number, source_line in enumerate(text.removeprefix("\ufeff").split("\n"), 1):
        line = source_line.strip()
        if not line:
            continue
        cluster_match = _CLUSTER.fullmatch(line)
        shader_match = _SHADER_SIZE.fullmatch(line)
        if cluster_match:
            index, multiplier, addend = map(int, cluster_match.groups())
            if index in indices:
                raise RuiFormatError(f"Line {line_number}: duplicate argument cluster {index}.")
            indices.add(index)
            clusters.append({"index": index, "multiplier": multiplier, "addend": addend, "arguments": []})
        elif shader_match:
            if shader_data_size is not None:
                raise RuiFormatError(f"Line {line_number}: duplicate Shader Data Size row.")
            shader_data_size = int(shader_match[1])
        elif line.startswith(("// ArgCluster", "// Shader Data Size")):
            raise RuiFormatError(f"Line {line_number}: malformed RUI metadata.")
        elif not line.startswith("//"):
            match = _ARGUMENT.fullmatch(line)
            if not match:
                raise RuiFormatError(f"Line {line_number}: malformed RUI argument row.")
            arg_type, identifier, offset, raw_default = match.groups()
            try:
                default = _decode_default(arg_type, raw_default)
                offset_bytes = int(offset)
                if offset_bytes > 65535:
                    raise ValueError("argument offset exceeds uint16 range")
            except ValueError as exc:
                raise RuiFormatError(f"Line {line_number}: {exc}.") from exc
            is_hash = _SHORT_HASH.fullmatch(identifier) is not None
            arguments.append(
                {
                    "type": arg_type,
                    "identifier": identifier,
                    "hash": identifier.lower() if is_hash else None,
                    "name": None if is_hash else identifier,
                    "offset": offset_bytes,
                    "default": default,
                    "default_raw": raw_default,
                    "cluster": None,
                }
            )

    if shader_data_size is None:
        raise RuiFormatError("Missing the Shader Data Size row.")
    if len(clusters) == 1:
        only_cluster = clusters[0]
        only_cluster["arguments"] = arguments
        for argument in arguments:
            argument["cluster"] = only_cluster["index"]

    return {
        "format": "rsx-ui-text",
        "shader_data_size": shader_data_size,
        "clusters": clusters,
        "arguments": arguments,
    }


def parse_rsx_cpp(text: str) -> dict:
    """Extract annotated fields from an RSX C++ layout without executing it."""
    layout = re.search(r"(?m)^\s*struct\s+([A-Za-z_]\w*)\s*\{", text)
    if not layout:
        raise RuiFormatError("Expected an RSX C++ RUI layout with a struct declaration.")
    body = text[layout.end() :]
    shader = re.search(r"(?m)^[ \t]*SHADER_DATA\(([0-9]+)\);", body)
    cluster = re.search(r"(?m)^// Hash Constants: ([0-9]+)/([0-9]+)[ \t]*$", text)
    slots = re.search(r"(?m)^// Hash Table Size: ([0-9]+)[ \t]*$", text)
    if not (shader or (cluster and slots)):
        raise RuiFormatError("Expected RSX shader data or hash-table annotations.")

    fields = []
    annotation = re.compile(
        r"^[ \t]*([A-Za-z_][\w:<>, *&]*?)\s+([A-Za-z_]\w*)(?:\[[^\]\r\n]+\])?"
        r";[ \t]*//[ \t]*@[ \t]*([0-9]+)\b"
    )
    for line in body.splitlines():
        # RSX emits instance fields before its generated accessor methods.
        if line.lstrip().startswith(("template", "};")):
            break
        match = annotation.match(line)
        if not match:
            continue
        arg_type, identifier, offset = match.groups()
        synthetic = re.fullmatch(r"var_([0-9a-fA-F]{1,4})_([0-9]+)", identifier)
        fields.append(
            {
                "type": arg_type,
                "identifier": identifier,
                "offset": int(offset),
                "hash": synthetic[1].lower() if synthetic else None,
                "slot": int(synthetic[2]) if synthetic else None,
            }
        )
    return {
        "format": "rsx-ui-cpp",
        "struct": layout[1],
        "shader_data_size": int(shader[1]) if shader else None,
        "hash_table_size": int(slots[1]) if slots else None,
        "hash_constants": {"multiplier": int(cluster[1]), "addend": int(cluster[2])} if cluster else None,
        "arguments": fields,
        "note": "Layout only. Defaults and render jobs require the original native RPAK.",
    }


def inspect_rsx_export(path: str | Path) -> dict:
    """Read an RSX layout export and include its source path."""
    source = Path(path)
    try:
        text = source.read_text(encoding="utf-8-sig")
        parse = parse_rsx_cpp if source.suffix.lower() == ".cpp" else parse_rsx_text
        result = parse(text)
    except UnicodeError as exc:
        raise RuiFormatError("Expected a UTF-8 RUI layout text export.") from exc
    result["source"] = str(source.resolve())
    return result


def validate_job_stream(data: bytes, *, expected_count: int | None = None) -> dict:
    """Validate type tags and exact boundaries of a raw v39 render-job region.

    Offsets are relative to the first byte supplied. If an expected count is
    supplied, bytes beyond that count are reported as trailing data.
    """
    if expected_count is not None and not 0 <= expected_count <= 65535:
        raise ValueError("Expected job count must be in the uint16 range 0–65535.")

    jobs = []
    errors = []
    position = 0
    byte_size = len(data)
    while position < byte_size and (expected_count is None or len(jobs) < expected_count):
        available = byte_size - position
        if available < _JOB_TYPE.size:
            errors.append(f"Truncated job type at byte {position}: need 2 bytes, have {available}.")
            break
        job_type = _JOB_TYPE.unpack_from(data, position)[0]
        if job_type >= len(V39_JOB_SIZES):
            errors.append(f"Unknown v39 job type {job_type} at byte {position}.")
            break
        size = V39_JOB_SIZES[job_type]
        if available < size:
            errors.append(f"Truncated type {job_type} job at byte {position}: need {size} bytes, have {available}.")
            break
        jobs.append({"index": len(jobs), "offset": position, "type": job_type, "size": size})
        position += size

    if expected_count is not None:
        if len(jobs) != expected_count:
            errors.append(f"Expected {expected_count} jobs, found {len(jobs)} complete jobs.")
        elif position != byte_size:
            errors.append(f"Found {byte_size - position} trailing bytes at byte {position}.")

    return {
        "version": 39,
        "valid": not errors,
        "jobs": jobs,
        "errors": errors,
        "bytes_consumed": position,
        "byte_size": byte_size,
        "expected_count": expected_count,
    }

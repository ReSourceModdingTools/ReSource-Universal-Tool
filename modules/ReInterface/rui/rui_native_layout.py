"""Semantic inspection and offset-preserving edits for classic RUI v39."""

import math
import struct

from rui_inspect import validate_job_stream

ARGUMENT_TYPES = (
    "None",
    "String",
    "Asset",
    "Bool",
    "Int",
    "Float",
    "Float2",
    "Float3",
    "Color",
    "GameTime",
    "WallTime",
    "UIHandle",
    "Image",
    "FontFace",
    "FontHash",
    "Array",
)
NUMBER_DEFAULTS = {
    3: "I",
    4: "i",
    5: "f",
    6: "2f",
    7: "3f",
    8: "4f",
    9: "f",
    10: "I",
    14: "I",
}
STRING_DEFAULTS = {1, 2, 12, 13}
JOB_NAMES = ("Text", "Image", "Ellipse", "Render target", "Masked render target", "Nested")
TRANSFORMS = (
    ("Reset", 0),
    ("Copy", 1),
    ("Pixel size", 5),
    ("Parent size", 5),
    ("Resize", 5),
    ("Fit width", 5),
    ("Fit height", 5),
    ("Fit aspect", 5),
    ("Axis between anchors", 10),
    ("Orient between anchors", 10),
    ("Size between anchors", 10),
    ("Three-anchor basis", 15),
    ("Rotate", 4),
    ("Apply to range", 3),
)
RETAIL_TRANSFORMS = tuple(TRANSFORMS[i] for i in (0, 1, 2, 3, 4, 5, 6, 8, 9, 10, 11, 12, 13, 7))
RETAIL_JOB_SIZES = (18, 42, 26)


def job_stream(data, count, retail=False):
    """Asset sections can carry alignment after the declared job records."""
    if retail:
        jobs, errors = [], []
        cursor = 0
        for _ in range(count):
            if cursor + 2 > len(data):
                errors.append("Truncated retail render-job type.")
                break
            kind = struct.unpack_from("<H", data, cursor)[0]
            if kind >= len(RETAIL_JOB_SIZES) or cursor + RETAIL_JOB_SIZES[kind] > len(data):
                errors.append("Invalid or truncated retail render job.")
                break
            size = RETAIL_JOB_SIZES[kind]
            jobs.append(dict(type=kind, offset=cursor, size=size))
            cursor += size
        report = dict(jobs=jobs, errors=errors, bytes_consumed=cursor, valid=not errors)
    else:
        report = validate_job_stream(data, expected_count=count)
    tail = data[report["bytes_consumed"] :]
    if len(report["jobs"]) == count and 0 < len(tail) < 16 and not any(tail):
        report.update(valid=True, errors=[], padding_bytes=len(tail))
    for row in report["jobs"]:
        row["family"] = JOB_NAMES[row["type"]]
        start = row["offset"]
        row["words"] = list(struct.unpack_from(f'<{row["size"] // 2}H', data, start))
    return report


def transform_groups(data, retail=False):
    groups = []
    formats = RETAIL_TRANSFORMS if retail else TRANSFORMS
    offset = 0
    while offset < len(data):
        start = offset
        opcode = data[offset]
        offset += 1
        if opcode >= len(formats):
            return groups, start
        name, width = formats[opcode]
        if opcode == 0:
            groups.append(dict(offset=start, opcode=opcode, name=name, operands=[]))
            continue
        if offset == len(data):
            return groups, start
        count = data[offset]
        offset += 1
        if not count or offset + 2 * width * count > len(data):
            return groups, start
        operands = [list(row) for row in struct.iter_unpack(f"<{width}H", data[offset : offset + 2 * width * count])]
        groups.append(dict(offset=start, opcode=opcode, name=name, operands=operands))
        offset += 2 * width * count
    return groups, None


def transforms(data, retail=False, parsed=None):
    """Flatten transform groups into per-row records; reuse ``parsed`` from transform_groups when given."""
    groups, tail = parsed if parsed is not None else transform_groups(data, retail)
    rows = []
    for group in groups:
        opcode, offset, name = (group[k] for k in ("opcode", "offset", "name"))
        if opcode == 0:
            rows.append(dict(offset=offset, opcode=opcode, name=name, words=[]))
        for i, words in enumerate(group["operands"]):
            rows.append(dict(offset=offset + 2 + i * len(words) * 2, opcode=opcode, name=name, words=words))
    return rows, tail


def encode_transform_program(groups, retail=False):
    if not isinstance(groups, list) or not groups:
        raise ValueError("A native transform program requires at least one group.")
    data = bytearray()
    formats = RETAIL_TRANSFORMS if retail else TRANSFORMS
    for group in groups:
        opcode, rows = group.get("opcode"), group.get("operands")
        if type(opcode) is not int or not 0 <= opcode < len(formats) or not isinstance(rows, list):
            raise ValueError("Choose a transform opcode and its operand rows.")
        data.append(opcode)
        if opcode == 0:
            if rows:
                raise ValueError("Reset has no operand rows.")
            continue
        width = formats[opcode][1]
        if not 1 <= len(rows) <= 255 or any(
            not isinstance(row, list)
            or len(row) != width
            or any(type(word) is not int or not 0 <= word <= 65535 for word in row)
            for row in rows
        ):
            raise ValueError(f"{formats[opcode][0]} requires 1–255 rows of {width} unsigned words.")
        data.append(len(rows))
        data.extend(b"".join(struct.pack(f"<{width}H", *row) for row in rows))
    if len(data) > 65535:
        raise ValueError("Native transform byte counts must fit 16 bits.")
    return bytes(data)


def curve_payload(keys, channels, cubic):
    if not isinstance(keys, list) or not 2 <= len(keys) <= 65535 or not 1 <= channels <= 64:
        raise ValueError("A curve requires at least two keys and a valid channel count.")
    try:
        times = [float(row["time"]) for row in keys]
        values = [
            float(value)
            for row in keys
            for column in (("values", "tangents") if cubic else ("values",))
            for value in row[column]
        ]
        if any(len(row["values"]) != channels or (cubic and len(row["tangents"]) != channels) for row in keys):
            raise ValueError("Each curve key must supply the declared channels.")
        payload = struct.pack(f"<{len(times) + len(values)}f", *times, *values)
    except (AttributeError, KeyError, TypeError, OverflowError, struct.error) as error:
        raise ValueError("Invalid native curve keys.") from error
    actual = struct.unpack(f"<{len(times) + len(values)}f", payload)
    if not all(math.isfinite(value) for value in actual) or any(
        a >= b for a, b in zip(actual[: len(times) - 1], actual[1 : len(times)])
    ):
        raise ValueError("Curve keys must be finite and strictly ordered at float32 precision.")
    return payload


def read_curve(block, count, channels, cubic):
    stride = channels * (2 if cubic else 1)
    words = count * (1 + stride)
    if count < 2 or not 1 <= channels <= 64 or words * 4 > len(block):
        return None
    data = struct.unpack_from(f"<{words}f", block)
    if not all(math.isfinite(value) for value in data) or any(data[i] >= data[i + 1] for i in range(count - 1)):
        return None
    keys = []
    for i, time in enumerate(data[:count]):
        base = count + i * stride
        row = dict(time=time, values=list(data[base : base + channels]))
        if cubic:
            row["tangents"] = list(data[base + channels : base + stride])
        keys.append(row)
    return keys


def _read_pointer_string(data, offset, origin, sections, locations, links):
    if offset + 8 > len(data) or not origin:
        return None
    target = links.get((origin["page"], origin["offset"] + offset))
    if not target:
        return "" if data[offset : offset + 8] == bytes(8) else None
    for name, location in locations.items():
        relative = target["target_offset"] - location["offset"]
        block = sections.get(name, b"")
        if target["target_page"] == location["page"] and 0 <= relative < len(block):
            end = block.find(b"\0", relative)
            if end != -1:
                try:
                    return block[relative:end].decode("utf-8")
                except UnicodeDecodeError:
                    return None
    return None


def describe_layout(sections, report):
    header = sections["header"]
    retail = report.get("native_version") == 30
    _, _, _, defaults_size, _, _, jobs, clusters = struct.unpack_from("<8H", header, 64)
    locations = report["section_locations"]
    links = {(r["source_page"], r["source_offset"]): r for r in report["relocations"]}
    defaults = sections.get("defaults", b"")[:defaults_size]
    names = sections.get("argument_names", b"")
    for row in report.get("argument_descriptors", []):
        kind, offset = row["kind"], row["offset"]
        row["type"] = ARGUMENT_TYPES[kind] if kind < len(ARGUMENT_TYPES) else f"Type {kind}"
        if row["name_offset"] < len(names):
            name = names[row["name_offset"] :].split(b"\0", 1)[0].decode("utf-8", "replace")
            if name:
                row["name"] = name
        if kind in NUMBER_DEFAULTS:
            fmt = "<" + NUMBER_DEFAULTS[kind]
            if offset + struct.calcsize(fmt) <= len(defaults):
                values = struct.unpack_from(fmt, defaults, offset)
                if all(math.isfinite(value) for value in values):
                    row["default"] = bool(values[0]) if kind == 3 else values[0] if len(values) == 1 else list(values)
        elif kind in STRING_DEFAULTS:
            value = _read_pointer_string(defaults, offset, locations.get("defaults"), sections, locations, links)
            if value is not None:
                row["default"] = value
        row["editable"] = "default" in row

    data = sections.get("cluster", b"")
    report["argument_clusters"] = [
        dict(
            index=index,
            first=first,
            count=count,
            multiplier=mul,
            addend=add,
            defaults_bytes=default_size,
            instance_bytes=instance_size,
        )
        for index, (first, count, mul, add, _, default_size, instance_size) in enumerate(
            struct.iter_unpack("<HHBBHHH6x", data[: min(clusters, len(data) // 18) * 18])
        )
    ]
    transform_bytes = sections.get("transform_bytes", b"")
    parsed = transform_groups(transform_bytes, retail)
    report["transform_groups"] = parsed[0]
    report["transform_records"], tail = transforms(transform_bytes, retail, parsed)
    if tail is not None:
        report["transform_opaque_offset"] = tail

    mapping = sections.get("mapping_and_padding", b"")
    loc = locations.get("mapping_and_padding")
    report["mapping_records"] = []
    if loc:
        for offset in range(0, len(mapping) - 15, 16):
            link = links.get((loc["page"], loc["offset"] + offset + 8))
            if link:
                count, word_a, word_b = struct.unpack_from("<IHH", mapping, offset)
                row = dict(
                    offset=offset,
                    count=count,
                    word_a=word_a,
                    word_b=word_b,
                    target_page=link["target_page"],
                    target_offset=link["target_offset"],
                )
                for name, location in locations.items():
                    relative = link["target_offset"] - location["offset"]
                    blob = sections.get(name, b"")
                    if location["page"] == link["target_page"] and 0 <= relative < len(blob):
                        keys = read_curve(blob[relative:], count, word_a, bool(word_b))
                        if keys:
                            row.update(channels=word_a, interpolation="Hermite" if word_b else "Linear", keys=keys)
                        break
                report["mapping_records"].append(row)
    report["render_jobs"] = job_stream(sections.get("render_jobs", b""), jobs, retail)
    for row in report["render_jobs"]["jobs"]:
        if row["type"] in (3, 4):
            offset = row["words"][3]
            row["target_offset"] = offset
            if offset + 4 <= len(defaults):
                row["target_default"] = struct.unpack_from("<I", defaults, offset)[0]
    return report


def encode_default(kind, value):
    fmt = NUMBER_DEFAULTS[kind]
    width = struct.calcsize("<" + fmt) // 4
    values = value if isinstance(value, list) else [value]
    if kind == 3:
        if type(value) is not bool:
            raise ValueError("A Boolean default must be true or false.")
        values = [int(value)]
    elif len(values) != width or any(
        type(v) not in (int, float) or (type(v) is float and not math.isfinite(v)) for v in values
    ):
        # Integers are always finite; math.isfinite would raise OverflowError on huge ints.
        raise ValueError(f"{ARGUMENT_TYPES[kind]} requires {width} finite numeric values.")
    if fmt in ("I", "i") and any(type(v) is not int for v in values):
        raise ValueError(f"{ARGUMENT_TYPES[kind]} requires an integer.")
    try:
        return struct.pack("<" + fmt, *values)
    except (OverflowError, struct.error) as error:
        raise ValueError(f"Default does not fit {ARGUMENT_TYPES[kind]} storage.") from error

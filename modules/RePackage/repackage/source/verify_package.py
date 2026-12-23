"""Read and validate an uncompressed, standalone RPak v7 or v8 and its STARPAKs."""

import argparse
import hashlib
import json
import mmap
from bisect import bisect_left
from collections import Counter, defaultdict
from contextlib import ExitStack
from pathlib import Path, PureWindowsPath
from struct import Struct, unpack_from

SEGMENT = Struct("<IIQ")
PAGE = Struct("<III")
POINTER = Struct("<II")
ASSET7 = Struct("<Q8xIIiiqHHIIIIII4s")
ASSET8 = Struct("<Q8xIIiiqqHHIIIHHIB3x4s")
STREAM_ENTRY = Struct("<QQ")


def require(condition, message):
    if not condition:
        raise ValueError(message)


def read_table(data, cursor, count, layout):
    end = cursor + count * layout.size
    require(end <= len(data), "table exceeds package length")
    return [layout.unpack_from(data, pos) for pos in range(cursor, end, layout.size)], end


def open_map(stack, path):
    stream = stack.enter_context(path.open("rb"))
    return stack.enter_context(mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ))


def read_banks(stack, folder, paths, stream_root):
    banks = []
    for engine_name in paths:
        name = PureWindowsPath(engine_name).name
        leaf = folder / name
        if not leaf.is_file() and stream_root is not None:
            engine_parts = PureWindowsPath(engine_name).parts
            require(
                all(part not in (".", "..") and ":" not in part and "\\" not in part for part in engine_parts),
                f"invalid game-relative STARPAK path {engine_name}",
            )
            rooted = stream_root.joinpath(*engine_parts)
            leaf = rooted if rooted.is_file() else stream_root / name
        data = open_map(stack, leaf)
        require(len(data) >= 4104 and data[:8] == b"SRPk\x01\0\0\0", f"invalid STARPAK {name}")
        (count,) = unpack_from("<Q", data, len(data) - 8)
        start = len(data) - 8 - count * STREAM_ENTRY.size
        require(start >= 4096 and start % 4096 == 0, f"invalid STARPAK index for {name}")
        entries, _ = read_table(data, start, count, STREAM_ENTRY)
        end = 4096
        for offset, size in entries:
            require(
                offset >= end and offset % 4096 == 0 and size > 0 and size % 4096 == 0 and offset + size <= start,
                f"overlapping or unaligned STARPAK block in {name}",
            )
            end = offset + size
        banks.append((data, dict(entries), {}))
    return banks


def describe_stream(encoded, banks, hash_streams):
    if encoded == -1:
        return None
    file_index = encoded & 0xFFF
    offset = encoded & ~0xFFF
    require(encoded >= 4096 and file_index < len(banks), "invalid asset streaming offset or file slot")
    data, entries, hashes = banks[file_index]
    require(offset in entries, f"streaming offset {offset} lacks a STARPAK index entry")
    entry = {"offset": offset, "file_index": file_index, "size": entries[offset]}
    if hash_streams:
        if offset not in hashes:
            with memoryview(data)[offset : offset + entries[offset]] as raw:
                hashes[offset] = hashlib.sha256(raw).hexdigest()
        entry["sha256"] = hashes[offset]
    return entry


def inspect(package, hash_streams=False, stream_root=None):
    with ExitStack() as stack:
        data = open_map(stack, package)
        require(len(data) >= 88 and data[:4] == b"RPak", "expected an RPak package")
        version, flags = unpack_from("<2H", data, 4)
        require(version in (7, 8), "expected RPak version 7 or 8")
        require(not flags & 0x8300, "expected an uncompressed package")
        size_offset = 40 if version == 7 else 48
        require(
            unpack_from("<Q", data, 24)[0] == unpack_from("<Q", data, size_offset)[0] == len(data),
            "declared package size differs from file length",
        )
        if version == 7:
            n_mandatory, n_segments, n_pages, patch_count = unpack_from("<4H", data, 56)
            n_optional = 0
            counts_offset, cursor, asset_layout, maximum_streams = 64, 88, ASSET7, 13
        else:
            require(len(data) >= 128, "truncated RPak version 8 package")
            n_mandatory, n_optional, n_segments, n_pages, patch_count = unpack_from("<5H", data, 72)
            require(not any(data[108:128]), "expected standalone S3 metadata")
            counts_offset, cursor, asset_layout, maximum_streams = 84, 128, ASSET8, 4
        n_pointers, n_assets, n_uses, n_dependents, n_extern, extern_size = unpack_from("<6I", data, counts_offset)
        require(patch_count == 0, "expected a standalone package without a patch chain")
        require(n_segments <= 20, "too many segments")
        banks = []
        paths = []
        for length in (n_mandatory, n_optional):
            raw_paths = data[cursor : cursor + length]
            require(len(raw_paths) == length and (not length or raw_paths[-1] == 0), "invalid STARPAK paths")
            cursor += length
            names = [name.decode("utf-8") for name in raw_paths.rstrip(b"\0").split(b"\0") if name]
            require(len(names) <= maximum_streams, "too many STARPAK references")
            paths.extend(names)
            banks.append(read_banks(stack, package.parent, names, stream_root))

        segments, cursor = read_table(data, cursor, n_segments, SEGMENT)
        pages, cursor = read_table(data, cursor, n_pages, PAGE)
        pointers, cursor = read_table(data, cursor, n_pointers, POINTER)
        records, cursor = read_table(data, cursor, n_assets, asset_layout)
        if version == 7:
            records = [(*record[:6], -1, *record[6:12], 0, *record[12:]) for record in records]
        uses, cursor = read_table(data, cursor, n_uses, POINTER)
        dependents, cursor = read_table(data, cursor, n_dependents, Struct("<I"))
        if n_extern:
            external_records, cursor = read_table(data, cursor, n_extern, Struct("<I"))
            require(
                cursor + extern_size <= len(data) and all(0 <= offset < extern_size for offset, in external_records),
                "invalid external package data",
            )
            cursor += extern_size
        else:
            require(extern_size == 0, "unindexed external package data")
        page_offsets = []
        segment_ends = [0] * n_segments
        for segment, alignment, length in pages:
            require(
                segment < n_segments
                and alignment > 0
                and alignment & (alignment - 1) == 0
                and alignment <= segments[segment][1],
                "invalid page segment or alignment",
            )
            page_offsets.append(cursor)
            cursor += length
            segment_ends[segment] = (segment_ends[segment] + alignment - 1) // alignment * alignment + length
        require(cursor == len(data), "serialized pages do not cover the expected file contents")
        require(segment_ends == [segment[2] for segment in segments], "segment footprint differs from aligned pages")

        def locate(index, offset, length):
            require(
                0 <= index < n_pages and 0 <= offset and offset + length <= pages[index][2],
                f"page {index} offset {offset} width {length} is out of bounds",
            )
            return page_offsets[index] + offset

        require(pointers == sorted(set(pointers)), "relocation locations must be unique and sorted")
        require(not set(uses).intersection(pointers), "a GUID reference overlaps a pointer relocation")
        pointer_offsets = defaultdict(list)
        for index, offset in pointers:
            target_page, target_offset = POINTER.unpack_from(data, locate(index, offset, 8))
            locate(target_page, target_offset, 0)
            pointer_offsets[index].append(offset)
        values = [unpack_from("<Q", data, locate(index, offset, 8))[0] for index, offset in uses]
        require(all(values), "registered null GUID reference")
        indices = {record[0]: index for index, record in enumerate(records)}
        require(len(indices) == n_assets and 0 not in indices, "duplicate or null asset GUID")
        report = []
        reverse = defaultdict(set)
        for index, record in enumerate(records):
            (
                guid,
                head,
                head_offset,
                cpu,
                cpu_offset,
                stream,
                optional,
                page_end,
                pending,
                dep_start,
                use_start,
                dep_count,
                use_count,
                _,
                header_size,
                asset_version,
                type_code,
            ) = record
            require(
                0 <= head < page_end <= n_pages and (cpu == -1 or 0 <= cpu < page_end),
                f"invalid page end for asset {guid:016X}",
            )
            header_location = locate(head, head_offset, header_size)
            if cpu >= 0:
                locate(cpu, cpu_offset, 0)
            require(
                use_start + use_count <= n_uses and dep_start + dep_count <= n_dependents,
                f"invalid relationship spans for asset {guid:016X}",
            )
            reference_values = values[use_start : use_start + use_count]
            local = {indices[g] for g in reference_values if g in indices and g != guid}
            require(pending == len(local) + 1, f"invalid local dependency count for asset {guid:016X}")
            for provider in local:
                reverse[provider].add(index)
            offsets = pointer_offsets[head]
            start = bisect_left(offsets, head_offset)
            end = bisect_left(offsets, head_offset + header_size)
            relative = [offset - head_offset for offset in offsets[start:end]]
            header = bytearray(data[header_location : header_location + header_size])
            for offset in relative:
                require(offset + 8 <= header_size, f"asset {guid:016X} has a relocation crossing its header boundary")
                header[offset : offset + 8] = b"\0" * 8
            report.append(
                {
                    "guid": f"{guid:016X}",
                    "type": type_code.rstrip(b"\0").decode("ascii"),
                    "version": asset_version,
                    "header_size": header_size,
                    "header_sha256": hashlib.sha256(header).hexdigest(),
                    "header_relocations": relative,
                    "uses": [f"{g:016X}" for g in sorted(reference_values)],
                    "mandatory": describe_stream(stream, banks[0], hash_streams),
                    "optional": describe_stream(optional, banks[1], hash_streams),
                }
            )
        for index, record in enumerate(records):
            dep_start, dep_count = record[9], record[11]
            listed = [dependent for dependent, in dependents[dep_start : dep_start + dep_count]]
            require(
                len(listed) == len(set(listed)) and set(listed) == reverse[index],
                f"incorrect dependent table for asset {record[0]:016X}",
            )
        return {
            "file": str(package),
            "version": version,
            "flags": flags,
            "pages": n_pages,
            "segments": n_segments,
            "pointers": n_pointers,
            "guid_reference_count": n_uses,
            "dependent_count": n_dependents,
            "stream_paths": paths,
            "counts": dict(sorted(Counter(a["type"] for a in report).items())),
            "assets": report,
        }


def compare(actual, reference, content=False):
    keys = ("guid", "type", "version", "header_size")
    rows = lambda report: {tuple(asset[key] for key in keys) for asset in report["assets"]}
    new, old = rows(actual), rows(reference)
    diff = {"only_in_output": sorted(new - old), "only_in_baseline": sorted(old - new)}
    if content:
        current_assets = {asset["guid"]: asset for asset in actual["assets"]}
        baseline_assets = {asset["guid"]: asset for asset in reference["assets"]}
        changed = defaultdict(list)
        fields = ("header_sha256", "header_relocations", "uses")
        for guid in sorted(current_assets.keys() & baseline_assets.keys()):
            a, b = current_assets[guid], baseline_assets[guid]
            for field in fields:
                if a[field] != b[field]:
                    changed[field].append(guid)
            for field in ("mandatory", "optional"):
                if (a[field] or {}).get("sha256") != (b[field] or {}).get("sha256"):
                    changed[field].append(guid)
        diff["content_differences"] = dict(changed)
    return diff


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("package", type=Path)
    parser.add_argument("--baseline", type=Path, help="compare GUIDs, types, versions and header sizes")
    parser.add_argument(
        "--compare-content", action="store_true", help="compare normalized headers, GUID uses and stream blocks"
    )
    parser.add_argument("--hash-streams", action="store_true", help="include SHA-256 per referenced STARPAK block")
    parser.add_argument("--stream-root", type=Path, help="directory containing externally referenced STARPAKs")
    parser.add_argument("--list-assets", action="store_true")
    args = parser.parse_args()
    try:
        require(not args.compare_content or args.baseline, "--compare-content requires --baseline")
        result = inspect(args.package, args.hash_streams or args.compare_content, args.stream_root)
        if args.baseline:
            result["inventory_diff"] = compare(
                result, inspect(args.baseline, args.compare_content), args.compare_content
            )
        if not (args.list_assets or args.hash_streams):
            result.pop("assets")
        print(json.dumps(result, indent=2))
    except (OSError, ValueError) as error:
        parser.exit(1, f"{type(error).__name__}: {error}\n")


if __name__ == "__main__":
    main()

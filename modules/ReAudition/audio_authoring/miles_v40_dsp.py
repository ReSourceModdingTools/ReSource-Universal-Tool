"""Serialize custom bus effects and baked IRs into the pinned v40 project."""

import struct
from pathlib import Path

from miles_v40_dsp_profiles import INTEGER_FIELDS, PARAMETERS


def install_chains(project, dsp, base, dll, *, append, u32, keys, number, name, bus_index, buses):
    keys(dsp, (), ("irs", "buses"))
    irs, custom = dsp.get("irs", {}), dsp.get("buses", {})
    if not isinstance(irs, dict) or not isinstance(custom, dict):
        raise ValueError("Expected IR and bus objects for custom buses")
    for key in (*irs, *custom):
        name(key)
    bus_count, stock_names = buses(project)
    if any(key in stock_names for key in custom):
        raise ValueError("Custom buses need names distinct from existing project buses")

    definitions = {}
    parallel_routes = {}
    output_buses = {}
    used_irs = set()

    def compile_chain(raw_chain, label):
        if not isinstance(raw_chain, list):
            raise ValueError(f"{label} needs an effects list")
        chain = []
        for effect in raw_chain:
            keys(effect, ("type",), ("parameters", "wet_db", "dry_db", "ir", "sidechain_bus"))
            kind = effect["type"]
            if not isinstance(kind, str) or kind not in PARAMETERS:
                raise ValueError(f"Unknown effect {kind!r}")
            filter_name, available = PARAMETERS[kind]
            params = effect.get("parameters", {})
            keys(params, (), available)
            sidechain = effect.get("sidechain_bus")
            if sidechain is not None:
                if kind not in ("compressor", "gate"):
                    raise ValueError(f"{filter_name} does not accept a sidechain bus")
                params = {**params, "sidechain_enable": 1}
            settings = [
                (index, number(params[prop], lo, hi, prop))
                for prop, (index, lo, hi) in available.items()
                if prop in params
            ]
            for prop in INTEGER_FIELDS & params.keys():
                if params[prop] % 1:
                    raise ValueError(f"{prop} must be a whole number")
            ir = None
            if kind == "convolver":
                ir = name(effect.get("ir"))
                if ir not in irs:
                    raise ValueError(f"Unknown impulse response {ir!r}")
                used_irs.add(ir)
            elif "ir" in effect:
                raise ValueError("Only a convolver accepts an IR")
            for idx, label, default in ((0x80, "wet_db", 0), (0x40, "dry_db", -96)):
                settings.append((idx, number(effect.get(label, default), -96, 12, label)))
            chain.append((filter_name, settings, ir, sidechain))
        return chain

    next_branch = 1
    for key, spec in custom.items():
        keys(spec, ("effects",), ("parent", "gain_db", "parallel"))
        raw_branches = spec.get("parallel", [])
        if not isinstance(raw_branches, list) or len(raw_branches) > 7:
            raise ValueError(f"{key} supports up to 8 parallel paths")
        parent = bus_index(spec.get("parent", 2), bus_count, stock_names)
        gain = number(spec.get("gain_db", 0), -96, 12, "Bus gain")
        if not raw_branches:
            definitions[key] = (parent, gain, compile_chain(spec["effects"], key))
            continue

        def branch_name():
            nonlocal next_branch
            branch = f"reverberate_branch_{next_branch}"
            while branch in custom or branch in stock_names:
                next_branch += 1
                branch = f"reverberate_branch_{next_branch}"
            next_branch += 1
            return branch

        # Native Miles creates primary parents first, then connects extra sends.
        # Order the output sum, its filter paths, and the input splitter.
        summed = branch_name()
        definitions[summed] = (parent, gain, [])
        output_buses[key] = summed
        branches = []
        for index, raw_chain in enumerate((spec["effects"], *raw_branches), 1):
            branch = branch_name()
            definitions[branch] = (summed, 0, compile_chain(raw_chain, f"{key} path {index}"))
            branches.append(branch)
        definitions[key] = (branches[0], 0, [])
        parallel_routes[key] = branches
    slots = {}
    if used_irs:
        from miles_v40_ir import bake_ir

        at = u32(project, 0xB8)
        stock = [u32(project, at + 4 * i) for i in range(u32(project, 0xD0))]
        free = sorted(set(range(1, 32)) - {entry >> 24 for entry in stock})
        if len(used_irs) > len(free):
            raise ValueError(f"Project has {len(free)} free impulse response slots")
        ir_at = u32(project, 0xB0)
        blobs = bytearray(project[ir_at : ir_at + sum(entry & 0xFFFFFF for entry in stock)])
        entries = list(stock)
        for ir, slot in zip(sorted(used_irs), free):
            path = irs[ir]
            if not isinstance(path, str) or not path:
                raise ValueError(f"IR {ir} must name a WAVE file")
            baked = bake_ir(Path(base) / path, dll)
            if len(baked) < 0x20 or len(baked) >= 1 << 24 or len(baked) % 32 or baked[0] != 1:
                raise ValueError(f"Unexpected v40 baked IR for {ir}")
            entries.append(slot << 24 | len(baked))
            blobs.extend(baked)
            slots[ir] = slot
        struct.pack_into("<Q", project, 0xB0, append(project, blobs, 32))
        struct.pack_into("<Q", project, 0xB8, append(project, struct.pack(f"<{len(entries)}I", *entries)))
        struct.pack_into("<I", project, 0xD0, len(entries))
    if not definitions:
        return {}, slots, {}, {}

    source_bus_at, strings, filter_at = (u32(project, o) for o in (0x28, 0x18, 0x48))
    rows = bytearray(project[source_bus_at : source_bus_at + bus_count * 0x80])
    prototype = rows[13 * 0x80 : 14 * 0x80]
    name_refs = {}

    def name_ref(value):
        if value not in name_refs:
            name_refs[value] = append(project, value.encode("ascii") + b"\0", 1) - strings
        return name_refs[value]

    if bus_count + len(definitions) > 0xFFFF:
        raise ValueError("Bus index exceeds the 16-bit parent field")
    indices = {key: index for index, key in enumerate(definitions, bus_count)}
    meters = {**stock_names, **{key: [indices[output_buses.get(key, key)]] for key in custom}}
    sidechains = {}
    for key in definitions:
        parent, gain, chain = definitions[key]
        encoded = bytearray()
        for n, (filter_name, settings, ir, sidechain) in enumerate(chain):
            properties = ([(0, slots[ir])] if ir else []) + settings
            encoded += struct.pack("<IHBB", name_ref(filter_name), len(properties), n == len(chain) - 1, 0)
            for prop, value in properties:
                encoded += struct.pack("<IIf", prop, 0xFFFFFFFF, value)
            if sidechain is not None:
                detector = bus_index(sidechain, bus_count + len(indices), meters)
                for logical_bus, paths in parallel_routes.items():
                    if key in paths and detector in (indices[logical_bus], indices[output_buses[logical_bus]]):
                        raise ValueError("Choose a sidechain source outside the effect's own parallel bus")
                sidechains.setdefault(indices[key], []).append((n, detector))
        row = bytearray(prototype)
        struct.pack_into("<I", row, 0, name_ref(key))
        row[4] = 2
        filter_ref = append(project, encoded) - filter_at if encoded else 0xFFFFFFFF
        parent_index = indices[parent] if isinstance(parent, str) else parent
        struct.pack_into("<IIH", row, 0x30, filter_ref, 0xFFFFFFFF, parent_index)
        struct.pack_into("<2f", row, 0x48, 0, 0)
        struct.pack_into("<f", row, 0x68, gain)
        extra = [indices[branch] for branch in parallel_routes.get(key, ())[1:]]
        struct.pack_into("<7H", row, 0x3A, *extra, *([0xFFFF] * (7 - len(extra))))
        struct.pack_into("<7f", row, 0x4C, *([0] * 7))
        rows.extend(row)
    if sidechains:
        from miles_v40_sidechain import install_sidechains

        install_sidechains(project, rows, sidechains, append=append, name_ref=name_ref)
    struct.pack_into("<Q", project, 0x28, append(project, rows))
    struct.pack_into("<I", project, 0xE8, bus_count + len(indices))
    return (
        {key: indices[key] for key in custom},
        slots,
        {key: [indices[branch] for branch in branches] for key, branches in parallel_routes.items()},
        {key: indices[output_buses.get(key, key)] for key in custom},
    )

"""V40 project bindings from a bus peak controller to a DSP detector."""

import struct

CONTROLLERS = 0x10
STRINGS = 0x18
EXPRESSIONS = 0x20
BUS_PARAMETERS = 0x50
CONTROLLER_COUNT = 0xE4
CONTROLLER_SIZE = 0x2C
BUS_SIZE = 0x80
BUS_PARAMETER_OFFSET = 0x34
NO_REFERENCE = 0xFFFFFFFF
BUS_PEAK_TYPE = 3
DB_VALUE = 0x40
FILTER_TARGET = 0x40
DETECTOR_INPUT = 9


def install_sidechains(project, buses, bindings, *, append, name_ref):
    """Write sidechain bindings keyed by destination bus and ordered filter index."""
    if not bindings:
        return
    controller_at, strings, expressions = struct.unpack_from("<3Q", project, CONTROLLERS)
    (bus_parameters,) = struct.unpack_from("<Q", project, BUS_PARAMETERS)
    (count,) = struct.unpack_from("<I", project, CONTROLLER_COUNT)
    controllers = bytearray(project[controller_at : controller_at + count * CONTROLLER_SIZE])
    bus_count = len(buses) // BUS_SIZE
    peak_names = {}
    existing_names = set()
    prototype = None

    for offset in range(0, len(controllers), CONTROLLER_SIZE):
        row = controllers[offset : offset + CONTROLLER_SIZE]
        (ref,) = struct.unpack_from("<I", row)
        name_at = strings + ref
        end = project.index(0, name_at)
        label = bytes(project[name_at:end]).lower()
        existing_names.add(label)
        source, flags, kind = struct.unpack_from("<HBB", row, 0x24)
        if kind == BUS_PEAK_TYPE and flags == DB_VALUE and source < bus_count:
            low, high = struct.unpack_from("<2f", row, 4)
            if (low, high) == (-96, 0):
                peak_names[source] = ref
                prototype = row
    if prototype is None:
        raise ValueError("The Miles project has no compatible bus-peak controller profile.")

    def concrete_bus(index):
        if type(index) is not int or not 0 <= index < bus_count:
            raise ValueError("Sidechain source bus is outside the Miles project.")
        visited = set()
        while buses[index * BUS_SIZE + 5]:
            if index in visited:
                raise ValueError("Invalid sidechain bus alias cycle.")
            visited.add(index)
            (index,) = struct.unpack_from("<H", buses, index * BUS_SIZE + 0x38)
            if index >= bus_count:
                raise ValueError("Sidechain source bus alias is outside the Miles project.")
        return index

    expression_refs = {}
    for destination, effects in bindings.items():
        if destination != concrete_bus(destination):
            raise ValueError("The effects bus for a sidechain must be a concrete bus.")
        parameter_offset_at = destination * BUS_SIZE + BUS_PARAMETER_OFFSET
        if struct.unpack_from("<I", buses, parameter_offset_at)[0] != NO_REFERENCE:
            raise ValueError("The sidechain effects bus already has authored bus parameter bindings.")
        records = bytearray()
        for chain_index, source in sorted(effects):
            source = concrete_bus(source)
            if source == destination:
                raise ValueError("Choose a separate sidechain source bus.")
            if not 0 <= chain_index <= 31:
                raise ValueError("A sidechain filter index must be between 0 and 31.")
            if source not in expression_refs:
                if source not in peak_names:
                    name = f"ReVerberateSidechain{source}"
                    while name.lower().encode("ascii") in existing_names:
                        name += "_"
                    existing_names.add(name.lower().encode("ascii"))
                    peak_names[source] = name_ref(name)
                    row = bytearray(prototype)
                    struct.pack_into("<I", row, 0, peak_names[source])
                    struct.pack_into("<H", row, 0x24, source)
                    controllers.extend(row)
                # Zero knots pass the named controller value through to the detector.
                expression = struct.pack("<BBHI", 0, 0, 0xFFFF, peak_names[source])
                expression_refs[source] = append(project, expression, 4) - expressions
            # The record count shares the first row's u16 slot; following rows use zero.
            records.extend(
                struct.pack(
                    "<IIH6B3f",
                    expression_refs[source],
                    NO_REFERENCE,
                    len(effects) if not records else 0,
                    FILTER_TARGET | chain_index,
                    DETECTOR_INPUT,
                    0,
                    0,
                    0,
                    3,
                    0,
                    0,
                    0,
                )
            )
        struct.pack_into("<I", buses, parameter_offset_at, append(project, records, 4) - bus_parameters)

    if len(controllers) != count * CONTROLLER_SIZE:
        struct.pack_into("<Q", project, CONTROLLERS, append(project, controllers))
        struct.pack_into("<I", project, CONTROLLER_COUNT, len(controllers) // CONTROLLER_SIZE)

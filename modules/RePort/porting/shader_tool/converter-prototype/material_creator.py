"""Build a Season 3 material project around a converted shaderset and local textures."""

import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[5] / "foundation/scripts"))
import rut_scratch  # noqa: E402
import dds_header
from convert_reflection import inspect
from shader_contract import binding_chunks

ASSET_NAME = re.compile(r"[a-z0-9][a-z0-9_]*(?:/[a-z0-9][a-z0-9_]*)*\Z")  # Season 3 has names that start with a digit, too.
GUID_NAME = re.compile(r"0x[0-9a-fA-F]{16}\Z")
PACKAGE_NAME = re.compile(r"[a-z][a-z0-9_]{0,47}\Z")


def resource_definition(code):
    (chunk_count,) = struct.unpack_from("<I", code, 28)
    for index in range(chunk_count):
        (offset,) = struct.unpack_from("<I", code, 32 + index * 4)
        if code[offset : offset + 4] != b"RDEF":
            continue
        (size,) = struct.unpack_from("<I", code, offset + 4)
        chunk = code[offset + 8 : offset + 8 + size]
        return chunk
    return None


def reflected_textures(code):
    """Return texture registers from the SM5 resource definition, if present."""
    chunk = resource_definition(code)
    if chunk is not None:
        count, table = struct.unpack_from("<2I", chunk, 8)
        if table + count * 32 > len(chunk):
            raise ValueError("Invalid shader resource definition.")
        slots = set()
        for row in range(table, table + count * 32, 32):
            (kind,) = struct.unpack_from("<I", chunk, row + 4)
            first, length = struct.unpack_from("<2I", chunk, row + 20)
            if kind == 2:
                slots.update(range(first, min(first + length, 128)))
        return slots
    return None


def texture_slot_requirements(path, layout=None):
    layout = inspect(path) if layout is None else layout
    binary = path.read_bytes()
    statuses = {}
    for stage, start, count in (
        ("pixel", 0, layout["pixel_textures"]),
        ("vertex", layout["pixel_textures"], layout["vertex_textures"]),
    ):
        variants = []
        for record in layout["stages"]:
            if record["stage"] != stage:
                continue
            for entry in record["entries"]:
                if entry["kind"] == "standard":
                    offset = entry["file_offset"]
                    variants.append(reflected_textures(binary[offset : offset + entry["bytes"]]))
        for slot in range(count):
            if not variants or None in variants:
                status = "Unknown"
            elif all(slot in bindings for bindings in variants):
                status = "Required"
            elif any(slot in bindings for bindings in variants):
                status = "Variant-dependent"
            else:
                status = "Optional"
            statuses[start + slot] = status
    return statuses


def reflected_uber_layout(code, *, detailed=False):
    chunk = resource_definition(code)
    if chunk is None:
        return None
    buffers, table, bindings, binding_table = struct.unpack_from("<4I", chunk)

    def name(offset):
        return chunk[offset : chunk.index(b"\0", offset)].decode("ascii", errors="replace")

    if table + buffers * 24 > len(chunk) or binding_table + bindings * 32 > len(chunk):
        raise ValueError("Invalid constant buffer reflection tables.")
    names = set()
    for offset in range(binding_table, binding_table + bindings * 32, 32):
        label, kind, _, _, _, register, _, _ = struct.unpack_from("<8I", chunk, offset)
        if kind == 0 and register == 0:
            names.add(name(label).lower())
    for offset in range(table, table + buffers * 24, 24):
        label, fields, field_table, size = struct.unpack_from("<4I", chunk, offset)
        if name(label).lower() not in (names & {"cbufuberstatic", "material", "materialconstants"}):
            continue
        if field_table + fields * 40 > len(chunk):
            raise ValueError("Invalid material constant field table.")
        used = {}
        reflected = []
        for row in range(field_table, field_table + fields * 40, 40):
            label, start, length, flags, type_offset = struct.unpack_from("<5I", chunk, row)
            if start + length > size:
                raise ValueError("Material constant exceeds the reflected buffer size.")
            if flags & 2:
                used[name(label)] = (start, length)
            if detailed:
                shape, kind, rows, columns, elements, members = struct.unpack_from("<6H", chunk, type_offset)
                format_code = {1: "I", 2: "i", 3: "f", 19: "I"}.get(kind)
                if shape not in (0, 1) or rows != 1 or elements or members or length != columns * 4:
                    format_code = None
                reflected.append((name(label), start, length, kind, format_code))
        minimum = max((start + length for start, length in used.values()), default=size)
        return size, minimum, reflected if detailed else used
    return None


def shader_uber_layouts(shaderset, wrapper, *, detailed=False):
    binary = shaderset.read_bytes()
    layouts = []
    for stage in wrapper["stages"]:
        for entry in stage["entries"]:
            if entry["kind"] != "standard":
                continue
            offset = entry["file_offset"]
            layout = reflected_uber_layout(binary[offset : offset + entry["bytes"]], detailed=detailed)
            if layout is not None and layout not in layouts:
                layouts.append(layout)
    return layouts


def validate_uber_layout(shaderset, buffer, wrapper):
    layouts = shader_uber_layouts(shaderset, wrapper)
    if layouts:
        minimum = max(layout[1] for layout in layouts)
        if len(buffer) < minimum:
            raise ValueError(
                f"Uber buffer has {len(buffer)} bytes but the reflected material fields reach byte {minimum - 1}."
            )
    return layouts


def validate_project_inputs(name, material_name, material, buffer, shaderset, textures):
    if not PACKAGE_NAME.fullmatch(name) or not ASSET_NAME.fullmatch(material_name):
        raise ValueError("Use lowercase asset names with underscores. Material names may contain slashes.")
    if not GUID_NAME.fullmatch(shaderset.stem):
        raise ValueError("Choose a GUID-named converted shaderset such as 0x0123456789ABCDEF.msw.")
    shader = inspect(shaderset)
    if {stage["stage"] for stage in shader["stages"]} != {"pixel", "vertex"}:
        raise ValueError("The shaderset must declare a pixel and vertex stage.")
    material = dict(material)
    if not buffer or len(buffer) % 16:
        raise ValueError("The material buffer must be nonempty and aligned to 16 bytes.")
    roles = material["$textureTypes"]
    required = set(material.get("$textures", {}))
    if textures.keys() - roles.keys() or required - textures.keys():
        raise ValueError("Assign every populated template texture slot and use declared slots only.")
    if any(int(slot) >= shader["pixel_textures"] + shader["vertex_textures"] for slot in textures):
        raise ValueError("A texture slot exceeds the selected shaderset's texture count.")
    dimensions = None
    for slot, texture in textures.items():
        try:
            info = dds_header.read(texture)
        except ValueError as error:
            raise ValueError(f"Slot {slot} must use a valid DDS file: {error}") from error
        width, height = info.width, info.height
        if dimensions is None or roles[slot] == "albedoTexture":
            dimensions = width, height
    return dimensions


def publish_project(staged, destination):
    """Publish once, never over something that is there already."""
    if destination.exists() or destination.is_symlink():
        raise FileExistsError(f"Choose a new project folder: {destination}")
    if not staged.is_dir() or staged.is_symlink():
        raise FileNotFoundError(f"The staged material project is unavailable: {staged}")
    rut_scratch.publish(staged, destination)


def add_material(assets, material_name, material, buffer, shaderset, textures, *, dimensions=None):
    """Write a material with its shader set and textures into a project folder that only the caller uses.

    Return the project's file entries. The material itself is the last one."""
    from model_material_capabilities import validate_model_material_capabilities

    validate_model_material_capabilities(material, shaderset)
    shader = inspect(shaderset)
    # Validation always precedes any reuse: slot/role admission remains the
    # converter's contract, independent of cache hits and identical byte content.
    from batch_work_cache import shared_dds, stage_shared_dds

    family = material["shaderType"]
    if not PACKAGE_NAME.fullmatch(family):
        raise ValueError("Invalid shader family in the material template.")
    planned_textures = {slot: shared_dds(source) for slot, source in textures.items()}

    material = dict(material)
    # The engine initializes every texture slot declared by the shaderset,
    # including slots with no assigned texture. RePackage otherwise sizes both
    # handle arrays from the highest populated slot, allowing those loops to
    # read surface-property strings immediately after the arrays as handles.
    material["textureSlotCount"] = shader["pixel_textures"] + shader["vertex_textures"]
    guid = f"0x{int(shaderset.stem, 16):016X}"
    set_route = f"shaderset/{guid}.rpak"
    material_route = f"material/{material_name}_{family}.rpak"
    wrapper = (assets / set_route).with_suffix(".msw")
    wrapper.parent.mkdir(parents=True, exist_ok=True)
    wrapper.write_bytes(shaderset.read_bytes())
    files = [{"_type": "shds", "_path": set_route, "$guid": guid}]
    routes, folders = {}, set()
    for slot, source in sorted(textures.items(), key=lambda item: int(item[0])):
        planned = planned_textures[slot]
        route = planned["route"] if planned is not None else f"texture/{material_name}_slot{slot}.rpak"
        target = (assets / route).with_suffix(".dds")
        if target.parent not in folders:
            target.parent.mkdir(parents=True, exist_ok=True)
            folders.add(target.parent)
        if planned is not None:
            stage_shared_dds(planned, target)
        else:
            shutil.copyfile(source, target)
        routes[slot] = route
        entry = {"_type": "txtr", "_path": route}
        if entry not in files:
            files.append(entry)
    material.update(name=material_name, shaderSet=guid, **{"$textures": routes})
    if dimensions:
        material.update(width=dimensions[0], height=dimensions[1])
    asset = (assets / material_route).with_suffix(".json")
    asset.parent.mkdir(parents=True, exist_ok=True)
    _write_json(asset, material)
    asset.with_suffix(".uber").write_bytes(buffer)
    files.append({"_type": "matl", "_path": material_route})
    return files


def add_pass_material(assets, build, material_name, material, buffer, shaderset, textures):
    """Add the material of one render pass to a project that is being made. Return its route."""
    project = material_name, material, buffer, shaderset, textures
    files = add_material(assets, *project, dimensions=validate_project_inputs(build["name"], *project))
    build["files"].extend(entry for entry in files if entry not in build["files"])
    return files[-1]["_path"]


def _write_json(path, value):
    path.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8")


def _write_project(folder, destination, name, *material, dimensions):
    (folder / "output").mkdir(parents=True)
    files = add_material(folder / "assets", *material, dimensions=dimensions)
    _write_json(
        folder / "build.json",
        dict(
            name=name,
            version=8,
            assetsDir=str(destination / "assets"),
            outputDir=str(destination / "output"),
            keepDevOnly=True,
            streamFileMandatory=f"paks/Win64/{name}.starpak",
            streamFileOptional=f"paks/Win64/{name}.opt.starpak",
            files=files,
        ),
    )


def save_project(destination, name, material_name, material, buffer, shaderset, textures, *, private=False):
    """Save a material project. private: only the caller uses the destination's parent, so write straight into it."""
    dimensions = validate_project_inputs(name, material_name, material, buffer, shaderset, textures)
    destination = destination.resolve()
    if destination.exists():
        raise FileExistsError(f"Choose a new project folder: {destination}")
    project = destination, name, material_name, material, buffer, shaderset, textures
    if private:
        _write_project(destination, *project, dimensions=dimensions)
        return destination / "build.json"
    destination.parent.mkdir(parents=True, exist_ok=True)
    with rut_scratch.TemporaryDirectory(prefix=".material-", dir=destination.parent) as temporary:
        staged = Path(temporary) / "project"
        _write_project(staged, *project, dimensions=dimensions)
        publish_project(staged, destination)
    return destination / "build.json"


OPAQUE_TEXTURE_ROLES = {
    "0": "albedoTexture",
    "1": "normalTexture",
    "2": "glossTexture",
    "3": "specTexture",
}
OPAQUE_PASS_FIELDS = (
    "$depthShadowMaterial",
    "$depthPrepassMaterial",
    "$depthVSMMaterial",
    "$depthShadowTightMaterial",
    "$colpassMaterial",
)


def create_opaque_project(destination, name, material_name, shaderset, constants, textures, pass_guids):
    """Bind the supplied RGDP textures and constants to the shader's own layout."""
    from shader_abi import inspect_shader_abi

    shader = inspect(shaderset)
    buffer = constants.read_bytes()
    validate_uber_layout(shaderset, buffer, shader)
    roles = {}
    for stage in inspect_shader_abi(shaderset)['stages']:
        for variant in stage['variants']:
            if variant['kind'] != 'standard':
                continue
            for binding in variant['abi']['resources']:
                if binding['kind'] != 2:
                    continue
                count = shader[stage['stage'] + '_textures']
                first = binding['first']
                if first >= count:
                    continue  # Engine resources follow the material texture table.
                if binding['count'] > count - first:
                    raise ValueError('Texture array crosses the material binding boundary')
                base = shader['pixel_textures'] if stage['stage'] == 'vertex' else 0
                for element in range(binding['count']):
                    slot = str(base + first + element)
                    role = binding['name']
                    if binding['count'] > 1:
                        role += f'[{element}]'
                    if roles.setdefault(slot, role) != role:
                        raise ValueError(f'Conflicting texture declarations at slot {slot}')
    if set(textures) != roles.keys():
        raise ValueError(f'Expected the shader texture bindings {roles}')
    links = {}
    for key, value in zip(OPAQUE_PASS_FIELDS, pass_guids, strict=True):
        if value and not GUID_NAME.fullmatch(value):
            raise ValueError(f"Enter a 16-digit hexadecimal GUID for {key}, or leave it blank.")
        links[key] = value or "0x0"
    material = {
        "shaderType": "rgdp",
        "width": 0,
        "height": 0,
        "depth": 0,
        "glueFlags": "0x56000020",
        "glueFlags2": "0x100000",
        "blendStates": ["0xF0000000"] * 8,
        "blendStateMask": "0x4",
        "depthStencilFlags": "0x17",
        "rasterizerFlags": "0x6",
        "uberBufferFlags": "0x0",
        "features": "0x1F5A92BD",
        "samplers": "0x1D0300",
        "surfaceProp": "default",
        "surfaceProp2": "",
        "$textures": roles,
        "$textureTypes": roles,
        "$textureAnimation": "0x0",
        **links,
    }
    return save_project(destination, name, material_name, material, buffer, shaderset, textures)


S3_MATERIAL_TYPES = ("rgdu", "rgdp", "rgdc", "sknu", "sknp", "sknc", "wldu", "wldc", "ptcu", "ptcs")
MATERIAL_STATE_FIELDS = (
    "glueFlags",
    "glueFlags2",
    "blendStates",
    "blendStateMask",
    "depthStencilFlags",
    "rasterizerFlags",
    "uberBufferFlags",
    "features",
    "samplers",
    "surfaceProp",
    "surfaceProp2",
)


def validate_custom_material(name, material_name, family, shaderset, constants, slots, state, game_slots=None):
    """Check authoring inputs without writing project files.

    game_slots are the texture slots that the game material of this shader set fills. The engine binds the others itself
    (a refraction reads the finished picture, for example), so no file is asked for them.
    """
    if family not in S3_MATERIAL_TYPES:
        raise ValueError("Select one of the ten Season 3 material types.")
    required = set(MATERIAL_STATE_FIELDS)
    if not isinstance(state, dict) or required - state.keys():
        raise ValueError("Supply all render-state fields shown in the default JSON.")
    allowed = required | set(OPAQUE_PASS_FIELDS) | {"$textureAnimation", "width", "height", "depth"}
    if state.keys() - allowed:
        raise ValueError("Unexpected render-state fields. The tool sets the name, type and asset links.")
    if not isinstance(state["blendStates"], list) or len(state["blendStates"]) != 8:
        raise ValueError("Enter eight blend state values.")
    numeric = [(key, state[key]) for key in MATERIAL_STATE_FIELDS[:-3]]
    numeric = [(key, value) for key, value in numeric if key != "blendStates"]
    numeric.append(("samplers", state["samplers"]))
    numeric.extend((f"blendStates[{i}]", value) for i, value in enumerate(state["blendStates"]))
    for key, value in numeric:
        try:
            number = int(value, 0) if isinstance(value, str) else value
        except ValueError:
            number = None
        if type(number) is not int or not 0 <= number < 2**64:
            raise ValueError(f"{key} must be a nonnegative integer or hexadecimal string.")
    for key in ("surfaceProp", "surfaceProp2"):
        if not isinstance(state[key], str):
            raise ValueError(f"{key} must be text.")
    material = {
        **dict.fromkeys(OPAQUE_PASS_FIELDS + ("$textureAnimation",), "0x0"),
        "width": 0,
        "height": 0,
        "depth": 0,
        **state,
        "shaderType": family,
    }
    textures = {str(slot): path for slot, (_role, path) in slots.items()}
    roles = {str(slot): role for slot, (role, _path) in slots.items()}
    if any(type(slot) is not int or slot < 0 for slot in slots):
        raise ValueError("Texture slot numbers must be nonnegative integers.")
    wrapper = inspect(shaderset)
    binary = shaderset.read_bytes()
    for stage in wrapper["stages"]:
        for entry in stage["entries"]:
            if entry["kind"] == "standard":
                start = entry["file_offset"]
                binding_chunks(binary[start : start + entry["bytes"]])
    requirements = texture_slot_requirements(shaderset, wrapper)
    missing = [
        str(slot)
        for slot, status in requirements.items()
        if status == "Required" and slot not in slots and (game_slots is None or slot in game_slots)
    ]
    if missing:
        raise ValueError(f"Assign DDS files to required texture slots {', '.join(missing)}.")
    material.update({"$textures": roles, "$textureTypes": roles})
    buffer = constants.read_bytes()
    validate_project_inputs(name, material_name, material, buffer, shaderset, textures)
    validate_uber_layout(shaderset, buffer, wrapper)
    return material, buffer, textures, requirements


def create_custom_project(
    destination, name, material_name, family, shaderset, constants, slots, state, game_slots=None
):
    """Export a user-authored material for any S3 type accepted by RePackage."""
    material, buffer, textures, _ = validate_custom_material(
        name, material_name, family, shaderset, constants, slots, state, game_slots
    )
    return save_project(destination, name, material_name, material, buffer, shaderset, textures)


def pack_project(manifest, repak):
    # Include hand-written companion/pass materials in the same compiled
    # model-capability admission used by automatic project packing.
    import sys

    porting = str(Path(__file__).resolve().parents[2])
    if porting not in sys.path:
        sys.path.insert(0, porting)
    from port_packages import validate_material_texture_slots

    build = json.loads(manifest.read_bytes())
    validate_material_texture_slots(build)
    settings = {"creationflags": subprocess.CREATE_NO_WINDOW} if os.name == "nt" else {}
    result = subprocess.run(
        [str(repak.resolve()), str(manifest)], cwd=manifest.parent, capture_output=True, **settings
    )
    log = manifest.parent / "repack.log"
    log.write_bytes(result.stdout + result.stderr)
    if result.returncode:
        raise ValueError(f"RePackage exited with code {result.returncode}. See {log}")
    build = json.loads(manifest.read_bytes())
    scripts = str(Path(__file__).resolve().parents[5] / "foundation/scripts")
    if scripts not in sys.path:
        sys.path.insert(0, scripts)
    from rut_streams import deduplicate

    packed = manifest.parent / build["outputDir"]
    starmaps = [packed / Path(build[k]).with_suffix(".starmap").name for k in ["streamFileMandatory"] if build.get(k)]
    notes = deduplicate([packed / f"{build['name']}.rpak"], starmaps)
    with log.open("a", encoding="utf-8") as extra:
        extra.writelines(note + "\n" for note in notes)
    if any(asset.get("_type") == "txan" for asset in build["files"]):
        package = Path(build["outputDir"]) / f"{build['name']}.rpak"
        validate_animated_package(package)


def validate_animated_package(package):
    """Catch undersized segment allocations in uncompressed v8 animation packs."""
    with package.open("rb") as stream:
        header = stream.read(128)
        if len(header) != 128 or header[:4] != b"RPak":
            raise ValueError("RePackage did not write a valid RPAK header.")
        if struct.unpack_from("<HH", header, 4) != (8, 0):
            return
        normal, optional, segment_count, page_count, patch_count = struct.unpack_from("<5H", header, 72)
        if patch_count:
            return
        stream.seek(128 + normal + optional)
        segments = stream.read(16 * segment_count)
        pages = stream.read(12 * page_count)
    if len(segments) != 16 * segment_count or len(pages) != 12 * page_count:
        raise ValueError("RePackage wrote incomplete RPAK page or segment tables.")
    required = [0] * segment_count
    for index, alignment, size in struct.iter_unpack("<III", pages):
        if index >= segment_count or not alignment or alignment & (alignment - 1):
            raise ValueError("RePackage wrote an invalid RPAK page index or alignment.")
        required[index] = (required[index] + alignment - 1) // alignment * alignment + size
    for index, (_, _, allocated) in enumerate(struct.iter_unpack("<IIQ", segments)):
        if allocated < required[index]:
            raise ValueError(
                f"RePackage wrote RPAK segment {index} with {allocated} bytes but the pages need "
                f"{required[index]}. The exported project is still available."
            )

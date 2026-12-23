// Use only importers already available in the selected Blender installation.
R"RSX_PY(
import addon_utils
import bpy
import ctypes
import json
import math
from mathutils import Matrix
import os
import time
import uuid
import pathlib
import runpy
import sys
import traceback

IMPORTERS = {
    "SMD": ("smd", "io_scene_valvesource", "Blender Source Tools"),
    "CAST": ("cast", "io_scene_cast", "CAST add-on"),
}


def available_importer(fmt):
    operator_name, module_name, label = IMPORTERS[fmt]
    operator = getattr(bpy.ops.import_scene, operator_name)
    try:
        operator.get_rna_type()
    except (AttributeError, RuntimeError, KeyError):
        for module in addon_utils.modules():
            if module.__name__.rsplit(".", 1)[-1] == module_name:
                addon_utils.enable(module.__name__, default_set=False)
                break
        try:
            operator.get_rna_type()
        except (AttributeError, RuntimeError, KeyError):
            raise RuntimeError(
                f"{label} is unavailable in this Blender installation. "
                "Select a Blender executable with the add-on already installed and working."
            ) from None
    return operator


def activate_armature(armature):
    for obj in list(bpy.context.selected_objects):
        obj.select_set(False)
    bpy.context.view_layer.objects.active = armature
    if armature is not None:
        armature.select_set(True)


def merge_weapons(armatures):
    # Rigging lives in the ReSource Weapon Rig Tools add-on; enable reloads it if it changed on disk.
    module = next((module for module in addon_utils.modules()
                   if module.__name__.rsplit(".", 1)[-1] == "resource_weapon_rig_tools"), None)
    if module is None:
        return ["ReSource Weapon Rig Tools is not installed; weapon not merged"]
    plugin = addon_utils.enable(module.__name__, default_set=False)
    if not hasattr(plugin, "auto_merge"):
        raise RuntimeError("Imported, but not merged: update ReSource Weapon Rig Tools and re-enable it")
    try:
        return [message for armature in armatures
                if (message := plugin.auto_merge(bpy.context, armature))]
    except Exception as error:
        raise RuntimeError(f"Imported, but not merged: {error}") from error


def import_entry(operator, scene, fmt, entry, target):
    if fmt == "CAST" and entry["animation"] and target is None:
        raise RuntimeError(f"No compatible armature was imported for {entry['path']}")
    activate_armature(target)
    before = set(scene.objects)
    options = {"filepath": entry["path"]}
    if fmt == "SMD":
        options["append"] = "APPEND" if target is not None else "NEW_ARMATURE"
    result = operator("EXEC_DEFAULT", **options)
    if "FINISHED" not in result:
        raise RuntimeError(f"Blender cancelled the import of {entry['path']}")
    return next((obj for obj in scene.objects
                 if obj not in before and obj.type == "ARMATURE"), None)


def import_files(operator, scene, fmt, entries):
    armatures = {}
    for entry in entries:
        target = armatures.get(entry["rig"])
        armature = import_entry(operator, scene, fmt, entry, target)
        if target is None and armature is not None:
            armatures[entry["rig"]] = armature
    return armatures


def posed_bones(armature):
    return {bone.name: armature.matrix_world @ bone.matrix for bone in armature.pose.bones}


def bake_sequence(scene, source, rig, names, correction, name):
    # Key the merged weapon bones to follow the sequence; bones the arms rig already had stay under its control.
    action = source.animation_data.action if source.animation_data else None
    if action is None:
        raise RuntimeError(f"Imported, but the sequence {name} produced no action to transfer")
    first, last = (round(value) for value in action.frame_range)
    bones = [rig.pose.bones[name] for name in names]
    if rig.animation_data is None:
        rig.animation_data_create()
    baked = bpy.data.actions.new(name)
    baked.use_fake_user = True
    rig.animation_data.action = baked
    previous = {}
    for frame in range(first, last + 1):
        scene.frame_set(frame)
        to_rig = rig.matrix_world.inverted() @ correction @ source.matrix_world
        for bone in bones:
            parent = bone.parent
            relation = {}
            if parent is not None:
                relation = {"parent_matrix": parent.matrix, "parent_matrix_local": parent.bone.matrix_local}
            basis = bone.bone.convert_local_to_pose(
                to_rig @ source.pose.bones[bone.name].matrix, bone.bone.matrix_local, invert=True, **relation)
            location, rotation, _ = basis.decompose()
            bone.location = location
            if bone.rotation_mode == "QUATERNION":
                if bone.name in previous:
                    rotation.make_compatible(previous[bone.name])
                bone.rotation_quaternion = previous[bone.name] = rotation
                channel = "rotation_quaternion"
            elif bone.rotation_mode == "AXIS_ANGLE":
                axis, angle = rotation.to_axis_angle()
                bone.rotation_axis_angle = (angle, *axis)
                channel = "rotation_axis_angle"
            else:
                euler = (rotation.to_euler(bone.rotation_mode, previous[bone.name]) if bone.name in previous
                         else rotation.to_euler(bone.rotation_mode))
                bone.rotation_euler = previous[bone.name] = euler
                channel = "rotation_euler"
            bone.keyframe_insert("location", frame=frame, group=bone.name)
            bone.keyframe_insert(channel, frame=frame, group=bone.name)
    return baked, first, last


def import_merged(operator, scene, fmt, entries, rotate):
    # Merge while each weapon still shows its reference pose, then carry sequences onto the merged rig.
    before = set(scene.objects)
    armatures = import_files(operator, scene, fmt, [entry for entry in entries if not entry["animation"]])
    imported = set(scene.objects) - before
    # A merged weapon takes the arms rig's orientation; the rotation option covers only what stays unmerged.
    merged_objects = set()
    messages = []
    for key, weapon in armatures.items():
        sequences = [entry for entry in entries if entry["animation"] and entry["rig"] == key]
        source = None
        if sequences:
            source = weapon.copy()
            source.data = weapon.data.copy()
            scene.collection.objects.link(source)
        existing = {obj: set(obj.data.bones.keys()) for obj in scene.objects if obj.type == "ARMATURE"}
        family = imported & {weapon, *weapon.children_recursive}
        merged = merge_weapons([weapon])
        # The add-on merges only when the open scene holds an arms rig sharing bones with the weapon.
        messages += merged or [f"{weapon.name} not merged: no arms rig in the open scene shares its bones"]
        settings = getattr(scene, "resource_weapon_tools", None)
        was_merged = settings is not None and settings.weapon == weapon and weapon.hide_get()
        if was_merged:
            merged_objects |= family
        if not sequences:
            continue
        if not was_merged:
            # Nothing was merged: the sequences belong on the weapon rig itself.
            bpy.data.objects.remove(source)
            for entry in sequences:
                import_entry(operator, scene, fmt, entry, weapon)
            continue
        rig = settings.custom
        bpy.context.view_layer.update()
        reference = posed_bones(source)
        names = [name for name in rig.data.bones.keys() if name not in existing.get(rig, ()) and name in reference]
        if not names:
            raise RuntimeError(f"Imported, but {weapon.name} added no bones to {rig.name} to carry its sequences")
        anchor = names[0]
        correction = (rig.matrix_world @ rig.data.bones[anchor].matrix_local) @ reference[anchor].inverted()
        frame = scene.frame_current
        baked = []
        for entry in sequences:
            source.animation_data_clear()
            import_entry(operator, scene, fmt, entry, source)
            # Not "imported": that set is still needed for the final rotation pass.
            action = source.animation_data.action if source.animation_data else None
            baked.append(bake_sequence(scene, source, rig, names, correction, pathlib.Path(entry["path"]).stem))
            source.animation_data_clear()
            if action is not None and action.users == 0:
                bpy.data.actions.remove(action)
        data = source.data
        bpy.data.objects.remove(source)
        if data.users == 0:
            bpy.data.armatures.remove(data)
        rig.animation_data.action, scene.frame_start, scene.frame_end = baked[0]
        scene.frame_set(frame if baked[0][1] <= frame <= baked[0][2] else baked[0][1])
        activate_armature(rig)
        messages.append(f"{len(baked)} sequences are actions on {rig.name}")
    if rotate:
        rotate_imported_models(scene, {obj for obj in imported - merged_objects if alive(obj, scene)})
    return messages


)RSX_PY"
// MSVC caps one string literal at 16380 bytes (C2026); adjacent raw literals concatenate byte-exact.
R"RSX_PY(def alive(obj, scene):
    try:
        return scene.objects.get(obj.name) == obj
    except ReferenceError:
        return False


def status(directory, mode, ok, message):
    (directory / f"{mode}-result.json").write_text(
        json.dumps({"ok": ok, "message": message}), encoding="utf-8"
    )


def rotate_imported_models(scene, imported):
    # Rotate each imported hierarchy once, then bake rotation into its model data.
    imported = set(imported)
    if not imported:
        return
    rotation = Matrix.Rotation(math.radians(90.0), 4, "X")
    selected = list(bpy.context.selected_objects)
    active = bpy.context.view_layer.objects.active
    try:
        for obj in imported:
            if obj.parent not in imported:
                obj.matrix_world = rotation @ obj.matrix_world
        bpy.context.view_layer.update()
        for obj in list(bpy.context.selected_objects):
            obj.select_set(False)
        models = [obj for obj in imported if obj.type in {"MESH", "ARMATURE"}]
        for obj in models:
            obj.select_set(True)
        if models:
            bpy.context.view_layer.objects.active = models[0]
            bpy.ops.object.transform_apply(location=False, rotation=True, scale=False)
    finally:
        for obj in list(bpy.context.selected_objects):
            obj.select_set(False)
        for obj in selected:
            obj.select_set(True)
        bpy.context.view_layer.objects.active = active


def read_json_bounded(file, limit):
    with file.open("rb") as stream:
        raw = stream.read(limit + 1)
    if len(raw) > limit:
        raise ValueError(f"ReSource ReSearch JSON exceeds its size limit: {file.name}")
    return json.loads(raw.decode("utf-8"))


def validated_transfer(fmt, directory):
    if fmt not in IMPORTERS:
        raise ValueError("Unsupported ReSource ReSearch import format")
    directory = directory.resolve(strict=True)
    if not directory.is_dir():
        raise ValueError("ReSource ReSearch transfer directory is invalid")
    manifest = directory / "assets.json"
    entries = read_json_bounded(manifest, manifest.stat().st_size)  # written by ReSearch; read whole
    if not isinstance(entries, list) or not entries:
        raise ValueError("ReSource ReSearch transfer must contain at least 1 entry")
    extension = ".smd" if fmt == "SMD" else ".cast"
    for entry in entries:
        if not isinstance(entry, dict) or not isinstance(entry.get("path"), str):
            raise ValueError("ReSource ReSearch asset entry has an invalid path")
        if type(entry.get("rig")) is not int or entry["rig"] < 0 or type(entry.get("animation")) is not bool:
            raise ValueError("ReSource ReSearch asset entry has invalid rig or animation metadata")
        model = pathlib.Path(entry["path"]).resolve(strict=True)
        if not model.is_relative_to(directory) or not model.is_file() or model.suffix.lower() != extension:
            raise ValueError(
                "ReSource ReSearch model must be inside its transfer directory and match the selected format")
        entry["path"] = str(model)
    options_file = directory / "options.json"
    options = read_json_bounded(options_file, 65536) if options_file.exists() else {}
    if not isinstance(options, dict) or type(options.get("rotate_x_90", False)) is not bool:
        raise ValueError("ReSource ReSearch rotation option must be a boolean")
    if type(options.get("merge_weapon", False)) is not bool:
        raise ValueError("ReSource ReSearch weapon merge option must be a boolean")
    return directory, entries, options


def import_transfer(fmt, directory, scene):
    directory, entries, options = validated_transfer(fmt, directory)
    importer = available_importer(fmt)
    rotate = options.get("rotate_x_90", False)
    messages = [f"Imported {len(entries)} files"]
    if options.get("merge_weapon", False):
        messages += import_merged(importer, scene, fmt, entries, rotate)
    else:
        before = set(scene.objects)
        import_files(importer, scene, fmt, entries)
        if rotate:
            rotate_imported_models(scene, set(scene.objects) - before)
    status(directory, "import", True, ". ".join(messages))


def connect(bridge):
    bridge.mkdir(parents=True, exist_ok=True)
    key = "rsx_blender_connection_" + str(os.getpid())
    previous = getattr(bpy, key, None)
    if previous is not None and bpy.app.timers.is_registered(previous):
        bpy.app.timers.unregister(previous)

    token = uuid.uuid4().hex
    inbox = bridge / token
    inbox.mkdir()
    (inbox / ".rotation-v1").touch()
    (inbox / ".auto-update-v1").touch()
    marker = bridge / f"{os.getpid()}.ready"
    marker.write_text(token, encoding="ascii")

    def receive():
        window = bpy.context.window or next(iter(bpy.context.window_manager.windows), None)
        if window is None:
            return 1.0
        # Keep the marker fresh so ReSearch can ignore leftovers from an exited Blender.
        os.utime(marker)
        for file in sorted(inbox.glob("*.json")):
            try:
                request = read_json_bounded(file, 65536)
                if (not isinstance(request, dict) or not isinstance(request.get("directory"), str)
                        or request.get("format") not in IMPORTERS):
                    raise ValueError("Invalid ReSource ReSearch connection request")
                file.unlink()
                directory = pathlib.Path(request["directory"])
                with bpy.context.temp_override(window=window):
                    # Load the current bridge script for every transfer, including after RUT updates.
                    # The rsx_* file/run names are the legacy contract with already-running Blender sessions.
                    latest = runpy.run_path(str(bridge / "connect_rsx.py"), run_name="rsx_bridge_library")
                    latest["import_transfer"](request["format"], directory, window.scene)
            except Exception as error:
                file.unlink(missing_ok=True)
                traceback.print_exc()
                ctypes.windll.user32.MessageBoxW(None, str(error), "ReSource ReSearch Blender import", 0x10)
        return 0.5

    setattr(bpy, key, receive)
    bpy.app.timers.register(receive, first_interval=0.5, persistent=True)


if __name__ != "rsx_bridge_library":
    args = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    if len(args) < 3 or args[0] not in ("probe", "import"):
        connect(pathlib.Path(__file__).parent)
    else:
        mode, fmt, directory = args[:3]
        directory = pathlib.Path(directory)
        try:
            if mode == "probe":
                available_importer(fmt)
                status(directory, mode, True, "")
            else:
                # Register before import so a failed first import can still be retried.
                if len(args) > 3:
                    connect(pathlib.Path(args[3]))
                # Keep the user's startup template, scene settings and objects.
                scene = bpy.context.window.scene if bpy.context.window else bpy.context.scene
                import_transfer(fmt, directory, scene)
        except Exception as error:
            status(directory, mode, False, str(error))
            traceback.print_exc()
            if mode == "import":
                ctypes.windll.user32.MessageBoxW(None, str(error), "ReSource ReSearch Blender import", 0x10)
            else:
                raise
)RSX_PY"

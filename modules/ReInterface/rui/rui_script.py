"""Generate S3 VScript bindings from a native RUI project and placement."""

import json
import math
import re
import struct
from pathlib import Path

FLOAT32_MAX = struct.unpack("<f", b"\xff\xff\x7f\x7f")[0]

DRAW_GROUPS = ("RUI_DRAW_HUD", "RUI_DRAW_COCKPIT", "RUI_DRAW_VIEW_MODEL", "RUI_DRAW_POSTEFFECTS")
# Season 3 draws these groups into the floating point HDR scene, the others into the display target bound after it.
SCENE_GROUPS = frozenset(("RUI_DRAW_WORLD", "RUI_DRAW_VIEW_MODEL"))
SETTERS = (
    ("Bool", "bool"),
    ("Int", "int"),
    ("Float", "float"),
    ("Float2", "vector"),
    ("Float3", "vector"),
    ("String", "string"),
    ("Asset", "asset"),
    ("Image", "asset"),
    ("GameTime", "float"),
)
TRACKERS = ("Float4", "Float3", "Float2", "Float", "Int", "Bool", "GameTime", "Image", "String")


def _literal(value):
    if not isinstance(value, str) or not value or any(ord(c) < 32 or ord(c) > 126 for c in value):
        raise ValueError("Placement names must be nonempty printable ASCII strings.")
    return json.dumps(value)


def _float32(value):
    return struct.pack("<f", value)


def _number(value):
    if type(value) not in (int, float) or not math.isfinite(value) or abs(value) > FLOAT32_MAX:
        raise ValueError("Placement coordinates must fit a finite native float.")
    text = f"{float(value):.9f}".rstrip("0").rstrip(".")
    text = text if "." in text else text + ".0"
    # Fixed 9-decimal text drops small magnitudes (1e-10 would become 0.0); fall back to the
    # shortest round-trip form, which Squirrel parses as a float literal, when the native value changes.
    return text if _float32(float(text)) == _float32(value) else repr(float(value))


def _vector(value):
    if not isinstance(value, list) or len(value) != 3:
        raise ValueError("A placement vector requires three components.")
    return "<" + ", ".join(_number(v) for v in value) + ">"


def _directions(right, down):
    for vector in (right, down):
        _vector(vector)
    cross = [right[(i + 1) % 3] * down[(i + 2) % 3] - right[(i + 2) % 3] * down[(i + 1) % 3] for i in range(3)]
    if math.hypot(*cross) <= math.hypot(*right) * math.hypot(*down) * 1e-6:
        raise ValueError("Right and down must define a nondegenerate surface.")


def generate(manifest):
    placement = manifest.get("script_placement", {})
    mode = placement.get("mode", "screen")
    retail = manifest.get("native_version") == 30
    if retail and mode not in ("screen", "plane", "sphere"):
        raise ValueError("Retail Titanfall 2 supports screen, plane, and sphere script placement in this editor.")
    name = manifest["name"]
    asset = placement.get("asset") or (name if name.startswith("ui/") else f"ui/{name}")
    asset = "$" + _literal(asset if asset.endswith(".rpak") else asset + ".rpak")
    prefix = placement.get("prefix") or "Rui" + re.sub(r"[^A-Za-z0-9_]", "_", name)
    if not re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", prefix):
        raise ValueError("The script function prefix must be a Squirrel identifier.")
    sort = placement.get("sort_key", 0)
    if type(sort) is not int or not -32768 <= sort <= 32767:
        raise ValueError("Sort key must fit a signed 16-bit integer.")

    functions = {}

    def function(suffix, signature, body, result="void"):
        key = prefix + "_" + suffix
        functions[key] = (
            f"{result} function {key}( {signature} )\n{{\n" + "".join("\t" + line + "\n" for line in body) + "}\n"
        )

    if mode in ("plane", "sphere"):
        right = placement.get("right", [0.0, 24.0, 0.0])
        down = placement.get("down", [0.0, 0.0, -12.0])
        _directions(right, down)
        vectors = ", ".join(_vector(v) for v in [placement.get("origin", [0.0, 0.0, 0.0]), right, down])
        if mode == "plane":
            clip = placement.get("clip", False)
            if type(clip) is not bool:
                raise ValueError("Plane clipping must be true or false.")
            topology = f"RuiTopology_CreatePlane( {vectors}, {str(clip).lower()} )"
        else:
            radius = placement.get("radius", 32.0)
            horizontal = placement.get("horizontal_arc", 90.0)
            vertical = placement.get("vertical_arc", 60.0)
            step = placement.get("arc_step", 8.0)
            args = ", ".join(_number(v) for v in (radius, horizontal, vertical, step))
            if not (radius > 0 and 0 <= horizontal <= 360 and 0 <= vertical <= 180 and step > 0):
                raise ValueError("Sphere radius and subdivision must be positive, with arcs within 360° by 180°.")
            topology = f"RuiTopology_CreateSphere( {vectors}, {args} )"
            function(
                "UpdateSphereArcs",
                "var topology, float horizontal, float vertical, float subdivision",
                ["RuiTopology_UpdateSphereArcs( topology, horizontal, vertical, subdivision )"],
            )
        attachment = _literal(placement["attachment"]) if placement.get("attachment") else '""'
        body = [
            f"var topology = {topology}",
            "if ( IsValid( parent ) )",
            f"\tRuiTopology_SetParent( topology, parent, {attachment} )",
            f"var widget = RuiCreate( {asset}, topology, RUI_DRAW_WORLD, {sort} )",
            "return [widget, topology]",
        ]
        function("Create", "entity parent = null", body, "array")
        function(
            "Destroy", "var widget, var topology", ["RuiDestroyIfAlive( widget )", "RuiTopology_Destroy( topology )"]
        )
        function(
            "UpdateTopology",
            "var topology, vector origin, vector right, vector down",
            ["RuiTopology_UpdatePos( topology, origin, right, down )"],
        )
        function(
            "ShareWithCode", "var topology, int codeCategory", ["RuiTopology_ShareWithCode( topology, codeCategory )"]
        )
    elif mode == "screen":
        group = placement.get("draw_group", DRAW_GROUPS[0])
        if group not in (DRAW_GROUPS[:2] if retail else DRAW_GROUPS):
            raise ValueError("Choose a screen draw group supported by the selected game.")
        function("Create", "var topology", [f"return RuiCreate( {asset}, topology, {group}, {sort} )"], "var")
        function("Destroy", "var widget", ["RuiDestroyIfAlive( widget )"])
    elif mode == "nested":
        arg = _literal(placement.get("macro_or_slot", "widget"))
        function("Create", "var parent", [f"return RuiCreateNested( parent, {arg}, {asset} )"], "var")
        function("Destroy", "var parent", [f"RuiDestroyNestedIfAlive( parent, {arg} )"])
    elif mode == "embedded":
        macro = _literal(placement.get("macro_or_slot", name))
        function("Register", "", [f"return RuiCreateEmbedded( {asset}, {macro} )"], "var")
        function("Lookup", "", [f"return RuiGetEmbeddedHandle( {macro} )"], "var")
        function("SetSize", "var widget, vector size", ["RuiSetEmbeddedRuiSize( widget, size )"])
    elif mode == "static_prop":
        function("Create", "StaticPropRui propRui", ["return RuiCreateOnStaticProp( propRui )"], "var")
        function("Destroy", "var widget", ["RuiDestroyIfAlive( widget )"])
    elif mode == "tooltip":
        function("Create", "", [f"return SetTooltipRui( string( {asset} ) )"], "var")
        function("Lookup", "", ["return GetTooltipRui()"], "var")
        function("Cursor", "", ["return GetCursorRui()"], "var")
        function("Show", "", ["ShowTooltipRui()"])
        function("Hide", "", ["HideTooltipRui()"])
    else:
        raise ValueError("Unknown RUI placement.")

    setter_prefix = "RuiSetEmbeddedRui" if mode == "embedded" else "RuiSet"
    for suffix, value_type in SETTERS:
        if mode != "embedded" or suffix in ("Bool", "Int", "Float", "Float2", "Float3", "String"):
            function(
                "Set" + suffix,
                f"var widget, string argument, {value_type} value",
                [f"{setter_prefix}{suffix}( widget, argument, value )"],
            )
    function(
        "SetColorAlpha",
        "var widget, string argument, vector color, float alpha",
        [f"{setter_prefix}ColorAlpha( widget, argument, color, alpha )"],
    )
    if mode != "embedded":
        for suffix in (("Float3", "Float", "Int", "GameTime", "Image") if retail else TRACKERS):
            function(
                "Track" + suffix,
                "var widget, string argument, entity source, int property, int customIndex = 0",
                [f"RuiTrack{suffix}( widget, argument, source, property, customIndex )"],
            )
        function(
            "SetResolution", "var widget, float width, float height", ["RuiSetResolution( widget, width, height )"]
        )
        command = "RuiSetDrawGroup" if retail else "RuiChangeDrawGroup"
        function("ChangeDrawGroup", "var widget, int drawGroup", [f"{command}( widget, drawGroup )"])
        if not retail:
            function("SetVisible", "var widget, bool visible", ["RuiSetVisible( widget, visible )"])
            function(
                "DistanceSortKey",
                "vector eye, vector position",
                ["return RuiCalculateDistanceSortKey( eye, position )"],
                "int",
            )
            function(
                "KeepSortKeyUpdated",
                "var widget, bool update, string argument",
                ["RuiKeepSortKeyUpdated( widget, update, argument )"],
            )
            for suffix in ("Size", "Position"):
                function("LastScreen" + suffix, "var widget", [f"return RuiGetLastScreen{suffix}( widget )"], "vector")

    game = "Retail Titanfall 2" if retail else "Apex Season 3"
    notes = [f"// {game} client VScript. Load the matching widget RPAK before invoking these functions."]
    if mode == "embedded":
        notes.append("// Call Register once during UI initialization. Use the same substitution name in text.")
    if mode in ("plane", "sphere"):
        notes.append("// Create returns [widget, topology]. When parented, the vectors are attachment-local.")
        notes.append(
            "// ShareWithCode is for engine-owned topologies. Use the owning engine path for cleanup after sharing."
        )
    if mode == "tooltip":
        notes.append("// Call from the UI VM. The cursor manages the tooltip lifetime.")
    if mode == "static_prop":
        notes.append("// The prop's existing RUI record chooses the asset.")
    return "\n".join(notes + [""] + [f"global function {key}" for key in functions] + [""] + list(functions.values()))


def export_script(project, output):
    project = Path(project).resolve(strict=True)
    output = Path(output).absolute()
    if output.suffix.lower() not in (".gnut", ".nut"):
        raise ValueError("Choose a .gnut or .nut output path.")
    script = generate(json.loads(project.read_text(encoding="utf-8-sig")))
    with output.open("x", encoding="utf-8", newline="\n") as stream:
        stream.write(script)
    return {"output": str(output), "script_functions": len(re.findall(r"^global function ", script, re.M))}

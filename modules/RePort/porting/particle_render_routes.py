"""Metadata-driven S3 world-pass companions for authored viewmodel refraction."""

import copy
import math
import struct
import uuid

from pcf_operator_codecs import SCHEMAS, compile_operator
from resource_model.identity import asset_guid
from porting_core import material_route_key

# The tuned operator fields are native float32; bound by the format, not by a preset.
FLOAT32_MAX = struct.unpack("<f", b"\xff\xff\x7f\x7f")[0]
FLOAT32_MIN_POSITIVE = struct.unpack("<f", b"\x01\x00\x00\x00")[0]


def _material_key(name):
    name = material_route_key(name, (".vmt", ".rpak"))
    return name


def _name(value):
    if not isinstance(value, str) or not value or value.startswith(("/", "\\")):
        raise ValueError("A relative companion effect name is required")
    if any(part in ("", ".", "..") for part in value.split("/")) or ":" in value or "\\" in value:
        raise ValueError("Unsafe companion effect name")
    return value


def _number(value, name, minimum, maximum):
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        raise ValueError(f"{name} requires a finite number")
    if not math.isfinite(value) or not minimum <= value <= maximum:
        raise ValueError(f"{name} must be between {minimum} and {maximum}")
    return value


def _set_fields(element, name, values):
    operation = next(
        (
            op
            for group in ("initializers", "operators", "emitters")
            for op in element.get(group, [])
            if op["name"] == name
        ),
        None,
    )
    if operation is None:
        raise ValueError(f"Particle tuning requires its authored {name} operator")
    payload = bytearray.fromhex(operation["payloadHex"])
    for key, _, fmt, offset, _ in SCHEMAS[name.casefold()][3]:
        if key in values:
            struct.pack_into("<" + fmt, payload, offset, values[key])
    operation["payloadHex"] = payload.hex()


def _generated_operator(element, label, name, values):
    attributes = {"functionName": {"type": 5, "value": name}}
    attributes.update({key: {"type": kind, "value": value} for key, (kind, value) in values.items()})
    return compile_operator(
        {
            "id": str(uuid.uuid5(uuid.UUID(element["id"]), label)),
            "attributes": attributes,
        },
        "operators",
    )


def _tune(element, tuning):
    supported = {"emissionRate", "alphaMin", "alphaMax", "radiusMin", "radiusMax", "lifetime", "maximumParticles"}
    unknown = set(tuning) - supported
    if unknown:
        raise ValueError("Unknown particle tuning fields: " + ", ".join(sorted(unknown)))
    positive = FLOAT32_MIN_POSITIVE
    changes = (
        ("emit_continuously", (("emissionRate", "emission_rate", 0, FLOAT32_MAX),)),
        ("Alpha Random", (("alphaMin", "alpha_min", 0, 255), ("alphaMax", "alpha_max", 0, 255))),
        (
            "Radius Random",
            (("radiusMin", "radius_min", 0, FLOAT32_MAX), ("radiusMax", "radius_max", 0, FLOAT32_MAX)),
        ),
        (
            "Lifetime Random",
            (("lifetime", "lifetime_min", positive, FLOAT32_MAX), ("lifetime", "lifetime_max", positive, FLOAT32_MAX)),
        ),
    )
    for operation_name, mappings in changes:
        values = {}
        for source, target, low, high in mappings:
            if source in tuning:
                value = _number(tuning[source], source, low, high)
                if source.startswith("alpha") and type(value) is not int:
                    raise ValueError("Particle alpha values require integers")
                values[target] = value
        if values:
            _set_fields(element, operation_name, values)
    for lower, upper in (("alphaMin", "alphaMax"), ("radiusMin", "radiusMax")):
        if lower in tuning and upper in tuning and tuning[lower] > tuning[upper]:
            raise ValueError(f"{lower} exceeds {upper}")
    if "maximumParticles" in tuning:
        capacity = tuning["maximumParticles"]
        if type(capacity) is not int or not 1 <= capacity <= 2**31 - 1:
            raise ValueError("maximumParticles must be a positive native signed integer")
        element["maximumParticles"] = capacity


def prepare_world_refraction(document, rules, material_profiles=None):
    """Clone selected viewmodel/Refract effects without changing their originals.

    Rules use resource-world-particle-routes-v1, a namespace, optional
    autoRefraction, and effects overrides selected by sourceEffect. Material
    evidence maps material names to {"shader": "Refract"} profiles. Authored
    child flags/materials and all settings survive unless explicitly changed.
    """
    from pcf_to_efct import ROOT_FIELDS

    if document.get("schema") != "resource-efct-pack-v1":
        raise ValueError("World particle routes require compiled EFCT data")
    if rules.get("schema") != "resource-world-particle-routes-v1":
        raise ValueError("Unknown world particle route schema")
    namespace = _name(rules["namespace"])
    profiles = material_profiles if material_profiles is not None else rules.get("materials", {})
    if not isinstance(profiles, dict):
        raise ValueError("Material evidence must map material names to shader profiles")
    profiles = {_material_key(key): value for key, value in profiles.items()}
    overrides = rules.get("effects", [])
    if not isinstance(overrides, list):
        raise ValueError("Effect route overrides must be an array")
    by_name = {}
    for rule in overrides:
        source = rule.get("sourceEffect")
        if not isinstance(source, str) or source in by_name:
            raise ValueError("Each route override requires a unique sourceEffect")
        by_name[source] = rule
    output = copy.deepcopy(document)
    names = {effect["name"] for effect in output["effects"]}
    identities = {
        int(effect["guid"], 0) if isinstance(effect["guid"], str) else effect["guid"] for effect in output["effects"]
    }
    matched, companions, routes = set(), [], []
    for effect in document["effects"]:
        source = effect.get("sourceName", effect["name"])
        rule = by_name.get(effect["name"], by_name.get(source))
        if rule is not None:
            matched.add(rule["sourceEffect"])
        root = next((el for el in effect["elements"] if el["name"] == effect["name"]), None)
        if root is None:
            raise ValueError("The compiled effect has no named root definition")
        header = bytearray.fromhex(root["headerHex"])
        if len(header) != 320:
            raise ValueError("The compiled root header must be 320 bytes")
        flag = ROOT_FIELDS["view model effect"][2]
        profile = profiles.get(_material_key(root["material"]), {})
        shader = profile.get("shader", profile.get("shaderClass", "")) if isinstance(profile, dict) else ""
        eligible = bool(header[flag]) and isinstance(shader, str) and shader.casefold() == "refract"
        if rule is None and not (rules.get("autoRefraction", False) and eligible):
            continue
        if not eligible:
            raise ValueError(f"{effect['name']} requires a viewmodel root and Refract material evidence")
        rule = rule or {}
        name = _name(rule.get("name", namespace + "/" + source.split("/")[-1] + "_world"))
        identity = asset_guid("effect/" + name + ".rpak")
        if name in names or identity in identities:
            raise ValueError("World companion name or asset GUID already exists")
        names.add(name)
        identities.add(identity)
        children = rule.get("children", "preserve")
        if children not in ("preserve", "omit"):
            raise ValueError("children must be preserve or omit")
        elements = copy.deepcopy(effect["elements"] if children == "preserve" else [root])
        cloned_root = None
        for index, element in enumerate(elements):
            old_name = element["name"]
            element["name"] = (
                name if old_name == effect["name"] else name + "/child_" + str(index) + "_" + old_name.split("/")[-1]
            )
            element["id"] = str(uuid.uuid5(uuid.UUID(element["id"]), element["name"]))
            if old_name == effect["name"]:
                cloned_root = element
        if "source" in cloned_root:  # effect_identity: a copy is its source with what was asked for here
            cloned_root["source"]["variant"] = ["world", {key: value for key, value in rule.items() if key != "name"}]
        header[flag] = 0
        cloned_root["headerHex"] = header.hex()
        if children == "omit":
            cloned_root["children"] = []
        _tune(cloned_root, rule.get("tuning", {}))
        control = rule.get("controlPoint")
        if control is not None:
            if type(control) is not int or not 1 <= control <= 63:
                raise ValueError("Strength controlPoint must be between 1 and 63")
            operation = _generated_operator(
                cloned_root,
                "strength-control",
                "Remap Control Point to Scalar",
                {
                    "input control point number": (2, control),
                    "output field": (2, 7),
                    "output is scalar of initial random range": (4, True),
                },
            )
            cloned_root.setdefault("operators", []).insert(0, operation)
        fade = rule.get("fadeOutFraction")
        if fade is not None:
            _number(fade, "fadeOutFraction", FLOAT32_MIN_POSITIVE, 1)
            operation = _generated_operator(
                cloned_root,
                "lifetime-fade",
                "Alpha Fade Out Simple",
                {
                    "proportional fade out time": (3, fade),
                },
            )
            operators = cloned_root.setdefault("operators", [])
            existing = next((i for i, op in enumerate(operators) if op["name"] == operation["name"]), None)
            if existing is None:
                operators.append(operation)
            else:
                operators[existing] = operation
        companions.append(
            {
                "name": name,
                "guid": hex(identity),
                "elements": elements,
                "sourceName": source,
                "rootProfile": effect.get("rootProfile"),
                "worldCompanionOf": effect["name"],
            }
        )
        routes.append(
            {
                "sourceEffect": effect["name"],
                "effect": name,
                "material": cloned_root["material"],
                "controlPoint": control,
                "children": children,
                "viewModelEffect": False,
            }
        )
    missing = set(by_name) - matched
    if missing:
        raise ValueError("Route source effects were not converted: " + ", ".join(sorted(missing)))
    output["effects"].extend(companions)
    output["convertedEffects"] = len(output["effects"])
    output["worldRenderRoutes"] = routes
    return output

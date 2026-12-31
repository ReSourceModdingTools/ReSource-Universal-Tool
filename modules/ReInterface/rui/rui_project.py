"""Editable project data for the standalone RUI authoring preview."""

from __future__ import annotations

from contextlib import suppress
from dataclasses import asdict, dataclass, field, fields
import json
import math
import os
from pathlib import Path
import re
from string import Formatter
from tempfile import NamedTemporaryFile
from typing import Mapping
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_scratch  # noqa: E402

from rui_expression import (
    ANIMATABLE_PROPERTIES,
    BINDABLE_PROPERTIES,
    COLOR_PROPERTIES,
    ExpressionError,
    compile_expression,
    parse_animations,
    parse_bindings,
)

PROJECT_FORMAT = "s3-rui-preview"
PROJECT_VERSION = 2
SUPPORTED_VERSIONS = (1, 2)  # version 2 adds motion fields; version 1 files load unchanged
ARGUMENT_KINDS = ("string", "int", "float", "bool", "color")
LAYER_KINDS = ("rectangle", "ellipse", "text", "image")
ALIGNMENTS = ("left", "center", "right")
ANCHORS = {
    "top_left": (0.0, 0.0),
    "top": (0.5, 0.0),
    "top_right": (1.0, 0.0),
    "left": (0.0, 0.5),
    "center": (0.5, 0.5),
    "right": (1.0, 0.5),
    "bottom_left": (0.0, 1.0),
    "bottom": (0.5, 1.0),
    "bottom_right": (1.0, 1.0),
}
IDENTIFIER = re.compile(r"[A-Za-z_][A-Za-z0-9_]*\Z")
COLOR = re.compile(r"#[0-9A-Fa-f]{6}\Z")
ArgumentValue = str | int | float | bool


class ProjectError(ValueError):
    """The project could not be read, saved, or validated."""


@dataclass(frozen=True)
class Argument:
    name: str
    kind: str = "string"
    default: ArgumentValue = ""


@dataclass(frozen=True)
class Layer:
    name: str
    kind: str = "rectangle"
    x: float = 0.0
    y: float = 0.0
    width: float = 100.0
    height: float = 40.0
    color: str = "#FFFFFF"
    text: str = ""
    font_size: int = 32
    visible: bool = True
    anchor: str = "top_left"
    align: str = "left"
    image_path: str = ""
    rotation: float = 0.0  # degrees, clockwise, about the layer center
    opacity: float = 1.0  # 0..1, multiplied with fades
    fade_in: float = 0.0  # seconds from timeline start
    fade_out: float = 0.0  # seconds before timeline end
    bindings: dict = field(default_factory=dict)  # property -> expression
    animations: dict = field(default_factory=dict)  # property -> keyframes


@dataclass(frozen=True)
class Project:
    name: str = "Untitled"
    width: int = 1920
    height: int = 1080
    background: str = "#121921"
    duration: float = 2.0  # timeline length in seconds
    loop: bool = True
    arguments: tuple[Argument, ...] = ()
    layers: tuple[Layer, ...] = ()


def new_project() -> Project:
    return Project()


def argument_values(project: Project) -> dict[str, ArgumentValue]:
    return {argument.name: argument.default for argument in project.arguments}


def layer_bounds(layer: Layer, width: float, height: float) -> tuple[float, float, float, float]:
    """Return logical left, top, right and bottom by aligning the anchor points."""
    horizontal, vertical = ANCHORS[layer.anchor]
    left = (width - layer.width) * horizontal + layer.x
    top = (height - layer.height) * vertical + layer.y
    return left, top, left + layer.width, top + layer.height


def _finite_number(value: object) -> bool:
    if type(value) not in (int, float):
        return False
    try:
        return math.isfinite(value)
    except OverflowError:
        return False


def _is_color(value: object) -> bool:
    return isinstance(value, str) and COLOR.fullmatch(value) is not None


def _accepts_argument_value(kind: str, value: object) -> bool:
    if kind == "string":
        return isinstance(value, str)
    if kind == "int":
        return type(value) is int
    if kind == "float":
        return _finite_number(value)
    if kind == "bool":
        return type(value) is bool
    return _is_color(value)


def argument_value_from_text(kind: str, text: str) -> ArgumentValue:
    """Convert an editor input into a typed preview value."""
    if kind not in ARGUMENT_KINDS:
        raise ProjectError(f"Unknown argument kind {kind!r}.")
    if kind == "string":
        return text
    cleaned = text.strip()
    if kind == "color" and _is_color(cleaned):
        return cleaned.upper()
    if kind == "bool" and cleaned.lower() in ("true", "false"):
        return cleaned.lower() == "true"
    try:
        if kind == "int":
            return int(cleaned, 10)
        if kind == "float":
            value = float(cleaned)
            if math.isfinite(value):
                return value
    except ValueError:
        pass
    raise ProjectError(f"Expected a {kind} value, got {text!r}.")


def format_text(text: str, values: Mapping[str, ArgumentValue]) -> str:
    """Substitute declared names such as {ammo}. Double braces escape literals."""
    result = []
    try:
        for literal, name, spec, conversion in Formatter().parse(text):
            result.append(literal)
            if name is None:
                continue
            if not IDENTIFIER.fullmatch(name) or spec or conversion:
                raise ProjectError(f"Invalid text placeholder {{{name}}}.")
            if name not in values:
                raise ProjectError(f"Unknown text argument {name!r}.")
            value = values[name]
            result.append(str(value).lower() if type(value) is bool else str(value))
    except ProjectError:
        raise
    except ValueError as exc:
        raise ProjectError(f"Invalid text template ({exc}).") from exc
    return "".join(result)


def _validate_argument(argument: Argument, address: str) -> None:
    if not isinstance(argument, Argument):
        raise ProjectError(f"{address} must be an argument.")
    if not isinstance(argument.name, str) or not IDENTIFIER.fullmatch(argument.name):
        raise ProjectError(f"{address}.name must be an identifier such as ammo_count.")
    if argument.kind not in ARGUMENT_KINDS:
        raise ProjectError(f"{address}.kind must be one of {', '.join(ARGUMENT_KINDS)}.")
    if not _accepts_argument_value(argument.kind, argument.default):
        raise ProjectError(f"{address}.default must be a {argument.kind} value.")


def _validate_layer(layer: Layer, address: str, values: Mapping[str, ArgumentValue]) -> None:
    if not isinstance(layer, Layer):
        raise ProjectError(f"{address} must be a layer.")
    if not isinstance(layer.name, str) or not layer.name.strip():
        raise ProjectError(f"{address}.name must be nonempty text.")
    if layer.kind not in LAYER_KINDS:
        raise ProjectError(f"{address}.kind must be one of {', '.join(LAYER_KINDS)}.")
    for key in ("x", "y", "width", "height"):
        number = getattr(layer, key)
        if not _finite_number(number):
            raise ProjectError(f"{address}.{key} must be a finite number.")
        if key in ("width", "height") and number <= 0:
            raise ProjectError(f"{address}.{key} must be positive.")
    if not _is_color(layer.color):
        raise ProjectError(f"{address}.color must use #RRGGBB.")
    if type(layer.font_size) is not int or layer.font_size <= 0:
        raise ProjectError(f"{address}.font_size must be a positive integer.")
    if type(layer.visible) is not bool:
        raise ProjectError(f"{address}.visible must be true or false.")
    if not isinstance(layer.anchor, str) or layer.anchor not in ANCHORS:
        raise ProjectError(f"{address}.anchor must be one of {', '.join(ANCHORS)}.")
    if layer.align not in ALIGNMENTS:
        raise ProjectError(f"{address}.align must be one of {', '.join(ALIGNMENTS)}.")
    if not isinstance(layer.text, str):
        raise ProjectError(f"{address}.text must be a string.")
    if not isinstance(layer.image_path, str) or any(ord(char) < 32 for char in layer.image_path):
        raise ProjectError(f"{address}.image_path must be a file path string without control characters.")
    if layer.kind == "image" and not layer.image_path.strip():
        raise ProjectError(f"{address}.image_path is required for an image layer.")
    if layer.kind == "text":
        try:
            format_text(layer.text, values)
        except ProjectError as exc:
            raise ProjectError(f"{address}.text: {exc}") from exc
    for key in ("rotation", "opacity", "fade_in", "fade_out"):
        number = getattr(layer, key)
        if not _finite_number(number):
            raise ProjectError(f"{address}.{key} must be a finite number.")
    if not 0 <= layer.opacity <= 1:
        raise ProjectError(f"{address}.opacity must be between 0 and 1.")
    if layer.fade_in < 0 or layer.fade_out < 0:
        raise ProjectError(f"{address}.fade_in and fade_out must not be negative.")
    layer_motion(layer, values, address)


def layer_motion(layer: Layer, values: Mapping[str, ArgumentValue], address: str = "layer") -> dict:
    """Compile a layer's bindings and tracks into the canvas motion contract."""
    if not isinstance(layer.bindings, dict) or not isinstance(layer.animations, dict):
        raise ProjectError(f"{address}.bindings and animations must be objects.")
    programs, colors, tracks = {}, {}, {}
    for key, source in layer.bindings.items():
        if key not in BINDABLE_PROPERTIES:
            raise ProjectError(f"{address}.bindings.{key}: bindable properties are {', '.join(BINDABLE_PROPERTIES)}.")
        if key in COLOR_PROPERTIES:
            value = values.get(source.strip(), source.strip())
            if not _is_color(value):
                raise ProjectError(f"{address}.bindings.{key} must name a color argument or use #RRGGBB.")
            colors[key] = value.upper()
            continue
        try:
            programs[key] = compile_expression(source, values)
        except ExpressionError as exc:
            raise ProjectError(f"{address}.bindings.{key}: {exc}") from exc
    for key, frames in layer.animations.items():
        if key not in ANIMATABLE_PROPERTIES:
            raise ProjectError(
                f"{address}.animations.{key}: animatable properties are {', '.join(ANIMATABLE_PROPERTIES)}."
            )
        if not frames:
            raise ProjectError(f"{address}.animations.{key} needs at least one keyframe.")
        if any(b["time"] < a["time"] for a, b in zip(frames, frames[1:])):
            raise ProjectError(f"{address}.animations.{key} keyframes must be in time order.")
        tracks[key] = frames
    return {
        "programs": programs,
        "colors": colors,
        "tracks": tracks,
        "fade": [layer.fade_in, layer.fade_out],
        "rotation": layer.rotation,
        "opacity": layer.opacity,
    }


def validate_project(project: Project) -> None:
    if not isinstance(project, Project):
        raise ProjectError("Expected a Project.")
    if not isinstance(project.name, str) or not project.name.strip():
        raise ProjectError("name must be nonempty text.")
    for key in ("width", "height"):
        value = getattr(project, key)
        if type(value) is not int or value <= 0:
            raise ProjectError(f"{key} must be a positive integer.")
    if not _is_color(project.background):
        raise ProjectError("background must use #RRGGBB.")
    if not _finite_number(project.duration) or project.duration <= 0:
        raise ProjectError("duration must be a positive finite number of seconds.")
    if type(project.loop) is not bool:
        raise ProjectError("loop must be true or false.")
    if not isinstance(project.arguments, tuple):
        raise ProjectError("arguments must be a tuple of Argument values.")
    values = {}
    for index, argument in enumerate(project.arguments):
        address = f"arguments[{index}]"
        _validate_argument(argument, address)
        if argument.name in values:
            raise ProjectError(f"{address}.name duplicates {argument.name!r}.")
        values[argument.name] = argument.default
    if not isinstance(project.layers, tuple):
        raise ProjectError("layers must be a tuple of Layer values.")
    for index, layer in enumerate(project.layers):
        _validate_layer(layer, f"layers[{index}]", values)


def _check_keys(data: object, expected: set[str], address: str) -> dict:
    if not isinstance(data, dict):
        raise ProjectError(f"{address} must be a JSON object.")
    unknown = data.keys() - expected
    if unknown:
        raise ProjectError(f"{address} contains unknown fields: {', '.join(sorted(unknown))}.")
    return data


def _records(data: dict, key: str, record_type: type[Layer] | type[Argument]) -> tuple:
    items = data.get(key, [])
    if not isinstance(items, list):
        raise ProjectError(f"{key} must be a JSON array.")
    expected = {field.name for field in fields(record_type)}
    records = []
    for index, item in enumerate(items):
        address = f"{key}[{index}]"
        item = _check_keys(item, expected, address)
        if "name" not in item:
            raise ProjectError(f"{address}.name is required.")
        if record_type is Layer:
            try:
                if "bindings" in item:
                    item["bindings"] = parse_bindings(item["bindings"])
                if "animations" in item:
                    item["animations"] = parse_animations(item["animations"])
            except ExpressionError as exc:
                raise ProjectError(f"{address}: {exc}") from exc
        records.append(record_type(**item))
    return tuple(records)


def _unique_object(pairs: list[tuple[str, object]]) -> dict:
    result = {}
    for key, value in pairs:
        if key in result:
            raise ProjectError(f"Duplicate JSON field {key!r}.")
        result[key] = value
    return result


def _reject_constant(value: str) -> None:
    raise ProjectError(f"Invalid JSON number {value}.")


def load_project(path: str | os.PathLike[str]) -> Project:
    try:
        data = json.loads(
            Path(path).read_text(encoding="utf-8-sig"),
            object_pairs_hook=_unique_object,
            parse_constant=_reject_constant,
        )
    except ProjectError:
        raise
    except (OSError, ValueError, RecursionError) as exc:
        raise ProjectError(f"Could not read {path}: {exc}") from exc

    expected = {field.name for field in fields(Project)} | {"format", "version"}
    data = _check_keys(data, expected, "project")
    if data.get("format") != PROJECT_FORMAT:
        raise ProjectError(f"Project format must be {PROJECT_FORMAT!r}.")
    if type(data.get("version")) is not int or data["version"] not in SUPPORTED_VERSIONS:
        raise ProjectError(f"Unsupported project version {data.get('version')!r}.")
    project_fields = {
        key: data[key] for key in ("name", "width", "height", "background", "duration", "loop") if key in data
    }
    project = Project(
        **project_fields,
        arguments=_records(data, "arguments", Argument),
        layers=_records(data, "layers", Layer),
    )
    validate_project(project)
    return project


def save_project(project: Project, path: str | os.PathLike[str]) -> None:
    """Validate and atomically replace a UTF-8 JSON project beside its destination."""
    validate_project(project)
    destination = Path(path)
    data = {"format": PROJECT_FORMAT, "version": PROJECT_VERSION, **asdict(project)}
    temporary = None
    try:
        with NamedTemporaryFile(
            mode="w",
            encoding="utf-8",
            newline="\n",
            prefix=".rui-",
            suffix=".tmp",
            dir=destination.parent,
            delete=False,
        ) as stream:
            temporary = Path(stream.name)
            json.dump(data, stream, ensure_ascii=False, allow_nan=False, indent=2)
            stream.write("\n")
            stream.flush()
            os.fsync(stream.fileno())
        rut_scratch.replace(temporary, destination)
        temporary = None
    except (OSError, ValueError) as exc:
        raise ProjectError(f"Could not save {path}: {exc}") from exc
    finally:
        if temporary is not None:
            with suppress(OSError):
                temporary.unlink(missing_ok=True)

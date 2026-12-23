"""Expressions, keyframe animation and fades for the standalone RUI authoring preview.

Expressions are compiled to a small postfix (RPN) program. Argument values are
folded in at preview time, so the GUI only has to supply ``time`` while it plays
the timeline. The same program format is evaluated here and by the native canvas.
"""

from __future__ import annotations

import math
import re
from typing import Mapping, Sequence

NUMERIC_PROPERTIES = ("x", "y", "width", "height", "rotation", "opacity", "font_size")
BOOL_PROPERTIES = ("visible",)
COLOR_PROPERTIES = ("color",)
BINDABLE_PROPERTIES = NUMERIC_PROPERTIES + BOOL_PROPERTIES + COLOR_PROPERTIES
ANIMATABLE_PROPERTIES = NUMERIC_PROPERTIES
EASINGS = ("linear", "step", "ease_in", "ease_out", "ease_in_out", "sine")

# name: (arity, implementation). The native canvas keeps an identical table.
FUNCTIONS = {
    "sin": (1, math.sin),
    "cos": (1, math.cos),
    "tan": (1, math.tan),
    "asin": (1, lambda a: math.asin(max(-1.0, min(1.0, a)))),
    "acos": (1, lambda a: math.acos(max(-1.0, min(1.0, a)))),
    "atan": (1, math.atan),
    "atan2": (2, math.atan2),
    "sqrt": (1, lambda a: math.sqrt(max(0.0, a))),
    "abs": (1, abs),
    "floor": (1, math.floor),
    "ceil": (1, math.ceil),
    "round": (1, lambda a: math.floor(a + 0.5)),
    "frac": (1, lambda a: a - math.floor(a)),
    "sign": (1, lambda a: (a > 0) - (a < 0)),
    "deg": (1, math.degrees),
    "rad": (1, math.radians),
    "exp": (1, lambda a: math.exp(min(a, 700.0))),
    "log": (1, lambda a: math.log(a) if a > 0 else 0.0),
    "pow": (2, lambda a, b: _safe_pow(a, b)),
    "min": (2, min),
    "max": (2, max),
    "mod": (2, lambda a, b: math.fmod(a, b) if b else 0.0),
    "step": (2, lambda edge, a: 1.0 if a >= edge else 0.0),
    "clamp": (3, lambda a, lo, hi: max(lo, min(hi, a))),
    "lerp": (3, lambda a, b, t: a + (b - a) * t),
    "smoothstep": (3, lambda lo, hi, a: _smoothstep(lo, hi, a)),
    "pulse": (1, lambda a: 0.5 + 0.5 * math.sin(a * math.tau)),
    "tri": (1, lambda a: 1.0 - abs(2.0 * (a - math.floor(a)) - 1.0)),
    "saw": (1, lambda a: a - math.floor(a)),
    "select": (3, lambda c, a, b: a if c else b),
}
CONSTANTS = {"pi": math.pi, "tau": math.tau, "e": math.e, "true": 1.0, "false": 0.0}
BINARY = {
    "||": (1, lambda a, b: float(bool(a) or bool(b))),
    "&&": (2, lambda a, b: float(bool(a) and bool(b))),
    "==": (3, lambda a, b: float(a == b)),
    "!=": (3, lambda a, b: float(a != b)),
    "<": (4, lambda a, b: float(a < b)),
    "<=": (4, lambda a, b: float(a <= b)),
    ">": (4, lambda a, b: float(a > b)),
    ">=": (4, lambda a, b: float(a >= b)),
    "+": (5, lambda a, b: a + b),
    "-": (5, lambda a, b: a - b),
    "*": (6, lambda a, b: a * b),
    "/": (6, lambda a, b: a / b if b else 0.0),
    "%": (6, lambda a, b: math.fmod(a, b) if b else 0.0),
    "^": (8, lambda a, b: _safe_pow(a, b)),
}
UNARY = {"neg": lambda a: -a, "not": lambda a: float(not a)}
TOKEN = re.compile(
    r"\s*(?:(\d+\.?\d*(?:[eE][-+]?\d+)?|\.\d+(?:[eE][-+]?\d+)?)"  # number
    r"|([A-Za-z_][A-Za-z0-9_]*)"  # name
    r"|(\|\||&&|==|!=|<=|>=|[-+*/%^<>!(),]))"  # symbol
)


class ExpressionError(ValueError):
    """An expression, binding or animation could not be compiled."""


def _safe_pow(a: float, b: float) -> float:
    try:
        result = math.pow(a, b)
    except (OverflowError, ValueError):
        return 0.0
    return result if math.isfinite(result) else 0.0


def _smoothstep(lo: float, hi: float, a: float) -> float:
    if hi == lo:
        return 1.0 if a >= hi else 0.0
    t = max(0.0, min(1.0, (a - lo) / (hi - lo)))
    return t * t * (3.0 - 2.0 * t)


def _tokens(source: str) -> list[tuple[str, str]]:
    result, position = [], 0
    source = source.rstrip()
    while position < len(source):
        match = TOKEN.match(source, position)
        if not match or match.end() == position:
            raise ExpressionError(f"Unexpected character {source[position:].lstrip()[:1]!r} in {source!r}.")
        number, name, symbol = match.groups()
        result.append(("num", number) if number else ("name", name) if name else ("sym", symbol))
        position = match.end()
    return result


def compile_expression(source: str, values: Mapping[str, object], variables: Sequence[str] = ("time",)) -> list:
    """Compile ``source`` to a postfix program, folding argument values into constants.

    Program items are JSON numbers (push), variable names from ``variables``,
    operator symbols, ``neg``/``not`` and function names with known arity.
    """
    if not isinstance(source, str) or not source.strip():
        raise ExpressionError("Expression is empty.")
    tokens, index, output = _tokens(source), 0, []

    def peek():
        return tokens[index] if index < len(tokens) else ("end", "")

    def take(expected: str | None = None):
        nonlocal index
        token = peek()
        if expected is not None and token[1] != expected:
            raise ExpressionError(f"Expected {expected!r} in {source!r}.")
        index += 1
        return token

    def primary():
        kind, text = take()
        if kind == "num":
            output.append(float(text))
        elif kind == "sym" and text == "(":
            binary(0)
            take(")")
        elif kind == "sym" and text in ("-", "+", "!"):
            binary(7)
            if text != "+":
                output.append("neg" if text == "-" else "not")
        elif kind == "name":
            if peek()[1] == "(":
                if text not in FUNCTIONS:
                    raise ExpressionError(f"Unknown function {text!r}. Available: {', '.join(sorted(FUNCTIONS))}.")
                take("(")
                count = 0
                if peek()[1] != ")":
                    while True:
                        binary(0)
                        count += 1
                        if peek()[1] != ",":
                            break
                        take(",")
                take(")")
                if count != FUNCTIONS[text][0]:
                    raise ExpressionError(f"{text}() takes {FUNCTIONS[text][0]} argument(s), got {count}.")
                output.append(text)
            elif text in variables:
                output.append(text)
            elif text in values:
                output.append(_numeric_argument(text, values[text]))
            elif text in CONSTANTS:
                output.append(CONSTANTS[text])
            else:
                raise ExpressionError(f"Unknown name {text!r}; use an argument, {', '.join(variables)} or a constant.")
        else:
            raise ExpressionError(f"Unexpected {text or 'end'!r} in {source!r}.")

    def binary(minimum: int):
        primary()
        while peek()[0] == "sym" and peek()[1] in BINARY and BINARY[peek()[1]][0] >= minimum:
            symbol = take()[1]
            precedence = BINARY[symbol][0]
            binary(precedence if symbol == "^" else precedence + 1)  # ^ is right-associative
            output.append(symbol)

    binary(0)
    if index != len(tokens):
        raise ExpressionError(f"Unexpected {tokens[index][1]!r} in {source!r}.")
    return _fold(output, variables)


def _numeric_argument(name: str, value: object) -> float:
    if type(value) is bool:
        return 1.0 if value else 0.0
    if type(value) in (int, float):
        return float(value)
    if isinstance(value, str):
        try:
            number = float(value)
        except ValueError:
            pass
        else:
            if math.isfinite(number):
                return number
    raise ExpressionError(
        f"Argument {name!r} is not numeric; only int, float and bool arguments can be used in expressions."
    )


def _fold(program: list, variables: Sequence[str]) -> list:
    """Evaluate constant sub-expressions so the canvas runs the shortest program."""
    stack: list[list] = []
    for item in program:
        if isinstance(item, float) or item in variables:
            stack.append([item])
            continue
        arity = 1 if item in UNARY else 2 if item in BINARY else FUNCTIONS[item][0]
        operands = stack[-arity:]
        del stack[-arity:]
        if all(len(part) == 1 and isinstance(part[0], float) for part in operands):
            stack.append([_apply(item, [part[0] for part in operands])])
        else:
            stack.append([token for part in operands for token in part] + [item])
    return [token for part in stack for token in part]


def _apply(item: str, operands: list[float]) -> float:
    try:
        if item in UNARY:
            result = UNARY[item](*operands)
        elif item in BINARY:
            result = BINARY[item][1](*operands)
        else:
            result = FUNCTIONS[item][1](*operands)
        result = float(result)
    except (OverflowError, ValueError, ZeroDivisionError):
        return 0.0
    return result if math.isfinite(result) else 0.0


def evaluate(program: Sequence, variables: Mapping[str, float]) -> float:
    stack: list[float] = []
    for item in program:
        if isinstance(item, (int, float)):
            stack.append(float(item))
        elif item in variables:
            stack.append(float(variables[item]))
        else:
            arity = 1 if item in UNARY else 2 if item in BINARY else FUNCTIONS[item][0]
            operands = stack[-arity:]
            del stack[-arity:]
            stack.append(_apply(item, operands))
    return stack[-1] if stack else 0.0


def ease(kind: str, t: float) -> float:
    t = max(0.0, min(1.0, t))
    if kind == "step":
        return 0.0 if t < 1.0 else 1.0
    if kind == "ease_in":
        return t * t
    if kind == "ease_out":
        return 1.0 - (1.0 - t) * (1.0 - t)
    if kind == "ease_in_out":
        return t * t * (3.0 - 2.0 * t)
    if kind == "sine":
        return 0.5 - 0.5 * math.cos(math.pi * t)
    return t


def sample_track(keyframes: Sequence[Mapping[str, object]], time: float) -> float:
    """Each keyframe's ease shapes the segment that ends at that keyframe."""
    if time <= keyframes[0]["time"]:
        return float(keyframes[0]["value"])
    for previous, current in zip(keyframes, keyframes[1:]):
        if time <= current["time"]:
            span = current["time"] - previous["time"]
            t = ease(str(current.get("ease", "linear")), (time - previous["time"]) / span if span else 1.0)
            return previous["value"] + (current["value"] - previous["value"]) * t
    return float(keyframes[-1]["value"])


def local_time(time: float, duration: float, loop: bool) -> float:
    if duration <= 0:
        return max(0.0, time)
    return math.fmod(max(0.0, time), duration) if loop else min(max(0.0, time), duration)


def fade_factor(time: float, duration: float, fade_in: float, fade_out: float) -> float:
    factor = 1.0
    if fade_in > 0:
        factor *= max(0.0, min(1.0, time / fade_in))
    if fade_out > 0 and duration > 0:
        factor *= max(0.0, min(1.0, (duration - time) / fade_out))
    return factor


# --- Compact text forms used by the property dialog ------------------------------


def parse_bindings(value: object) -> dict[str, str]:
    """Accept {"x": "expr"} or lines such as ``x = 40 * sin(time)``."""
    if isinstance(value, dict):
        return {str(key): str(expr) for key, expr in value.items()}
    if not isinstance(value, str):
        raise ExpressionError("bindings must be an object or 'property = expression' lines.")
    result: dict[str, str] = {}
    for line in re.split(r"[\n;]", value):
        if not line.strip():
            continue
        key, separator, expr = line.partition("=")
        if not separator or not key.strip() or not expr.strip():
            raise ExpressionError(f"Binding {line.strip()!r} must look like 'property = expression'.")
        if key.strip() in result:
            raise ExpressionError(f"Property {key.strip()!r} is bound twice.")
        result[key.strip()] = expr.strip()
    return result


def parse_animations(value: object) -> dict[str, list[dict]]:
    """Accept structured tracks or lines such as ``opacity: 0=0, 0.4=1 ease_out``."""
    if isinstance(value, dict):
        tracks = {}
        for key, frames in value.items():
            if isinstance(frames, str):
                tracks[str(key)] = _parse_keyframes(frames, str(key))
            elif isinstance(frames, list):
                tracks[str(key)] = [_keyframe(frame, str(key)) for frame in frames]
            else:
                raise ExpressionError(f"animations.{key} must be a keyframe list.")
        return tracks
    if not isinstance(value, str):
        raise ExpressionError("animations must be an object or 'property: time=value ease, ...' lines.")
    tracks = {}
    for line in value.splitlines():
        if not line.strip():
            continue
        key, separator, frames = line.partition(":")
        if not separator or not key.strip():
            raise ExpressionError(f"Animation {line.strip()!r} must look like 'property: 0=0, 1=100 ease_out'.")
        if key.strip() in tracks:
            raise ExpressionError(f"Property {key.strip()!r} is animated twice.")
        tracks[key.strip()] = _parse_keyframes(frames, key.strip())
    return tracks


def _parse_keyframes(text: str, property_name: str) -> list[dict]:
    frames = []
    for part in text.split(","):
        if not part.strip():
            continue
        moment, separator, rest = part.partition("=")
        words = rest.split()
        if not separator or not words or len(words) > 2:
            raise ExpressionError(f"Keyframe {part.strip()!r} in {property_name} must look like 'time=value [ease]'.")
        try:
            frame = {"time": float(moment), "value": float(words[0]), "ease": words[1] if len(words) == 2 else "linear"}
        except ValueError as exc:
            raise ExpressionError(
                f"Keyframe {part.strip()!r} in {property_name} needs numeric time and value."
            ) from exc
        frames.append(_keyframe(frame, property_name))
    return frames


def _keyframe(frame: object, property_name: str) -> dict:
    if not isinstance(frame, dict) or not {"time", "value"} <= frame.keys() or frame.keys() - {"time", "value", "ease"}:
        raise ExpressionError(f"{property_name} keyframes need time, value and optional ease.")
    time, value, kind = frame["time"], frame["value"], frame.get("ease", "linear")
    for number in (time, value):
        if type(number) not in (int, float) or not math.isfinite(number):
            raise ExpressionError(f"{property_name} keyframe time and value must be finite numbers.")
    if kind not in EASINGS:
        raise ExpressionError(f"{property_name} ease must be one of {', '.join(EASINGS)}.")
    return {"time": float(time), "value": float(value), "ease": kind}


def bindings_text(bindings: Mapping[str, str]) -> str:
    return "\n".join(f"{key} = {expr}" for key, expr in bindings.items())


def animations_text(tracks: Mapping[str, Sequence[Mapping]]) -> str:
    def number(value: float) -> str:
        return f"{value:g}"

    return "\n".join(
        f"{key}: "
        + ", ".join(
            f"{number(f['time'])}={number(f['value'])}" + ("" if f["ease"] == "linear" else f" {f['ease']}")
            for f in frames
        )
        for key, frames in tracks.items()
    )


# --- Native runtime encoding -------------------------------------------------------
# Opcode order is shared with rui_motion_runtime.hpp (apply_op). Append only.
OPCODES = (
    "neg",
    "not",
    "+",
    "-",
    "*",
    "/",
    "%",
    "^",
    "<",
    "<=",
    ">",
    ">=",
    "==",
    "!=",
    "&&",
    "||",
    "sin",
    "cos",
    "tan",
    "asin",
    "acos",
    "atan",
    "atan2",
    "sqrt",
    "abs",
    "floor",
    "ceil",
    "round",
    "frac",
    "sign",
    "deg",
    "rad",
    "exp",
    "log",
    "pow",
    "min",
    "max",
    "mod",
    "step",
    "clamp",
    "lerp",
    "smoothstep",
    "pulse",
    "tri",
    "saw",
    "select",
)
_OPCODE_INDEX = {name: index for index, name in enumerate(OPCODES)}
PUSH_CONSTANT, PUSH_TIME, PUSH_ARGUMENT, APPLY = 0, 1, 2, 3


def encode_program(program: Sequence, arguments: Sequence[str]) -> list[tuple[int, int, float]]:
    """Encode a compiled program as (code, index, constant) rows for the game callback."""
    rows = []
    argument_index = {}
    for position, name in enumerate(arguments):
        argument_index.setdefault(name, position)
    for item in program:
        if isinstance(item, (int, float)):
            rows.append((PUSH_CONSTANT, 0, float(item)))
        elif item == "time":
            rows.append((PUSH_TIME, 0, 0.0))
        elif item in argument_index:
            rows.append((PUSH_ARGUMENT, argument_index[item], 0.0))
        else:
            rows.append((APPLY, _OPCODE_INDEX[item], 0.0))
    return rows

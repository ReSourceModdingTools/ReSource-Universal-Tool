"""Translate a bounded, ordered material-proxy program to a GPU float program.

Operator semantics are based on Valve's Source SDK 2013 mathproxy.cpp and
functionproxy.cpp. Runtime state and material-variable storage types are
not available in the target shader. The evaluator runs once per draw time.
"""

import math
import re

VARIABLE = re.compile(r"(\$[a-z_][a-z0-9_]*)(?:\[([0-3])\])?\Z")
MAX_INSTRUCTIONS = 256

# Source keys in evaluation order. None marks a required input.
OPERATORS = {
    "add": (("srcvar1", None), ("srcvar2", None)),
    "subtract": (("srcvar1", None), ("srcvar2", None)),
    "multiply": (("srcvar1", None), ("srcvar2", None)),
    "divide": (("srcvar1", None), ("srcvar2", None)),
    "equals": (("srcvar1", None),),
    "abs": (("srcvar1", None),),
    "frac": (("srcvar1", None),),
    "int": (("srcvar1", None),),
    "clamp": (("srcvar1", None), ("min", 0), ("max", 1)),
    "sine": (("sineperiod", 1), ("sinemin", 0), ("sinemax", 1), ("timeoffset", 0)),
    "linearramp": (("rate", 1), ("initialvalue", 0)),
    "currenttime": (),
    "lessorequal": (("srcvar1", None), ("srcvar2", None), ("lessequalvar", None), ("greatervar", None)),
    "selectfirstifnonzero": (("srcvar1", None), ("srcvar2", None)),
    "wrapminmax": (("srcvar1", None), ("minval", 0), ("maxval", 1)),
    "uniformnoise": (("minval", 0), ("maxval", 1)),
    "gaussiannoise": (("mean", 0), ("halfwidth", 1), ("minval", -1e6), ("maxval", 1e6)),
}

EXPRESSIONS = {
    "add": "{0}+{1}",
    "subtract": "{0}-{1}",
    "multiply": "{0}*{1}",
    "divide": "({1}!=0 ? {0}/{1} : {0})",
    "equals": "{0}",
    "abs": "abs({0})",
    "frac": "{0}-trunc({0})",
    "int": "trunc({0})",
    "clamp": "clamp({0},min({1},{2}),max({1},{2}))",
    "sine": "lerp({1},{2},0.5+0.5*sin(6.283185307179586*(time-{3})/({0}!=0 ? {0} : 1)))",
    "linearramp": "{0}*time+{1}",
    "currenttime": "time",
    "lessorequal": "({0}<={1} ? {2} : {3})",
    "selectfirstifnonzero": "({0}!=0 ? {0} : {1})",
    "wrapminmax": "proxyWrap({0},{1},{2})",
    "uniformnoise": "lerp(min({0},{1}),max({0},{1}),proxyRandom(time,{seed}))",
    "gaussiannoise": "proxyGaussian(time,{seed},{0},{1},{2},{3})",
}

BASE_SINKS = {
    "$alpha": ("GLOBAL_ALPHA",),
    "$layeralpha1": ("LAYER_ALPHA1",),
    "$layeralpha2": ("LAYER_ALPHA2",),
    "$layercolor1": tuple("LAYER1_TINT_" + channel for channel in "RGB"),
    "$layercolor2": tuple("LAYER2_TINT_" + channel for channel in "RGB"),
}
UV_SINKS = {
    (layer, field): tuple(f"LAYER{layer}_{macro}_{axis}" for axis in "UV")
    for layer in (1, 2)
    for field, macro in (("translate", "TRANSLATE"), ("scale", "SCALE"), ("center", "CENTER"))
}
UV_SINKS.update({(layer, "rotation"): (f"LAYER{layer}_ROTATION",) for layer in (1, 2)})
ALL_SINKS = {macro for names in (*BASE_SINKS.values(), *UV_SINKS.values()) for macro in names}
ALL_SINKS.add("BOUND_TEXTURE2_RATE")


def references(proxies):
    """Collect the declared scratch fields reachable through math proxy inputs/outputs."""
    return {
        match[1]
        for proxy in proxies
        if proxy["name"].casefold() in OPERATORS
        for value in proxy["values"].values()
        if (match := VARIABLE.fullmatch(value.casefold()))
    }


def number(value):
    try:
        result = float(value)
    except (TypeError, ValueError):
        raise ValueError(f"Invalid visual proxy number {value!r}") from None
    if not math.isfinite(result) or abs(result) > 1e6:
        raise ValueError("Non-finite or excessive visual proxy number")
    return result


class VisualMath:
    def __init__(self, values, defaults, scratch, color_aliases):
        self.values = values
        self.symbols = {key: list(value) for key, value in defaults.items()}
        self.scratch = scratch
        self.color_aliases = color_aliases
        self.instructions = []
        self.sinks = {}
        self.runtime_writers = set()
        self.initial_reads = set()
        self.written = set()

    def read(self, value, *, track=True):
        match = VARIABLE.fullmatch(str(value).casefold())
        if not match:
            return [number(value)]
        name, component = match.groups()
        name = self.color_aliases.get(name, name)
        if name in self.runtime_writers:
            raise ValueError(f"Visual proxy depends on runtime-written variable {name}")
        if name not in self.symbols:
            if name not in self.values or name not in self.scratch:
                raise ValueError(f"Undeclared or unsupported visual proxy variable {name}")
            raw = self.values[name].strip()
            tokens = raw[1:-1].split() if raw.startswith("[") and raw.endswith("]") else [raw]
            if not 1 <= len(tokens) <= 4:
                raise ValueError(f"Invalid visual proxy vector width for {name}")
            self.symbols[name] = [number(token) for token in tokens]
        values = self.symbols[name]
        if component is None:
            indices = range(len(values))
        else:
            index = int(component)
            if len(values) == 1 or index >= len(values):
                raise ValueError(f"Invalid visual proxy component {value}")
            indices = (index,)
        if track:
            self.initial_reads.update((name, i) for i in indices if type(values[i]) is float)
        return [values[i] for i in indices]

    def apply(self, operation, fields):
        inputs = OPERATORS[operation]
        allowed = {key for key, _ in inputs} | {"resultvar"}
        required = {key for key, default in inputs if default is None} | {"resultvar"}
        if not required <= fields.keys() <= allowed:
            raise ValueError(f"Unsupported {operation} fields")
        match = VARIABLE.fullmatch(fields["resultvar"].casefold())
        if match is None:
            raise ValueError(f"Invalid {operation} result variable")
        name, component = match.groups()
        if name in {"$color", "$color2"} and name not in self.color_aliases:
            raise ValueError(f"Visual proxy {name} is shadowed by the authored layer tint")
        name = self.color_aliases.get(name, name)
        previous = self.read(name, track=False)
        indices = [int(component)] if component is not None else list(range(len(previous)))
        if max(indices) >= len(previous) or component is not None and len(previous) == 1:
            raise ValueError(f"Invalid {operation} result component {fields['resultvar']}")
        self.written.update((name, i) for i in indices)
        vectors = [self.read(fields.get(key, default)) for key, default in inputs]
        if operation in {"sine", "linearramp", "uniformnoise", "gaussiannoise"} and any(len(v) != 1 for v in vectors):
            raise ValueError(f"{operation} requires scalar controls")
        if operation in {"divide", "selectfirstifnonzero", "lessorequal", "wrapminmax"} and len(indices) != 1:
            raise ValueError(f"{operation} supports scalar outputs only")
        if any(len(v) not in {1, len(indices)} for v in vectors):
            raise ValueError(f"Incompatible vector widths for {operation}")
        if len(self.instructions) + len(indices) > MAX_INSTRUCTIONS:
            raise ValueError("Visual proxy program is too large")
        updated = previous[:]
        emitted = {}
        for i, index in enumerate(indices):
            operands = [v[0] if len(v) == 1 else v[i] for v in vectors]
            key = tuple((type(value), value) for value in operands)
            if key not in emitted:
                emitted[key] = len(self.instructions)
                self.instructions.append((operation, operands))
            updated[index] = emitted[key]
        self.symbols[name] = updated

    def set_runtime_writer(self, variable):
        if any(isinstance(value, int) for value in self.symbols.get(variable, ())):
            raise ValueError(f"Conflicting runtime and visual proxy writers for {variable}")
        self.runtime_writers.add(variable)

    def bind_uv(self, layer, field, variable):
        name = variable.casefold()
        if name not in self.scratch and name not in self.symbols:
            return False
        values = self.read(name)
        if not any(isinstance(value, int) for value in values):
            return False
        macros = UV_SINKS[layer, field]
        if len(values) == 1 and len(macros) == 2:
            values = values * 2
        self.bind(macros, values)
        return True

    def bind(self, macros, values):
        if len(macros) != len(values):
            raise ValueError("Incompatible visual proxy output width")
        self.sinks.update(zip(macros, values))

    def finish(self):
        if not self.instructions:
            return None
        for key, macros in BASE_SINKS.items():
            values = self.symbols.get(key, ())
            if any(isinstance(value, int) for value in values):
                self.bind(macros, values)
        if not self.sinks:
            raise ValueError("Visual proxy program does not feed a supported shader parameter")
        feedback = sorted({name for name, _ in self.written & self.initial_reads})
        if feedback:
            raise ValueError("Visual proxy program depends on values from a previous draw: " + ", ".join(feedback))
        return {"instructions": self.instructions, "outputs": self.sinks}


def shader_defines(program):
    """Emit only compiler-owned syntax, bounded numeric constants and generated identifiers."""
    instructions = program["instructions"]
    outputs = program["outputs"]
    if len(instructions) > MAX_INSTRUCTIONS or not outputs or not outputs.keys() <= ALL_SINKS:
        raise ValueError("Invalid visual proxy program")

    def operand(value, limit):
        if type(value) is int:
            if not 0 <= value < limit:
                raise ValueError("Invalid visual proxy operation reference")
            return f"proxyValue{value}"
        if type(value) is not float:
            raise ValueError("Visual proxy operands must be numeric")
        return f"({format(number(value), '.17g')})"

    lines = []
    for index, (operation, inputs) in enumerate(instructions):
        if operation not in OPERATORS or len(inputs) != len(OPERATORS[operation]):
            raise ValueError("Invalid visual proxy operation")
        expression = EXPRESSIONS[operation].format(*(operand(value, index) for value in inputs), seed=index * 2)
        lines.append(f"float proxyValue{index}=({expression});")
    defines = ["#define RESOURCE_PROXY_PROGRAM " + " ".join(lines)]
    for key, value in outputs.items():
        expression = operand(value, len(instructions))
        if key.endswith("_ROTATION"):
            expression = f"radians({expression})"
        defines.extend((f"#undef {key}", f"#define {key} ({expression})"))
    return "\n".join(defines) + "\n"

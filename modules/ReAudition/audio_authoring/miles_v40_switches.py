"""Named startup choices for authored S3 Miles Switch Containers."""

import json

CONTAINER_FIELDS = (
    "kind",
    "selection",
    "weights",
    "plays",
    "controller",
    "gain_db",
    "input_min",
    "input_max",
    "states",
    "state_hooks",
)
# Stock S3 project controller domains for the desktop state value preview.
BUILTIN_SWITCH_RANGES = {
    "Speed": (0, 2000),
    "InitialOcclusion": (0, 100),
    "Occlusion": (0, 100),
    "SlowOcclusion": (0, 100),
    "CodeValue": (0, 1000),
    "Importance": (0, 100),
    "Enmity": (0, 100),
    "SoundscapeFloor": (-100, 100),
    "ListenerSoundscapeRoof": (0, 100),
}


def state_name(value):
    if (
        not isinstance(value, str)
        or not 1 <= len(value) <= 63
        or value != value.strip()
        or any(not 32 <= ord(char) <= 126 for char in value)
    ):
        raise ValueError("A state needs 1 to 63 printable ASCII characters without surrounding spaces.")
    return value


def new_state_name(source, states):
    used = {value.casefold() for value in states}
    candidate, index = source, 1
    while candidate.casefold() in used:
        index += 1
        suffix = f"_{index}"
        candidate = source[: 63 - len(suffix)] + suffix
    return candidate


def validate_states(name, pool):
    if "states" not in pool and "state_hooks" not in pool:
        return
    if pool.get("kind") != "switch":
        raise ValueError(f"{name} must be a Switch Container to use named states.")
    states = pool.get("states", pool["variants"])
    if not isinstance(states, list) or len(states) != len(pool["variants"]):
        raise ValueError(f"{name} needs one state name per sound.")
    if len({state_name(value).casefold() for value in states}) != len(states):
        raise ValueError(f"{name} needs distinct state names.")
    expose = pool.get("state_hooks", False)
    if type(expose) is not bool:
        raise ValueError(f"{name} has an invalid named state hook setting.")
    if expose and str(pool.get("controller", "CodeValue")).casefold() != "codevalue":
        raise ValueError(f"{name} must use CodeValue to export named state helpers to Apex.")


def switch_input_range(pool, controller, number, name):
    controller_name, minimum, maximum = controller
    default_maximum = min(maximum, 100) if controller_name == "CodeValue" else maximum
    low = number(pool.get("input_min", minimum), minimum, maximum, "Container input start")
    high = number(pool.get("input_max", default_maximum), low, maximum, "Container input end")
    if high == low:
        raise ValueError(f"{name} needs an input end greater than its start")
    return low, high


def switch_band_edges(low, high, count):
    return [low + (high - low) * index / count for index in range(count + 1)] if count else []


def codevalue_state_centers(low, high, states, container):
    edges = switch_band_edges(low, high, len(states))
    for state, start, end in zip(states, edges, edges[1:]):
        # CodeValue's authored domain is wider than the game's script-fed 0..100 range.
        start, end = max(0, start), min(100, end)
        if start >= end:
            raise ValueError(f"{container} state {state!r} is outside the 0 to 100 Apex hook range.")
        yield round((start + end) / 2, 9)


def build_state_helpers(bank, events, containers, controllers, *, number):
    """Generate an opt-in server entry point for each event with direct named switches."""
    declarations, bodies, mappings = [], [], {}
    for event, definition in sorted(events.items()):
        state_values = {}
        for action in definition["actions"]:
            for layer in action.get("layers", []):
                if not isinstance(layer, dict):
                    continue
                container_name = layer.get("container")
                pool = containers.get(container_name, {})
                if not pool.get("state_hooks", False):
                    continue
                states = pool.get("states", pool["variants"])
                low, high = switch_input_range(pool, controllers["codevalue"], number, container_name)
                centers = codevalue_state_centers(low, high, states, container_name)
                for state, value in zip(states, centers):
                    previous = state_values.get(state)
                    if previous is not None and previous != value:
                        raise ValueError(f"{event} maps state {state!r} to different values. Rename one of the states.")
                    state_values[state] = value
        if not state_values:
            continue
        function = f"S3Audio_{bank}_StartState_{event}"
        declarations.append(f"global function {function}")
        bodies.extend(
            (
                f"void function {function}( entity emitter, string state )",
                "{",
                "\tif ( !IsValid( emitter ) )",
                "\t\treturn",
                "\tfloat codeValue = 0.0",
            )
        )
        for index, (state, value) in enumerate(state_values.items()):
            branch = "if" if index == 0 else "else if"
            bodies.extend((f"\t{branch} ( state == {json.dumps(state)} )", f"\t\tcodeValue = {value:.9f}"))
        bodies.extend(
            (
                "\telse",
                "\t\treturn",
                "\temitter.SetSoundCodeControllerValue( codeValue )",
                f'\tEmitSoundOnEntity( emitter, "{event}" )',
                "}",
                "",
            )
        )
        mappings[event] = {"function": function, "states": state_values}
    if not mappings:
        return None, {}
    return (
        "\n".join(
            (
                "// Start a sound in a named state. Entry points are server-side.",
                "// The selected value is shared by all CodeValue effects on the emitter.",
                *declarations,
                "",
                *bodies,
            )
        ),
        mappings,
    )

"""Generate opt-in Apex script entry points for an authored event's CodeValue."""

import re

GAME_CONTROLLERS = (
    "Speed",
    "InitialOcclusion",
    "Occlusion",
    "SlowOcclusion",
    "CodeValue",
    "Importance",
    "Enmity",
    "SoundscapeFloor",
    "ListenerSoundscapeRoof",
)

SCRIPT_SIGNALS = {
    "custom_value": None,
    "health_percent": ("GetHealth", "GetMaxHealth"),
    "shield_percent": ("GetShieldHealth", "GetShieldHealthMax"),
    "speed_units_per_second": None,
}


def codevalue_route_gain(low_db=0, high_db=-12):
    if not all(-96 <= gain <= 12 for gain in (low_db, high_db)):
        raise ValueError('Route gain endpoints must be between -96 and 12 dB.')
    return {'controller': 'CodeValue', 'points': [[0, low_db], [100, high_db]]}


def build_script(bank, entries, event_inputs, *, keys, number):
    if not isinstance(entries, dict):
        raise ValueError("Gameplay hooks must map event names to input settings")
    functions, declarations = [], []
    for event, hook in sorted(entries.items()):
        if event not in event_inputs or "CodeValue" not in event_inputs[event]:
            raise ValueError(f"{event} needs a CodeValue curve before it can have a gameplay hook")
        keys(hook, ("source",), ("input_min", "input_max", "parameter"))
        source = hook["source"]
        if not isinstance(source, str) or source not in SCRIPT_SIGNALS:
            raise ValueError(f"Unknown gameplay signal {source!r}")
        if source != "custom_value" and ("input_min" in hook or "parameter" in hook):
            raise ValueError("Only a custom game parameter uses a name or input minimum")
        if "input_max" in hook and source not in ("custom_value", "speed_units_per_second"):
            raise ValueError("Only speed and custom game parameters use an input maximum")
        if source == "custom_value":
            parameter = hook.get("parameter", "gameValue")
            if not isinstance(parameter, str) or not re.fullmatch(r"[A-Za-z][A-Za-z0-9_]{0,62}", parameter):
                raise ValueError("The custom game parameter needs an ASCII identifier")
            minimum = number(hook.get("input_min", 0), -100000, 100000, "Custom input minimum")
            maximum = number(hook.get("input_max", 100), minimum, 100000, "Custom input maximum")
            if maximum - minimum < 0.000001:
                raise ValueError("The custom input maximum must exceed its minimum")
            argument = "float gameValue"
            signal = [
                f"\t// Custom game parameter: {parameter}",
                f"\tfloat codeValue = ( gameValue - {minimum:.9f} ) * ( 100.0 / {maximum-minimum:.9f} )",
            ]
        else:
            argument = "entity signalSource"
            signal = ["\tif ( !IsValid( signalSource ) )", "\t\treturn"]
            if source == "speed_units_per_second":
                maximum = number(hook.get("input_max", 500), 1, 100000, "Speed at CodeValue 100")
                signal.append(
                    f"\tfloat codeValue = Length( signalSource.GetVelocity() ) * " f"( 100.0 / {maximum:.6f} )"
                )
            else:
                getter, max_getter = SCRIPT_SIGNALS[source]
                signal.extend(
                    (
                        f"\tfloat maximum = float( signalSource.{max_getter}() )",
                        "\tfloat codeValue = maximum > 0.0 ? "
                        f"100.0 * float( signalSource.{getter}() ) / maximum : 0.0",
                    )
                )
        start = f"S3Audio_{bank}_Start_{event}"
        update = f"S3Audio_{bank}_Update_{event}"
        arg_name = argument.split()[1]
        declarations.extend((f"global function {start}", f"global function {update}"))
        functions.extend(
            (
                f"void function {update}( entity emitter, {argument} )",
                "{",
                "\tif ( !IsValid( emitter ) )",
                "\t\treturn",
                *signal,
                "\tif ( codeValue < 0.0 )",
                "\t\tcodeValue = 0.0",
                "\tif ( codeValue > 100.0 )",
                "\t\tcodeValue = 100.0",
                "\temitter.SetSoundCodeControllerValue( codeValue )",
                "}",
                "",
                f"void function {start}( entity emitter, {argument} )",
                "{",
                "\tif ( !IsValid( emitter ) )",
                "\t\treturn",
                *(("\tif ( !IsValid( signalSource ) )", "\t\treturn") if source != "custom_value" else ()),
                f"\t{update}( emitter, {arg_name} )",
                f'\tEmitSoundOnEntity( emitter, "{event}" )',
                "}",
                "",
            )
        )
    return "\n".join(
        (
            "// Load from a server-side mod script and call Start or Update.",
            "// CodeValue is shared by the sounds on the emitter entity.",
            *declarations,
            "",
            *functions,
        )
    )

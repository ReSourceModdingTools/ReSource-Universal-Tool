"""Bank-authored actions and queued controls mapped from the S3 Miles v40 ABI."""

import ctypes
import math
import struct

AUTHORED_ACTIONS = {
    "stop",
    "stop_bus",
    "break",
    "seek",
    "bus_disable",
    "bus_enable",
    "loop_range",
    "set_controller",
    "marker",
}


def _read_number(value, name, minimum=None, maximum=None):
    if type(value) not in (int, float):
        raise ValueError(f"{name} must be a finite number.")
    if (minimum is not None and value < minimum) or (maximum is not None and value > maximum):
        raise ValueError(f"{name} is outside the supported range.")
    try:
        struct.pack("<f", value)
    except OverflowError as error:
        raise ValueError(f"{name} is outside the float32 range.") from error
    if not math.isfinite(value):
        raise ValueError(f"{name} must be a finite number.")
    return value


def _fields(row, required, optional=()):
    missing = set(required) - row.keys()
    extra = row.keys() - {"action", *required, *optional}
    if missing or extra:
        raise ValueError(f"Invalid fields for {row['action']!r}: missing {sorted(missing)}, unknown {sorted(extra)}.")


def compile_authored_action(row, bank_name, events, intern, resolve_bus, controller_names):
    """Encode one authored control row or return None for an unrelated play/child row."""
    if not isinstance(row, dict) or "action" not in row:
        return None
    action = row["action"]
    if not isinstance(action, str) or action not in AUTHORED_ACTIONS:
        raise ValueError(f"Unknown Miles action {action!r}.")
    if action == "marker":
        _fields(row, ())
        return bytearray(struct.pack("<BBH", 10, 0, 1))
    if action == "set_controller":
        _fields(row, ("controller", "value"))
        name = row["controller"]
        if not isinstance(name, str) or name not in controller_names:
            raise ValueError(f"Unknown project controller {name!r}.")
        val = _read_number(row["value"], "Controller value")
        return bytearray(struct.pack("<BBHfffII", 9, 0, 6, 0.0, 0.0, val, intern(name), 0))
    if action == "stop_bus":
        _fields(row, ("bus",), ("fade_ms",))
        fade = _read_number(row.get("fade_ms", 0), "Bus stop fade")
        if fade < 0 and fade != -1:
            raise ValueError("Invalid bus fade duration")
        return bytearray(struct.pack("<BBHIBBhIff", 2, 0, 6, resolve_bus(row["bus"]), 0, 0, 0, 0, fade, 0.0))
    if action in ("bus_disable", "bus_enable"):
        _fields(row, ("bus",))
        opcode = 1 if action == "bus_disable" else 2
        return bytearray(struct.pack("<BBHIBBhIff", 2, 0, 6, resolve_bus(row["bus"]), 0, 0, 0, opcode, 0.0, 0.0))

    fields = {
        "stop": (("target",), ("fade_ms", "bank")),
        "break": (("target",), ("bank",)),
        "seek": (("target", "time_ms"), ("bank",)),
        "loop_range": (("target", "start_ms", "end_ms", "plays"), ("bank",)),
    }
    _fields(row, *fields[action])
    target = row["target"]
    # A target can also be an event of another loaded bank.
    bank_name = row.get("bank", bank_name)
    if not all(isinstance(text, str) and text for text in (target, bank_name)) or (
        "bank" not in row and target not in events
    ):
        raise ValueError(f"Unknown target event {target!r}.")
    target_ref = intern(f"{bank_name}/{target}")
    if action == "stop":
        fade = _read_number(row.get("fade_ms", 0), "Fade milliseconds")
        # Stock S3 and TF|2 event stops store -1 when no fade length is authored.
        if fade < 0 and fade != -1:
            raise ValueError("Invalid stop fade duration")
        return bytearray(struct.pack("<BBHIBBhIff", 2, 0, 6, target_ref, 0x40, 0, 0, 0, fade, 0.0))
    if action == "seek":
        ms = _read_number(row["time_ms"], "Seek milliseconds", 0, 600_000)
        return bytearray(struct.pack("<BBHIBBhIff", 2, 2, 6, target_ref, 0x40, 0, 0, 3, ms, 0.0))
    if action == "break":
        # Operation 4 with only the repeat operand enabled. One remaining
        # traversal retires the voice at its existing end without seeking.
        return bytearray(struct.pack("<BBHIBBhIff", 2, 0, 6, target_ref, 0x60, 0, 1, 4, 0.0, 0.0))

    start = _read_number(row["start_ms"], "Loop start milliseconds", 0, 600_000)
    end = _read_number(row["end_ms"], "Loop end milliseconds", start, 600_000)
    repeat = row["plays"]
    if repeat == "forever":
        repeat = 0
    elif type(repeat) is not int or not 1 <= repeat <= 255:
        raise ValueError("Loop plays must be 1..255 or 'forever'.")
    if end <= start:
        raise ValueError("Loop end must be after its start.")
    return bytearray(struct.pack("<BBHIBBhIff", 2, 2, 6, target_ref, 0x66, 2, repeat, 4, start, end))


class EventQueue:
    """Enqueue on a native queue owned by the embedding program. It submits separately."""

    def __init__(self, miles, queue):
        if not queue:
            raise ValueError("A Miles queue handle is required.")
        self.miles, self.queue = miles, queue

    def _invoke(self, name, types, *values):
        fn = getattr(self.miles, "Miles" + name)
        fn.argtypes = [ctypes.c_void_p, *types]
        fn.restype = ctypes.c_uint64
        result = fn(self.queue, *values)
        if not result:
            raise RuntimeError(f"Miles could not enqueue {name}.")
        return result

    def play(self, event):
        """Start by qualified name or (bank ID, selector)."""
        if isinstance(event, str):
            if not event or "\0" in event or event in ("PAUSE", "RESUME", "STOP", "STOPNOW"):
                raise ValueError("Enter an event name, not a reserved transport command.")
            types = (ctypes.c_char_p,)
            value = event.encode("utf-8")
            name = "QueueEventRun"
        elif (
            isinstance(event, (list, tuple))
            and len(event) == 2
            and all(type(x) is int and 0 <= x <= 0xFFFFFFFF for x in event)
        ):
            types = (ctypes.POINTER(ctypes.c_uint32),)
            value = (ctypes.c_uint32 * 2)(*event)
            name = "QueueEventRunByTemplateId"
        else:
            raise ValueError("Expected a Miles name or a (bank ID, selector) pair.")
        return self._invoke(name, types, value)

    def _transport(self, target, verb, fade_ms=None):
        if type(target) is not int or not 0 < target <= 0xFFFFFFFFFFFFFFFF:
            raise ValueError("Expected a nonzero Miles event handle or pause token.")
        fade = None if fade_ms is None else _read_number(fade_ms, "Fade milliseconds", 0, 600_000)
        self._invoke("QueueEventFilterId", (ctypes.c_uint64,), target)
        if fade is not None:
            self._invoke("QueueEventFadeOutTime", (ctypes.c_float,), fade)
        return self._invoke("QueueEventRun", (ctypes.c_char_p,), verb)

    def pause(self, target):
        """Return the Miles pause token for use with resume."""
        return self._transport(target, b"PAUSE")

    def resume(self, pause_token):
        return self._transport(pause_token, b"RESUME")

    def stop(self, target, *, fade_ms=None):
        return self._transport(target, b"STOP", fade_ms)

    def stop_now(self, target):
        return self._transport(target, b"STOPNOW")

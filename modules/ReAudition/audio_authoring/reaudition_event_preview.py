"""Prepare authored or stock project data for the native audition worker."""

import json
from pathlib import Path
from queue import Empty, SimpleQueue
import subprocess
import sys
from rut_scratch import TemporaryDirectory
from threading import Thread
import time

from miles_v40_pack import EFFECT_BUSES, build_project, play_with_audio_defaults


def build_preview(ship, stock, spec, event, *, room_available=True, silent=False):
    from reaudition_tf2 import version

    if version(stock) == 13:
        from reaudition_tf2_compile import build_preview as legacy

        return legacy(ship, stock, spec, event, silent=silent)
    events = spec["events"]
    keep = {event}
    pending = [event]
    while pending:
        for action in events[pending.pop()]["actions"]:
            target = action.get("event", action.get("target"))
            if target in events and target not in keep:
                keep.add(target)
                pending.append(target)
    spec["events"] = {name: row for name, row in events.items() if name in keep}
    spec.pop("game_bindings", None)
    used = set()
    containers = set()
    for row in spec["events"].values():
        row.pop("included", None)
        for action in row["actions"]:
            if "layers" not in action:
                continue
            for layer in action["layers"]:
                if isinstance(layer, str):
                    used.add(layer)
                elif "container" in layer:
                    name = layer["container"]
                    containers.add(name)
                    used.update(spec["containers"][name]["variants"])
                elif "source" in layer:
                    used.add(layer["source"])
                else:
                    used.update(layer.get("variants", []))
            if room_available:
                resolved = play_with_audio_defaults(spec, action)
                sends = resolved.get("sends", [])
                convolution = EFFECT_BUSES["convolution"]
                if (
                    len(sends) < 7
                    and resolved.get("bus") != convolution
                    and all(send.get("bus") != convolution and send.get("effect") != "convolution" for send in sends)
                ):
                    action["sends"] = [
                        *sends,
                        {
                            "effect": "convolution",
                            "gain_db": 0,
                            "spatial": False,
                            "gain_rtpc": {"controller": "ConvolutionSend1P", "points": [[0, -96], [40, -12]]},
                        },
                    ]
    spec["sources"] = {name: path for name, path in spec["sources"].items() if name in used}
    spec["containers"] = {name: row for name, row in spec.get("containers", {}).items() if name in containers}
    if "source_processing" in spec:
        spec["source_processing"] = {name: row for name, row in spec["source_processing"].items() if name in used}
    directory = TemporaryDirectory(prefix="reverberate-event-preview-")
    try:
        output = Path(directory.name)
        result = build_project(ship, spec, Path.cwd(), output, stock_project=stock)
        session = PreviewSession(directory, ship.parent.parent, output, result["bank"], silent)
        session.mix_buses = {"": 0, **result.get("dspOutputBuses", {})}
        return session
    except Exception:
        directory.cleanup()
        raise


class PreviewSession:
    def __init__(self, directory, sdk, ship, bank, silent, *, bank_options=()):
        self.directory = directory
        self.messages = SimpleQueue()
        worker = Path(__file__).with_name("miles_v40_preview_worker.py")
        command = [
            str(Path(sys.executable).with_name("python.exe")),
            "-B",
            str(worker),
            str(sdk),
            str(ship),
            bank,
            *bank_options,
        ]
        self.mix_buses = {"": 0}
        if silent:
            command.append("--silent")
        self.process = subprocess.Popen(
            command,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            encoding="utf-8",
            errors="replace",
            creationflags=subprocess.CREATE_NO_WINDOW,
        )
        Thread(target=self.read_messages, daemon=True).start()

    def read_messages(self):
        for line in self.process.stdout:
            try:
                self.messages.put(json.loads(line))
            except json.JSONDecodeError:
                self.messages.put({"type": "error", "message": line.strip()})
        self.messages.put({"type": "exited"})

    def send(self, action, **fields):
        command = json.dumps(dict(action=action, **fields), allow_nan=False)
        self.process.stdin.write(command + "\n")
        self.process.stdin.flush()

    def close(self):
        try:
            if self.process.poll() is None:
                self.send("close")
                self.process.wait(timeout=1)
        except (OSError, subprocess.TimeoutExpired):
            self.process.terminate()
            self.process.wait(timeout=3)
        finally:
            self.process.stdin.close()
            self.process.stdout.close()
            if self.directory is not None:
                self.directory.cleanup()


def build_stock_preview(sdk, catalog, *, silent=False):
    """Open the original Miles project, bank and streams in read-only preview."""
    options = ["--project-file", str(catalog.project), "--bank-file", str(catalog.bank), "--language", catalog.language]
    for pair in catalog.patches:
        options.extend(("--stream-pair", str(pair.base or ""), str(pair.localized or "")))
    return PreviewSession(None, sdk, catalog.project.parent, catalog.bank_name, silent, bank_options=options)


def warm_stock_preview(builder, sdk, catalog, cancelled):
    session = builder(sdk, catalog)
    try:
        deadline = time.monotonic() + 50
        while not cancelled.is_set():
            try:
                message = session.messages.get(timeout=0.1)
            except Empty:
                if time.monotonic() >= deadline:
                    raise ValueError(f"Miles timed out while opening {catalog.bank.name}.") from None
                continue
            kind = message.get("type")
            if kind == "ready":
                session.send("configure_mix", buses=session.mix_buses)
                return session
            if kind in ("error", "exited"):
                raise ValueError(message.get("message", "The Miles preview process exited."))
        raise ValueError("Stock preview loading was cancelled.")
    except Exception:
        session.close()
        raise

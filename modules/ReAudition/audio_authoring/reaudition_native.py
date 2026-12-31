"""Headless single-session adapter for RUT. One UTF-8 JSON reply per request."""

import json
import math
import sys
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
from rut_scratch import TemporaryDirectory  # noqa: E402
from miles_audio_cli import DEFAULT_SHIP
from miles_v40_pack import build_project, checked_name, pcm_info, project_buses
from reaudition_native_events import inspect_stock_event
from reaudition_event_preview import PreviewSession, build_stock_preview
from reaudition_stock_catalog import load_stock_catalog


def wire_record(value):
    # Native words also have float interpretations, including NaNs. Retain the
    # unsigned bits and make only non-JSON float interpretations textual.
    if isinstance(value, float) and not math.isfinite(value):
        return str(value)
    if isinstance(value, dict):
        return {k: wire_record(v) for k, v in value.items()}
    if isinstance(value, (tuple, list)):
        return [wire_record(v) for v in value]
    return value


def selector_names(node):
    if node and node.get("children"):
        for child in node["children"]:
            yield from selector_names(child)
    elif node and node.get("selection") == "source" and node.get("source_name"):
        yield node["source_name"]
    else:
        yield "Unknown source"


def flow_action(row, names, buses):
    action = row["action"]
    kind = action.replace("_", " ").capitalize()
    if action in ("unresolved_native", "native_action"):
        kind += f" #{row['native_opcode']}"
    if action == "native_target_control":
        kind += f" #{row['operation']}"

    def label(value):
        if isinstance(value, str) and value:
            return value
        if isinstance(value, dict):
            if "event" in value:
                return "Unknown target (" + "/".join(filter(None, (value.get("bank"), value["event"]))) + ")"
            if "external_string_reference" in value:
                return f"Unknown target #{value['external_string_reference']}"
        return "Unknown target"

    sounds, routes, bus_ids, settings = [], [], [], []
    if action == "play":
        sounds = [
            name for group in row["groups"] for layer in group["layers"] for name in selector_names(layer["selector"])
        ] or ["Unknown source"]
        target = sounds[0] if len(sounds) == 1 else f"{len(sounds)} sounds"
        for route in row["routes"]:
            index = route.get("bus")
            bus_ids.append(str(index) if index is not None else "")
            routes.append(
                route.get("bus_name")
                or buses.get(index)
                or (f"Unknown bus #{index}" if index is not None else "Unknown bus")
            )
        if not routes:
            routes.append("Unknown bus")
    elif action == "nested_event":
        target = (
            ", ".join(names.get(v, v) if isinstance(v, str) else label(v) for v in row["events"]) or "Unknown target"
        )
    elif "bus" in row:
        target = buses.get(row["bus"]) or f"Unknown bus #{row['bus']}"
        if row.get("exclude_matching_bus"):
            target = "Except " + target
    elif action == "set_mix_state":
        target = label(row.get("mix_group", row.get("group"))) + " / " + label(row.get("state"))
    elif "controllers" in row:
        target = ", ".join(map(label, row["controllers"]))
    elif row.get("target_kind") == "none":
        target = "No target"
    elif action == "event_settings":
        settings = [
            f"Distance {row['native_distance_value']}",
            f"Controllers {row['controller_declaration_count']}",
            f"Native flags {row['native_flags']}",
            f"Flag byte 04 {row['native_flag_byte_04']}",
            f"Flag word 06 {row['native_flag_word_06']}",
        ]
        settings.extend(
            f"Native timing {i}: {word['value']}"
            for i, word in enumerate(row["native_timing_words"], 1)
            if not word["unset"]
        )
        target = " / ".join(settings)
    elif action == "randomize_emitter_position":
        target = f"Radius {row['radius']}" if "radius" in row else "Radius expression"
    elif action in ("marker", "native_noop"):
        target = f"Native flags {row['native_flags']}" if "native_flags" in row else "No operation"
    else:
        target = label(row.get("target", row.get("controller")))
    return dict(
        kind=kind,
        target=target,
        sounds=sounds,
        routes=routes,
        bus_ids=bus_ids,
        settings=settings,
        native=wire_record(row),
    )


class Session:
    def __init__(self):
        self.player = self.catalog = self.spec = None
        self.ship = DEFAULT_SHIP.resolve()
        self.lock = threading.Lock()
        self.state = "Idle"
        self.error = ""
        self.buses = {}
        self.gains = {}
        self.audition = {}  # level_db / normalize, kept across preview workers
        self.master = []
        self.bus_names = None
        # UI bus label <-> worker mix key. Labels come from the project hierarchy.
        self.bus_labels, self.bus_keys, self.bus_label_of = [""], {"": ""}, {"": ""}
        self.levels = {}

    def close(self):
        with self.lock:
            old, self.player = self.player, None
            self.state, self.master, self.buses, self.error = "Idle", [], {}, ""
            self.levels = {}
        if old:
            old.close()

    def monitor(self, player):
        # Drain even while the workspace sleeps. Never retain a waveform backlog.
        while True:
            msg = player.messages.get()
            kind = msg.get("type")
            with self.lock:
                if player is not self.player:
                    return
                if kind == "state":
                    self.state = msg["state"]
                    if self.state == "stopped":
                        self.master, self.levels = [], {}
                elif kind == "meter":
                    self.master = msg.get("master") or []
                    self.levels = {
                        self.bus_label_of[key]: value
                        for key, value in (msg.get("buses") or {}).items()
                        if key in self.bus_label_of and isinstance(value, (int, float)) and math.isfinite(value)
                    }
                elif kind == "error":
                    self.error = msg["message"]
                elif kind == "exited":
                    self.error = self.error or "Miles preview exited. Press Play to restart."
                    self.state = "Exited"
                    self.master, self.levels = [], {}
                    return

    def project_bus_names(self):
        """Index -> UI label for every bus of the open Miles project (v13 and v40)."""
        if self.bus_names is None:
            names = {}
            if self.project.is_file():
                try:
                    from reaudition_tf2 import project_hierarchy

                    for bus in project_hierarchy(self.project)["buses"]:
                        i = bus["index"]
                        names[i] = f"{bus['name']} [{i}]" if bus.get("name") else f"Bus {i}"
                except Exception:
                    count, refs = project_buses(self.project.read_bytes())
                    names = {i: f"Bus {i}" for i in range(count)}
                    names.update({i: f"{name} [{i}]" for name, ids in refs.items() for i in ids})
            self.bus_names = names
        return self.bus_names

    def map_buses(self, layout):
        """Expose master, DSP outputs and every project bus; returns the worker mix layout."""
        layout = dict(layout)
        used = set(layout.values())
        labels, keys = [""], {"": ""}
        for name in layout:
            if name:
                labels.append(name)
                keys[name] = name
        for index, label in sorted(self.project_bus_names().items()):
            if index in used or label in keys:
                continue
            key = f"meter_bus_{index}"
            layout[key] = index
            labels.append(label)
            keys[label] = key
        self.bus_labels, self.bus_keys = labels, keys
        self.bus_label_of = {key: label for label, key in keys.items()}
        return layout

    def open(self, request):
        path = Path(request["path"]).resolve(strict=True)
        ship = Path(request.get("ship") or DEFAULT_SHIP).resolve()
        project = Path(request.get("project") or ship / "audio.mprj").resolve()
        catalog = spec = None
        if path.suffix.lower() == ".mbnk":
            if not request.get("project"):
                project = path.with_name("audio.mprj")
            catalog = load_stock_catalog(project, path, request.get("language") or "english")
            events = catalog.events
        elif path.suffix.lower() == ".wav":
            pcm_info(path)
            name = checked_name(request.get("event") or path.stem)
            bank = checked_name(request.get("bank") or name)
            bus = request.get("wavBus", "")
            if not bus.isdecimal():
                raise ValueError("Bus number for a WAV must be a whole number. Set it in the Project panel; your Miles project lists its buses.")
            spec = dict(
                bank=bank,
                sources={"source": path.name},
                events={name: {"actions": [{"layers": ["source"], "bus": int(bus)}]}},
            )
            events = spec["events"]
        else:
            spec = json.loads(path.read_text(encoding="utf-8-sig"))
            events = spec["events"]
            if not isinstance(events, dict) or not isinstance(spec["sources"], dict):
                raise ValueError("This .json file is not a Miles project: it has no events and sources.")
        names = sorted(events, key=str.casefold)
        if not names:
            raise ValueError("No events in this project.")
        bank = catalog.bank_name if catalog is not None else spec["bank"]
        self.close()
        self.spec, self.catalog, self.path = spec, catalog, path
        self.flow_cache = {}
        self.bus_names = None
        self.ship, self.project = ship, project
        self.gains.clear()
        self.map_buses({"": 0})
        layers = {}
        if spec:
            for name in names:
                entry = events[name]
                if not isinstance(entry, dict):
                    continue
                actions = entry.get("actions")
                if not isinstance(actions, list):
                    continue
                layers[name] = [
                    [source, action.get("pre_delay_ms", 0), str(action.get("bus", ""))]
                    for action in actions
                    if isinstance(action, dict) and isinstance(action.get("layers"), list)
                    for source in action["layers"]
                    if isinstance(source, str)
                ]
        return dict(
            events=names,
            layers=layers,
            stock=catalog is not None,
            source=str(path),
            bank=bank,
            buses=self.bus_labels,
            sources=list(spec["sources"]) if spec else [],
        )

    def flow(self, event):
        if self.catalog is None:
            raise ValueError("Open a Miles bank first.")
        if event not in self.flow_cache:
            # The reader shares the directory and expands only reachable records.
            decoded = inspect_stock_event(self.catalog, event)
            rows = []
            for alias, entry in decoded.events.items():
                for record in entry["actions"]:
                    row = flow_action(record, decoded.event_names, self.project_bus_names())
                    row["event"] = decoded.event_names[alias]
                    rows.append(row)
            if len(self.flow_cache) >= 64:
                self.flow_cache.pop(next(iter(self.flow_cache)))
            self.flow_cache[event] = dict(actions=rows, unsupported=wire_record(decoded.unsupported))
        return dict(event=event, source=str(self.path), **self.flow_cache[event])

    def build(self, output):
        return build_project(self.ship, self.spec, self.path.parent, output, stock_project=self.project)

    def start(self):
        self.close()
        if self.catalog is not None:
            player = build_stock_preview(self.ship.parent.parent, self.catalog)
        else:
            directory = TemporaryDirectory(prefix="rut-preview-")
            try:
                output = Path(directory.name)
                receipt = self.build(output)
                player = PreviewSession(directory, self.ship.parent.parent, output, receipt["bank"], False)
                player.mix_buses = {"": 0, **receipt.get("dspOutputBuses", {})}
            except Exception:
                directory.cleanup()
                raise
        self.player = player
        try:
            deadline = time.monotonic() + 50
            while True:
                msg = player.messages.get(timeout=max(0, deadline - time.monotonic()))
                if msg["type"] == "ready":
                    break
                if msg["type"] in ("error", "exited"):
                    raise RuntimeError(msg.get("message", "Miles did not start"))
            self.buses = self.map_buses(player.mix_buses)
            player.send("configure_mix", buses=self.buses)
            if self.gains:
                player.send("mix_gains", gains=self.worker_gains(self.gains))
            threading.Thread(target=self.monitor, args=(player,), daemon=True).start()
        except Exception:
            self.close()
            raise

    def worker_gains(self, gains):
        return {self.bus_keys[label]: db for label, db in gains.items() if label in self.bus_keys}

    def command(self, req):
        action = req["action"]
        result = {}
        if action == "open":
            result = self.open(req)
        elif action == "flow":
            result = self.flow(req["event"])
        elif action == "play":
            if not self.player or self.player.process.poll() is not None:
                self.start()
                result["buses"] = list(self.bus_labels)
                result["gains"] = self.gains.copy()
            # Don't report a previous event's terminal state before the worker
            # has had a chance to acknowledge the new play command.
            with self.lock:
                self.state = "Starting"
            self.audition.update((key, req[key]) for key in ("level_db", "normalize") if key in req)
            self.player.send("play", event=req["event"], **self.audition)
        elif action == "gain":
            self.gains[req["bus"]] = req["db"]
            if self.player and self.player.process.poll() is None:
                self.player.send("mix_gains", gains=self.worker_gains({req["bus"]: req["db"]}))
        elif action in ("level", "normalize"):
            field, key = ("db", "level_db") if action == "level" else ("enabled", "normalize")
            self.audition[key] = req[field]
            if self.player and self.player.process.poll() is None:
                self.player.send(action, **{field: req[field]})
        elif action in ("stop", "pause", "resume"):
            if self.player:
                self.player.send(action)
        elif action == "save":
            dest = Path(req["path"]).resolve()
            if dest.parent != self.path.parent or dest.suffix.lower() != ".json":
                raise ValueError("Save the copy as a new .json file in the folder of the project, so it still finds its sounds.")
            with dest.open("x", encoding="utf-8") as file:
                json.dump(self.spec, file, indent=2, allow_nan=False)
            result["notice"] = "Saved " + str(dest)
        elif action == "export":
            dest = Path(req["path"]).resolve()
            dest.mkdir(exist_ok=False)
            self.build(dest)
            result["notice"] = "Compiled " + str(dest)
        elif action == "validate":
            with TemporaryDirectory(prefix="rut-validate-") as temp:
                self.build(Path(temp))
            result["notice"] = "The project compiles without mistakes"
        elif action != "poll":
            raise ValueError("Unknown request")
        with self.lock:
            result.update(state=self.state, master=self.master, levels=self.levels)
            if self.error:
                result["error"], self.error = self.error, ""
        return result


def main():
    wire = sys.stdout.buffer
    sys.stdout = sys.stderr
    session = Session()
    try:
        for line in sys.stdin.buffer:
            try:
                reply = session.command(json.loads(line))
                data = json.dumps(reply, allow_nan=False)
            except Exception as exc:
                data = json.dumps({"error": str(exc) or type(exc).__name__})
            wire.write(data.encode("utf-8") + b"\n")
            wire.flush()
    finally:
        session.close()


if __name__ == "__main__":
    main()

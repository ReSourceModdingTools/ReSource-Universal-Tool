"""Prepare and merge editable copies of selected bank events."""

from array import array
from copy import deepcopy
from dataclasses import asdict, dataclass
import json
from pathlib import Path

import audio_profiles  # noqa: F401  (finds the shared scripts)
from rut_scratch import TemporaryDirectory


@dataclass(frozen=True)
class PreparedStockImport:
    event: str
    events: dict
    sources: dict
    report: Path
    warning_count: int


def stock_source_choices(catalog, name):
    from reaudition_native_events import inspect_stock_event

    return inspect_stock_event(catalog, name).sources


def preview_stock_source(catalog, descriptor, sdk, normalize=False, *, progress=None):
    from reaudition_preview import SOURCE_PREVIEW_GAIN, preview_source
    from reaudition_stock_monitor import ANALYSIS_FLOOR, AUDITION_PEAK_DB
    from reaudition_stock_sources import extract_stock_source

    if progress:
        progress("Extracting sound source…")
    with TemporaryDirectory(prefix="reverberate-stock-source-") as directory:
        source = extract_stock_source(catalog, descriptor, Path(directory) / "source", for_preview=True)
        original_channels = None
        if source.suffix.casefold() == '.bcf':
            with source.open('rb') as handle:
                original_channels = handle.read(6)[5]
        else:
            try:
                import wave

                with wave.open(str(source), 'rb') as handle:
                    original_channels = handle.getnchannels()
            except (OSError, wave.Error):
                pass
        if progress:
            progress(
                f"Decoding and downmixing {original_channels} channels to stereo…"
                if original_channels and original_channels > 2
                else "Decoding stereo audio…" if original_channels == 2 else "Decoding audio…"
            )
        channels, rate, samples, limited = preview_source(source, catalog.bank.parent, full=True)
    pcm = array("h", samples)
    peak = max(map(abs, pcm), default=0)
    from reaudition_silence import remember

    remember(catalog, descriptor, peak, original_channels, not limited)
    if not normalize or peak == 0:
        if progress:
            progress("Preparing waveform…")
        return channels, rate, samples, limited
    if peak < 32768 * ANALYSIS_FLOOR:
        raise ValueError(f"{descriptor.name} contains no measurable preview signal.")
    if progress:
        progress("Normalizing preview audio…")
    gain = (32767 * 10 ** (AUDITION_PEAK_DB / 20)) / (SOURCE_PREVIEW_GAIN * peak)
    # Signed samples index this table directly. The negative half uses
    # Python's negative indexing, avoiding a multiply and round per sample.
    gain_table = array(
        "h",
        (max(-32768, min(32767, round((index if index < 32768 else index - 65536) * gain))) for index in range(65536)),
    )
    normalized = array("h", map(gain_table.__getitem__, pcm))
    if progress:
        progress("Preparing waveform…")
    return channels, rate, normalized.tobytes(), limited


def preview_quiet_event_source(catalog, name, sdk):
    sources = stock_source_choices(catalog, name)
    for descriptor in list(sources.values())[:8]:
        try:
            result = preview_stock_source(catalog, descriptor, sdk, normalize=True)
            if any(result[2]):
                return result
        except (OSError, ValueError):
            continue
    raise ValueError(f"{name} produced no audible mix and has no supported non-silent source to audition.")


def prepare_stock_import(catalog, name, directory):
    if catalog.format_version == 13:
        from reaudition_tf2_compile import prepare_import

        return prepare_import(catalog, name, directory)
    from reaudition_stock_import import reconstruct_stock_event
    from reaudition_stock_sources import extract_stock_source, UnsupportedStockSource

    reconstructed = reconstruct_stock_event(catalog, name)
    directory = Path(directory).resolve()
    directory.mkdir(parents=True, exist_ok=True)
    events = deepcopy(reconstructed.events)
    omissions = list(reconstructed.unsupported)
    extracted = {}
    with TemporaryDirectory(prefix="staging-", dir=directory) as folder:
        stage = Path(folder)
        destination = directory / f"{reconstructed.root_event}-{stage.name.removeprefix('staging-')}"
        payload = stage / "assets"
        payload.mkdir()
        for key, source in reconstructed.sources.items():
            try:
                file = extract_stock_source(catalog, source, payload / key)
            except (UnsupportedStockSource, OSError, ValueError) as error:
                omissions.append({"source": key, "reason": str(error)})
                continue
            extracted[key] = file.relative_to(payload)

        for event, rows in events.items():
            kept = []
            for index, row in enumerate(rows["actions"]):
                if "layers" in row:
                    layers = [layer for layer in row["layers"] if layer_resolves(layer, extracted)]
                    if len(layers) != len(row["layers"]):
                        omissions.append(
                            {
                                "event": event,
                                "action_index": index,
                                "reason": "A source or variant could not be extracted.",
                                "original_row": row,
                            }
                        )
                    if not layers:
                        continue
                    row = {**row, "layers": layers}
                kept.append(row)
            rows["actions"] = kept
            original = reconstructed.event_names[event]
            notes = f"Imported from {catalog.bank.name} as {original}."
            rows["notes"] = f"{rows['notes']}\n{notes}" if rows.get("notes") else notes

        report_name = "stock-import.json"
        report = {
            "project": str(catalog.project),
            "bank": str(catalog.bank),
            "language": catalog.language,
            "event": name,
            "event_names": reconstructed.event_names,
            "sources": {
                key: {"file": extracted[key].as_posix() if key in extracted else None, **asdict(descriptor)}
                for key, descriptor in reconstructed.sources.items()
            },
            "review": omissions,
        }
        (payload / report_name).write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        payload.rename(destination)
    return PreparedStockImport(
        reconstructed.root_event,
        events,
        {key: str(destination / file) for key, file in extracted.items()},
        destination / report_name,
        len(omissions),
    )


def layer_resolves(layer, extracted):
    if isinstance(layer, str):
        return layer in extracted
    if "variants" in layer:
        return bool(layer["variants"]) and all(name in extracted for name in layer["variants"])
    return layer.get("source") in extracted


def reserve_names(names, existing):
    used = {name.casefold() for name in existing}
    aliases = {}
    for name in names:
        chosen = name
        suffix = 2
        while chosen.casefold() in used:
            ending = f"_{suffix}"
            chosen = name[: 63 - len(ending)] + ending
            suffix += 1
        aliases[name] = chosen
        used.add(chosen.casefold())
    return aliases


def rename_import(prepared, existing_events, existing_sources):
    events = reserve_names(prepared.events, existing_events)
    sources = reserve_names(prepared.sources, existing_sources)
    new_events = {}
    for prior, data in deepcopy(prepared.events).items():
        for action in data["actions"]:
            for key in ("event", "target"):
                if key in action:
                    action[key] = events.get(action[key], action[key])
            if "layers" in action:
                layers = []
                for layer in action["layers"]:
                    if isinstance(layer, str):
                        layer = sources[layer]
                    elif "variants" in layer:
                        layer["variants"] = [sources[name] for name in layer["variants"]]
                    elif "source" in layer:
                        layer["source"] = sources[layer["source"]]
                    layers.append(layer)
                action["layers"] = layers
        new_events[events[prior]] = data
    return events[prepared.event], new_events, {sources[key]: path for key, path in prepared.sources.items()}

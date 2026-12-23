"""GainBlock transfer curve and built-in shaping presets."""

import math
import tkinter as tk

from miles_v40_dsp_profiles import EFFECT_DEFAULTS

PRESETS = {
    "Soft Clip": {"midpoint_db": -10, "base_gain_db": 0, "midpoint_gain_db": -1.5, "rail_gain_db": -7},
    "Hard Clip": {"midpoint_db": -6, "base_gain_db": 0, "midpoint_gain_db": 0, "rail_gain_db": -6},
}


def level(db):
    return 0 if db <= -94 else 10 ** (db / 20)


def transfer(sample, properties):
    values = EFFECT_DEFAULTS["gain_block"] | properties
    axis = max(-128, min(127, int(sample * 128)))
    prefix = "negative_" if axis < 0 and values["negative_controls"] else ""
    distance = abs(axis)
    midpoint = int(128 * level(values[prefix + "midpoint_db"]) + 0.5)
    base = values["base_gain_db"]
    mid_gain = values[prefix + "midpoint_gain_db"]
    rail = values[prefix + "rail_gain_db"]
    if not distance:
        gain = base
    elif midpoint and distance <= midpoint:
        gain = base + (mid_gain - base) * distance / midpoint
    else:
        gain = mid_gain + (rail - mid_gain) * (distance - midpoint) / (128 - midpoint)
    return sample * level(gain)


def draw_transfer(canvas, colors, properties, wet_db, dry_db, *, fixed_span=None):
    canvas.delete("all")
    width, height = canvas.winfo_width(), canvas.winfo_height()
    left, top, right, bottom = 38, 13, width - 14, height - 28
    if right <= left or bottom <= top:
        return
    wet, dry = level(wet_db), level(dry_db)
    inputs = [i / 256 for i in range(-256, 257)]
    outputs = [transfer(sample, properties) * wet + sample * dry for sample in inputs]
    span = fixed_span or max(1, math.ceil(max(map(abs, outputs))))

    def coords(x, y):
        return left + (x + 1) * (right - left) / 2, bottom - (y / span + 1) * (bottom - top) / 2

    for i in range(-8, 9):
        x = i / 8
        px, _ = coords(x, 0)
        canvas.create_line(px, top, px, bottom, fill=colors["line"] if i % 4 == 0 else colors["background"])
        if i % 4 == 0:
            canvas.create_text(px, bottom + 10, text=f"{x:g}", fill=colors["subtle"])
    for i in range(-8, 9):
        y = span * i / 8
        _, py = coords(0, y)
        canvas.create_line(left, py, right, py, fill=colors["line"] if i % 4 == 0 else colors["background"])
        if i % 4 == 0:
            canvas.create_text(left - 5, py, text=f"{y:g}", anchor=tk.E, fill=colors["subtle"])
    canvas.create_line(*coords(-1, -1), *coords(1, 1), fill=colors["muted"], dash=(3, 4))
    canvas.create_line(
        *(coord for sample, value in zip(inputs, outputs) for coord in coords(sample, value)),
        fill=colors["accent"],
        width=2,
    )
    handles = []
    slopes = [("", 1)]
    if properties["negative_controls"]:
        slopes.append(("negative_", -1))
    for prefix, sign in slopes:
        pivot = min(0.992, max(0.008, level(properties[prefix + "midpoint_db"])))
        for field, magnitude in (("midpoint_gain_db", pivot), ("rail_gain_db", 1)):
            sample = sign * magnitude
            x, y = coords(sample, transfer(sample, properties) * wet + sample * dry)
            canvas.create_oval(x - 4, y - 4, x + 4, y + 4, fill=colors["plot"], outline=colors["accent"], width=2)
            handles.append((prefix, sign, field, x, y))
    return (left, top, right, bottom, span), handles

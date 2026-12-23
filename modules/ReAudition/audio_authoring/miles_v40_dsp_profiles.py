"""Editable processor profiles for the stock S3 Miles filter registry."""

# Descriptors of the stock filters, each property looked up by name.
# Each field is (project key, label, property index, minimum, maximum, default).
# Keep the original authoring defaults for existing ReAudition effects.
PROFILES = {
    "delay": (
        "Delay",
        "Delay",
        (
            ("delay_ms", "Delay (ms)", 0, 0.005, 400, 125),
            ("feedforward", "Feedforward", 1, 0, 1, 0),
            ("feedback", "Feedback", 2, 0, 1, 0.35),
        ),
    ),
    "reverb": (
        "Reverb",
        "Reverb",
        (
            ("damping", "Damping", 0, 0.05, 1, 0.5),
            ("decay_seconds", "Decay (s)", 1, 0, 5, 1.5),
            ("predelay_seconds", "Pre-delay (s)", 2, 0, 0.2, 0.02),
        ),
    ),
    "convolver": ("Convolution", "Convolver", (("gain_db", "Gain (dB)", 1, -96, 12, 0),)),
    "lowpass": ("Lowpass", "Low-pass", (("cutoff_hz", "Cutoff (Hz)", 0, 20, 24000, 1200),)),
    "highpass": ("Highpass", "High-pass", (("cutoff_hz", "Cutoff (Hz)", 0, 20, 24000, 20),)),
    "bandpass": (
        "Bandpass",
        "Band-pass",
        (
            ("width_hz", "Width (Hz)", 0, 20, 24000, 400),
            ("center_hz", "Center (Hz)", 1, 20, 24000, 2000),
        ),
    ),
    "lfe_lowpass": (
        "LFE Lowpass",
        "LFE Low-pass",
        (
            ("cutoff_hz", "Cutoff (Hz)", 0, 20, 24000, 120),
            ("iterations", "Iterations", 1, 1, 8, 4),
        ),
    ),
    "parametric_eq": (
        "ParametricEQ",
        "Parametric EQ",
        (
            ("q", "Q", 0, 0.01, 1, 1),
            ("center_hz", "Center (Hz)", 1, 20, 24000, 1000),
            ("gain_db", "Gain (dB)", 2, -96, 12, -8),
        ),
    ),
    "compressor": (
        "Compress",
        "Compressor",
        (
            ("attack_ms", "Attack (ms)", 0, 0, 1000, 20),
            ("release_ms", "Release (ms)", 1, 0, 1000, 20),
            ("threshold_db", "Threshold (dB)", 2, -96, 0, -6),
            ("ratio", "Ratio", 3, 1, 100, 2),
            ("hold_ms", "Hold (ms)", 4, 0, 1000, 0),
            ("max_reduction_db", "Max gain reduction (dB)", 5, -96, 0, -96),
            ("makeup_db", "Make-up gain (dB)", 6, 0, 12, 0),
            ("lookahead_ms", "Lookahead (ms)", 7, 0, 20, 0),
            ("sidechain_enable", "Side chain enable (0 or 1)", 8, 0, 1, 0),
            ("sidechain_input_db", "Side chain input level (dB)", 9, -96, 0, 0),
        ),
    ),
    "gate": (
        "Gate",
        "Gate",
        (
            ("attack_ms", "Attack (ms)", 0, 0.1, 1000, 10),
            ("release_ms", "Release (ms)", 1, 0.1, 1000, 10),
            ("hold_ms", "Hold (ms)", 2, 0, 5000, 0),
            ("threshold_db", "Threshold (dB)", 3, -96, 0, -60),
            ("hysteresis_db", "Hysteresis (dB)", 4, -96, 0, -3),
            ("closed_gain_db", "Closed gain (dB)", 5, -96, 0, -96),
            ("open_gain_db", "Open gain (dB)", 6, -96, 0, 0),
            ("lookahead_ms", "Lookahead (ms)", 7, 0, 20, 0),
            ("sidechain_enable", "Side chain enable (0 or 1)", 8, 0, 1, 0),
            ("sidechain_input_db", "Side chain input level (dB)", 9, -96, 0, 0),
        ),
    ),
    "gain": ("Gain", "Gain", (("gain_db", "Gain (dB)", 0, -96, 24, 0),)),
    "gain_block": (
        "GainBlock",
        "Waveshaper (Gain Block)",
        (
            ("midpoint_gain_db", "Midpoint gain (dB)", 0, -96, 12, 0),
            ("base_gain_db", "Base gain (dB)", 1, -96, 12, -12),
            ("rail_gain_db", "Rail gain (dB)", 2, -96, 12, -6),
            ("midpoint_db", "Midpoint (dB)", 3, -96, 0, -6),
            ("negative_controls", "Negative controls (0 or 1)", 4, 0, 1, 0),
            ("negative_midpoint_gain_db", "Negative midpoint gain (dB)", 5, -96, 0, 0),
            ("negative_rail_gain_db", "Negative rail gain (dB)", 6, -96, 0, 0),
            ("negative_midpoint_db", "Negative midpoint (dB)", 7, -96, 0, -6),
        ),
    ),
    "flanger": (
        "Flanger",
        "Flanger",
        (
            ("rate_hz", "Rate (Hz)", 0, 0.01, 50, 11),
            ("depth", "Modulation depth", 1, -1, 1000, 200),
            ("feedback", "Feedback", 2, -0.9, 0.9, 0.3),
        ),
    ),
    "chorus": (
        "Chorus",
        "Chorus",
        (
            ("rate_hz", "Rate (Hz)", 0, 0.01, 50, 11),
            ("delay_ms", "Delay (ms)", 1, 0, 200, 20),
            ("depth", "Modulation depth", 2, -1, 1000, 200),
            ("feedback", "Feedback", 3, -0.9, 0.9, 0.3),
        ),
    ),
}

PARAMETERS = {
    kind: (native, {key: (index, low, high) for key, _, index, low, high, _ in fields})
    for kind, (native, _, fields) in PROFILES.items()
}
EFFECT_LABELS = {kind: native for kind, (native, _, _) in PROFILES.items()}
EFFECT_DEFAULTS = {
    kind: {key: default for key, _, _, _, _, default in fields} for kind, (_, _, fields) in PROFILES.items()
}
EFFECT_FIELDS = {key: label for _, _, fields in PROFILES.values() for key, label, _, _, _, _ in fields}
INTEGER_FIELDS = frozenset(("iterations", "negative_controls", "sidechain_enable"))

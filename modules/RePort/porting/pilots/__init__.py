"""Titanfall 2 pilots for bundled mods: movement values, class settings, bodies and hands, from the user's own games."""

from pathlib import Path
import sys

sys.path[:0] = [p for p in (str(Path(__file__).resolve().parents[4] / f) for f in ('foundation/scripts', 'modules/ReInterface/rui')) if p not in sys.path]

import rut_paths  # noqa: E402,F401  (finds every scripts folder)

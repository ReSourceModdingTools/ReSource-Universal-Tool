"""Makes the scripts folders of the other levels importable, however this package was started."""

import sys
from pathlib import Path

_FOUNDATION = str(Path(__file__).resolve().parents[4] / 'foundation/scripts')
if _FOUNDATION not in sys.path:
    sys.path.insert(0, _FOUNDATION)
import rut_paths  # noqa: E402,F401  (finds every scripts folder)

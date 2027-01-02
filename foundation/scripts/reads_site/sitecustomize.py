"""Python loads this by itself in every program that RUT starts while it notes what a run uses, see rut_reads."""

import importlib.util
import os
import sys

_here = os.path.dirname(os.path.abspath(__file__))
_scripts = os.path.dirname(_here)
sys.path.append(_scripts)
try:
    import rut_reads

    rut_reads.joined()
finally:
    sys.path.remove(_scripts)
    sys.path[:] = [path for path in sys.path if os.path.abspath(path) != _here]  # the program sees the folders it always had

_own = sys.modules.pop('sitecustomize', None)
_next = importlib.util.find_spec('sitecustomize') if _own else None
if _own:
    sys.modules['sitecustomize'] = _own  # Python looks for it there when this file ends
if _next:
    _next.loader.exec_module(importlib.util.module_from_spec(_next))  # the one of this Python

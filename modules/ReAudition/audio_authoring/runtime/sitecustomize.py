"""Give scripts their own folder on sys.path, which the path file of this runtime leaves out.

The path file keeps the runtime apart from any other Python on the PC. A script still has to find the modules
beside it, exactly as it does with an installed Python.
"""

import os
import sys


def script_folder(arguments):
    """The folder of the script Python was started with, or None for -c, -m and an interactive start."""
    values = iter(arguments[1:])
    for argument in values:
        if argument in ('-c', '-m', '-'):
            return None
        if argument in ('-W', '-X', '--check-hash-based-pycs'):
            next(values, None)
        elif not argument.startswith('-'):
            path = os.path.realpath(argument)
            return path if os.path.isdir(path) else os.path.dirname(path)
    return None


folder = script_folder(sys.orig_argv)
if folder and folder not in sys.path:
    sys.path.insert(0, folder)
del folder

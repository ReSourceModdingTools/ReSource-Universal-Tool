"""The created time of a game package (RPak header, offset 8, a Windows file time); foundation/package_time.hpp in Python.

When 2 loaded packages hold the same asset, the game uses the one of the package with the newer time. So every package
that is written gets the time it is written at, and a changed copy is never older than the package it was made from.
"""

import struct
import time

from rut_scratch import EPOCH

OFFSET = 8


def now():
    return time.time_ns() // 100 + EPOCH


def read(path):
    """The created time of a package file."""
    with open(path, 'rb') as stream:
        return struct.unpack_from('<Q', stream.read(OFFSET + 8), OFFSET)[0]


def renew(package):
    """Date a package in a bytearray: after the time it has now, which is 0 in a new one."""
    older = struct.unpack_from('<Q', package, OFFSET)[0]
    struct.pack_into('<Q', package, OFFSET, max(now(), older + 1))

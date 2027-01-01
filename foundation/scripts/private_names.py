"""Names and IDs that RUT makes up for what it writes; foundation/private_names.hpp in Python, with equal results.

Such a name is made only from what the thing is (its source, its content, the mod or map that owns it), so every PC gives the
same thing the same name and a different thing another one. Never from the time, a random value, a path of this PC or what
else is installed.
"""

import hashlib
import json
import re

import rut_pack_time

DIGITS = 8  # of a digest in a name


def digest(*parts):
    """SHA-256 (hex) of the parts: bytes as they are, text as UTF-8, other values as JSON with sorted keys. Each part is preceded by
    its size, so 'ab' + 'c' is not 'a' + 'bc'."""
    found = hashlib.sha256()
    for part in parts:
        data = part if isinstance(part, bytes) else part.encode() if isinstance(part, str) else json.dumps(part, sort_keys=True).encode()
        found.update(len(data).to_bytes(8, 'little') + data)
    return found.hexdigest()


def package_digest(package):
    """SHA-256 (hex) of what a game package (bytes) holds, without its created time: 2 PCs that make the same package get different times."""
    package, at = memoryview(package), rut_pack_time.OFFSET
    if len(package) < at + 8:
        return hashlib.sha256(package).hexdigest()
    found = hashlib.sha256(package[:at])
    found.update(bytes(8))
    found.update(package[at + 8:])
    return found.hexdigest()


def leaf(name, other):
    """A name from a user or a file as 1 part of an asset route; `other` when nothing of it can be used."""
    return re.sub('[^a-z0-9_]', '_', name.casefold()).strip('_') or other

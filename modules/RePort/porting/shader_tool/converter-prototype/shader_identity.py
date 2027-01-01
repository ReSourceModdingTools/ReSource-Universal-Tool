"""What the name of a converted shader is made from: its HLSL source with its defines and its profile, not the compiled bytes.

Each Windows brings its own d3dcompiler_47.dll, and 2 versions of it can write other bytes for the same source. A name from those
bytes would be another one on every PC with another version, while the scripts and materials of a mod keep the one of the author.
"""

from hashlib import sha256
import re


class Program(bytes):
    """Compiled code that knows the digest of its source."""

    @classmethod
    def of(cls, code, source, profile):
        """source: everything that the compiler reads, with the defines in front of it."""
        made = cls(code)
        made.source = sha256(profile.encode() + b'\0' + source).digest()
        return made


def defines_that_count(defines, source, code, build):
    """Those of these #define lines, which the mesh asks for, that change the code of this source. build(defines) compiles it with others."""
    lines = defines.splitlines(keepends=True)
    return b''.join(line for line in lines if re.search(rb'\b' + re.escape(line.split()[1]) + rb'\b', source)
                    and build(b''.join(other for other in lines if other is not line)) != code)


def shader_identity(*programs):
    """A digest of these programs in this order. A program that was not compiled here is one of a game: its bytes are its source."""
    return sha256(b''.join(getattr(program, 'source', None) or sha256(program or b'').digest() for program in programs)).hexdigest()

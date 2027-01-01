"""What the name of a converted shader is made from: its HLSL source with its defines and its profile, not the compiled bytes.

Each Windows brings its own d3dcompiler_47.dll, and 2 versions of it can write other bytes for the same source. A name from those
bytes would be another one on every PC with another version, while the scripts and materials of a mod keep the one of the author.
"""

from hashlib import sha256


class Program(bytes):
    """Compiled code that knows the digest of its source."""

    @classmethod
    def of(cls, code, source, profile):
        """source: everything that the compiler reads, with the defines in front of it."""
        made = cls(code)
        made.source = sha256(profile.encode() + b'\0' + source).digest()
        return made


def defines_that_count(defines, source, preprocess):
    """Those of these #define lines, which the mesh asks for, that change what the compiler reads. preprocess(text) gives a source
    with its conditions decided, which the language settles and not the version of the compiler."""
    lines = defines.splitlines(keepends=True)

    def read(chosen):
        text = preprocess(b''.join(chosen) + source)
        return b' '.join(b' '.join(line for line in text.splitlines() if not line.lstrip().startswith(b'#line')).split())

    whole = read(lines) if lines else b''
    return b''.join(line for line in lines if read([other for other in lines if other is not line]) != whole)


def shader_identity(*programs):
    """A digest of these programs in this order. A program that was not compiled here is one of a game: its bytes are its source."""
    return sha256(b''.join(getattr(program, 'source', None) or sha256(program or b'').digest() for program in programs)).hexdigest()

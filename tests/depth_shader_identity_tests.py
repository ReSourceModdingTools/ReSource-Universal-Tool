"""Two builds of 1 source shader set give 1 depth shader, so models from different packages go into 1 mod."""

from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import unittest

ROOT = Path(__file__).resolve().parents[1]
PORT = ROOT / 'modules' / 'RePort' / 'porting'
sys.path[:0] = [str(PORT), str(PORT / 'shader_tool' / 'converter-prototype')]

from convert_shader import convert_depth  # noqa: E402


class DepthIdentity(unittest.TestCase):
    def wrapper(self, folder, digest, **kind):
        output = convert_depth(Path('source.msw'), digest, output=Path(folder) / '_'.join(map(str, (digest, *kind.values()))), **kind)
        (path,) = output.rglob('*.msw')
        return path.name, path.read_bytes()

    def test_the_source_build_does_not_change_the_shader(self):
        with TemporaryDirectory() as folder:
            made = set()
            for skinned in (True, False):
                for vsm in (True, False):
                    first = self.wrapper(folder, 'a', skinned=skinned, vsm=vsm)
                    self.assertEqual(first, self.wrapper(folder, 'b', skinned=skinned, vsm=vsm))
                    made.add(first[0])
            self.assertEqual(len(made), 4)


if __name__ == '__main__':
    unittest.main()

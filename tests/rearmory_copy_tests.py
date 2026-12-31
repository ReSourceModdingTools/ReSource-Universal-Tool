"""A change to a weapon of the game is refused with a mark the page acts on, and the same change works in the copy."""

import contextlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "modules/ReArmory/rearmory"))
import rearmory  # noqa: E402
import rearmory_cli  # noqa: E402

TEXT = 'WeaponData\n{\n\t"damage_near_value"\t"20"\n}\n'


def call(*args):
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        code = rearmory_cli.main([str(a) for a in args])
    return code, json.loads(out.getvalue())


class CopyTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        game = self.root / "game"
        game.mkdir()
        (game / rearmory.WRITE_GUARD["read_only_markers"][0]).write_text("{}", encoding="utf-8")
        self.weapon = game / "test_rifle.txt"
        self.weapon.write_text(TEXT, encoding="utf-8")
        self.ops = self.root / "ops.json"
        ops = [{"op": "set", "path": "WeaponData/damage_near_value", "value": "35"}]
        self.ops.write_text(json.dumps(ops), encoding="utf-8")

    def test_change_goes_into_the_copy(self):
        code, result = call("edit", self.weapon, "--in-place", "--ops", self.ops)
        self.assertEqual((code, result["status"], result.get("read_only")), (1, "error", True))
        project = self.root / "test_rifle"
        code, result = call("import", self.weapon, "--project", project, "--folder", self.weapon.parent, "--weapon", "test_rifle")
        self.assertEqual(code, 0, result)
        code, result = call("edit", project, "--in-place", "--ops", self.ops)
        self.assertEqual(code, 0, result)
        self.assertIn('"35"', Path(result["config"]).read_text(encoding="utf-8"))
        self.assertEqual(self.weapon.read_text(encoding="utf-8"), TEXT)

    def test_other_errors_carry_no_mark(self):
        code, result = call("new", "--project", self.root / "new", "--weapon", "bad name")
        self.assertEqual((code, "read_only" in result), (1, False))


if __name__ == "__main__":
    unittest.main()

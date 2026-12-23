"""Offline checks of the NPC data editor core. Usage: python tests/ai_data_tests.py [--game <game folder>]

The file round trips and the known never-picked rules need the installed game; without --game they are skipped.
"""

from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT / "modules/ReBuild/ai_authoring")]
import ai_data  # noqa: E402
from line_text import LineText  # noqa: E402

GAME = None
SELECTOR = "Selector Combat // c\r\n\tTakeCoverFromEnemy health > 0.1\r\n\tChaseEnemy\r\nSelector_End\r\n"


def document(text):
    path = Path(tempfile.mkdtemp()) / "file.txt"
    path.write_bytes(text.encode())
    return LineText.read(path, ai_data.COMMENT)


class Offline(unittest.TestCase):
    def test_never_picked_and_rewrite(self):
        lines = document(SELECTOR)
        self.assertEqual(lines.data(), SELECTOR.encode())
        rules = ai_data.selector_rules(lines)[0][0]["rules"]
        self.assertEqual([rule.get("never", False) for rule in rules], [True, False])
        ai_data.edit_selector(lines, {"op": "rewrite", "line": 1, "schedule": "ChaseEnemy"})
        self.assertEqual(
            lines.data().decode(),
            "Selector Combat // c\r\n\tChaseEnemy health < 0.1\r\n\tTakeCoverFromEnemy\r\n\tChaseEnemy\r\nSelector_End\r\n",
        )

    def test_unknown_task_and_task_limit(self):
        schedule, task = ai_data.names("schedules")[1], ai_data.names("tasks")[1]
        limit = ai_data.schema()["schedule_format"]["max_tasks"]

        def text(tasks):
            rows = "".join(f"\t\t\t{name}\t0\n" for name in tasks)
            return f"Schedule\n\t{schedule}\n\t\tTasks\n{rows}\t\tInterrupts\nEnd_Schedule\n"

        self.assertEqual(ai_data.schedule_blocks(document(text([task] * limit)))[1], [])
        self.assertTrue(ai_data.schedule_blocks(document(text([task] * (limit + 1))))[1])
        self.assertTrue(ai_data.schedule_blocks(document(text(["TASK_NOT_REAL"])))[1])

    def test_map_only_schedule_is_refused(self):
        with self.assertRaises(ValueError):
            ai_data.line_view("schedule", [], target="map")


class ModFolder(unittest.TestCase):
    """A small game and a mod that keeps its files in the second known subfolder."""

    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.addCleanup(self.folder.cleanup)
        self.game, self.mod = Path(self.folder.name) / "source", Path(self.folder.name) / "mod"
        self.sub = ai_data.FORMAT["game_subfolders"][-1]
        self.class_key, self.selector_key = ai_data.SETTINGS["class_key"], ai_data.SETTINGS["selector_key"]
        self.index = "classes\r\n{\r\n\timport npc_a.txt // first\r\n\timport npc_b.txt\r\n}\r\n"
        self.write(self.game, "settings", "classes.txt", self.index)
        self.write(self.game, "settings", "npc_a.txt", f"npc_a\n{{\n\t{self.class_key} npc_a\n\t{self.selector_key} behavior_a\n}}\n")
        self.write(self.game, "settings", "npc_b.txt", f"npc_b\n{{\n\t{self.class_key} npc_a\n}}\n")
        self.write(self.game, "settings", "npc_loose.txt", "npc_loose\n{\n}\n")
        self.write(self.game, "behavior", "behaviors.txt", "behavior_a\n")
        self.write(self.game, "behavior", "behavior_a.txt", "Selector Common\n\tSelectSchedule_Idle\nSelector_End\n")

    def write(self, root, group, name, text):
        path = root / self.sub / ai_data.FORMAT[group]["folder"] / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(text.encode())

    def test_settings_problems(self):
        def messages(name):
            return [row["message"] for row in ai_data.settings_view([self.game], name)["problems"]]

        self.assertEqual(messages("npc_a"), [])
        self.assertEqual(messages("npc_b"), [], "the selector comes from the base class")
        self.assertEqual(
            messages("npc_loose"),
            [ai_data.MESSAGES["no_selector"], ai_data.MESSAGES["unlisted_type"].format(index="classes.txt")],
        )

    def test_unlisted_selector_is_refused(self):
        edit = [{"op": "set", "key": self.selector_key, "value": "behavior_missing"}]
        with self.assertRaises(ValueError):
            ai_data.save_settings([self.game], "npc_a", edit, self.mod)
        self.assertFalse(self.mod.exists())

    def test_new_type_extends_the_mods_own_lists(self):
        self.write(self.mod, "settings", "classes.txt", self.index)
        self.write(self.mod, "behavior", "behaviors.txt", "behavior_a\n")
        written = ai_data.new_type([self.game], "npc_a", "npc_new", self.mod, selector="behavior_new", position=1)
        self.assertEqual({Path(path).relative_to(self.mod).parts[0] for path in written}, {self.sub})
        roots = [self.mod, self.game]
        self.assertEqual(ai_data.index_names(roots), ["npc_a.txt", "npc_new.txt", "npc_b.txt"])
        self.assertEqual(ai_data.behavior_names(roots), ["behavior_a", "behavior_new"])
        view = ai_data.settings_view(roots, "npc_new")
        self.assertEqual((view["selector"], view["problems"]), ("behavior_new", []))


class Installed(unittest.TestCase):
    def setUp(self):
        if GAME is None:
            self.skipTest("no --game folder")

    def files(self, folder):
        return [path for found in ai_data.data_folders(GAME, folder) for path in sorted(found.glob("*.txt"))]

    def test_round_trip(self):
        paths = self.files(ai_data.SETTINGS["folder"])
        self.assertTrue(paths)
        for path in paths:
            with self.subTest(path.name), tempfile.TemporaryDirectory() as out:
                text, bom = ai_data.kv.read_config(path)
                ai_data.parse_keyvalues(text)
                saved = Path(out) / path.name
                ai_data.kv.write_config(saved, ai_data.edit_settings(text, []), bom)
                self.assertEqual(saved.read_bytes(), path.read_bytes())
        for path in self.files(ai_data.BEHAVIOR["folder"]):
            with self.subTest(path.name):
                self.assertEqual(LineText.read(path, ai_data.COMMENT).data(), path.read_bytes())

    def test_known_files(self):
        never = []
        for name in ai_data.behavior_names([GAME]):
            view = ai_data.line_view("selector", [GAME], name)
            self.assertEqual([row for row in view["problems"] if row["level"] == "error"], [], name)
            never += [name for state in view["items"] for rule in state["rules"] if rule.get("never")]
        self.assertEqual(len(never), 5, never)
        view = ai_data.line_view("schedule", [GAME])
        self.assertEqual([row for row in view["problems"] if row["level"] == "error"], [])


if __name__ == "__main__":
    if "--game" in sys.argv:
        at = sys.argv.index("--game")
        GAME = Path(sys.argv[at + 1])
        del sys.argv[at : at + 2]
    unittest.main()

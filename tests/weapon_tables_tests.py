"""ReArmory weapon tables: reading, byte-exact edits, checks and reload commands.

python tests/weapon_tables_tests.py [--game <game folder>]
"""

from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "modules" / "ReArmory" / "rearmory"))

import rearmory  # noqa: E402
import weapon_tables as wt  # noqa: E402

GAME = None
WEAPON = 'WeaponData\r\n{\r\n\t"printname"\t"Test gun"\r\n\t"blast_pattern"\t"wide"\r\n\t"ammo_pool_type"\t"bullet"\r\n\tMods\r\n\t{\r\n\t}\r\n}\r\n'
BLAST = '// head\r\nWeaponBlastPatterns\r\n{\r\n\twide // note\r\n\t{\r\n\t\tbullet_0\t"1 2 0 0"\r\n\t\tbullet_1\t"-1 2 0.5 0"\r\n\t}\r\n}\r\n'
KICK = 'WeaponViewkickPatterns\n{\n\tclimb\n\t{\n\t\tloop_offset "1"\n\t\tstart_max "-1"\n\t\tbullet_0 "0.5 -1 0 0"\n\t\tbullet_1 "-0.25 -1 0 0"\n\t}\n}\n'
IMPACT = 'ImpactTable\n{\n\tSound\n\t{\n\t\tC "hit_concrete"\n\t}\n}\n'
STATUS = "slow\nstim\n"
POOLS = "bullet\nspecial\n//_count\n"
SCRIPT = '''global function RegisterModWeapon
global function RegisterCustomWeaponDamageDef
global struct CustomWeaponData
{
	string className
	int tier
	array<string> baseMods
	float lowWeaponChance
	string name = ""
	bool isCP
}
void function RegisterModWeapon( CustomWeaponData weaponData, bool enableGroundLoot = true ) {}
void function RegisterCustomWeaponDamageDef( string weaponRef, string name = "Unknown" ) {}
void function Use() { StatusEffect_AddTimed( p, eStatusEffect.slow, 1, 1, 0 ) } // eStatusEffect.not_real
'''


def messages(result, level=None):
    return [f["message"] for f in result["findings"] if level in (None, f["level"])]


class Tables(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.game = Path(temp.name) / "game"
        base = self.game / wt.DATA["roots"][0]
        self.put(base, wt.DATA["weapon_folder"] + "/mp_weapon_test.txt", WEAPON)
        for table, text in (("blast", BLAST), ("viewkick", KICK), ("status", STATUS), ("ammo_pool", POOLS)):
            self.put(base, wt.TABLES[table]["files"][0], text)
        self.put(base, wt.TABLES["impact"]["folder"] + "/default.txt", IMPACT)
        self.put(base, wt.DATA["script_folder"] + "/sh_test.nut", SCRIPT)
        self.project = Path(temp.name) / "project"
        rearmory.import_weapon(base / wt.DATA["weapon_folder"] / "mp_weapon_test.txt", self.project, namespace="test_ns")

    def put(self, base, relative, text):
        path = base / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(text.encode())

    def own(self, table):
        return self.project / wt.DATA["project_folder"] / wt.TABLES[table]["files"][0]

    def edit(self, table, *ops):
        return wt.edit(self.project, table, list(ops), self.game)

    def load(self, table, record=None):
        return wt.load(self.project, self.game, table, record)

    def test_read_points_and_users(self):
        blast = self.load("blast")
        self.assertEqual(blast["selected"], "wide")
        self.assertEqual(blast["records"][0]["used_by"], ["mp_weapon_test"])
        self.assertEqual([(p["x"], p["y"]) for p in blast["records"][0]["points"]], [(1, 2), (-1, 2)])
        kick = self.load("viewkick")["records"][0]
        self.assertEqual([(p["x"], p["y"]) for p in kick["points"]], [(0.5, -1), (0.25, -2)])

    def test_edit_keeps_every_other_byte(self):
        stock = (self.game / wt.DATA["roots"][0] / wt.TABLES["blast"]["files"][0])
        self.edit("blast", dict(op="set", record="wide", key="bullet_1", value="3 4 0 0"))
        self.assertEqual(self.own("blast").read_bytes().decode(), BLAST.replace("-1 2 0.5 0", "3 4 0 0"))
        self.assertEqual(stock.read_bytes().decode(), BLAST)
        self.assertEqual(self.load("blast")["file"]["origin"], "project")
        self.edit("blast", dict(op="revert"))
        self.assertFalse(self.own("blast").exists())

    def test_add_rename_delete(self):
        self.edit("blast", dict(op="add", name="tight", copy_of="wide"), dict(op="add_entry", record="tight", value="9 9 0 0"))
        records = self.load("blast")["records"]
        self.assertEqual([r["name"] for r in records], ["wide", "tight"])
        self.assertEqual([r["key"] for r in records[1]["rows"]], ["bullet_0", "bullet_1", "bullet_2"])
        self.edit("blast", dict(op="rename", record="tight", name="narrow"), dict(op="delete", record="narrow"))
        self.assertEqual(self.own("blast").read_bytes().decode(), BLAST)
        with self.assertRaises(ValueError):
            self.edit("blast", dict(op="add", name="wide"))

    def test_limits_and_types(self):
        table = wt.TABLES["blast"]
        ops = [dict(op="add", name=f"p{i}", copy_of="wide") for i in range(table["max_records"])]
        self.edit("blast", *ops, dict(op="set", record="wide", key="bullet_0", value="1 2"))
        errors = messages(self.load("blast"), "error")
        self.assertTrue(any("engine takes" in m for m in errors), errors)
        self.assertTrue(any("needs 4 numbers" in m for m in errors), errors)
        self.edit("viewkick", dict(op="set", record="climb", key="loop_offset", value="9"))
        self.assertTrue(any("jumps back" in m for m in messages(self.load("viewkick"), "error")))

    def test_missing_name_blocks_export(self):
        self.edit("blast", dict(op="rename", record="wide", name="other"))
        self.assertTrue(any("wide is used by mp_weapon_test" in m for m in messages(self.load("blast"), "error")))
        self.assertTrue(any(f["level"] == "error" for f in wt.project_findings(self.project, self.game)))

    def test_name_lists(self):
        self.edit("status", dict(op="add", name="frozen"))
        self.assertEqual(self.own("status").read_bytes().decode(), STATUS + "frozen\n")
        self.edit("status", dict(op="rename", record="stim", name="haste"), dict(op="delete", record="frozen"))
        self.assertEqual(self.own("status").read_bytes().decode(), "slow\nhaste\n")
        result = self.load("status")
        self.assertIn("haste", result["unused"])
        self.assertFalse(any("not_real" in m for m in messages(result)), "names in comments are not used")
        self.edit("ammo_pool", dict(op="add", name="arrow"))
        self.assertEqual([r["name"] for r in self.load("ammo_pool")["records"]], ["bullet", "special", "arrow"])

    def test_terminator_stays_last(self):
        table = wt.TABLES["cooldown"]
        text = wt._edit_names(table, "a\r\n" + table["terminator"] + "\r\n", dict(op="add", name="b"))
        self.assertEqual(text, "a\r\nb\r\n" + table["terminator"] + "\r\n")

    def test_impact_table_is_a_new_file(self):
        self.edit("impact", dict(op="add", name="mine"), dict(op="set", record="mine", key="Sound/M", value="hit_metal"))
        result = self.load("impact", "mine")
        self.assertEqual({r["key"]: r["value"] for r in next(r for r in result["records"] if r["name"] == "mine")["rows"]}, {"Sound/C": "hit_concrete", "Sound/M": "hit_metal"})
        with self.assertRaises(ValueError):
            self.edit("impact", dict(op="delete", record="default"))
        with self.assertRaises(ValueError):
            self.edit("impact", dict(op="add", name="../escape"))
        self.edit("impact", dict(op="delete", record="mine"))
        self.assertFalse(any(r["name"] == "mine" for r in self.load("impact")["records"]))

    def test_reload_rows(self):
        for table in wt.TABLES:
            row = wt.live_reload(table)
            self.assertTrue(row["server"] or row["client"] or row["restart"], table)
        with self.assertRaises(ValueError):
            wt.live_reload("status", {})  # nothing to send: the game needs a restart


class Installed(unittest.TestCase):
    """Every table of a real install reads, and an edit there and back restores the bytes."""

    def setUp(self):
        if not GAME:
            self.skipTest("no --game")

    def test_read(self):
        for table in wt.TABLES:
            with self.subTest(table):
                self.assertTrue(wt.load(None, GAME, table)["records"])

    def test_round_trip(self):
        for table in wt.TABLES.values():
            path, _, _ = wt.locate(table, None, GAME, table.get("default_record"))
            if table.get("per_file") or path is None:
                continue
            with self.subTest(table["id"]):
                text, _ = rearmory.read_config(path)
                change = wt._edit_names if table["kind"] == "names" else wt._edit_keyvalues
                more = change(table, text, dict(op="add", name=table.get("name_prefix", "") + "rearmory_test"))
                self.assertNotEqual(more, text)
                self.assertEqual(change(table, more, dict(op="delete", record=table.get("name_prefix", "") + "rearmory_test")), text)


if __name__ == "__main__":
    if "--game" in sys.argv:
        at = sys.argv.index("--game")
        GAME = sys.argv[at + 1]
        del sys.argv[at : at + 2]
    unittest.main()

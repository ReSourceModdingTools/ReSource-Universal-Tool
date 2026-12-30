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


class WeaponFile(unittest.TestCase):
    """The weapon file itself: no change means the same bytes, and Revert all brings the first bytes back."""

    # CRLF, a byte order mark, a comment and a byte that is not UTF-8.
    RAW = b"\xef\xbb\xbf" + (
        'WeaponData\r\n{\r\n\t"printname"\t"Gun"\r\n\t"weapon_type_flags" "A"\r\n\t"damage_near_value"\t"20" // near\r\n\t"fire_rate" "5.5"\r\n\t"ammo_clip_size" "10"\r\n'
        '\t"is_semi_auto" "1"\r\n\tMods\r\n\t{\r\n\t\tbig_mag\r\n\t\t{\r\n\t\t\t"ammo_clip_size" "++8"\r\n\t\t}\r\n\t\tpainted_red\r\n\t\t{\r\n\t\t\t"skin" "2"\r\n\t\t}\r\n\t}\r\n}\r\n// caf'
    ).encode() + b"\xe9\r\n"

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name)
        self.corpus = self.folder / "corpus"
        self.corpus.mkdir()
        source = self.corpus / "mp_weapon_a.txt"
        source.write_bytes(self.RAW)
        for name, kind, damage in (("b", "A", 40), ("c", "B", 900)):
            (self.corpus / f"mp_weapon_{name}.txt").write_text(f'WeaponData\n{{\n"weapon_type_flags" "{kind}"\n"damage_near_value" "{damage}"\n"fire_mode" "mode_{name}"\n}}\n')
        self.project = self.folder / "project"
        rearmory.import_weapon(source, self.project, namespace="ns")
        self.file = self.project / rearmory.project_info(self.project)["manifest"]["config"]

    def stats(self, *mods):
        return rearmory.stats(self.project, apply=list(mods), corpus=[self.corpus])

    def row(self, result, part, key):
        return next(r for r in result[part] if r.get("id", r["key"] if "key" in r else None) == key)

    def test_unchanged_text_keeps_every_byte(self):
        self.assertEqual(self.file.read_bytes(), self.RAW)
        rearmory.write_text(self.project, rearmory.load_document(self.project)["text"])
        self.assertEqual(self.file.read_bytes(), self.RAW)
        self.assertFalse(self.stats()["changed"])

    def test_revert_brings_the_first_bytes_back(self):
        for value in ("21", "22"):
            rearmory.edit(self.project, [dict(op="set", path=["WeaponData", "damage_near_value"], value=value)])
        self.assertIn(b"// near", self.file.read_bytes())
        self.assertTrue(self.stats()["changed"])
        rearmory.revert(self.project)
        self.assertEqual(self.file.read_bytes(), self.RAW)
        self.assertFalse(self.stats()["changed"])

    def test_nothing_to_revert_is_reported(self):
        with self.assertRaises(ValueError):
            rearmory.revert(self.project)

    def test_a_copy_does_not_take_the_original_along(self):
        rearmory.edit(self.project, [dict(op="set", path=["WeaponData", "damage_near_value"], value="21")])
        rearmory.duplicate_project(self.project, self.folder / "copy", "mp_weapon_copy")
        self.assertFalse(rearmory.is_changed(self.folder / "copy"))

    def test_mods_show_in_the_stats(self):
        result = self.stats("big_mag")
        magazine = self.row(result, "stats", "magazine")
        self.assertEqual((magazine["value"], magazine["delta"]), (18, 8))
        effects = {m["name"]: (m["label"], m["effect"]) for m in result["mods"]}
        self.assertEqual(effects["big_mag"], ("Big mag", dict(stat="magazine", value=18)))
        self.assertEqual(effects["painted_red"], ("Painted red", dict(settings=1)))

    def test_ranges_come_from_weapons_of_the_same_kind(self):
        near = self.row(self.stats(), "edit", "damage_near_value")
        self.assertEqual((near["value"], near["range"]["min"], near["range"]["max"]), ("20", 20, 40))

    def test_fire_mode_choices(self):
        choices = self.row(self.stats(), "edit", "fire_mode")["choices"]
        self.assertEqual([c["label"] for c in choices if c["selected"]], ["Semi-auto"])
        self.assertEqual(next(c["set"] for c in choices if c["label"] == "Automatic"), {"is_semi_auto": "0"})
        self.assertIn("mode_b", [c["label"] for c in choices])

    def test_reload_commands(self):
        self.assertEqual(self.stats()["reload"]["kind"], wt.DATA["weapon_reload"])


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

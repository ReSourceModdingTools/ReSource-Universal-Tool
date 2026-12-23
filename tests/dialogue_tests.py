"""Offline checks of event variant sets and the dialogue module. Usage: python tests/dialogue_tests.py [--game <game folder>]

Checks against the real scripts and environment file need the installed game; without --game they are skipped.
"""

import json
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "modules/ReAudition/audio_authoring"), str(ROOT / "modules/ReAudition/dialogue")]
import dialogue_mod  # noqa: E402
import dialogue_tables as tables  # noqa: E402
import event_variants as sets  # noqa: E402
from script_index import ScriptIndex, condition  # noqa: E402

GAME = None
ENVIRONMENTS = """// comment
{ name: "default" emitter_suffixes: [ "_ext" ] emitter_controllers: { Reverb: 0.0 } }
{ name: "room" emitter_suffixes: [ "_intsm" "_int" ] }
{ name: "closet" inherit: "room" }
{ name: "void" emitter_suffixes: [] }
"""
SCRIPTS = {
    "scripts.rson": """When: "SERVER || CLIENT"
Scripts:
[
    sh_sp_dialogue.gnut // comment
    sh_dialogue.gnut
]
When: "SERVER"
Scripts:
[
    conversation/_survival_commentary.gnut
]
""",
    "sh_sp_dialogue.gnut": """global function RegisterCSVDialogue
global function RegisterDisabledBattleChatterEvents
global const PRIORITY_LOW = 5 // low
struct { array<string> validPerspectives = ["", "solo"] } file
void function RegisterCSVDialogue( asset dt )
{
}
void function RegisterDisabledBattleChatterEvents( array<string> disabledEvents )
{
}
void function Uses( entity e )
{
    Time(); IsValid( e ); RandomFloat( 1.0 ); e.IsPlayer(); GetGameState()
}
""",
    "sh_dialogue.gnut": """global function RegisterConversation
global const int VO_PRIORITY_GAMEMODE = 800
void function RegisterConversation( string conversation, int priority, float debounceTime = 1.0, int range = 0, array<string> inherited = [] )
{
}
""",
    "conversation/_survival_commentary.gnut": """global function PlayBattleChatterLineToSpeakerAndTeam
global function AddCallback_OnPlayerKilled
global function AddCallback_GameStateEnter
global function AddCallback_Ask
global enum eGameState
{
    Playing,
    Epilogue
}
#if CLIENT
global function OnlyClient
void function OnlyClient()
{
}
#endif
void function PlayBattleChatterLineToSpeakerAndTeam( entity speakingPlayer, string chatterLine, entity addressee = null )
{
}
void function AddCallback_OnPlayerKilled( void functionref( entity victim, entity attacker, var damageInfo ) callbackFunc )
{
}
void function AddCallback_GameStateEnter( int gameState, void functionref() callbackFunc )
{
}
void function AddCallback_Ask( bool functionref( entity ) callbackFunc )
{
}
""",
}


def fake_game():
    root = Path(tempfile.mkdtemp())
    for name, text in SCRIPTS.items():
        path = root / tables.RULES["script_root"] / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
    return root


def lines(*names):
    return tables.apply_edits(tables.new_table("dialogue"), [{"op": "add", "row": {"name": n, "alias": "diag_mp_%voice%_" + n + "_%perspective%"}} for n in names])


class Variants(unittest.TestCase):
    def setUp(self):
        self.table = sets.environment_table(ENVIRONMENTS)

    def test_inherit_and_order(self):
        self.assertEqual(self.table["environments"]["closet"], ["_intsm", "_int"])
        self.assertEqual(self.table["environments"]["void"], [])
        self.assertEqual(sets.search_order(self.table, "room", True), ["_enemy_intsm", "_intsm", "_enemy_int", "_int", "_enemy", ""])
        self.assertEqual(self.table["catalog"][-2:], ["", "_enemy"])

    def test_pick(self):
        names = ["Shot", "shot_int", "Shot_enemy"]
        self.assertEqual(sets.resolve(names, "Shot", self.table, "room", True)["plays"], "shot_int")
        self.assertEqual(sets.resolve(names, "Shot", self.table, "void", True)["plays"], "Shot_enemy")
        self.assertEqual(sets.resolve(names, "Shot", self.table, "void", False)["plays"], "Shot")

    def test_build(self):
        project = {"events": {"Shot": {"actions": [{"layers": ["a"], "gain_db": 0}]}, "shot_INT": {"actions": []}}}
        built, report = sets.build_set(project, "shot", self.table, overrides={"_enemy": {"gain_db": 3}, "_intsm": {"bus": 1}})
        self.assertEqual(report["kept"], ["shot_INT"])
        self.assertEqual(built["events"]["Shot_enemy_intsm"]["actions"][0], {"layers": ["a"], "gain_db": 3, "bus": 1})
        self.assertEqual(built["events"]["Shot_intsm"]["actions"][0]["gain_db"], 0)
        self.assertNotIn("Shot_enemy", project["events"])
        self.assertEqual(len(report["added"]), 2 * 4 - 2)
        linked, _ = sets.build_set(project, "Shot", self.table, ["_enemy"], mode="link")
        self.assertEqual(linked["events"]["Shot_enemy"], {"actions": [{"event": "Shot"}]})
        with self.assertRaises(ValueError):
            sets.build_set(built, "Shot_enemy", self.table)

    def test_swapped_names_and_mask(self):
        report = sets.variant_report(["Shot", "Shot_int_enemy"], "Shot", self.table)
        self.assertEqual(report["neverPicked"], [{"event": "Shot_int_enemy", "rename": "Shot_enemy_int"}])
        rows = "".join(f'{{ name: "e{i}" emitter_suffixes: [ "_s{i}" ] }}\n' for i in range(40))
        self.assertTrue(sets.environment_table('{ name: "default" }\n' + rows)["clashes"])

    def test_bad_files(self):
        for text in ('{ name: "room" }', '{ name: "default" }{ name: "a" inherit: "b" }', '{ name: "default"'):
            with self.assertRaises(ValueError):
                sets.environment_table(text)


class Dialogue(unittest.TestCase):
    def test_round_trip_and_edits(self):
        table = tables.apply_edits(lines("a", "b"), [
            {"op": "set", "at": 0, "values": {"dialogue": 'Say "hi", now', "priority": 5}},
            {"op": "move", "at": 1, "to": 0},
        ])
        path = Path(tempfile.mkdtemp()) / "t.csv"
        path.write_bytes(tables.table_text(table).encode())
        self.assertEqual(tables.read_table(path), table)
        self.assertEqual([row["name"] for row in table["rows"]], ["b", "a"])
        with self.assertRaises(ValueError):
            tables.apply_edits(table, [{"op": "set", "at": 0, "values": {"priority": "high"}}])

    def test_checks(self):
        self.assertFalse(tables.check_table(lines("a", "a", "b"))["errors"])
        self.assertTrue(tables.check_table(lines("a", "b", "a"))["errors"])
        self.assertTrue(tables.check_table(lines("a"), taken={"a": "stock"})["errors"])
        events = ["diag_mp_bob_a_1p", "diag_mp_bob_a_3p", "diag_mp_amy_a_1p"]
        report = tables.check_table(lines("a"), events=events)
        self.assertEqual(report["voices"], ["amy", "bob"])
        self.assertEqual([name for row in report["missingEvents"] for name in row["events"]], ["diag_mp_amy_a_3p"])

    def test_scripts(self):
        self.assertTrue(condition("SERVER && !CLIENT", {"SERVER": True}))
        self.assertFalse(condition("(false)", {}))
        game = fake_game()
        server, client = (ScriptIndex(game, side, tables.RULES) for side in ("SERVER", "CLIENT"))
        self.assertIn("AddCallback_OnPlayerKilled", server.callbacks())
        self.assertNotIn("AddCallback_Ask", server.callbacks())
        self.assertNotIn("OnlyClient", server.functions)
        self.assertNotIn("AddCallback_OnPlayerKilled", client.functions)
        self.assertEqual(tables.priorities(server), {"PRIORITY_LOW": 5})

    def document(self, **changes):
        doc = dialogue_mod.new_document("My.Lines")
        doc.update(changes)
        folder = Path(tempfile.mkdtemp())
        (folder / "lines.csv").write_bytes(tables.table_text(lines("bc_new")).encode())
        doc["tables"] = [{"file": "lines.csv"}]
        (folder / "doc.json").write_text(json.dumps(doc), encoding="utf-8")
        return dialogue_mod.load_document(folder / "doc.json")

    def test_generate(self):
        trigger = {
            "callback": {"function": "AddCallback_OnPlayerKilled"},
            "if": "attacker != victim",
            "chance": 0.5,
            "cooldown": 10,
            "per": "attacker",
            "play": [{"function": "PlayBattleChatterLineToSpeakerAndTeam", "args": {"speakingPlayer": "attacker", "chatterLine": "bc_new"}}],
        }
        state = {
            "callback": {"function": "AddCallback_GameStateEnter", "args": {"gameState": "eGameState.Playing"}},
            "play": [{"function": "RegisterConversation", "args": {"conversation": "talk", "priority": 1}}],
        }
        doc, loaded = self.document(
            triggers=[trigger, state], conversations=[{"name": "talk", "priority": "VO_PRIORITY_GAMEMODE"}], disabled_lines=["bc_new"]
        )
        result = dialogue_mod.generate(doc, loaded, fake_game())
        self.assertEqual(result["errors"], [])
        script = next(text for name, text in result["files"].items() if name.endswith(".gnut"))
        for text in (
            'RegisterCSVDialogue( $"datatable/my_lines/lines.rpak" )',
            'RegisterConversation( "talk", VO_PRIORITY_GAMEMODE )',
            'RegisterDisabledBattleChatterEvents( [ "bc_new" ] )',
            "AddCallback_OnPlayerKilled( RUTDialogue_My_Lines_Trigger1 )",
            "AddCallback_GameStateEnter( eGameState.Playing, RUTDialogue_My_Lines_Trigger2 )",
            "entity0_0.IsPlayer()",
        ):
            self.assertIn(text, script)

    def test_refuses_unknown_names(self):
        play = {"function": "PlayBattleChatterLineToSpeakerAndTeam", "args": {"speakingPlayer": "attacker", "chatterLine": "bc_new"}}
        good = {"callback": {"function": "AddCallback_OnPlayerKilled"}, "play": [play]}
        for bad in (
            {**good, "callback": {"function": "AddCallback_Nothing"}},
            {**good, "side": "CLIENT"},
            {**good, "if": "nobody.IsPlayer()"},
            {**good, "if": "true ) DoEvil(); if ( true"},
            {**good, "chance": 2},
            {**good, "play": [{**play, "args": {"chatterLine": "bc_new"}}]},
            {**good, "callback": {"function": "AddCallback_GameStateEnter", "args": {"gameState": "eGameState.Nope"}}},
        ):
            doc, loaded = self.document(triggers=[bad])
            self.assertTrue(dialogue_mod.generate(doc, loaded, fake_game())["errors"], bad)


class Installed(unittest.TestCase):
    def setUp(self):
        if not GAME:
            self.skipTest("no --game folder")

    def test_environment_file(self):
        table = sets.load_table([GAME])
        self.assertTrue(table["suffixes"])
        self.assertEqual(len(table["catalog"]), 2 * (len(table["suffixes"]) + 1))

    def test_real_scripts(self):
        server = ScriptIndex(GAME, "SERVER", tables.RULES)
        for name in (*tables.RULES["functions"].values(), "PlayBattleChatterLineToSpeakerAndTeam"):
            self.assertIn(name, server.functions)
        self.assertIn("AddCallback_OnPlayerKilled", server.callbacks())
        self.assertTrue(tables.priorities(server) and tables.priorities(server, "conversation"))
        where = tables.RULES["perspective_list"]
        self.assertTrue(server.string_list(where["file"], where["name"]))


if __name__ == "__main__":
    if "--game" in sys.argv:
        at = sys.argv.index("--game")
        GAME = Path(sys.argv[at + 1])
        del sys.argv[at : at + 2]
    unittest.main()

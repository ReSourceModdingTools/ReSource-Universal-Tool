"""Every operator of the format has a place in ReIgnite's settings: Amount, Look or Motion.

Checks modules/ReIgnite/operator_layout.json against the operator schema the editor reads.
Run: python tests/reignite_operator_layout_tests.py
"""
import json
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
GROUPS = {"Amount", "Look", "Motion"}
INT, COLOR, VECTOR, BOOL = 2, 8, 10, 4


def load(path):
    return json.loads((ROOT / path).read_text(encoding="utf-8"))


class OperatorLayout(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        schema = load("modules/RePort/porting/efct_s3_operator_schemas.json")["operators"]
        cls.fields = {f"{group}/{name}".lower(): {f[3]: f for f in variant["fields"]}
                      for name, op in schema.items() for group, variant in op["variants"].items()}
        cls.sizes = {f"{group}/{name}".lower(): len(variant["defaultHex"]) // 2
                     for name, op in schema.items() for group, variant in op["variants"].items()}
        layout = load("modules/ReIgnite/operator_layout.json")
        cls.attributes = {a["id"]: a for a in layout["attributes"]}
        cls.operators = {name.lower(): op for name, op in layout["operators"].items()}

    def test_every_operator_is_covered(self):
        self.assertEqual(set(self.fields) - set(self.operators), set(), "operators without a group")
        self.assertEqual(set(self.operators) - set(self.fields), set(), "entries for no operator of the format")

    def test_every_operator_lands_in_a_group(self):
        for name, op in self.operators.items():
            with self.subTest(name):
                if "by" in op:
                    self.assertEqual(self.fields[name][op["by"]][1], INT)
                    self.assertIn(str(op["by"]), op["values"])
                else:
                    self.assertIn(op["group"], GROUPS)

    def test_attributes(self):
        self.assertEqual(sorted(self.attributes), list(range(25)))
        for a in self.attributes.values():
            self.assertIn(a["group"], GROUPS)
        names = [a["name"] for a in self.attributes.values()]
        self.assertEqual(len(names), len(set(names)))

    def test_rows_name_real_fields(self):
        for name, op in self.operators.items():
            fields = self.fields[name]
            labels = [r["name"] for r in op.get("rows", [])]
            self.assertEqual(len(labels), len(set(labels)), name)
            for row in op.get("rows", []):
                with self.subTest(f"{name}: {row['name']}"):
                    for token in re.findall(r"\{(\d+)\}", row["name"]):
                        self.assertIn(token, op["values"])
                    self.assertTrue(row.get("curve") or row.get("at"))
                    for at in row.get("at", []):
                        self.assertIn(at, fields)
                    if len(row.get("at", [])) == 2:
                        self.assertEqual(*[fields[at][1] for at in row["at"]])
                        self.assertNotEqual(fields[row["at"][0]][1], VECTOR)
                    if isinstance(row.get("unit"), dict):
                        self.assertEqual(fields[row["unit"]["by"]][1], BOOL)
            for at in list(op.get("values", {})) + list(op.get("choices", {})):
                self.assertEqual(fields[int(at)][1], INT, name)

    def test_same_operator_twice_is_told_apart(self):
        # An operator that names what it drives has that name in every main row.
        for name, op in self.operators.items():
            if "by" in op:
                self.assertTrue(any("{%d}" % op["by"] in r["name"] for r in op["rows"]), name)

    def test_curves(self):
        curves = {n: o["curve"] for n, o in self.operators.items() if "curve" in o}
        self.assertTrue(curves)
        for name, c in curves.items():
            fields, end = self.fields[name], c["points"] * c["stride"]
            self.assertLessEqual(end, self.sizes[name])
            self.assertEqual(min(fields), end, f"{name}: the points end where the 1st setting starts")
            self.assertEqual(c["value"] + 4 * c["parts"], c["stride"])
            for key in ("by", "how", "length", "in_lives", "loop"):
                self.assertIn(c[key], fields)
            for at in c["range"]:
                self.assertIn(at, fields)


if __name__ == "__main__":
    unittest.main()

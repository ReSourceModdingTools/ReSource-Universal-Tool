"""The parts of the mod's scripts and settings that follow from the catalog."""

from .catalog import GUNS
from .kv import parse, quote

STATS = ('stat_damage', 'stat_accuracy', 'stat_range', 'stat_rof', 'ammo_clip_size')
STATS_SCRIPT = """untyped

global function TF2Loadout_UpdateWeaponStats

// Damage, accuracy, range, fire rate and magazine, as Titanfall 2 shows them.
array function TF2Loadout_SourceWeaponStats(table record)
{
 if (!("sourceClass" in record))
  return []
 switch (expect string(record.sourceClass))
 {
%s }
 return []
}

void function TF2Loadout_UpdateWeaponStats(var menu, table record, table comparison)
{
 array values = TF2Loadout_SourceWeaponStats(record)
 array previous = TF2Loadout_SourceWeaponStats(comparison)
 array titles = ["DAMAGE", "ACCURACY", "RANGE", "FIRE RATE", "MAGAZINE"]
 for (int index = 0; index < 5; index++)
 {
  var panel = Hud_GetChild(menu, index < 4 ? "TF2CircularStat" + index : "TF2NumberStat0")
  Hud_SetVisible(panel, values.len() == 5)
  if (values.len() != 5)
   continue
  int value = expect int(values[index])
  var rui = Hud_GetRui(panel)
  RuiSetString(rui, "titleText", expect string(titles[index]))
  RuiSetString(rui, "valueText", string(value))
  if (index == 4)
   continue
  int oldValue = previous.len() == 5 ? expect int(previous[index]) : value
  if (oldValue == 0)
   oldValue = value
  int baseValue = value < oldValue ? value : oldValue
  int endValue = value > oldValue ? value : oldValue
  RuiSetBool(rui, "isPositive", value >= oldValue)
  RuiSetFloat(rui, "barFrac", clamp(float(baseValue) / 100.0, 0.0, 1.0))
  RuiSetFloat(rui, "extensionFrac", clamp(float(endValue) / 100.0, 0.0, 1.0))
 }
}
"""


def weapon_stats(game, name):
    text, config = game.config(name)
    values = {k: config.get(k, 0) for k in STATS}
    weapon = next(n for n in parse(text) if n.children)
    for block in weapon.children:
        if block.key.casefold() == 'mp_base':
            values.update({n.key: n.value for n in block.children if n.key in values and n.value is not None})
    return [int(float(values[k])) for k in STATS]


def stats_script(game, catalog):
    names = sorted({row['sourceClass'] for group in GUNS for row in catalog[group].values()})
    return STATS_SCRIPT % ''.join(f'  case "{n}": return {weapon_stats(game, n)}\n' for n in names)


def mod_vdf(info, convars=(), texts=()):
    """convars: [(name, help text, {default, min, max})], saved with the player's settings. texts: the localization files."""
    rows = ''.join(f'    {quote(k)} {quote(v)}\n' for k, v in info.items())
    if convars:
        rows += '    "ConVars"\n    {\n'
        for name, text, values in convars:
            rows += f'        {quote(name)}\n        {{\n            "flags" "ARCHIVE|RELEASE"\n            "helpText" {quote(text)}\n'
            rows += '            "Values"\n            {\n' + ''.join(f'                {quote(k)} {quote(v)}\n' for k, v in values.items())
            rows += '            }\n        }\n'
        rows += '    }\n'
    if texts:
        rows += '    "LocalizationFiles"\n    {\n' + ''.join(f'        {quote(n)} "1"\n' for n in texts) + '    }\n'
    return f'"Mod"\n{{\n{rows}}}\n'


def saved_choices(catalog):
    saved, defaults = catalog['_persistence'], catalog['_defaults']
    rows = [(saved['active'], 'Selected Titanfall pilot loadout slot', dict(default=0, min=0, max=len(defaults) - 1))]
    for number, (slot, default) in enumerate(zip(saved['slots'], defaults), 1):
        rows += [
            (slot['name'], f'Pilot loadout {number} display name', dict(default=default['name'])),
            (slot['data'], f'Pilot loadout {number} catalog selections', dict(default='')),
        ]
    if 'boost' in saved:
        rows.append((saved['boost'], 'Selected Titanfall boost', dict(default=saved['firstBoost'])))
    return rows


def script_list(groups):
    """groups: [(where, [script])]"""
    return '\n'.join(f'When: "{where}"\nScripts:\n[\n' + ''.join(f'    {n}\n' for n in names) + ']\n' for where, names in groups)

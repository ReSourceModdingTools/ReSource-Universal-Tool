"""Facts from the source models of the guns: the parts that attachments and mods show on the gun in the menu."""

from collections import namedtuple
import json
import re

from resource_model.model import parse_model

from .catalog import GUNS, model_facts, squirrel
from .kv import parse

Part = namedtuple('Part', 'name base shapes')  # shapes: for every choice, whether it has any mesh.


def body_parts(model):
    parts = parse_model(model['path'].read_bytes()).bodyparts if model else []
    return [Part(p.name, p.base, tuple(m.vertex_count > 0 for m in p.models)) for p in parts]


def mod_settings(text):
    """{mod: its values} of a weapon config."""
    weapon = next(n for n in parse(text) if n.children)
    blocks = [n for n in weapon.children if n.key.casefold() == 'mods']
    for node in weapon.children:
        if node.key.casefold() == 'mp_base':
            blocks += [n for n in node.children if n.key.casefold() == 'mods']
    mods = {}
    for block in blocks:
        for mod in block.children:
            mods.setdefault(mod.key, {}).update({n.key: n.value for n in mod.children if n.value is not None})
    return mods


def bindings(config, world, view):
    """{number in the config: (part index, part)}. The config names parts of the model in the hands. Some have another name in the
    world model; then the part at the same place is used, if everything before it is the same in both."""
    names = {p.name: i for i, p in enumerate(world)}
    view_names = {p.name: i for i, p in enumerate(view)}
    aligned = view and all(names[n] == i for n, i in view_names.items() if n in names)
    out = {}
    for key, name in config.items():
        if match := re.fullmatch(r'bodygroup(\d+)_name', key):
            index = names.get(name)
            if index is None and aligned and name in view_names:
                index = view_names[name]
                if [p[1:] for p in view[: index + 1]] != [p[1:] for p in world[: index + 1]]:
                    continue
            if index is not None:
                out[int(match[1])] = index, world[index]
    return out


def profiles(game, catalog):
    """{source weapon: {base: parts, mods: {mod: parts}}}"""
    out = {}
    for name in dict.fromkeys(n for group in GUNS for n in catalog[group]):
        text, config = game.config(name)
        world, view = (model_facts(game, config.get(k)) for k in ('playermodel', 'viewmodel'))
        if not world:
            continue
        found = bindings(config, body_parts(world), body_parts(view))

        def row(number, state):
            index, part = found[number]
            return dict(name=part.name, index=index, count=len(part.shapes), state=int(state))

        mods = {}
        for mod, values in mod_settings(text).items():
            rows = [row(int(m[1]), v) for k, v in values.items() if (m := re.fullmatch(r'bodygroup(\d+)_set', k)) and int(m[1]) in found]
            if rows:
                mods[mod] = rows
        out[name] = dict(base=[row(n, config.get(f'bodygroup{n}_set', 0)) for n in sorted(found)], mods=mods)
    return out


def bodygroup_script(rows):
    cases = ''.join(f' case {json.dumps(k)}: return {squirrel(v)}\n' for k, v in rows.items() if v['base'])
    return BODYGROUPS % dict(cases=cases)


BODYGROUPS = """untyped

global function TF2PilotPreview_ApplyBodygroups

table function TF2PilotPreview_BodygroupProfile(string sourceClass)
{
 switch (sourceClass)
 {
%(cases)s }
 return {}
}

void function TF2PilotPreview_SetSourceBodygroup(entity model, table group)
{
 int bodygroup = expect int(group.index)
 // A name that the model lacks gives the first part, which must not change.
 if (model.FindBodygroup(expect string(group.name)) != bodygroup)
  return
 int state = expect int(group.state)
 int sourceCount = expect int(group.count)
 if (state < 0 || state >= sourceCount || state >= model.GetBodygroupModelCount(bodygroup))
  return
 model.SetBodygroupModelByIndex(bodygroup, state)
}

// The parts of the gun itself first, then those of the chosen mods.
void function TF2PilotPreview_ApplyBodygroups(entity model, string sourceClass, string selectedMods)
{
 if (!IsValid(model))
  return
 table profile = TF2PilotPreview_BodygroupProfile(sourceClass)
 if (!("base" in profile))
  return
 array defaults = expect array(profile.base)
 table modifiers = expect table(profile.mods)
 foreach (table group in defaults)
  TF2PilotPreview_SetSourceBodygroup(model, group)
 foreach (string mod in split(selectedMods, " "))
 {
  if (!(mod in modifiers))
   continue
  array changes = expect array(modifiers[mod])
  foreach (table group in changes)
   TF2PilotPreview_SetSourceBodygroup(model, group)
 }
}
"""

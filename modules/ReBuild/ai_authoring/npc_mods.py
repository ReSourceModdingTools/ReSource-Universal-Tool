"""Steps the bundled NPC mods share: models from the user's own game, NPC types, and our changes to the game's scripts.

A text of the mod names a ported model as @models/...mdl@. Its place in Season 3 is known only after the port, so
fill_routes writes it then. Changes to the game's own scripts are kept as operations (script edits below), so no game
text is stored in RUT and they apply to the scripts the user has.
"""

import itertools
import json
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[3]
for _entry in (str(ROOT / 'foundation/scripts'), str(Path(__file__).resolve().parent)):
    if _entry not in sys.path:
        sys.path.insert(0, _entry)

import ai_data  # noqa: E402
from ai_data import kv  # noqa: E402
from line_text import LineText  # noqa: E402
from script_text import globals_first  # noqa: E402

MARK = re.compile(r'@(models/[^@\s"]+\.mdl)@')
TEXTS = {'.txt', '.nut', '.gnut', '.rson', '.res', '.vdf', '.json'}
SCRIPTS = 'scripts/vscripts'
SETTINGS = ai_data.SETTINGS


# ---------------------------------------------------------------- models
def texts(folder):
    return [p for p in sorted(Path(folder).rglob('*')) if p.is_file() and p.suffix in TEXTS]


def marked_models(folder):
    """Source models the texts of a mod name, each once."""
    return list(dict.fromkeys(name for p in texts(folder) for name in MARK.findall(p.read_bytes().decode('utf-8'))))


def fill_routes(folder, routes):
    for path in texts(folder):
        old = path.read_bytes().decode('utf-8')
        missing = {name for name in MARK.findall(old) if name not in routes}
        if missing:
            raise ValueError(f'{path.name} names models that were not ported: ' + ', '.join(sorted(missing)))
        new = MARK.sub(lambda m: routes[m[1]], old)
        if new != old:
            path.write_bytes(new.encode('utf-8'))


def _only(sources):
    if len(sources) != 1:
        raise ValueError('This mod reads several games: say which one')
    return sources


def _effects(job, pack, names, tools, source, particles, profile):
    """The effects that the sequences of these models start, from the game that has them, or None when neither has any."""
    from weapons.sequence_effects import SequenceEffects
    from weapons.source_files import SourceFiles

    work = Path(job.work) / 'effects'
    for game in (g for g in (source, particles) if g):
        files = SourceFiles(tools, game, work / 'files')
        if any(route.startswith('particles/') and route.endswith('.pcf') for route in files.names):
            return SequenceEffects(names, files, name=pack, work=work, tools=tools, source=game, animated=source,
                                   profile=profile, game=job.game, report=job.report)
    return None


def port(job, folder, pack, models=(), change=None, source=None, looks=(), particles=None):
    """Port the marked models of the mod folder and models into 1 pak, and write their places into the texts.

    source: (game, folder) to port from, for a mod with several games or with a set of files made ready for the port.
    looks: names of recolor rules. Their models are ported too, with each look as extra skins (model_looks).
    particles: the Source that gives the effects the models start, for a game whose files hold none.
    """
    import rut_paths

    rut_paths.bootstrap()
    import universal_tf2port as tf2port

    source_id, root = source or next(iter(_only(job.sources).items()))
    rules = [json.loads((ROOT / f'modules/RePort/porting/recolor_rules/{name}.json').read_text(encoding='utf-8')) for name in looks]
    names = list(dict.fromkeys([*marked_models(folder), *models, *(m for r in rules for m in r['models'])]))
    sys.path.append(str(ROOT / 'modules/RePort/porting'))
    profile, tools = tf2port.load_profile(), tf2port.Tools()
    source = tf2port.Source(tools, profile, source_id, root)
    effects = _effects(job, pack, names, tools, source, particles, profile)
    steps = [step for step in (change, effects and effects.link) if step]
    if rules:
        import model_looks

        steps.append(lambda manifests: model_looks.add_looks(manifests, rules, report=job.report))

    def changed(manifests):
        for step in steps:
            manifests = step(manifests)
        return manifests

    given = [p for p in Path(folder).rglob('*') if p.is_file()]
    there = tf2port.Installed(tools, job.game, job.addition) if job.addition else None
    routes = tf2port.port_models(names, folder, job.own_name(pack), game=job.game, source_root=root, work=Path(job.work) / 'port', change=changed if steps else None,
                                 tools=tools, source=source, drawn=effects and effects.paks, addition=there, report=job.report)
    if there:
        if not routes:
            raise ValueError('Every model of this mod is installed already')
        only_new(job, folder, given, routes)
    fill_routes(folder, {**(there.routes if there else {}), **routes})
    precache_types(job.game, folder)
    return routes


def only_new(job, folder, given, routes):
    """Make a mod folder one that only adds to what is installed: its own id, and of the files it was given only the NPC types
    that name a model in routes, each under a name no type has yet."""
    folder, new = Path(folder), {}
    have = {p.stem.casefold() for place in ai_data.data_folders(job.game, SETTINGS['folder']) for p in place.glob('*' + SETTINGS['suffix'])}
    types = {p for place in ai_data.data_folders(folder / 'overrides', SETTINGS['folder']) for p in place.glob('*' + SETTINGS['suffix'])}
    for path in given:
        if path.relative_to(folder).as_posix() == 'mod.vdf':
            continue
        text = path.read_bytes().decode('utf-8') if path in types and path.name != SETTINGS['index'] else ''
        path.unlink()
        if routes.keys() & set(MARK.findall(text)):
            name = next(n for i in itertools.count(2) if (n := f'{path.stem}_{i}').casefold() not in have)
            have.add(name.casefold())
            new[path.with_name(name + path.suffix)] = re.sub(rf'(?mi)^(\s*"?){re.escape(path.stem)}(?="?\s*(?:\{{|$))', rf'\g<1>{name}', text)
    for path, text in new.items():
        path.write_bytes(text.encode('utf-8'))
    settings, bom = kv.read_config(folder / 'mod.vdf')
    for key, change in (('id', lambda old: job.addition), ('name', lambda old: old + ', more variants')):
        settings, count = re.subn(rf'(?mi)^(\s*"?{key}"?\s+")([^"]*)"', lambda m: f'{m[1]}{change(m[2])}"', settings)
        if count != 1:
            raise ValueError(f'mod.vdf has {count} rows named {key}')
    kv.write_config(folder / 'mod.vdf', settings, bom)
    if new:
        add_types(job.game, folder)
    job.report(f'{len(routes)} new models, {len(new)} NPC types: ' + ', '.join(sorted(p.stem for p in new)))


def drawn_models(root, files=None):
    """Every model of a game that has a mesh and is not only the animations of other models. root, files: as for source_set.SourceSet."""
    from port_models import included_routes

    if files:
        there = files.unpack(sorted(n for n in files.names if n.startswith('models/') and n.endswith('.mdl')))
        libraries = {re.sub(r'[\\/]+', '/', name).casefold() for p in there.values() for name in included_routes(p.read_bytes())}
        return [n for n in there if n not in libraries and any(n.removesuffix('.mdl') + s in files.names for s in ('.vvd', '.dx11.vtx'))]
    files = {p.relative_to(root).as_posix().casefold(): p for p in sorted((Path(root) / 'models').rglob('*.mdl'))}
    libraries = {re.sub(r'[\\/]+', '/', name).casefold() for p in files.values() for name in included_routes(p.read_bytes())}
    return [name for name, p in files.items() if name not in libraries and any(p.with_suffix(s).is_file() for s in ('.vvd', '.dx11.vtx'))]


def planned_models(root, plan, mods, drawn=None, files=None):
    """The models a plan of port_with_counterparts names: extra, and those of the game below its folders that no mod of
    not_in brings and leave_out does not name. mods: the folder of the bundled mods."""
    names = list(plan.get('extra', []))
    if starts := plan.get('below'):
        drawn = drawn or drawn_models(root, files)
        gone = {name.casefold() for name in plan.get('leave_out', {})}
        for mod in plan.get('not_in', []):
            other = json.loads((Path(mods) / mod / 'edits/models.json').read_text(encoding='utf-8'))
            gone.update(name.casefold() for name in [*marked_models(Path(mods) / mod), *planned_models(root, other, mods, drawn, files)])
        names += [name for name in drawn if name.startswith(tuple(starts)) and name not in gone]
    return list(dict.fromkeys(names))


def write_routes(folder, routes):
    """models.json in the mod folder: where the game finds each model, for scripts and mods that use them."""
    (Path(folder) / 'models.json').write_bytes((json.dumps(dict(sorted(routes.items())), indent=2) + '\n').encode('utf-8'))


def _longest_start(starts, name):
    return max((s for s in starts if name.startswith(s)), key=len, default=None)


def set_with_counterparts(folder, plan_file, roots, work, report=lambda text: None, names_only=False):
    """(the folder of the set that port_with_counterparts ports, the Source of the other game, the extra models).

    folder: the mod folder with the texts that name models. roots {game: its folder}. names_only: what the models draw is left out,
    because their names and those of their animations do not depend on it."""
    import rut_paths

    rut_paths.bootstrap()
    from port_models import included_routes
    from source_set import SourceSet
    from weapons.source_files import SourceFiles
    import texture_recolor
    import universal_tf2port as tf2port

    plan, work = json.loads(Path(plan_file).read_text(encoding='utf-8')), Path(work)
    game, other = plan['game'], plan['other']
    tools, profile = tf2port.Tools(), tf2port.load_profile()
    own = tf2port.Source(tools, profile, game, roots[game])
    # A game that is 1 unpacked folder is read where it is. Of any other, the files that are needed are unpacked.
    files = None if own.loose else SourceFiles(tools, own, work / 'game')
    root = files.work if files else own.root
    extra, starts = planned_models(root, plan, Path(plan_file).parents[2], files=files), plan.get('counterparts', {})
    for name, why in plan.get('leave_out', {}).items():
        report(f'{name} is left out: {why}')
    names = list(dict.fromkeys([*marked_models(folder), *extra]))
    made = SourceSet(root, work / 'set', files)
    made.add_models(names)
    for rules in plan.get('looks', []):
        looks, rules = work / 'looks' / Path(rules).stem, Path(texture_recolor.__file__).with_name('recolor_rules') / rules
        look_root, named = root, json.loads(rules.read_text(encoding='utf-8'))
        if names_only:
            made.lay_over(None, named['models'], named)
            continue
        if files:
            wanted = SourceSet(root, work / 'look-set' / rules.stem, files)
            wanted.add_models(named['models'])
            wanted.add_materials()
            wanted.add_material_files([*named['materials'], *(row['base'] for row in named['materials'].values() if 'base' in row),
                                       *(row['material'] for row in named.get('swatches', {}).values())])
            look_root = wanted.folder
        texture_recolor.recolor(look_root, rules, None, looks)
        made.lay_over(looks, named['models'], named)
    source = tf2port.Source(tools, profile, other, roots[other])
    for name in names:
        start = _longest_start(starts, name)
        if 'clips_below' not in plan or not included_routes((made.folder / name).read_bytes()):
            continue
        if start is None or made.animate_like(name, starts[start], source, plan['clips_below']) is None:
            labelled = made.animate_own(name, plan['clips_below'], plan.get('activities'), plan.get('events'), other=source)
            report(f'{name} keeps the animations of its own game' + (f', {len(labelled)} activities with clips it has under another name' if labelled else ''))
            asked = _longest_start(plan.get('asked_of', {}), name)
            if asked is not None and (lacks := made.lacks(name, plan['asked_of'][asked], source)):
                report(f'{name} has no clip for {len(lacks)} activities, and none is made up for them: {", ".join(lacks)}')
    for body, bones in (made.drive_bones(plan['driven'], source) if 'driven' in plan else {}).items():
        report(f'{len(bones)} bones that {body} lacks move with its animations: {", ".join(bones)}')
    made.add_animations()
    if names_only:
        return made.folder, source, extra
    for name in made.add_materials():
        report(f'No material file for {name}')
    made.add_files(sorted(n for n in files.names if n.startswith('scripts/surfaceproperties')) if files
                   else [path.relative_to(root).as_posix() for path in sorted((root / 'scripts').glob('surfaceproperties*'))])
    if settings := own.data.get('cockpits'):  # the player settings tell the port which models are cockpits
        made.add_files(sorted(n for n in files.names if n.casefold().startswith(settings[0])) if files
                       else [path.relative_to(root).as_posix() for path in sorted((root / settings[0]).rglob('*')) if path.is_file()])
    return made.folder, source, extra


def port_with_counterparts(job, folder, pack, plan_file):
    """port, for the bodies of one game that take the animations of their counterparts in another.

    plan_file: {"game": the game of the bodies, "other": that of their counterparts, "counterparts": {start of a model name: body of the other game}, "clips_below": folder for the clips only
    this game has, "driven" {bone only these bodies have: [bones of the counterpart that do its work]}: see SourceSet.drive_bones,
    "extra": models no text names, "below", "not_in", "leave_out" {model: why}: see planned_models, "looks": rules of texture_recolor that add skins}. The longest start
    counts. A model that has no animation models, no counterpart or bones of another length than its counterpart keeps the
    clips of its own game; "activities" {clip: activities} and "events" name what else those are for, see SourceSet.animate_own.
    "asked_of" {start of a model name: body of the other game}: such a body is held against the activities of that one, and
    those it has no clip for are reported. Nothing is given to it for them.
    """
    import rut_paths

    rut_paths.bootstrap()
    import rut_scratch

    made, source, extra = set_with_counterparts(folder, plan_file, job.sources, job.work, job.report)
    game = json.loads(Path(plan_file).read_text(encoding='utf-8'))['game']
    routes = port(job, folder, pack, extra, source=(game, made), particles=source)
    for folder in (made, Path(job.work) / 'game', Path(job.work) / 'look-set'):
        if folder.exists():
            rut_scratch.remove(folder)
    return routes


def sounds(job, folder, name, needs=(), stock=(), root=None):
    """Bring the sounds the ported animations and the scripts of the mod ask for.

    needs: banks of mods it needs. root: the game that has the sounds, when the mod reads several. stock: scripts of the game that run its NPCs; some name sounds Season 3 has lost.
    """
    import rut_paths

    rut_paths.bootstrap()
    sys.path.append(str(ROOT / 'modules/ReAudition/audio_authoring'))
    import mod_banks
    import port_sounds

    root = root or next(iter(_only(job.sources).values()))
    folder = Path(folder)
    if job.addition:  # the installed mod has its bank
        needs, name = [*needs, name + '_audio'], job.own_name(name)
    report = mod_banks.add_bank(job.game, folder, job.output, Path(job.work) / 'sounds', name, sources=[root], needs=needs,
                                packages=sorted((folder / 'paks/Win64').glob('*.rpak')),
                                scripts=[folder, *(ai_data.required([job.game], 'scripts/vscripts', s) for s in stock)])
    for _, text in port_sounds.messages(report):
        job.report(text)
    return report


# ---------------------------------------------------------------- sounds of hits
IMPACTS = 'scripts/impacts'
IMPACT_ROW = re.compile(r'(?m)^(?P<start>[ \t]*"(?P<surface>[^"\n]+)"[ \t]+")(?P<value>[^"\n]*)"|^[ \t]*"?(?P<block>\w+)"?\s*?(?://[^\n]*)?$')


def _impact_rows(text):
    """((block, surface), match) of every row of an impact table."""
    block = None
    for row in IMPACT_ROW.finditer(text):
        if row['block']:
            block = row['block'].casefold()
        else:
            yield (block, row['surface'].casefold()), row


def heard_impacts(text, source, present, event_key):
    """(the table, [(sound it lacks, sound it got)]). A sound that no bank of this game has makes way for the one the source game plays there."""
    there = {}
    for place, row in _impact_rows(source):
        there.setdefault(place, row['value'])
    out, at, changes = [], 0, []
    for place, row in _impact_rows(text):
        sound = there.get(place, '')
        if not (place[0] or '').startswith('sound') or event_key(row['value']) in present or event_key(sound) not in present:
            continue
        out += [text[at:row.start('value')], sound]
        at = row.end('value')
        changes.append((row['value'], sound))
    return ''.join([*out, text[at:]]), changes


def _shared_tables(game, files):
    """(file name, text, text of the source game) of every impact table that both games have."""
    mine = {}
    for folder in ai_data.data_folders(game, IMPACTS):
        for path in folder.glob('*.txt'):
            mine.setdefault(path.name.casefold(), path)
    for path in files.unpack(sorted(n for n in files.names if n.startswith(IMPACTS + '/') and n.endswith('.txt'))).values():
        if own := mine.pop(path.name.casefold(), None):
            yield own.name, *(p.read_bytes().decode('utf-8', 'surrogateescape') for p in (own, path))


def impact_sounds(job, folder):
    """Give the game's impact tables the sounds they lost, from the same place in the source game's tables, as overrides."""
    import rut_paths

    rut_paths.bootstrap()
    import port_sounds
    import sound_names
    from universal_map_audio_names import miles_inventory

    ship = port_sounds.target_ship([job.game])
    own = {name.casefold() for name in port_sounds.own_banks(ship)}
    banks = [path for path in ship.glob('*.mbnk') if path.stem.casefold() in own]
    present = {sound_names.event_key(event) for _, event in miles_inventory(rut_paths.HOST, banks)}
    for name, text, source in _shared_tables(job.game, _source_files(job)):
        new, changes = heard_impacts(text, source, present, sound_names.event_key)
        if changes:
            target = Path(folder) / 'overrides' / IMPACTS / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(new.encode('utf-8', 'surrogateescape'))
            job.report(f'{name}: ' + ', '.join(f'{old} is now {sound}' for old, sound in dict.fromkeys(changes)))


# ---------------------------------------------------------------- NPC types
def _settings_file(out, name):
    """The place of a class file in the mod that is being made. ai_data.write_target refuses every folder with a mod.vdf."""
    path = ai_data.find_file([out], SETTINGS['folder'], name) or Path(out) / SETTINGS['folder'] / name
    path.parent.mkdir(parents=True, exist_ok=True)
    return path


def add_types(game, folder):
    """Import every NPC type the mod folder brings in its own copy of the user's class list, in name order.

    The list is read when a level starts, on the server and on the client, after the overrides are mounted. Types the
    user's list already has keep their place, so both sides get the same order. Call it before route_settings, which
    adds copies of the game's own types.
    """
    out = Path(folder) / 'overrides'
    own = ai_data.find_file([out], SETTINGS['folder'], SETTINGS['index'])
    text, bom = kv.read_config(own or ai_data.required([game], SETTINGS['folder'], SETTINGS['index']))
    have = {name.casefold() for name in ai_data.index_names([out if own else game])}
    for found in ai_data.data_folders(out, SETTINGS['folder']):
        for path in sorted(found.glob('*' + SETTINGS['suffix'])):
            if path.name != SETTINGS['index'] and path.name.casefold() not in have:
                text = ai_data.add_import(text, path.name)
    kv.write_config(_settings_file(out, SETTINGS['index']), text, bom)


def precache_types(game, folder):
    """Load the models and weapons the NPC types of the mod name, and hand each NPC its weapon, in a script of the mod.

    The engine ends the match when an NPC spawns with a model no script has loaded. Season 3 also reads the DefaultWeapon
    of a type into the NPC's spawn options and then gives nothing: that line is commented out in its
    ai/_ai_spawn_content.gnut, and Titanfall 2 has it. What a script of the mod already names is left to that script.
    Returns (models, weapons) that were added.
    """
    import universal_mod_files as mod_files

    folder = Path(folder)
    scripts = folder / SCRIPTS
    said = '\n'.join(p.read_text(encoding='utf-8', errors='surrogateescape') for p in texts(scripts)).casefold() if scripts.is_dir() else ''
    found = {'model': {}, 'weapon': {}}
    armed = {}  # class of the engine: types
    for place in ai_data.data_folders(folder / 'overrides', SETTINGS['folder']):
        for path in sorted(place.glob('*' + SETTINGS['suffix'])):
            if path.name == SETTINGS['index']:
                continue
            for row in ai_data.settings_block(kv.read_config(path)[0]).children:
                kind = next((k for k in found if row.key.value.casefold().startswith('default' + k)), None)
                value = row.value.value if kind and row.value else ''
                if value and value.casefold() not in said:
                    found[kind].setdefault(value.casefold(), value)
                    if kind == 'weapon':
                        values = ai_data.own_values(path, [folder / 'overrides', game])
                        base = values.get(SETTINGS['class_key'].casefold(), ('', path.stem))[1]
                        armed.setdefault(base, {})[path.stem] = None
    models, weapons = (list(found[k].values()) for k in ('model', 'weapon'))
    if not models and not weapons:
        return models, weapons
    mod_id = mod_files.read_mod_id(folder / 'mod.vdf')
    start = mod_files.mod_init_callback(mod_id, 'SERVER')
    name = mod_files.normalized_mod_id(mod_id).casefold() + '_precache.gnut'
    index = scripts / 'scripts.rson'
    if start.casefold() in said:
        raise ValueError(f'{start} is in a script of the mod already. Load there: ' + ', '.join(models + weapons))
    lines = [f'global function {start}', '', f'void function {start}()', '{', '\tif ( IsLobby() )', '\t\treturn', '',
             *(f'\tPrecacheModel( $"{m}" )' for m in models), *(f'\tPrecacheWeapon( "{w}" )' for w in weapons)]
    if armed:
        arm = mod_files.normalized_mod_id(mod_id) + '_Arm'
        types = [t for names in armed.values() for t in names]
        lines += [*(f'\tAddSpawnCallback( "{base}", {arm} )' for base in armed), '}', '',
                  f'void function {arm}( entity npc )', '{',
                  '\tarray<string> types = [', *(f'\t\t"{t}",' for t in types[:-1]), f'\t\t"{types[-1]}"', '\t]',
                  '\tif ( !types.contains( npc.GetAISettingsName() ) || npc.GetMainWeapons().len() > 0 || npc.ai.mySpawnOptions_weapon == null )',
                  '\t\treturn', '',
                  '\tNPCDefaultWeapon weapon = expect NPCDefaultWeapon( npc.ai.mySpawnOptions_weapon )',
                  '\tnpc.GiveWeapon( weapon.wep, WEAPON_INVENTORY_SLOT_ANY, weapon.mods )',
                  '\tnpc.SetActiveWeaponByName( eActiveInventorySlot.mainHand, weapon.wep )']
    lines += ['}', '']
    scripts.mkdir(parents=True, exist_ok=True)
    (scripts / name).write_bytes('\n'.join(lines).encode('utf-8'))
    old = index.read_text(encoding='utf-8').rstrip() + '\n' if index.is_file() else ''
    index.write_bytes((old + mod_files.scripts_rson([('SERVER', [name])])).encode('utf-8'))
    mod_files.add_start_functions(folder)
    return models, weapons


def set_values(game, folder, name, edits):
    """Set values of 1 of the game's own NPC types: [{"key", "value", "when": "[$mp]" for that row only}]."""
    out = Path(folder) / 'overrides'
    text, bom = kv.read_config(ai_data.required([out, game], SETTINGS['folder'], name))
    for edit in edits:
        rows = [n for n in ai_data.settings_block(text).children if n.key.value.casefold() == edit['key'].casefold()
                and (kv._node_end(text, n)[0] or '').strip('[]') == edit.get('when', '').strip('[]')]
        if len(rows) != 1:
            raise ValueError(f'{name} of this Season 3 has {len(rows)} rows {edit["key"]} {edit.get("when", "")}')
        text = kv._replace_token(text, rows[0].value, edit['value'])
    kv.write_config(_settings_file(out, name), text, bom)


def _others_have(game, folder, names):
    """Which of these models a mod other than the one in folder brings under the same name. NPC types that name one keep it."""
    import rut_paths

    rut_paths.bootstrap()
    import universal_tf2port as tf2port

    guids = {tf2port.name_guid(name): name for name in names}
    return {guids[g] for g in guids.keys() & tf2port.installed_guids(tf2port.Tools(), game, without=[Path(folder).name])[0]} if guids else set()


def edit_types(game, folder, edits_file):
    """Set values of the game's own NPC types: {"npc_x.txt": edits for set_values}.
    A marked model does not replace one that another installed mod gives the type."""
    out = Path(folder) / 'overrides'
    for name, edits in json.loads(Path(edits_file).read_text(encoding='utf-8')).items():
        marked = {e['key'].casefold() for e in edits if MARK.fullmatch(e['value'])}
        block = ai_data.settings_block(kv.read_config(ai_data.required([out, game], SETTINGS['folder'], name))[0]).children if marked else ()
        now = {n.key.value.casefold(): n.value.value for n in block if n.key.value.casefold() in marked}
        kept = _others_have(game, folder, set(now.values()))
        set_values(game, folder, name, [e for e in edits if now.get(e['key'].casefold()) not in kept])


def route_settings(game, folder, routes):
    """Point the user's NPC types at the ported models. Season 3 names source models it does not have.
    A model that another installed mod brings under that name stays with the types that name it."""
    rows = {re.sub(r'\.mdl$', '.rmdl', name): route for name, route in routes.items()}
    for name in _others_have(game, folder, rows):
        del rows[name]
    if not rows:
        return []
    find = re.compile('(?<![^"\\s])(' + '|'.join(map(re.escape, sorted(rows))) + ')(?![^"\\s])', re.I)
    done = []
    for source in ai_data.data_folders(game, SETTINGS['folder']):
        for path in sorted(source.glob('*' + SETTINGS['suffix'])):
            text, bom = kv.read_config(ai_data.find_file([Path(folder) / 'overrides'], SETTINGS['folder'], path.name) or path)
            new = find.sub(lambda m: rows[m[0].casefold()], text)
            if new != text and path.name not in done:
                kv.write_config(_settings_file(Path(folder) / 'overrides', path.name), new, bom)
                done.append(path.name)
    return done


def _source_files(job):
    """The SourceFiles of a mod with 1 source game."""
    import rut_paths

    rut_paths.bootstrap()
    import universal_tf2port as tf2port

    sys.path.append(str(ROOT / 'modules/RePort/porting'))
    from weapons.source_files import SourceFiles

    source_id, root = next(iter(_only(job.sources).items()))
    tools = tf2port.Tools()
    return SourceFiles(tools, tf2port.Source(tools, tf2port.load_profile(), source_id, root), job.work / 'files')


def source_texts(job):
    """read(route): the text of a file of the source game of a mod with 1 source, None when the game has no such file."""
    files = _source_files(job)
    return lambda route: files.text(route) if route.casefold() in files.names else None


def _game_rule(name):
    """A rule of the source game's behavior as this game writes it, None when its program has no such rule.
    The 2 games write some of them with the class in front and some without."""
    known, low = ai_data.folded('selectors'), name.casefold()
    base = low.rsplit('::', 1)[-1]
    with_class = [n for n in ai_data.names('selectors') if '::' in n and n.casefold().rsplit('::', 1)[1] == base]
    if low in known:
        return known[low]
    if '::' in low:
        return known.get(base)
    return with_class[0] if len(with_class) == 1 else None


def _rules(document):
    """{(state, rule) in lower case} of a behavior."""
    return {(state['name'].casefold(), rule['schedule'].casefold())
            for state in ai_data.selector_rules(document)[0] for rule in state['rules']}


def types_with_behavior(folder):
    """File names of the NPC types of a mod that name a behavior themselves, and not through the type they are based on."""
    key, found = SETTINGS['selector_key'].casefold(), []
    for place in ai_data.data_folders(Path(folder) / 'overrides', SETTINGS['folder']):
        for path in sorted(place.glob(f'*{SETTINGS["suffix"]}')):
            if path.name.casefold() != SETTINGS['index'].casefold() and key in (row := ai_data.own_values(path)) and row[key][2] == path:
                found.append(path.name)
    return found


def source_behaviors(game, folder, types, read, report=lambda text: None):
    """Give NPC types whose bodies come from the source game the behavior that game made them for.

    Season 3 kept the type of an NPC it never used with a rest of its rules: its Reaper has 3 of Titanfall 2's 30,
    none to attack with and none to go where a script sends it. A behavior of the user's game that has every rule of
    the source game's stays as it is. Otherwise the source game's rules are the behavior, written as this game names
    them. A state or rule its program does not know is left out and reported.

    types: file names of NPC types, as route_settings returns them. read(route): the text of a file of the source
    game, None when it has none. Returns the names of the behaviors written.
    """
    out, behavior, key = Path(folder) / 'overrides', ai_data.BEHAVIOR, SETTINGS['selector_key'].casefold()
    states, wanted, done = ai_data.folded('states'), set(), []
    for name in types:
        chain = ai_data.settings_chain([out, game], name[:-len(SETTINGS['suffix'])])
        wanted |= {values[key][1].casefold() for _, values in chain if key in values}
    for selector in sorted(wanted):
        file = selector + behavior['suffix']
        text = read(f"{behavior['folder']}/{file}")
        if text is None:
            continue
        document, left_out = LineText(text.replace('\r\n', '\n'), ai_data.COMMENT), []
        for state in ai_data.selector_rules(document)[0]:
            known = state['name'].casefold() in states
            if not known:
                left_out.append(state['name'])
            for rule in state['rules']:
                ours = _game_rule(rule['schedule']) if known else None
                if ours is None:
                    left_out += [rule['schedule']] if known else []
                    document.replace_words(rule['line'], ai_data.COMMENT + rule['text'])
                elif ours != rule['schedule']:
                    document.replace_words(rule['line'], ours + rule['text'][len(rule['schedule']):])
            if not known:
                for line in {state['line'], state['end']} - {None}:
                    document.replace_words(line, ai_data.COMMENT + ' '.join(document.lines[line].words))
        have = ai_data.find_file([out, game], behavior['folder'], file)
        if have and _rules(document) <= _rules(LineText.read(have, ai_data.COMMENT)):
            continue
        if left_out:
            report(f'{file}: this game does not have ' + ', '.join(dict.fromkeys(left_out)))
        target = out / behavior['folder'] / file
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(document.data())
        done.append(selector)
    listed = {name.casefold() for name in ai_data.behavior_names([out, game])}
    if new := [name for name in done if name not in listed]:
        index = ai_data.required([out, game], behavior['folder'], behavior['index'])
        lines = index.read_text(encoding='utf-8-sig').rstrip().split('\n')
        (out / behavior['folder'] / behavior['index']).write_text('\n'.join([*lines, *new, '']), encoding='utf-8', newline='\n')
    return done


# ---------------------------------------------------------------- script edits
def _function(lines, name):
    """(first, last) line of the body of a script function; the whole file when name is empty."""
    if not name:
        return 0, len(lines) - 1
    head = re.compile(rf'^(?:\S[^=;]*\s)?function\s+{re.escape(name)}\s*\(')
    start = next((i for i, line in enumerate(lines) if head.match(line)), None)
    end = None if start is None else next((i for i in range(start + 1, len(lines)) if lines[i].startswith('}')), None)
    if end is None:
        raise ValueError(f'has no function {name}')
    return start, end


_COMMENTED = re.compile(r'^([ \t]*)//[ ]?(.*)$')


def _commented(lines, first, last):
    """{line number: the line without its comment mark} of the lines that are commented out. A comment inside a block comment stays."""
    out, block = {}, False
    for i in range(first, last + 1):
        line = lines[i]
        if not block and (m := _COMMENTED.match(line)):
            out[i] = m[1] + m[2]
            continue
        if not block and line.lstrip().startswith('/*'):
            line, block = line.replace('/*', '', 1), True
        if block:
            if '*/' in line:
                line, block = line.replace('*/', '', 1), False
            out[i] = line
    return out


def _cut_block(lines, plain, first, at, end):
    """Close and reopen a block comment that the lines from at to end are only a part of. What is left of it stays a comment."""
    start = None
    for i in range(first, len(lines)):
        if start is None and lines[i].lstrip().startswith('/*') and i in plain:
            start = i
        if start is None or '*/' not in lines[i]:
            if start is None and i > end:
                break
            continue
        if start <= end < i:
            if any(plain[k].strip() for k in range(end + 1, i + 1)):
                lines[end + 1] = '/*' + lines[end + 1]
            else:
                del lines[end + 1:i + 1]
        if start < at <= i:
            lines[at - 1] += ' */'
        start = None
        if i >= end:
            break


def _uncomment(lines, edit):
    first, last = _function(lines, edit.get('in'))
    place, plain = edit.get('in') or 'the file', _commented(lines, first, last)
    hits = [i for i, line in plain.items() if re.search(edit['at'], line.strip())]
    if not hits:
        def before(line):  # the line without our own names
            for old, new in edit.get('words', {}).items():
                line = line.replace(new, old) if new else line
            return line.strip()

        if any(re.search(edit['at'], text) for i in range(first, last + 1) for text in (lines[i].strip(), before(lines[i]))):
            return  # This Season 3 has the code already.
    if len(hits) != 1:
        raise ValueError(f'{"does not have" if not hits else "has more than 1"} commented line "{edit["at"]}" in {place}')
    at = end = hits[0]
    if edit.get('to'):
        end = next((i for i in range(at, last + 1) if i in plain and re.search(edit['to'], plain[i])), None)
        if end is None:
            raise ValueError(f'does not have commented line "{edit["to"]}" in {place}')
    text = '\n'.join(plain.get(i, lines[i]) for i in range(at, end + 1))
    for old, new in edit.get('words', {}).items():
        if old not in text:
            raise ValueError(f'does not have "{old}" in the commented part "{edit["at"]}" of {place}')
        text = text.replace(old, new)
    _cut_block(lines, plain, first, at, end)
    lines[at:end + 1] = text.split('\n')


def statements(text, call):
    """{first quoted name: lines} of the calls in a script to the functions that call, a regex, stands for."""
    found = {}
    for m in re.finditer(rf'(?m)^[ \t]*(?:{call})(\()\s*"(\w+)"', text):
        depth = 0
        for end in range(m.start(1), len(text)):
            depth += (text[end] == '(') - (text[end] == ')')
            if not depth:
                break
        found[m[2]] = [line.rstrip() for line in text[m.start() : end + 1].splitlines()]
    return found


def edit_script(text, edits, folder=None, source=None):
    """Apply edits to a script and keep everything else byte for byte. Added global declarations come above the first function.

    {"in": function or "" for the whole file, "at": regex of 1 line, "to": regex of the last line (replace only),
     "do": "before", "after" or "replace", "text": our lines, a file beside the edits or what to take from the source game, "done": regex of a line that
     shows the script already has the change (default: our first line)}
    "do": "uncomment" takes the comment marks off the lines from "at" to "to", which name the lines without their marks. Season 3 keeps
    much of the code of Titanfall 2 that way. "words" {old: new} replaces names in the restored lines.
    What to take is {"script": its path, "call": regex of functions, "names": the first text of each call}, and source(path)
    gives that script. So the text of the source game stays in the user's own copy.
    """
    newline = '\r\n' if '\r\n' in text else '\n'
    lines = text.split(newline)
    for edit in edits:
        if edit['do'] == 'uncomment':
            _uncomment(lines, edit)
            continue
        body = edit['text']
        if isinstance(body, dict):
            there = statements(source(body['script']), body['call'])
            if missing := [n for n in body['names'] if n not in there]:
                raise ValueError(f'needs {", ".join(missing)}, which {body["script"]} of the source game does not have')
            body = [line for n in body['names'] for line in there[n]]
        elif isinstance(body, str):
            body = (Path(folder) / body).read_text(encoding='utf-8').removesuffix('\n').split('\n')
        done = edit.get('done') or ('^' + re.escape(next(s for s in map(str.strip, body) if s)) + '$')
        first, last = _function(lines, edit.get('in'))
        span = range(first, last + 1)
        if any(re.search(done, lines[i].strip()) for i in span):
            continue
        hits = [i for i in span if re.search(edit['at'], lines[i].strip())]
        if len(hits) != 1:
            raise ValueError(f'{"does not have" if not hits else "has more than 1"} line "{edit["at"]}" in {edit.get("in") or "the file"}')
        at = end = hits[0]
        if edit.get('to'):
            end = next((i for i in range(at, last + 1) if re.search(edit['to'], lines[i].strip())), None)
            if end is None:
                raise ValueError(f'does not have line "{edit["to"]}" in {edit.get("in") or "the file"}')
        start, stop = {'before': (at, at), 'after': (at + 1, at + 1), 'replace': (at, end + 1)}[edit['do']]
        lines[start:stop] = body
    return globals_first(newline.join(lines), text)


def edit_scripts(game, folder, edits_file, source=None):
    """Write the user's own scripts with our edits into the overrides of the mod."""
    edits_file = Path(edits_file)
    for name, edits in json.loads(edits_file.read_text(encoding='utf-8')).items():
        directory, _, file = f'{SCRIPTS}/{name}'.rpartition('/')
        script = ai_data.required([game], directory, file)
        try:
            new = edit_script(script.read_bytes().decode('utf-8', 'surrogateescape'), edits, edits_file.parent, source)
        except ValueError as error:
            raise ValueError(f'{name} of this Season 3 {error}. The script was changed; the mod cannot be made from it.') from None
        target = Path(folder) / 'overrides' / directory / file
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(new.encode('utf-8', 'surrogateescape'))

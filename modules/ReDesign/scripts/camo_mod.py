"""Make a mod from a camo design: its own patterns in 1 shared list, and the camos that models wear.

A camo is a number in the list of the game, with 1 shared pattern texture. A model shows it through the skin whose
materials take a camo, so no material is made per camo. Numbers depend on the mods of the player: the script of the mod
asks the RePaintCompanion plugin for them by name.
"""

from pathlib import Path
import argparse
import json
import re
import shutil
import subprocess
import sys

import rut_paths
import rut_scratch

for _folder in ('app/scripts', 'modules/RePort/porting', 'modules/ReBuild/ai_authoring'):
    if str(rut_paths.ROOT / _folder) not in sys.path:
        sys.path.append(str(rut_paths.ROOT / _folder))

import universal_mod_files as mod_files  # noqa: E402

SCHEMA = 'resource-camos-v1'
REPORT = 'camo-conversion.json'  # a mod folder with this file was made here and can be made again
CAMO_SKIN = 'camo'
DETAIL_NAMES = ('detailTexture', 'detailMap', 'detailColorMap')  # what the shaders of the game and of a port call it


def _porting():
    import port_packages  # noqa: F401  first: it opens the folders of the porter
    import port_camos
    import studio_skins

    return port_camos, studio_skins


def _guid(value):
    return value if isinstance(value, int) else int(str(value), 16)


def slug(name):
    return re.sub(r'[^a-z0-9]+', '_', name.casefold()).strip('_')


def read_design(path):
    design = json.loads(Path(path).read_text(encoding='utf-8-sig'))
    if design.get('schema') != SCHEMA:
        raise ValueError('This is not a camo design')
    if problem := mod_files.mod_id_error(design.get('id')):
        raise ValueError(problem)
    if not design.get('patterns') and not design.get('worn'):
        raise ValueError('Add a camo of your own, or give a model a camo first')
    return design


def own_patterns(design, folder):
    """{name in the design: (name in the list, texture file)} in the order of the design."""
    from porting_core import shader_module

    dds_header = shader_module('dds_header')
    found, taken = {}, {}
    for row in design.get('patterns', ()):
        name, leaf = row['name'], slug(row['name'])
        if not leaf:
            raise ValueError(f'The camo name "{name}" needs a letter from a to z or a digit')
        if leaf in taken:
            raise ValueError(f'The camos "{taken[leaf]}" and "{name}" need names that differ more')
        source = (Path(folder) / row['file']).resolve()
        if not source.is_file():
            raise ValueError(f'The picture of "{name}" is missing: {source}')
        try:
            info = dds_header.read(source)
        except ValueError as error:
            raise ValueError(f'The picture of "{name}" is not a DDS texture: {error}') from None
        if not info.single_2d:
            raise ValueError(f'The picture of "{name}" has to be 1 flat texture')
        taken[leaf] = name
        found[name] = f'camos/{mod_files.normalized_mod_id(design["id"]).casefold()}/{leaf}', source
    return found


class Library:
    """The assets of the packages that the design names, found by GUID."""

    def __init__(self, packages, work, tools=None):
        import universal_tf2port

        self.tools, self.work, self.rows = tools or universal_tf2port.Tools(), Path(work), {}
        for package in packages:
            for row in self.tools.listed([package]):
                if row.get('guid'):
                    self.rows.setdefault((row['type'], _guid(row['guid'])), {**row, 'package': package})

    def fetch(self, kind, guids, suffix):
        """{GUID: (route, file)} of those that the packages have."""
        by_package, found = {}, {}
        for guid in dict.fromkeys(guids):
            if row := self.rows.get((kind, guid)):
                by_package.setdefault(row['package'], []).append((guid, row['name'].replace('\\', '/')))
        for package, wanted in by_package.items():
            self.tools._json(['export', package, *(part for guid, _ in wanted for part in ('--guid', f'0x{guid:016x}')),
                              '--model-format', 'native', '--no-auto-dependencies', '--out', self.work])
            for guid, name in wanted:
                file = self.work / Path(name).with_suffix(suffix)
                if not file.is_file():
                    raise RuntimeError(f'{name} could not be read from {Path(package).name}')
                found[guid] = name, file
        return found


def _camo_copy(route):
    """The route of the copy of a material that takes a camo. The end names the shader type and stays."""
    head, _, tail = route.removesuffix('.rpak').rpartition('_')
    return f'{head}_{CAMO_SKIN}_{tail}.rpak' if head else f'{tail}_{CAMO_SKIN}.rpak'


def add_camo_skin(studio, mask, copies):
    """The model with 1 skin more: the first skin, with the masked materials in their form that takes a camo.

    mask: GUIDs of materials of the model. copies: {GUID: (route, GUID)} of those forms. Returns (model, skin number).
    """
    _, studio_skins = _porting()
    have, rows, names = studio_skins.textures(studio), studio_skins.skins(studio), studio_skins.skin_names(studio)
    places = [at for at, (_, guid) in enumerate(have) if guid in mask]
    if lacking := set(mask) - {have[at][1] for at in places}:
        raise ValueError(f'{len(lacking)} materials of the camo mask are not in the model')
    added = [(copies[have[at][1]][0], copies[have[at][1]][1], at) for at in places]
    swap = {at: len(have) + i for i, at in enumerate(places)}
    rows.append(tuple(swap.get(index, index) for index in rows[0]))
    label = next(name for name in (CAMO_SKIN, *(f'{CAMO_SKIN}_{n}' for n in range(2, len(names) + 3))) if name not in names)
    return studio_skins.set_skins(studio, added, rows, [*names[1:], label]), len(rows) - 1


def _stage(assets, entries, kind, route, source, guid=None):
    place = Path(assets) / Path(route).with_suffix(source.suffix)
    place.parent.mkdir(parents=True, exist_ok=True)
    if source.resolve() != place.resolve():
        shutil.copyfile(source, place)
    if all((row['_type'], row['_path']) != (kind, route) for row in entries):
        entries.append({'_type': kind, '_path': route, **({'$guid': f'0x{guid:016x}'} if guid is not None else {})})
    return place


def _material(assets, entries, route, data, source):
    data['name'] = route.removeprefix('material/').removesuffix('.rpak').rpartition('_')[0]
    place = _stage(assets, entries, 'matl', route, source)
    place.write_text(json.dumps(data, indent=2), encoding='utf-8')
    if source.with_suffix('.uber').is_file():
        shutil.copyfile(source.with_suffix('.uber'), place.with_suffix('.uber'))


def camo_materials(mask, library, assets, entries):
    """Put a copy that takes a camo of each of these materials in the project. Returns {GUID: (route, GUID)}."""
    from resource_model.identity import asset_guid

    port_camos, _ = _porting()
    shader_slots, shaders, copies = port_camos._shader_slots(), {}, {}

    def make(guid, name, source):
        """False when the shader of the material has no detail texture, which is what a camo replaces."""
        data = json.loads(source.read_text(encoding='utf-8-sig'))
        shader = _guid(data['shaderSet'])
        if shader not in shaders:
            if not (found := library.fetch('shds', [shader], '.msw').get(shader)):
                raise ValueError(f'The shader of {name} is not in the open packages')
            shaders[shader] = found, [slot for slot, (label, plain) in shader_slots.pixel_textures(found[1]).items()
                                      if plain and label in DETAIL_NAMES]
        found, slots = shaders[shader]
        if len(slots) != 1 or not _guid((data.get('$textures') or {}).get(str(slots[0])) or '0'):
            return False
        data['$textureTypes'] = {**(data.get('$textureTypes') or {}), str(slots[0]): 'detailTexture'}
        data['glueFlags'] = hex(port_camos.number(data.get('glueFlags', 0)) | port_camos.FLAG)
        if slots[0] != port_camos.SLOT:  # use_camo_slot makes the shader that has it there
            _stage(assets, entries, 'shds', *found, shader)
        copy = _camo_copy(name)
        copies[guid] = copy, asset_guid(copy)
        pair = _guid(data.get('$colpassMaterial') or '0')
        for other, (route, file) in library.fetch('matl', [pair] if pair else [], '.json').items():
            if other in copies or make(other, route, file):
                data['$colpassMaterial'] = f'0x{copies[other][1]:016x}'
        _material(assets, entries, copy, data, source)
        return True

    found = library.fetch('matl', mask, '.json')
    if len(found) != len(mask):
        raise ValueError(f'{len(mask) - len(found)} materials of the camo mask are not in the open packages')
    if refused := [Path(name).stem for guid, (name, source) in found.items() if guid not in copies and not make(guid, name, source)]:
        raise ValueError('No camo can show on ' + ', '.join(sorted(refused)) + ': the shader has no detail texture, which a camo replaces')
    return copies


def camo_skin(row, library, assets, entries):
    """The number of the skin that shows camos on a worn model. A model with a camo mask of its own gets a copy with 1 skin more."""
    port_camos, studio_skins = _porting()
    route = row['model'].replace('\\', '/')
    found = library.fetch('mdl_', [guid for (kind, guid), each in library.rows.items()
                                   if kind == 'mdl_' and each['name'].replace('\\', '/').casefold() == route.casefold()], '.rmdl')
    if not found:
        raise ValueError(f'{route} is not in the open packages')
    route, model = next(iter(found.values()))
    studio = model.read_bytes()
    if mask := {_guid(guid) for guid in row.get('mask', ())}:
        copies = camo_materials(mask, library, assets, entries)
        studio, skin = add_camo_skin(studio, mask, copies)
        place = _stage(assets, entries, 'mdl_', route, model)
        place.write_bytes(studio)
        for suffix in ('.vg', '.phy', '.rson'):  # the shape, the collision, and the names of its rig and animations
            if model.with_suffix(suffix).is_file():
                shutil.copyfile(model.with_suffix(suffix), place.with_suffix(suffix))
        return route, skin
    drawn = {guid for _, guid in studio_skins.textures(studio)}
    materials = {f'0x{guid:016x}': json.loads(file.read_text(encoding='utf-8-sig'))
                 for guid, (_, file) in library.fetch('matl', drawn, '.json').items()}
    families = port_camos.model_camo_family(studio, materials)
    if not families:
        raise ValueError(f'{Path(route).stem} has no skin that takes a camo. Choose its camo mask first')
    return route, families[0][0]


def npc_classes(game):
    """The classes of the engine that the NPC types of the game use."""
    import ai_data

    settings, found = ai_data.SETTINGS, set()
    for name in ai_data.index_names([game]):
        if path := ai_data.find_file([game], settings['folder'], name):
            values = ai_data.own_values(path, [game])
            found.add(values.get(settings['class_key'].casefold(), ('', Path(name).stem))[1])
    return sorted(found)


def worn_script(mod_id, worn, classes):
    """The server script that gives each model its camo. worn: {model: (skin, name of the pattern)}."""
    start, short = mod_files.mod_init_callback(mod_id, 'SERVER'), mod_files.normalized_mod_id(mod_id)
    rows = [f'\tfile.skins[ "{model.casefold()}" ] <- {skin}\n\tfile.camos[ "{model.casefold()}" ] <- "{name}"' for model, (skin, name) in worn.items()]
    npcs = ''.join(f'\tAddSpawnCallback( "{each}", {short}_Body )\n' for each in classes)
    return f'''global function {start}

struct
{{
	table<string, int> skins
	table<string, string> camos
}} file

void function {start}()
{{
{chr(10).join(rows)}

	AddCallback_OnPlayerRespawned( {short}_Body )
	AddCallback_OnPlayerWeaponActivated( {short}_Gun )
{npcs}}}

void function {short}_Body( entity body )
{{
	string model = string( body.GetModelName() ).tolower()
	foreach ( string name, string camo in file.camos )
	{{
		// the text of an asset has its quotes around the name
		if ( model.find( name ) == -1 )
			continue

		int number = RePaintCompanion_GetCamoIndex( camo )
		if ( number < 0 )
			return
		body.SetSkin( file.skins[ name ] )
		body.SetCamo( number )
		return
	}}
}}

void function {short}_Gun( entity player, entity weapon, entity oldWeapon )
{{
	if ( !IsValid( weapon ) )
		return

	string gun = weapon.GetWeaponClassName()
	string models = ( string( GetWeaponInfoFileKeyFieldAsset_Global( gun, "viewmodel" ) ) + string( GetWeaponInfoFileKeyFieldAsset_Global( gun, "playermodel" ) ) ).tolower()
	foreach ( string name, string camo in file.camos )
	{{
		if ( models.find( name ) == -1 )
			continue

		int number = RePaintCompanion_GetCamoIndex( camo )
		if ( number < 0 )
			return
		weapon.SetWeaponSkin( file.skins[ name ] )
		weapon.SetWeaponCamo( number )
		return
	}}
}}
'''


def pack(manifest, target):
    folder = rut_paths.ROOT / 'modules/RePackage/repackage/bin'
    tool = folder / 'RePackage.Port.dll'
    command = [rut_paths.ROOT / 'build/dotnet/dotnet.exe', tool] if tool.exists() else [folder / 'RePackage.exe']
    done = subprocess.run([str(part) for part in (*command, manifest)], capture_output=True, text=True, errors='replace',
                          creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
    if done.returncode or not target.is_file():
        raise ValueError((done.stderr + done.stdout)[-4000:] or 'The camos could not be packed')
    return target


def project(design, folder, work, library):
    """Write the packing project below work. Returns (build.json or None, {worn model: (skin, camo name)}, report)."""
    import manifest_core
    from resource_model.identity import asset_guid

    port_camos, _ = _porting()
    package, assets, entries = mod_files.normalized_mod_id(design['id']).casefold(), Path(work) / 'assets', []
    assets.mkdir(parents=True)
    own, rows, worn = own_patterns(design, folder), [], {}
    for name, source in own.values():
        route = f'texture/{name}.rpak'
        guid = asset_guid(route)
        _stage(assets, entries, 'txtr', route, source, guid)
        entries[-1]['disableStreaming'] = True
        rows.append((name, f'0x{guid:016x}'))
    for row in design.get('worn', ()):
        name = own[row['camo']][0] if row['camo'] in own else row['camo'].replace('\\', '/').casefold().removeprefix('texture/').removesuffix('.rpak')
        model, skin = camo_skin(row, library, assets, entries)
        if model in worn:
            raise ValueError(f'{Path(model).stem} has 2 camos')
        worn[model] = skin, name
    entries = port_camos.use_camo_slot(entries, assets)
    used = {_guid(data['shaderSet']) for entry in entries if entry['_type'] == 'matl'
            for data in [json.loads((assets / entry['_path']).with_suffix('.json').read_text(encoding='utf-8'))]}
    # The shader a material had before belongs to its game and is not part of the mod.
    entries = [entry for entry in entries if entry['_type'] != 'shds' or _guid(entry['$guid']) in used]
    if rows:
        entries = port_camos.put_list(entries, assets, package, rows)
    report = {'schema': 'resource-camo-mod-v1', 'patterns': [name for name, _ in rows],
              'worn': [{'model': model, 'camoRows': [skin], 'camo': name} for model, (skin, name) in worn.items()]}
    if not entries:
        return None, worn, report
    port_camos.check(entries, assets)
    entries.sort(key=lambda entry: manifest_core.ORDER.get(entry['_type'], 999))
    paks = Path(work) / 'paks'
    paks.mkdir()
    manifest = Path(work) / 'build.json'
    manifest.write_text(json.dumps(dict(name=package, version=8, keepDevOnly=True, assetsDir=str(assets), outputDir=str(paks),
                                        streamFileMandatory=f'paks/Win64/{package}.starpak', files=entries), indent=2), encoding='utf-8')
    return manifest, worn, report


def build_mod(source, output, game=None, packages=(), tools=None, packer=pack):
    """Make the mod folder. An older one of the same mod and author is replaced, any other folder is refused."""
    import universal_tf2port as tf2port

    port_camos, _ = _porting()
    source, output = Path(source).resolve(), Path(output).resolve()
    design = read_design(source)
    if output.exists() and (not output.is_dir() or any(output.iterdir()) and not (output / REPORT).is_file()):
        raise ValueError(f'{output} has other files. Choose an empty folder')
    author = design.get('author') or 'Unknown'
    if (output / REPORT).is_file():
        # A mod of another player can have the same ID, and with it the same folder.
        found = [mod_files.read_mod_value(output / 'mod.vdf', key) for key in ('id', 'author')]
        if found != [design['id'], author]:
            raise ValueError(f'{output} has the mod "{found[0]}" of {found[1] or "an unknown author"}, so it stays as it is. '
                             'Choose another folder, or give your mod another ID')
    if design.get('worn') and not game:
        raise ValueError('Choose the game folder first: the script of the mod needs its NPC types')
    output.parent.mkdir(parents=True, exist_ok=True)
    with rut_scratch.TemporaryDirectory(prefix=output.name + '.', dir=output.parent) as temp:
        temp = Path(temp)
        mod = temp / output.name
        mod.mkdir()
        library = Library(packages, temp / 'source', tools)
        manifest, worn, report = project(design, source.parent, temp / 'work', library)
        if manifest:
            print('Packing the camos', file=sys.stderr, flush=True)
            name = json.loads(manifest.read_text(encoding='utf-8'))['name']
            pak = packer(manifest, temp / 'work/paks' / f'{name}.rpak')
            for platform in tf2port.load_profile()['port']['platforms']:
                tf2port.stage_paks([pak], mod, platform)
        tf2port.require_plugin(mod, port_camos.PLUGIN_FILE)
        fields = {'name': design.get('name') or output.name, 'id': design['id'], 'description': design.get('description') or 'Camos',
                  'version': design.get('version') or '1.0.0', 'author': author}
        files = {'mod.vdf': mod_files.mod_vdf(fields), REPORT: json.dumps(report, indent=2) + '\n'}
        if worn:
            script = mod_files.normalized_mod_id(design['id']).casefold() + '_camos.gnut'
            files[f'{mod_files.SCRIPT_ROOT}/{script}'] = worn_script(design['id'], worn, npc_classes(game))
            files[f'{mod_files.SCRIPT_ROOT}/scripts.rson'] = mod_files.scripts_rson([('SERVER', [script])])
        mod_files.write_tree(mod, files)
        # The older mod leaves only when the new one is in its place.
        older = temp / 'older'
        if output.exists():
            output.rename(older)
        try:
            mod.rename(output)
        except OSError:
            if older.exists():
                older.rename(output)
            raise
    return {**report, 'folder': str(output), 'plugin': port_camos.PLUGIN}


def main(argv=None):
    parser = argparse.ArgumentParser(description='Camos: 1 shared list of patterns, and the models that wear them')
    actions = parser.add_subparsers(dest='action', required=True)
    mod = actions.add_parser('mod', help='Make a mod from a camo design')
    mod.add_argument('--source', metavar='FILE.json', required=True, help='The camo design (.json)')
    mod.add_argument('--output', metavar='FOLDER', required=True, help='The mod folder to make')
    mod.add_argument('--game', metavar='FOLDER', help='The Season 3 folder')
    mod.add_argument('--package', metavar='FILE.rpak', action='append', default=[], help='An RPAK that has the worn models, their materials and shaders')
    args = parser.parse_args(argv)
    return build_mod(args.source, args.output, args.game, args.package)


if __name__ == '__main__':
    print(json.dumps(main(), indent=2))

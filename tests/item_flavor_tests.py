"""Item flavor library: new items, parents, root lists, persistence and mod output. Uses made up data, no game install."""

import copy
import json
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / p) for p in ('formats/scripts', 'foundation/scripts', 'modules/ReDeploy/scripts', 'modules/RePort/porting')]
import item_flavors as flavors  # noqa: E402

ITEM = 'settings/itemflav/'


def field(name, kind, child=None, count=1):
    row = {'name': name, 'type': kind, 'offset': 0}
    if child:
        row['layout'] = {'name': '', 'extra_index': 0, 'array_count': count, 'stride': 8, 'fields': child}
    return row


COMMON = [field('assetName', 'string'), field('itemType', 'string'), field('localizationKey_NAME', 'string'),
          field('quality', 'string'), field('grxMode', 'string'), field('grxMode', 'string')]
ENTRY = [field('flavor', 'asset_path'), field('featureFlag', 'string')]
LAYOUTS = {
    'hero': [*COMMON, field('power', 'asset_path'), field('looks', 'dynamic_array', ENTRY), field('signs', 'dynamic_array', ENTRY)],
    'look': [*COMMON, field('scale', 'float3'), field('slots', 'fixed_array', [field('val', 'int32')], 2)],
    'sign': COMMON, 'power': COMMON, 'song': COMMON, 'loner': COMMON,
}


def layout(kind):
    return {'name': f'settings_layout/settings_itemtype_{kind}_layout.rpak', 'extra_index': 0, 'array_count': 1, 'stride': 64,
            'fields': LAYOUTS[kind]}


def item(path, kind, number, **changes):
    asset = ITEM + path + '.rpak'
    fields = flavors.blank_row(layout(kind))
    ref = flavors.item_ref(asset)
    values = {'assetName': asset, 'itemType': kind, 'localizationKey_NAME': f'#{ref}_NAME', 'quality': 'COMMON', 'grxMode': 'REGULAR'}
    flavors.put(fields, layout(kind), values | changes, asset)
    return {'schema': flavors.documents.SCHEMA, 'asset_type': 'stgs', 'version': 1, 'guid': flavors.asset_guid(asset), 'name': asset,
            'data': {'layout_guid': f'{list(LAYOUTS).index(kind) + 1:016x}', 'layout': layout(kind), 'value_bytes': 64, 'uniqueId': number,
                     '$modFlags': 0, 'mod_name_count': 0, 'mod_value_count': 0, 'fields': fields}}


def entries(*paths):
    return [{'flavor': ITEM + p + '.rpak'} for p in paths]


def exports():
    found = [item('sign/_empty', 'sign', 50), item('song/one', 'song', 60)]
    for index, name in enumerate(('ann', 'bob')):
        found += [
            item(f'power/{name}_jump', 'power', 10 + index), item(f'look/{name}/classic', 'look', 20 + index),
            item(f'look/{name}/rare', 'look', 30 + index), item(f'sign/{name}', 'sign', 40 + index),
            item(f'hero/{name}', 'hero', 70 + index, power=f'{ITEM}power/{name}_jump.rpak',
                 looks=entries(f'look/{name}/classic', f'look/{name}/rare'), signs=entries('sign/_empty', f'sign/{name}')),
        ]
    found.append({'schema': flavors.documents.SCHEMA, 'asset_type': 'stlt', 'version': 0, 'guid': f'{6:016x}',
                  'name': layout('loner')['name'], 'data': layout('loner')})
    return found


LISTS = f'''global function Rebuild
global const array<asset> HEROES =
[
	$"{ITEM}hero/ann.rpak",
	//$"{ITEM}hero/old.rpak",
	$"{ITEM}hero/bob.rpak"
]
global array<asset> SONGS = [
	$"{ITEM}song/one.rpak",
]

void function Rebuild()
{{
	SONGS.clear()
	for ( int i = 0; i < 1; i++ )
	{{
		SONGS.append( GetAsset( i ) ) // }}
	}}
}}'''.replace('\n', '\r\n')
ITEMS = '''global enum eItemType
{
	INVALID,
	hero, // a comment, with a comma
	look,
	#if(false)
	#endif
	sign, power, song, loner,
	COUNT
}
enum eQuality { COMMON, RARE }
enum eMode { NONE, REGULAR }
void function Read( asset a )
{
	string t = GetGlobalSettingsString( a, "itemType" )
	Assert( t in eItemType )
	string m = GetGlobalSettingsString( Get( a ), "grxMode" )
	int mode = eMode[m]
}
int function Quality( asset a )
{
	return eQuality[GetGlobalSettingsString( a, "quality" )]
}
void function Roots()
{
	foreach( asset h in HEROES )
	{
		ItemFlavor ornull f = RegisterItemFlavorFromSettingsAsset( h )
	}
	foreach ( asset s in SONGS )
		RegisterItemFlavorFromSettingsAsset( s )
	foreach ( asset s in OTHER )
		print( s )
}
'''
PDEF = '''$ENUM_START eHero
	SAID00000000070
	SAID00000000071//bob
$ENUM_END
$STRUCT_START sLoadouts
	int look_for_SAID00000000070
	int look_for_SAID00000000071
	int last
$STRUCT_END
	sLoadouts loadouts
'''.replace('\n', '\r\n')
LIST_FILE = 'scripts/vscripts/lists.gnut'
PDEF_FILE = 'cfg/server/persistent_1.pdef'


class Cosmetics(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.dir = Path(temporary.name)
        self.root = self.dir / 'game'
        self.put('platform/' + LIST_FILE, LISTS)
        self.put('platform/scripts/vscripts/items.gnut', ITEMS)
        self.put(PDEF_FILE, PDEF)
        self.put('mods/mods.vdf', '"ModList"\n{\n\t"other.mod" "1"\n\t"own.mod" "1"\n}\n')
        self.catalog = flavors.Catalog(exports())

    def put(self, name, text):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(text.encode())

    def mod(self, folder, ident, files, priority=0):
        rows = {'name': folder, 'id': ident, 'author': 'a', 'description': 'd', 'version': '1', 'overridePriority': priority}
        self.put(f'mods/{folder}/mod.vdf', '"Mod"\n{\n' + ''.join(f'"{k}" "{v}"\n' for k, v in rows.items()) + '}\n')
        for name, text in files.items():
            self.put(f'mods/{folder}/overrides/{name}', text)

    def spec(self, *items):
        return {'schema': flavors.SPEC_SCHEMA, 'items': list(items),
                'mod': {'name': 'Own', 'id': 'own.mod', 'author': 'a', 'description': 'd', 'version': '1'}}

    def build(self, *items, **options):
        return flavors.build(self.spec(*items), self.catalog, flavors.Game(self.root, 'own.mod'), **options)

    def hero(self, name='cat', **changes):
        return {'asset': f'{ITEM}hero/{name}.rpak', 'template': f'{ITEM}hero/ann.rpak'} | changes

    def look(self, name='gold', **changes):
        place = [{'parent': f'{ITEM}hero/ann.rpak', 'field': 'looks'}]
        return {'asset': f'{ITEM}look/ann/{name}.rpak', 'template': f'{ITEM}look/ann/classic.rpak', 'attach': place} | changes

    def document(self, plan, path):
        return next(d for d in plan['assets'] if d['name'] == ITEM + path + '.rpak')

    def test_template_item(self):
        plan = self.build(self.look(set={'scale': [1, 2, 3], 'slots': [4, 5], 'quality': 'RARE'}, text={'NAME': 'Gold'}))
        self.assertEqual([], plan['report']['problems'])
        made = self.document(plan, 'look/ann/gold')
        values = {f['name']: f['value'] for f in made['data']['fields']}
        self.assertEqual(ITEM + 'look/ann/gold.rpak', values['assetName'])
        self.assertEqual('#look_ann_gold_NAME', values['localizationKey_NAME'])
        self.assertEqual(['NONE'] * 2, [f['value'] for f in flavors.rows_of(made, 'grxMode')])
        self.assertEqual([4, 5], [row[0]['value'] for row in values['slots']])
        self.assertEqual(flavors.asset_guid(made['name']), made['guid'])
        parent = self.document(plan, 'hero/ann')
        looks = [row[0]['value'] for row in flavors.value_of(parent, 'looks')]
        self.assertEqual([ITEM + f'look/ann/{n}.rpak' for n in ('classic', 'rare', 'gold')], looks)
        self.assertEqual(2, len(flavors.value_of(self.catalog.get(parent['name']), 'looks')))
        self.assertIn('"look_ann_gold_NAME" "Gold"', plan['files']['resource/own_mod_english.txt'])

    def test_type_only_item(self):
        plan = self.build({'asset': ITEM + 'song/two.rpak', 'type': 'song'})
        self.assertEqual([], plan['report']['problems'])
        self.assertEqual('#song_two_NAME', flavors.value_of(self.document(plan, 'song/two'), 'localizationKey_NAME'))
        plan = self.build({'asset': ITEM + 'loner/a.rpak', 'type': 'loner', 'set': {'quality': 'RARE'}})
        self.assertEqual([], plan['report']['problems'])
        self.assertEqual(f'{6:016x}', self.document(plan, 'loner/a')['data']['layout_guid'])

    def test_bad_input(self):
        for changes, text in (
            ({'set': {'missing': 1}}, 'no field'), ({'set': {'scale': [1]}}, 'float3'), ({'set': {'slots': [1]}}, '2 entries'),
            ({'asset': ITEM + 'look/Ann.rpak'}, 'a-z'), ({'asset': ITEM + 'look/ann/rare.rpak'}, 'shipped item'),
            ({'asset': ITEM + 'look/ann_rare.rpak'}, 'already used'), ({'uniqueId': 20}, 'is used by'), ({'uniqueId': 2**31}, 'from 1 to'),
        ):
            with self.subTest(text), self.assertRaisesRegex(ValueError, text):
                self.build(self.look(**changes))
        self.assertTrue(any('quality' in p for p in self.build(self.look(set={'quality': 'SHINY'}))['report']['problems']))
        self.assertTrue(any('needs attach' in p for p in self.build(self.look(attach=[]))['report']['problems']))

    def test_unique_id(self):
        first = flavors.unique_id('a', {})
        self.assertEqual(first, flavors.unique_id('a', {}))
        self.assertNotEqual(first, flavors.unique_id('a', {first: 'b'}))
        kept = {'items': [{'asset': ITEM + 'look/ann/gold.rpak', 'uniqueId': 1234}]}
        self.assertEqual(1234, self.build(self.look(), previous=kept)['report']['items'][0]['uniqueId'])

    def test_required_lists(self):
        empty = self.build(self.hero(set={'looks': []}))['report']['problems']
        self.assertTrue(any('looks is empty' in p for p in empty))
        order = self.build(self.hero(set={'signs': entries('sign/ann', 'sign/_empty')}))['report']['problems']
        self.assertTrue(any('must start with' in p for p in order))
        wrong = self.build(self.hero(set={'power': ITEM + 'song/one.rpak'}))['report']['problems']
        self.assertTrue(any('holds power' in p for p in wrong))
        lost = self.build(self.hero(set={'power': ITEM + 'power/none.rpak'}))['report']['problems']
        self.assertTrue(any('not in the exports or the spec' in p for p in lost))

    def test_root_lists_and_persistence(self):
        song = {'asset': ITEM + 'song/two.rpak', 'type': 'song'}
        plan = self.build(self.hero(), song)
        text = plan['files']['overrides/' + LIST_FILE]
        self.assertNotIn('\n', text.replace('\r\n', ''))
        self.assertEqual([ITEM + f'hero/{n}.rpak' for n in ('ann', 'bob', 'cat')], flavors.list_entries(text)['HEROES'])
        self.assertLess(text.index('SONGS.clear()'), text.index('song/two.rpak'))
        self.assertTrue(text.rstrip().endswith('}'))
        number = flavors.said(plan['report']['items'][0]['uniqueId'])
        pdef = plan['files']['overrides/' + PDEF_FILE]
        blocks = {name: flavors.pdef_rows(pdef.splitlines()[a:b]) for _, name, a, b in flavors.pdef_blocks(pdef.splitlines())}
        self.assertEqual(['SAID00000000070', 'SAID00000000071', number], blocks['eHero'])
        self.assertEqual(['int last', f'int look_for_{number}'], blocks['sLoadouts'][-2:])
        self.assertEqual(LISTS.encode(), (self.root / 'platform' / LIST_FILE).read_bytes())

    def test_other_mods_are_kept(self):
        hero = f'\t$"{ITEM}hero/dog.rpak",\r\n'
        low = LISTS.replace(f'\t$"{ITEM}hero/ann.rpak"', hero + f'\t$"{ITEM}hero/ann.rpak"')
        self.put('mods/mods.vdf', '"ModList"\n{\n\t"low.mod" "1"\n\t"high.mod" "1"\n\t"off.mod" "0"\n\t"own.mod" "1"\n}\n')
        self.mod('low', 'low.mod', {LIST_FILE: low, PDEF_FILE: PDEF.replace('$ENUM_END', '\tSAID00000000099\r\n$ENUM_END')}, 3)
        self.mod('high', 'high.mod', {LIST_FILE: LISTS.replace('GetAsset( i )', 'GetOther( i )')}, 7)
        self.mod('off', 'off.mod', {LIST_FILE: LISTS.replace('hero/ann', 'hero/off')}, 9)
        self.mod('own', 'own.mod', {LIST_FILE: LISTS.replace('hero/ann', 'hero/stale')}, 20)
        plan = self.build(self.hero())
        text = plan['files']['overrides/' + LIST_FILE]
        for part in ('hero/dog', 'hero/cat', 'GetOther( i )'):
            self.assertIn(part, text)
        for part in ('hero/off', 'hero/stale'):
            self.assertNotIn(part, text)
        self.assertIn('SAID00000000099', plan['files']['overrides/' + PDEF_FILE])
        self.assertIn('"overridePriority" "8"', plan['files']['mod.vdf'])

    def test_unlisted_type_registers_from_a_function(self):
        one, two = ({'asset': f'{ITEM}loner/{n}.rpak', 'type': 'loner', 'set': {'quality': 'RARE'}} for n in 'ab')
        text = self.build(one, two)['files']['overrides/' + LIST_FILE]
        self.assertEqual([one['asset'], two['asset']], flavors.list_entries(text)[flavors.ROOT_FUNCTION])
        body = next(text[a:b] for name, a, b in flavors.functions(text) if name == 'Rebuild')
        self.assertIn(f'AddCallback_RegisterRootItemFlavors( {flavors.ROOT_FUNCTION} )', body)
        again, _ = flavors.merge_script(text, LISTS, [], {flavors.ROOT_FUNCTION: [one['asset'], ITEM + 'loner/c.rpak']})
        self.assertEqual(3, len(flavors.list_entries(again)[flavors.ROOT_FUNCTION]))
        self.assertEqual(1, again.count('AddCallback_RegisterRootItemFlavors'))

    def test_parent_versions_of_other_mods(self):
        changed = copy.deepcopy(self.catalog.get(ITEM + 'hero/ann.rpak'))
        flavors.attach(changed, 'looks', ITEM + 'look/ann/theirs.rpak')
        plan = self.build(self.look(), others=[('theirs', flavors.Catalog([changed]))])
        looks = [row[0]['value'] for row in flavors.value_of(self.document(plan, 'hero/ann'), 'looks')]
        self.assertEqual(['theirs', 'gold'], [Path(v).stem for v in looks[2:]])

    def test_starter_builds_a_whole_chain(self):
        spec = flavors.starter(self.catalog, ITEM + 'hero/ann.rpak', ITEM + 'hero/cat.rpak')
        made = [i['asset'].removeprefix(ITEM) for i in spec['items']]
        self.assertEqual(['hero/cat.rpak', 'power/cat_jump.rpak', 'look/cat/classic.rpak', 'sign/cat.rpak'], made)
        plan = self.build(*spec['items'])
        self.assertEqual([], plan['report']['problems'])
        self.assertEqual([], plan['report']['changed_parents'])
        signs = [Path(row[0]['value']).stem for row in flavors.value_of(self.document(plan, 'hero/cat'), 'signs')]
        self.assertEqual(['_empty', 'cat'], signs)

    def test_write_and_rebuild(self):
        out = self.dir / 'out'
        song = {'asset': ITEM + 'song/two.rpak', 'type': 'song'}
        first = flavors.write(self.build(self.look(), song), out)
        self.assertTrue(all((out / name).is_file() for name in first['files']))
        flavors.write(self.build(self.look(), previous=flavors.read_manifest(out)), out)
        self.assertFalse((out / 'assets' / (song['asset'] + '.structured.json')).exists())
        self.assertFalse((out / 'mod/overrides' / LIST_FILE).exists())
        document = json.loads((out / f'assets/{ITEM}look/ann/gold.rpak.structured.json').read_text(encoding='utf-8'))
        self.assertEqual(flavors.documents.SCHEMA, document['schema'])
        (self.dir / 'mine').mkdir()
        (self.dir / 'mine/file.txt').write_text('keep')
        with self.assertRaisesRegex(ValueError, 'not empty'):
            flavors.write(self.build(self.look()), self.dir / 'mine')

    def test_types(self):
        rows = flavors.types(self.catalog, flavors.Game(self.root))['types']
        self.assertEqual({'parent': 'hero', 'field': 'looks', 'uses': 4}, rows['look']['parents'][0])
        self.assertTrue(rows['loner']['accepted_by_scripts'])
        self.assertEqual(['COMMON', 'RARE'], next(f for f in rows['song']['fields'] if f['name'] == 'quality')['values'])


if __name__ == '__main__':
    unittest.main()

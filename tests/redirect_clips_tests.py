"""ReDirect clips: the Loop setting of animations and the camera that follows an actor.

Validator, exported script and preview data. Everything runs on scenes made here; no game is needed.
"""

from pathlib import Path
import copy
import re
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
for folder in ('modules/ReDirect/scripts', 'app/scripts', 'foundation/scripts'):
    sys.path.insert(0, str(ROOT / folder))
import universal_redirect as redirect  # noqa: E402

REGISTRY = redirect.load_registry()
SCENES = sorted((ROOT / 'foundation/profiles/rebuild/sequences').glob('*.rutseq.json'))


class Evidence:
    """The shipped evidence, plus the script functions a game folder would confirm."""

    def __init__(self):
        self.real = redirect.evidence_api.load(None)

    def __getattr__(self, name):
        return getattr(self.real, name)

    def api(self, name):
        fact = self.real.api(name)
        return fact if fact['verified'] else dict(fact, verified=True, reason=None)

    def accepts(self, name, count):
        return self.real.accepts(name, count) if self.real.api(name)['verified'] else True


EVIDENCE = Evidence()


def clip(cid, kind, start, length, **params):
    return {'id': cid, 'type': kind, 'start': start, 'length': length, 'params': params}


def scene(actor_clips=(), camera_clips=(), **fields):
    seq = redirect.new_sequence('clips', fps=20.0, duration=10.0, registry=REGISTRY)
    seq['actors'] = [
        {'id': 'beast', 'name': 'Beast', 'classname': 'prop_dynamic', 'model': 'mdl/test/beast.rmdl', 'origin': [100, 0, 0], 'angles': [0, 90, 0]},
    ]
    seq['tracks'] = [
        {'id': 't_beast', 'actor': 'beast', 'clips': list(actor_clips)},
        {'id': 't_scene', 'actor': None, 'clips': list(camera_clips)},
    ]
    seq['start'] = {'mode': 'manual'}
    seq.update(fields)
    return seq


def codes(seq, level='errors'):
    return [row['code'] for row in redirect.validate(seq, REGISTRY, EVIDENCE, locator=False)[level]]


def script(seq):
    text, unsupported, _ = redirect.build_squirrel(seq, REGISTRY, EVIDENCE, 'sha')[:3]
    return text, unsupported


def function(text, name):
    found = re.search(r'^void function \w*' + re.escape(name) + r'\(.*?^\}', text, re.S | re.M)
    assert found, name + ' is not in the script'
    return found.group(0)


def preview(seq):
    return redirect.preview_data(seq, REGISTRY, locator=False)


FOLLOW = dict(actor='beast', distance=100.0, height=50.0, angle=0.0, smoothing=0.0, look_height=50.0)
RELEASE = clip('back', 'camera_release', 9.0, 0.1)


class Loop(unittest.TestCase):
    TYPES = ('animation', 'animation_scripted', 'animation_ref')

    def test_setting(self):
        for kind in self.TYPES:
            self.assertEqual(REGISTRY['clip_types'][kind]['params']['loop']['default'], False)
        self.assertEqual(codes(scene([clip('a', 'animation', 1, 4, sequence='idle', loop=True)])), [])
        self.assertIn('bad_param', codes(scene([clip('a', 'animation', 1, 4, sequence='idle', loop='yes')])))

    def test_off_changes_nothing(self):
        plain = scene([clip('a', 'animation', 1, 4, sequence='idle')])
        off = scene([clip('a', 'animation', 1, 4, sequence='idle', loop=False)])
        self.assertEqual(script(plain)[0], script(off)[0])
        self.assertNotIn('OnAnimationDone', script(plain)[0])
        self.assertNotIn('loop', preview(off)['actors'][0]['animation_segments'][0])

    def test_script(self):
        text, unsupported = script(scene([clip('a', 'animation', 1, 4, sequence='idle', loop=True, initial_time=0.5)]))
        self.assertEqual(unsupported, [])
        track, loop, end = function(text, 'Track_t_beast'), function(text, '_Loop_a'), function(text, 'EndLoop_a')
        self.assertIn('Anim_SetInitialTime', track)
        self.assertRegex(track, r'thread \w*Loop_a\( actor, sequence_a, begin \)')
        self.assertIn('actor.EndSignal( "OnDestroy" )', loop)
        self.assertIn('float ends = begin + 5', loop)
        self.assertIn('actor.Anim_Play( sequence_a )', loop)
        self.assertNotIn('Anim_SetInitialTime', loop)
        self.assertLess(loop.index('Anim_GetPlaybackRate'), loop.index('Anim_Play('))
        self.assertLess(loop.index('Anim_Play('), loop.index('Anim_SetPlaybackRate'))
        self.assertIn('actor.Anim_Stop()', end)
        self.assertIn('OnAnimationInterrupted', function(text, 'PlayedOut'))

    def test_next_animation_takes_over(self):
        text, _ = script(scene([clip('a', 'animation', 1, 4, sequence='idle', loop=True), clip('b', 'animation', 5, 2, sequence='run')]))
        self.assertIn('Loop_a', text)
        self.assertNotIn('EndLoop_a', text)
        self.assertNotIn('Loop_b', text)

    def test_preview(self):
        seq = scene([clip('a', 'animation', 1, 4, sequence='idle', loop=True, initial_time=0.5)])
        info = {'duration': 1.0, 'fps': 20.0, 'events': [{'cycle': 0.75, 'name': 'step'}]}
        real, redirect._rseq_info = redirect._rseq_info, lambda *_: info
        try:
            looped = preview(seq)
            seq['tracks'][0]['clips'][0]['params']['loop'] = False
            once = preview(seq)
        finally:
            redirect._rseq_info = real
        times = [[round(e['time'], 3) for e in p['events'] if e['kind'] == 'anim_event'] for p in (looped, once)]
        self.assertEqual(times, [[1.25, 2.25, 3.25, 4.25], [1.25]])
        self.assertIs(looped['actors'][0]['animation_segments'][0]['loop'], True)


class Follow(unittest.TestCase):
    def test_validator(self):
        self.assertEqual(codes(scene(camera_clips=[clip('c', 'camera_follow', 1, 4, **FOLLOW), RELEASE])), [])
        self.assertEqual(codes(scene(camera_clips=[clip('c', 'camera_follow', 1, 4, actor='beast'), RELEASE])), [])
        for change, code in (
            ({'actor': None}, 'bad_param'), ({'actor': 'nobody'}, 'bad_param'), ({'distance': -1}, 'param_range'),
            ({'smoothing': -0.1}, 'param_range'), ({'height': 'high'}, 'bad_param'), ({'angle': [0, 0, 0]}, 'bad_param'),
        ):
            with self.subTest(change):
                self.assertIn(code, codes(scene(camera_clips=[clip('c', 'camera_follow', 1, 4, **dict(FOLLOW, **change)), RELEASE])))
        self.assertIn('missing_param', codes(scene(camera_clips=[clip('c', 'camera_follow', 1, 4), RELEASE])))
        self.assertIn('needs_world', codes(scene([clip('c', 'camera_follow', 1, 4, **FOLLOW)], [RELEASE])))
        self.assertIn('state_not_cleared', codes(scene(camera_clips=[clip('c', 'camera_follow', 1, 4, **FOLLOW)]), 'warnings'))

    def test_actor_not_there(self):
        seq = scene(camera_clips=[clip('c', 'camera_follow', 1, 4, **FOLLOW), RELEASE])
        seq['actors'][0][REGISTRY['actor_lifetime']['fields']['spawn']['key']] = 3.0
        self.assertIn('ref_outside_lifetime', codes(seq, 'warnings'))

    def test_script(self):
        text, unsupported = script(scene(camera_clips=[clip('c', 'camera_follow', 1, 4, **FOLLOW), RELEASE]))
        self.assertEqual(unsupported, [])
        self.assertRegex(function(text, 'Track_t_scene'), r'thread \w*Follow\( .*begin \+ 5')
        move, whole = function(text, 'FollowTarget'), function(text, '_Follow')
        for signal in ('target.EndSignal( "OnDestroy" )', 'target.EndSignal( "OnDeath" )', 'carrier.EndSignal( "OnDestroy" )'):
            self.assertIn(signal, move)
        for call in ('SetViewEntity( camera, true )', 'NonPhysicsMoveTo(', 'NonPhysicsRotateTo(', 'WaitFrame()'):
            self.assertIn(call, move)
        self.assertLess(whole.index('if ( !lost[0] )'), whole.index('ClearViewEntity'))
        self.assertNotRegex(text, r'\{\w+\}')

    def test_ends_with_the_next_shot(self):
        cut = clip('cut', 'camera_cut', 3, 1, origin=[0, 0, 0], angles=[0, 0, 0])
        text, _ = script(scene(camera_clips=[clip('c', 'camera_follow', 1, 4, **FOLLOW), cut, RELEASE]))
        self.assertRegex(function(text, 'Track_t_scene'), r'Follow\( .*begin \+ 3')

    def test_move_starts_where_the_follow_is(self):
        move = clip('m', 'camera_move', 5, 2, origin=[0, 0, 0], angles=[0, 0, 0])
        seq = scene(camera_clips=[clip('c', 'camera_follow', 1, 4, **FOLLOW), move, RELEASE])
        self.assertEqual(codes(seq), [])
        track = function(script(seq)[0], 'Track_t_scene')
        self.assertLess(track.index('e_m.SetOrigin( file.e_c.GetOrigin() )'), track.index('e_m.NonPhysicsMoveTo('))
        frames = preview(seq)['camera']
        self.assertEqual(frames[100]['origin'], frames[99]['origin'])
        self.assertEqual(frames[140]['origin'], [0, 0, 0])
        cut = scene(camera_clips=[clip('c', 'camera_cut', 1, 4, origin=[9, 9, 9], angles=[0, 0, 0]), move, RELEASE], loop=True)
        self.assertNotIn('SetOrigin( file.e_c.GetOrigin() )', script(cut)[0])

    def test_preview_place(self):
        frames = preview(scene(camera_clips=[clip('c', 'camera_follow', 1, 4, **FOLLOW), RELEASE]))['camera']
        self.assertIsNone(frames[0])
        # Behind an actor that faces +Y, looking along its facing.
        self.assertEqual((frames[20]['origin'], frames[20]['angles']), ([100.0, -100.0, 50.0], [0.0, 90.0, 0.0]))
        self.assertEqual(frames[20]['follow'], 'beast')
        self.assertEqual(frames[150]['origin'], frames[20]['origin'])  # held until the view goes back
        self.assertIsNone(frames[185])
        right = preview(scene(camera_clips=[clip('c', 'camera_follow', 1, 4, **dict(FOLLOW, angle=90.0, look_height=0.0)), RELEASE]))['camera'][20]
        self.assertEqual(right['origin'], [200.0, 0.0, 50.0])
        self.assertAlmostEqual(right['angles'][0], 26.5651, 3)  # looks down

    def test_preview_smoothing(self):
        walk = [clip('w', kind, 2, 2, **params) for kind, params in self.moves()]
        if not walk:
            self.skipTest('the registry has no clip that moves an actor')
        near, soft = (
            preview(scene(walk, [clip('c', 'camera_follow', 1, 7, **dict(FOLLOW, smoothing=s)), RELEASE]))['camera'] for s in (0.0, 0.5)
        )
        self.assertAlmostEqual(near[80]['origin'][0], 300.0, 3)
        self.assertLess(soft[60]['origin'][0], near[60]['origin'][0])
        steps = [b['origin'][0] - a['origin'][0] for a, b in zip(soft[20:150], soft[21:151])]
        self.assertTrue(all(0 <= s <= 200 / 40 + 1e-3 for s in steps))
        self.assertAlmostEqual(soft[159]['origin'][0], 300.0, 0)

    @staticmethod
    def moves():
        for kind, spec in REGISTRY['clip_types'].items():
            if spec.get('preview', {}).get('kind') == 'translate' and not spec.get('actor_categories'):
                return [(kind, {spec['preview']['target']: [300, 0, 0]})]
        return []

    def test_preview_actor_gone(self):
        seq = scene(camera_clips=[clip('c', 'camera_follow', 1, 6, **FOLLOW), RELEASE])
        seq['actors'][0][REGISTRY['actor_lifetime']['fields']['despawn']['key']] = 3.0
        frames = preview(seq)['camera']
        self.assertIsNotNone(frames[59])
        self.assertTrue(all(f is None for f in frames[60:]))


class Unconfirmed(unittest.TestCase):
    def test_plain_export_says_what_it_leaves_out(self):
        class Partly(Evidence):
            def api(self, name):
                fact = super().api(name)
                return dict(fact, verified=False, reason='not found') if name == REGISTRY['managed']['apis'][0] else fact

        seq = scene([clip('a', 'animation', 1, 4, sequence='idle', loop=True)], [clip('c', 'camera_follow', 1, 4, **FOLLOW), RELEASE])
        text, unsupported = redirect.build_squirrel(seq, REGISTRY, Partly(), 'sha')[:2]
        where = [row['where'] for row in unsupported]
        self.assertIn('clip a (animation)', where)
        self.assertIn('clip c (camera_follow)', where)
        self.assertRegex(text, r'Anim_Play\(')
        self.assertNotRegex(text, r'\{\w+\}')
        report = redirect.validate(seq, REGISTRY, Partly(), locator=False)
        self.assertIn('managed_unsupported', [row['code'] for level in ('errors', 'warnings') for row in report[level]])


class Roles(unittest.TestCase):
    """A character known only by its class and AI settings: its installed model is looked up where the scene is used."""

    def soldiers(self, **fields):
        seq = scene([clip('a', 'animation', 0, 2, sequence='climb')])
        seq['actors'][0].update({'classname': 'npc_soldier', 'aisettings': 'npc_soldier'})
        del seq['actors'][0]['model']
        seq['actors'][0].update(fields)
        return seq

    def test_the_script_names_the_character_and_not_a_model(self):
        text = script(self.soldiers())[0]
        name = '$"' + redirect.managed.ROLE + 'clips/beast.rmdl"'
        for call in ('PrecacheModel( ', 'CanPlay( ', 'SetValueForModelKey( '):
            self.assertIn(call + name, text)
        self.assertIn('SetAISettings( "npc_soldier" )', text)

    def test_a_chosen_model_stays(self):
        text = script(self.soldiers(model='mdl/test/mine.rmdl'))[0]
        self.assertIn('SetValueForModelKey( $"mdl/test/mine.rmdl" )', text)
        self.assertNotIn(redirect.managed.ROLE, text)

    def package(self, seq, model, sequences=None):
        found = {'model': model, 'missing': [] if model else ['aisettings'], 'package': {'guid': 1} if model else None}
        before = redirect.actor_sources
        redirect.actor_sources = lambda s, *_, **__: ({a['id']: found for a in s['actors']}, {1: {'sequences': sequences or {}}}, {})
        try:
            report, tree, _ = redirect._package(
                seq, REGISTRY, EVIDENCE, entity_mode='auto', locator=False, locator_cache=None, allow_errors=False
            )
        finally:
            redirect.actor_sources = before
        self.assertIsNotNone(tree, report['errors'])
        return report, next(text for path, text in tree.items() if path.endswith('.nut')), tree

    def test_a_mod_gets_the_installed_model_and_where_its_animations_are(self):
        seq = self.soldiers()
        _, text, tree = self.package(seq, 'mdl/test/found.rmdl', {'climb': {'name': 'animseq/test/pack/climb.rseq'}})
        self.assertIn('SetValueForModelKey( $"mdl/test/found.rmdl" )', text)
        self.assertIn('"animseq/test/pack/climb.rseq"', text)
        self.assertIn('"animseq\\\\test\\\\pack\\\\climb.rseq"', text)
        self.assertNotIn(redirect.managed.ROLE, text)
        self.assertNotIn('mdl/test/found.rmdl', tree[redirect.MARKER])  # the saved scene keeps the character open

    def test_a_mod_without_an_installed_model_is_reported(self):
        report, text, _ = self.package(self.soldiers(), None)
        self.assertIn('role_model_missing', [row['code'] for row in report['warnings']])
        self.assertIn('is left out, its model or animations are not in this game', text)


class Shipped(unittest.TestCase):
    def test_scenes_stay_as_they_are(self):
        self.assertTrue(SCENES)
        for path in SCENES:
            with self.subTest(path.name):
                seq = redirect.load_sequence(path)
                before = copy.deepcopy(seq)
                text = script(seq)[0]
                self.assertEqual(seq, before)
                shipped = path.with_name(path.name.replace('.rutseq.json', '.nut')).read_text(encoding='utf-8')
                for actor in seq['actors']:
                    if redirect.managed.is_npc(actor, REGISTRY, EVIDENCE) and not actor.get('model'):
                        self.assertIn(f'$"{redirect.managed.ROLE}{seq["name"]}/{actor["id"]}.rmdl"', shipped)
                        self.assertIn('// Source sha256 ' + redirect.digest(seq), shipped)
                for name in ('PlayedOut', 'FollowTarget', 'EndLoop_'):
                    self.assertNotIn(name, text)


if __name__ == '__main__':
    unittest.main()

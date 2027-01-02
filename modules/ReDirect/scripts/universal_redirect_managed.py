"""Managed Squirrel export for ReDirect scenes.

A managed scene repeats, moves with a map anchor, survives characters that are
missing, shot or destroyed, runs steps from animation events, and removes its
effects, sounds and ropes after every pass. The plain exporter
(universal_redirect.build_squirrel) stays in charge of scenes that need none of
this. Engine calls come from the clip registry; the helper calls below are
listed in the registry (managed.apis) and checked against the same evidence.
"""

import json

SCENE_FIELDS = ('loop', 'anchor')
ACTOR_FIELDS = ('required', 'fallbacks', 'sequence_folders')
ROLE = 'role/'  # starts the name that stands for a model still to be looked up
SIGNAL = 'signal:'


def _clips(seq):
    for track in seq.get('tracks', []):
        if isinstance(track, dict) and not track.get('muted'):
            for clip in track.get('clips', []):
                if isinstance(clip, dict):
                    yield track, clip


def asked(seq, registry):
    """The things in a scene that only a managed export can do."""
    out = [k for k in SCENE_FIELDS if seq.get(k)]
    out += sorted({k for a in seq.get('actors', []) if isinstance(a, dict) for k in ACTOR_FIELDS if a.get(k)})
    out += sorted({k for _, c in _clips(seq) for k in ('on_event', 'event_actor') if c.get(k)})
    out += sorted({c['type'] for _, c in _clips(seq) if registry['clip_types'].get(c.get('type'), {}).get('managed_only')})
    out += sorted({k for _, c in _clips(seq) for k in _switched_on(c, registry, 'managed_only')})
    return out


def _switched_on(clip, registry, flag):
    """The settings of a clip that are on and that the registry marks with a flag."""
    params = clip.get('params')
    specs = registry['clip_types'].get(clip.get('type'), {}).get('params', {})
    return [k for k, spec in specs.items() if spec.get(flag) and isinstance(params, dict) and params.get(k)]


def left_out(clip, registry):
    """What the plain exporter cannot do of a clip: the whole clip (its type) or some of its settings."""
    kind = [clip['type']] if registry['clip_types'].get(clip.get('type'), {}).get('managed_only') else []
    return kind or _switched_on(clip, registry, 'managed_only')


def repeats(clip, registry):
    """True when a clip plays its animation again and again until it ends."""
    return bool(_switched_on(clip, registry, 'repeats'))


def is_npc(actor, registry, evidence):
    fact = evidence.entity_class(actor.get('classname'))
    return bool(fact) and fact.get('category') in registry['managed']['npc_categories']


def missing_apis(registry, evidence):
    return [a for a in registry['managed']['apis'] if not evidence.api(a)['verified']]


def wanted(seq, registry, evidence):
    """True when the scene asks for it, or animates characters (whose models may be absent)."""
    if asked(seq, registry):
        return True
    actors = {a.get('id'): a for a in seq.get('actors', [])}
    return any(
        'sequence' in c.get('params', {}) and t.get('actor') in actors and is_npc(actors[t['actor']], registry, evidence)
        for t, c in _clips(seq)
    )


def roles(seq, registry, evidence):
    """Animated characters without a model of their own, id -> actor: their class and settings name who they are, and
    the installed model is looked up where the scene is put in the game (map build, or save and install as a mod)."""
    playing = {t.get('actor') for t, c in _clips(seq) if 'sequence' in c.get('params', {})}
    return {a['id']: a for a in seq.get('actors', []) if not a.get('model') and a['id'] in playing and is_npc(a, registry, evidence)}


def with_role_models(seq, registry, evidence):
    """The scene with a name in place of each model that is still open. ReBuild looks up its model at build time
    (modules/ReBuild/map_scene_models.cpp); no installed asset has such a name."""
    open_models = roles(seq, registry, evidence)
    if not open_models:
        return seq
    return dict(seq, actors=[
        dict(a, model=f'{ROLE}{seq["name"]}/{a["id"]}.rmdl') if a['id'] in open_models else a for a in seq['actors']
    ])


def candidates(actor):
    """The actor itself, then its stand-ins in order: (overrides, folders, sequence replacements)."""
    out = [({}, actor.get('sequence_folders', []), {})]
    for row in actor.get('fallbacks', []):
        over = {k: v for k, v in row.items() if k in ('classname', 'model', 'aisettings')}
        out.append((over, row.get('sequence_folders', []), row.get('sequences', {})))
    return out


def sequence_names(candidate, name):
    """Names to look a sequence up by on 1 candidate's own model; empty when it has no equivalent."""
    _, folders, replaced = candidate
    name = replaced.get(name, name)
    if not name:
        return []
    return [name] if '/' in name or '\\' in name else [name] + [f + name + '.rseq' for f in folders]


def models(seq):
    """Every model a scene can put in the map, first choice before its stand-ins."""
    out = []
    for actor in seq.get('actors', []):
        for over, _, _ in candidates(actor):
            model = over.get('model', actor.get('model'))
            if model and model not in out:
                out.append(model)
    return out


class _Scene:
    def __init__(self, api, seq, registry, evidence, rows):
        self.api, self.seq, self.registry, self.evidence, self.rows = api, seq, registry, evidence, rows
        self.names = api._Names(seq)
        self.fn = self.names.func
        self.unsupported, self.slots, self.functions, self.extra = [], [], [], []
        self.anchor = seq.get('anchor')
        self.actors = {a['id']: a for a in seq.get('actors', [])}
        self.npcs = {i for i, a in self.actors.items() if is_npc(a, registry, evidence)}
        self.lives = {i: api.lifetime(a, registry) for i, a in self.actors.items()}
        self.timed = {i for i, (spawn, despawn) in self.lives.items() if spawn > api.EPS or despawn is not None}
        self.clips = {i: [] for i in self.actors}
        for track, clip in _clips(seq):
            if track.get('actor') in self.clips:
                self.clips[track['actor']].append(clip)
        self.previous = api.previous_clips(seq, registry)

    # ---- text helpers

    def function(self, name, params, body):
        params = f' {params} ' if params else ''
        self.functions.append(f'void function {self.fn(name)}({params})\n{{\n' + '\n'.join(body or ['\t// nothing to do']) + '\n}\n')

    def emit(self, ops, values, indent, where):
        out = []
        for op in ops:
            params = values.get('_params', {})
            if 'when' in op and op['when'] not in params:
                continue
            if not all(params.get(k) for k in op.get('needs', [])) or any(params.get(k) for k in op.get('unless', [])):
                continue
            ok, reason, _ = self.api.op_support(op, self.evidence)
            if not ok:
                self.unsupported.append({'where': where, 'reason': reason})
                out.append(indent + f'// RUT-UNSUPPORTED {where}: {reason}')
                continue
            code = self.api._fill(op['code'], {k: v for k, v in values.items() if k != '_params'})
            out += [indent + line for line in code.split('\n')]
        return out

    def space(self, kind, text):
        if not self.anchor or kind not in ('position', 'angles'):
            return text
        return f'{self.fn("At" if kind == "position" else "Turn")}( {text} )'

    def literal(self, spec, value):
        return self.space(spec.get('space'), self.api._literal(spec['type'], value, self.names, self.registry))

    def placed(self, row, key):
        return self.space('position' if key == 'origin' else 'angles', self.api._vector_text(dict(row['properties']).get(key, '0 0 0')))

    def create(self, row, indent):
        return self.api._create_lines(
            row, self.registry, self.names, self.emit, indent,
            vector=lambda key, text: self.space({'origin': 'position', 'angles': 'angles'}.get(key), text),
        )

    def end_signals(self, aid, indent='\t'):
        lines = [indent + 'actor.EndSignal( "OnDestroy" )']
        return lines + ([indent + 'actor.EndSignal( "OnDeath" )'] if aid in self.npcs else [])

    def strings(self, items):
        return '[ ' + ', '.join(self.api._sq_string(i) for i in items) + ' ]' if items else '[]'

    # ---- actors

    def sequences(self, aid, candidate):
        out = []
        for clip in self.clips[aid]:
            name = clip.get('params', {}).get('sequence')
            for entry in sequence_names(candidate, name) if name else []:
                if entry not in out:
                    out.append(entry)
        return out

    def pick(self):
        body = []
        for aid, actor in self.actors.items():
            self.slots.append(('int', 'pick_' + aid))
            options = candidates(actor)
            animated = any(self.sequences(aid, c) for c in options)
            body.append(f'\tfile.pick_{aid} = ' + ('-1' if animated else '0'))
            if not animated:
                continue
            for n, option in enumerate(options):
                model = option[0].get('model', actor.get('model'))
                names = self.sequences(aid, option)
                if not model or not names:
                    continue
                body.append(f'\tif ( file.pick_{aid} < 0 && {self.fn("CanPlay")}( ${self.api._sq_string(model)}, {self.strings(names)} ) )')
                body.append(f'\t\tfile.pick_{aid} = {n}')
            label = f'{self.seq["name"]}: {self.api._display(actor)}'
            body.append(f'\tif ( file.pick_{aid} < 0 )')
            body.append('\t\tprintt( ' + self.api._sq_string(label + ' is left out, its model or animations are not in this game') + ' )')
            if len(options) > 1:
                body.append(f'\telse if ( file.pick_{aid} > 0 )')
                body.append('\t\tprintt( ' + self.api._sq_string(label + ' uses a stand-in, its own model is not in this game') + ' )')
        self.function('PickActors', '', body)

    def actor_functions(self, aid):
        actor, npc = self.actors[aid], aid in self.npcs
        row = next(r for r in self.rows if r['role'] == 'actor' and r['id'] == aid)
        var = self.names.handle(aid)
        body, options = [], candidates(actor)
        for n, (over, _, _) in enumerate(options):
            if n and row['placement'] == 'file':
                break
            changed = dict(row, properties=[[k, over.get(k, v)] for k, v in row['properties']])
            changed['classname'] = over.get('classname', row['classname'])
            present = {k for k, _ in changed['properties']}
            changed['properties'] += [[k, v] for k, v in over.items() if k not in present and k != 'classname']
            if len(options) > 1:
                body += [f'\tif ( file.pick_{aid} == {n} )', '\t{'] + self.create(changed, '\t\t') + ['\t}']
            else:
                body += self.create(changed, '\t')
        body += [f'\tentity actor = {var}', '\tif ( !IsValid( actor ) )', '\t\treturn']
        for field, spec in self.registry.get('actor_fields', {}).items():
            if field in actor:
                body += self.emit(spec['setup'], {'actor': 'actor', 'value': self.literal(spec, actor[field]), '_params': {}}, '\t', f'actor {aid} {field}')
        body += self.events(aid)
        if self.held(aid):
            body.append(f'\tthread {self.fn("Watch_" + aid)}( actor )')
        self.function('Create_' + aid, '', body)
        alive = f'IsValid( {var} )' + (f' && IsAlive( {var} )' if npc else '')
        body = [f'\tif ( file.pick_{aid} < 0 )', '\t\treturn', f'\tif ( !( {alive} ) )', '\t{', f'\t\t{self.fn("Create_" + aid)}()', '\t\treturn', '\t}', f'\tentity actor = {var}']
        used = {c['type'] for c in self.clips[aid]}
        done = []
        for kind in sorted(used):
            for line in self.emit(self.registry['clip_types'][kind].get('reset_ops', []), {'actor': 'actor', '_params': {}}, '\t', f'actor {aid} reset'):
                if line not in done:
                    done.append(line)
        if actor.get('parent') and '\tactor.ClearParent()' not in done:
            done.insert(0, '\tactor.ClearParent()')
        done.sort(key=lambda line: 'ClearParent' not in line)
        body += done + [f'\tactor.SetOrigin( {self.placed(row, "origin")} )', f'\tactor.SetAngles( {self.placed(row, "angles")} )']
        self.function('Ready_' + aid, '', body)

    def held(self, aid):
        """Objects a character can be holding; they are put down when it dies."""
        if aid not in self.npcs:
            return []
        out = [i for i, a in self.actors.items() if a.get('parent') == aid]
        for other, clips in self.clips.items():
            if any(c['type'] == 'parent' and c.get('params', {}).get('parent') == aid for c in clips) and other not in out:
                out.append(other)
        return out

    def watch(self, aid):
        held = self.held(aid)
        if not held:
            return
        lines = [f'\t\t\t{self.fn("PutDown")}( {self.names.handle(h)}, actor )' for h in held]
        self.function('Watch_' + aid, 'entity actor', self.end_signals(aid) + ['\tOnThreadEnd(', '\t\tfunction() : ( actor )', '\t\t{'] + lines + ['\t\t}', '\t)', '\tWaitForever()'])

    def events(self, aid):
        """Steps started by events of this character's animations; they can act on any row of the scene."""
        lines, groups = [], {}
        for target, clips in self.clips.items():
            for clip in clips:
                if clip.get('on_event') and clip.get('event_actor', target) == aid:
                    groups.setdefault(clip['on_event'], []).append((target, clip))
        for n, (event, clips) in enumerate(groups.items()):
            handler = f'Event_{aid}_{n}'
            body = ['\tfloat begin = file.begin', '\tfloat at = Time() - begin']
            for target, clip in clips:
                test = f'at >= {self.api._num(clip["start"])} && at <= {self.api._num(clip["start"] + clip["length"])}'
                if target != aid:
                    test += f' && IsValid( {self.names.handle(target)} )'
                body += [f'\tif ( {test} )', '\t{', '\t\tentity actor = ' + ('source' if target == aid else self.names.handle(target))]
                body += self.clip(target, clip, '\t\t') + ['\t}']
            self.function(handler, 'entity source', body)
            if event.startswith(SIGNAL):
                name = self.api._sq_string(event[len(SIGNAL):])
                waiter = f'Signal_{aid}_{n}'
                self.function(waiter, 'entity actor', self.end_signals(aid) + ['\twhile ( true )', '\t{', f'\t\tactor.WaitSignal( {name} )', f'\t\t{self.fn(handler)}( actor )', '\t}'])
                lines.append(f'\tthread {self.fn(waiter)}( actor )')
            else:
                name = self.api._sq_string(event)
                lines += [f'\tif ( !HasAnimEvent( actor, {name} ) )', f'\t\tAddAnimEvent( actor, {name}, {self.fn(handler)} )']
        return lines

    # ---- steps

    def end(self, clip):
        """When a clip ends; one that holds a state (such as the view) also ends when another clip changes it."""
        end, spec = clip['start'] + clip['length'], self.registry['clip_types'][clip['type']]
        if spec.get('ends_with_state'):
            for _, other in _clips(self.seq):
                kind = self.registry['clip_types'][other['type']]
                if spec['sets_state'] in (kind.get('sets_state'), kind.get('clears_state')) and clip['start'] + self.api.EPS < other['start'] < end:
                    end = other['start']
        return end

    def values(self, actor_id, clip):
        spec, params = self.registry['clip_types'][clip['type']], dict(clip.get('params', {}))
        values = {
            'actor': 'actor' if actor_id else 'null',
            'actor_or_null': 'actor' if actor_id else 'null',
            'length': self.api._num(clip['length']),
            'ends': 'begin + ' + self.api._num(self.end(clip)),
            'scene': self.fn(''),
            '_params': params,
        }
        for key, pspec in spec.get('params', {}).items():
            if key in params or 'default' in pspec:
                values['p:' + key] = self.literal(pspec, params.get(key, pspec.get('default')))
        role = spec.get('entity')
        if role:
            carried = self.registry['entities'][role].get('carries')
            values['carrier'] = self.names.handle(clip['id'])
            values['entity'] = self.names.handle(self.api._carried_id(clip['id'], carried) if carried else clip['id'])
        if spec.get('slot_type'):
            values['slot'] = 'slot_' + clip['id']
        return spec, values

    def clip(self, actor_id, clip, indent):
        spec, values = self.values(actor_id, clip)
        where = f'clip {clip["id"]} ({clip["type"]})'
        checks = []
        for key, pspec in spec.get('params', {}).items():
            if pspec['type'] == 'actor_ref' and not pspec.get('may_be_gone') and clip.get('params', {}).get(key):
                checks.append(f'IsValid( {values["p:" + key]} )')
        name = clip.get('params', {}).get('sequence') if actor_id else None
        inner = indent + ('\t' if checks else '')
        lines = []
        if name:
            options = [sequence_names(c, name) for c in candidates(self.actors[actor_id])]
            if len(options) == 1:
                lines.append(f'{inner}string sequence_{clip["id"]} = {self.fn("Find")}( actor, {self.strings(options[0])} )')
            else:
                lines.append(f'{inner}string sequence_{clip["id"]} = ""')
                for n, option in enumerate(options):
                    if option:
                        lines += [f'{inner}if ( file.pick_{actor_id} == {n} )', f'{inner}\tsequence_{clip["id"]} = {self.fn("Find")}( actor, {self.strings(option)} )']
            values['p:sequence'] = 'sequence_' + clip['id']
            group = spec.get('managed_ops', spec.get('ops', []))
            # A placement point belongs to the animation it was made for; a stand-in's replacement plays where it stands.
            placed = [k for k in values['_params'] if k == 'ref' or k.startswith('ref_') or k == 'use_ref_attachment']
            swapped = [n for n, c in enumerate(candidates(self.actors[actor_id])) if name in c[2] and options[n]]

            def play(values, indent):
                if not (placed and swapped):
                    return self.emit(group, values, indent, where)
                plain = dict(values, _params={k: v for k, v in values['_params'].items() if k not in placed})
                in_place = self.emit(group, plain, indent + '\t', where)
                ops = self.emit(group, values, indent + '\t', where)
                test = ' || '.join(f'file.pick_{actor_id} == {n}' for n in swapped)
                return [f'{indent}if ( {test} )', indent + '{'] + in_place + [indent + '}', indent + 'else', indent + '{'] + ops + [indent + '}']

            ops = play(values, inner + '\t')
            if ops and repeats(clip, self.registry):
                ops.append(f'{inner}\tthread {self.repeat(actor_id, clip, spec, values, checks, play, where)}( actor, sequence_{clip["id"]}, begin )')
            lines += [f'{inner}if ( sequence_{clip["id"]} != "" )', inner + '{'] + ops + [inner + '}'] if ops else []
        else:
            prior = self.previous.get(clip['id'])
            if prior and self.registry['clip_types'][prior['type']].get('preview', {}).get('follow'):
                lines += self.emit(spec.get('after_follow_ops', []), dict(values, previous=self.names.handle(prior['id'])), inner, where)
            lines += self.emit(spec.get('managed_ops', spec.get('ops', [])), values, inner, where)
            if spec.get('preview', {}).get('follow'):
                self.need(FOLLOW)
        if checks and lines:
            lines = [f'{indent}if ( {" && ".join(checks)} )', indent + '{'] + lines + [indent + '}']
        return lines

    def need(self, helpers):
        if helpers not in self.extra:
            self.extra.append(helpers)

    def repeat(self, aid, clip, spec, values, checks, play, where):
        """The function that plays a clip's animation again until the clip ends; returns its name."""
        rule, num = self.registry['managed']['repeat'], self.api._num
        self.need(PLAYED)
        name, stop = 'Loop_' + clip['id'], 'EndLoop_' + clip['id']
        again = dict(values, _params={k: v for k, v in values['_params'].items() if k not in rule['first_only']})
        body = self.end_signals(aid) + [f'\tfloat ends = {values["ends"]}', '\tarray<bool> playing = [ true ]']
        end = clip['start'] + clip['length']
        # An animation that starts right then takes over by itself.
        if not any(c is not clip and not c.get('on_event') and 'sequence' in c.get('params', {}) and abs(c['start'] - end) <= self.api.EPS for c in self.clips[aid]):
            stops = self.emit(spec.get('reset_ops', []), values, '\t\t', where + ' end')
            self.function(stop, 'entity actor, float ends, array<bool> playing', self.end_signals(aid) + [f'\t{self.fn("Until")}( ends )', '\tif ( playing[0] )', '\t{'] + stops + ['\t}'])
            body.append(f'\tthread {self.fn(stop)}( actor, ends, playing )')
        body += [
            '\twhile ( true )', '\t{',
            '\t\tarray<bool> done = [ false ]', f'\t\twaitthread {self.fn("PlayedOut")}( actor, done )',
            '\t\tif ( !done[0] )', '\t\t{', '\t\t\tplaying[0] = false // another animation took over', '\t\t\treturn', '\t\t}',
            '\t\tif ( Time() >= ends )', '\t\t\treturn',
        ]
        if checks:
            body += [f'\t\tif ( !( {" && ".join(checks)} ) )', '\t\t\treturn']
        body += self.emit(rule['before'], values, '\t\t', where) + play(again, '\t\t') + self.emit(rule['after'], values, '\t\t', where) + ['\t}']
        self.function(name, f'entity actor, string sequence_{clip["id"]}, float begin', body)
        return self.fn(name)

    def track(self, track):
        aid = track.get('actor')
        body = []
        if aid in self.timed:
            body += [f'\t{self.fn("Until")}( begin + {self.api._num(self.lives[aid][0])} )', f'\tif ( !IsValid( {self.names.handle(aid)} ) )', f'\t\t{self.fn("Arrive_" + aid)}()']
        if aid:
            body += [f'\tentity actor = {self.names.handle(aid)}', '\tif ( !IsValid( actor ) )', '\t\treturn'] + self.end_signals(aid)
        for clip in sorted(track.get('clips', []), key=lambda c: (c['start'], c['id'])):
            if clip.get('on_event'):
                continue  # run by the animation event instead
            lines = self.clip(aid, clip, '\t')
            if not lines:
                continue
            if clip['start'] > self.api.EPS:
                body.append(f'\t{self.fn("Until")}( begin + {self.api._num(clip["start"])} )')
            body += [f'\t// clip {clip["id"]} ({clip["type"]})'] + lines
        self.function('Track_' + track['id'], 'float begin', body)


HELPERS = '''vector function {At}( vector offset )
{
	return file.anchorOrigin + RotateVector( offset, file.anchorAngles )
}

vector function {Turn}( vector angles )
{
	return AnglesCompose( file.anchorAngles, angles )
}
'''

COMMON = '''void function {Until}( float time )
{
	float left = time - Time()
	if ( left > 0.0 )
		wait left
}

string function {Find}( entity actor, array<string> sequences )
{
	foreach ( string sequence in sequences )
	{
		if ( actor.Anim_HasSequence( sequence ) )
			return sequence
	}
	return ""
}

bool function {CanPlay}( asset model, array<string> sequences )
{
	entity probe = CreatePropDynamic( model, {place}, < 0.0, 0.0, 0.0 > )
	bool found = IsValid( probe ) && {Find}( probe, sequences ) != ""
	if ( IsValid( probe ) )
		probe.Destroy()
	return found
}

void function {PutDown}( entity held, entity holder )
{
	if ( !IsValid( held ) || held.GetParent() != holder )
		return
	held.ClearParent()
	held.SetOrigin( OriginToGround( held.GetOrigin() ) )
}

void function {EndEffect}( entity effect, float time )
{
	{Until}( time )
	if ( IsValid( effect ) )
		EffectStop( effect )
}

void function {EndRope}( entity rope, float time )
{
	{Until}( time )
	if ( IsValid( rope ) )
		rope.Destroy()
}

void function {EndSound}( entity actor, string sound, float time )
{
	actor.EndSignal( "OnDestroy" )
	{Until}( time )
	StopSoundOnEntity( actor, sound )
}
'''

# Added only to scenes that use them.
PLAYED = '''void function {PlayedOut}( entity actor, array<bool> done )
{
	actor.EndSignal( "OnAnimationInterrupted" )
	actor.WaitSignal( "OnAnimationDone" )
	done[0] = true
}
'''

FOLLOW = '''vector function {FollowAt}( vector point, float yaw, float distance, float height )
{
	return point - RotateVector( < distance, 0.0, 0.0 >, < 0.0, yaw, 0.0 > ) + < 0.0, 0.0, height >
}

void function {Follow}( entity target, entity carrier, entity camera, float distance, float height, float angle, float lookHeight, float smoothing, float ends )
{
	array<bool> lost = [ true ]
	if ( IsValid( target ) && IsValid( carrier ) && IsValid( camera ) && ( !target.IsNPC() || IsAlive( target ) ) )
		waitthread {FollowTarget}( target, carrier, camera, distance, height, angle, lookHeight, smoothing, ends, lost )
	if ( IsValid( carrier ) )
		carrier.NonPhysicsStop()
	if ( !lost[0] )
		return
	// The target died or was removed: players get their own view back.
	foreach ( entity player in GetPlayerArray() )
		player.ClearViewEntity()
}

void function {FollowTarget}( entity target, entity carrier, entity camera, float distance, float height, float angle, float lookHeight, float smoothing, float ends, array<bool> lost )
{
	target.EndSignal( "OnDestroy" )
	target.EndSignal( "OnDeath" )
	carrier.EndSignal( "OnDestroy" )
	float pitch = VectorToAngles( < distance, 0.0, lookHeight - height > ).x
	vector point = target.GetOrigin()
	float yaw = target.GetAngles().y
	float last = Time()
	carrier.SetOrigin( {FollowAt}( point, yaw + angle, distance, height ) )
	carrier.SetAngles( < pitch, yaw + angle, 0.0 > )
	foreach ( entity player in GetPlayerArray() )
		player.SetViewEntity( camera, true )
	while ( true )
	{
		WaitFrame()
		if ( Time() >= ends )
			break
		float passed = Time() - last
		last = Time()
		float part = smoothing > 0.0 ? passed / ( passed + smoothing ) : 1.0
		point += ( target.GetOrigin() - point ) * part
		yaw += AngleDiff( yaw, target.GetAngles().y ) * part
		carrier.NonPhysicsMoveTo( {FollowAt}( point, yaw + angle, distance, height ), 0.1, 0.0, 0.0 )
		carrier.NonPhysicsRotateTo( < pitch, yaw + angle, 0.0 >, 0.1, 0.0, 0.0 )
	}
	lost[0] = false
}
'''


# Read back by scene_script() in formats/map_scripts.inl: a scene that repeats, and how it does without map settings.
REPEAT = '// Repeat '


def _helpers(text, scene):
    for name in ('At', 'Turn', 'Until', 'Find', 'CanPlay', 'PutDown', 'EndEffect', 'EndRope', 'EndSound', 'PlayedOut', 'FollowAt', 'FollowTarget', 'Follow'):
        text = text.replace('{' + name + '}', scene.fn(name))
    return text.replace('{place}', 'file.anchorOrigin' if scene.anchor else '< 0.0, 0.0, 0.0 >')


def build(api, seq, registry, evidence, source_sha, rows, callback=None):
    """Squirrel text, unsupported ops and function names of a managed scene."""
    s = _Scene(api, seq, registry, evidence, rows)
    fn, num, quote = s.fn, api._num, api._sq_string
    if seq.get('loop'):
        s.slots.append(('void functionref()', 'driver'))
    s.slots += [('entity', 'e_' + r['id']) for r in rows] + [('float', 'begin'), ('bool', 'running'), ('array<entity>', 'effects'), ('array<entity>', 'ropes')]
    if s.anchor:
        s.slots += [('vector', 'anchorOrigin'), ('vector', 'anchorAngles')]
    loop = seq.get('loop')
    gap = loop.get('gap', 0) if isinstance(loop, dict) else 0
    trigger = loop.get('trigger', 'automatic') if isinstance(loop, dict) else 'automatic'

    # Init: map check, precache, signals, then Setup once the level is ready.
    init = []
    mod = registry.get('mod') or {}
    if seq.get('map'):
        init += s.emit(mod.get('map_guard', []), {'map': quote(seq['map'])}, '\t', 'map check')
    init += [f'\tPrecacheModel( ${quote(m)} )' for m in models(seq)]
    signals = []
    for track, clip in _clips(seq):
        spec, values = s.values(track.get('actor'), clip)
        if spec.get('slot_type'):
            s.slots.append((spec['slot_type'], values['slot']))
        init += s.emit(spec.get('init', []), values, '\t', f'clip {clip["id"]} ({clip["type"]}) init')
        event = clip.get('on_event') or ''
        if event.startswith(SIGNAL) and event[len(SIGNAL):] not in signals:
            signals.append(event[len(SIGNAL):])
    init += [f'\tRegisterSignal( {quote(n)} )' for n in signals]
    ready = s.emit(mod.get('level_ready', []), {'setup': fn('Setup')}, '\t', 'level ready')
    init += ready if ready and not any('RUT-UNSUPPORTED' in line for line in ready) else [f'\t{fn("Setup")}()']

    s.pick()
    for aid in s.actors:
        s.actor_functions(aid)
        s.watch(aid)

    def attach(aid, indent):
        parent = s.actors[aid].get('parent')
        if not parent:
            return []
        var, holder, point = s.names.handle(aid), s.names.handle(parent), s.actors[aid].get('attachment', '')
        ops = s.emit(
            registry['actor_parent']['setup'],
            {'actor': var, 'parent': holder, 'attachment': quote(point), 'offset': 'false' if point else 'true'},
            indent + '\t', f'actor {aid} parent',
        )
        return [f'{indent}if ( IsValid( {var} ) && IsValid( {holder} ) )', indent + '{'] + ops + [indent + '}']

    # Setup: anchor, choice of models, things that stay, then the start.
    setup = []
    if s.anchor:
        setup += [
            f'\tarray<entity> anchors = GetEntArrayByScriptName( {quote(s.anchor)} )',
            '\tif ( anchors.len() == 0 )', '\t{',
            f'\t\tprintt( {quote(seq["name"] + ": its map anchor " + s.anchor + " is not in this map, the scene does not run")} )',
            '\t\treturn', '\t}',
            '\tfile.anchorOrigin = anchors[0].GetOrigin()', '\tfile.anchorAngles = anchors[0].GetAngles()',
        ]
    setup.append(f'\t{fn("PickActors")}()')
    missing, needed = [], [a for a, row in s.actors.items() if row.get('required')]
    if needed:
        missing = ['\tif ( ' + ' || '.join(f'file.pick_{a} < 0' for a in needed) + ' )']
        setup += [*missing, '\t{', f'\t\tprintt( {quote(seq["name"] + ": the scene does not run without an actor it needs")} )', '\t\treturn', '\t}']
    fixed = [r for r in rows if r['role'] != 'actor']
    for row in fixed:
        setup += s.create(row, '\t')
        if row.get('parent'):
            setup += s.emit(
                registry['actor_parent']['setup'],
                {'actor': s.names.handle(row['id']), 'parent': s.names.handle(row['parent']), 'attachment': '""', 'offset': 'true'},
                '\t', f'{row["role"]} {row["id"]} carried',
            )
    start = seq.get('start', {'mode': 'manual'})
    mode = registry['start_modes'][start.get('mode', 'manual')]
    values, handler, extra = {'play': fn('Play')}, None, []
    if mode.get('requires') == 'trigger':
        values['trigger'] = s.names.handle(start['trigger'])
    if mode.get('handler_from'):
        handler = values['handler'] = fn('Start')
        signature = evidence.handler_signature(mode['handler_from'])
        if signature is None:
            raise ValueError(mode['handler_from'] + ' has no documented functionref signature in evidence')
        args = [a.strip() for a in signature.split(',') if a.strip()]
        args = [a if len(a.split()) > 1 else f'{a} arg{n}' for n, a in enumerate(args)]
        once = mode.get('once', True)
        if mode.get('requires') == 'trigger':
            once = next((t.get('once', True) for t in seq.get('triggers', []) if t['id'] == start['trigger']), once)
        guard = ''
        if once:
            s.slots.append(('bool', 'started'))
            guard = '\tif ( file.started )\n\t\treturn\n\tfile.started = true\n'
        extra.append(f'void function {handler}( {", ".join(args)} )\n{{\n{guard}\tthread {fn("Play")}()\n}}\n'.replace('(  )', '()'))
    if loop:
        # A map's driver decides when the scene arrives (map_scripts_deploy.inl).
        setup += ['\tif ( file.driver != null )', '\t{', '\t\tthread file.driver()', '\t\treturn', '\t}']
    if trigger == 'button':
        setup.append(f'\tprintt( {quote(seq["name"] + ": waits for its button, or for a script that calls " + fn("Arrive"))} )')
    else:
        setup += s.emit(mode.get('init', []), values, '\t', 'start ' + start.get('mode', 'manual'))

    # Pass: everyone in place, all rows on 1 clock, then a clean stage.
    body = []
    for aid in s.actors:
        if aid in s.timed:
            var = s.names.handle(aid)
            body += [f'\tif ( IsValid( {var} ) )', f'\t\t{var}.Destroy()']
        else:
            body.append(f'\t{fn("Ready_" + aid)}()')
    for row in fixed:
        if registry['entities'][row['role']].get('carries') or row['role'] not in ('skit_node', 'trigger') and not row.get('parent'):
            var = s.names.handle(row['id'])
            body += [f'\tif ( IsValid( {var} ) )', '\t{', f'\t\t{var}.SetOrigin( {s.placed(row, "origin")} )', f'\t\t{var}.SetAngles( {s.placed(row, "angles")} )', '\t}']
    for aid in s.actors:
        if aid not in s.timed and s.actors[aid].get('parent') not in s.timed:
            body += attach(aid, '\t')
    body += ['\tfloat begin = Time()', '\tfile.begin = begin']
    lives = {}
    for aid in s.actors:
        if aid not in s.timed:
            continue
        spawn, despawn = s.lives[aid]
        var = s.names.handle(aid)
        s.function('Arrive_' + aid, '', [f'\t{fn("Ready_" + aid)}()'] + attach(aid, '\t'))
        life = [f'\t{fn("Until")}( begin + {num(spawn)} )', f'\tif ( !IsValid( {var} ) )', f'\t\t{fn("Arrive_" + aid)}()']
        if despawn is not None:
            life += [f'\t{fn("Until")}( begin + {num(despawn)} )', f'\tif ( IsValid( {var} ) )', '\t{']
            life += s.emit(registry['actor_lifetime'].get('despawn', []), {'actor': var}, '\t\t', f'actor {aid} despawn') + ['\t}']
        s.function('Life_' + aid, 'float begin', life)
        lives[aid] = fn('Life_' + aid)
        body.append(f'\tthread {lives[aid]}( begin )')
    for track in seq.get('tracks', []):
        if not track.get('muted') and track.get('clips'):
            s.track(track)
            body.append(f'\tthread {fn("Track_" + track["id"])}( begin )')
    body.append(f'\t{fn("Until")}( begin + {num(seq["duration"])} )')
    if loop:
        body.append(f'\t{fn("CleanUp")}()')
        clean = []
        for track, clip in _clips(seq):
            spec, vals = s.values(track.get('actor'), clip)
            stops = s.emit(spec.get('stop_ops', []), vals, '\t\t' if track.get('actor') else '\t', f'clip {clip["id"]} stop')
            if stops and track.get('actor'):
                var = s.names.handle(track['actor'])
                stops = [f'\tif ( IsValid( {var} ) )', '\t{', f'\t\tentity actor = {var}'] + stops + ['\t}']
            if stops and stops != clean[-len(stops):]:
                clean += stops
        clean += [
            '\tforeach ( entity effect in file.effects )', '\t{', '\t\tif ( IsValid( effect ) )', '\t\t\tEffectStop( effect )', '\t}', '\tfile.effects.clear()',
            '\tforeach ( entity rope in file.ropes )', '\t{', '\t\tif ( IsValid( rope ) )', '\t\t\trope.Destroy()', '\t}', '\tfile.ropes.clear()',
        ]
        s.function('CleanUp', '', clean)
    s.function('Pass', '', body)
    play = ['\tif ( file.running )', '\t\treturn', '\tfile.running = true']
    if loop:
        play += ['\twhile ( true )', '\t{', f'\t\t{fn("Pass")}()'] + ([f'\t\twait {num(gap)}'] if gap > 0 else []) + ['\t}']
    else:
        play += [f'\t{fn("Pass")}()', '\tfile.running = false']

    header = [
        f'// Generated by ReSource Universal Tool from the scene "{seq.get("title") or seq["name"]}".',
        f'// Source sha256 {source_sha}. Re-export instead of editing.',
        f'// {callback}() runs when the mod loads and calls {fn("Init")}().' if callback
        else f'// Call {fn("Init")}() from your mod init; it sets the scene up when the level is ready.',
    ]
    filed = [r['id'] for r in rows if r['placement'] == 'file']
    if filed:
        header.append(f'// Entity-file output: merge {seq["name"]}_script.ent into the map script partition ({len(filed)} entities).')
    if loop:
        repeat = {'title': seq.get('title') or seq['name'], 'trigger': trigger, 'gap': gap}
        header.append(REPEAT + json.dumps(repeat))
    if s.unsupported:
        header.append(f'// {len(s.unsupported)} unsupported op(s) are marked RUT-UNSUPPORTED below.')
    text = '\n'.join(header) + '\n\n'
    text += ''.join(f'global function {f}\n' for f in ([callback] if callback else []) + [fn('Init'), fn('Play')] + ([fn('Arrive'), fn('SetDriver')] if loop else [])) + '\n'
    text += 'struct\n{\n' + ''.join(f'\t{t} {n}\n' for t, n in s.slots) + '} file\n\n'
    text += f'void function {fn("Init")}()\n{{\n' + '\n'.join(init) + '\n}\n\n'
    text += f'void function {fn("Setup")}()\n{{\n' + '\n'.join(setup) + '\n}\n\n'
    text += f'void function {fn("Play")}()\n{{\n' + '\n'.join(play) + '\n}\n\n'
    if loop:
        arrive = [*missing, *(['\t\treturn'] if missing else []), '\tif ( file.running )', '\t\treturn', '\tfile.running = true', f'\t{fn("Pass")}()', '\tfile.running = false']
        text += f'// Plays the scene 1 time and returns when it has ended.\nvoid function {fn("Arrive")}()\n{{\n' + '\n'.join(arrive) + '\n}\n\n'
        text += f'// Call before the level is ready: driver then runs in place of the scene\'s own start.\nvoid function {fn("SetDriver")}( void functionref() driver )\n{{\n\tfile.driver = driver\n}}\n\n'
    text += '\n'.join(s.functions + extra) + '\n'
    text += (_helpers(HELPERS, s) + '\n' if s.anchor else '') + _helpers(COMMON, s)
    text += ''.join('\n' + _helpers(helpers, s) for helpers in s.extra)
    if callback:
        text += f'\nvoid function {callback}()\n{{\n\t{fn("Init")}()\n}}\n'
    return text, s.unsupported, {
        'init': fn('Init'), 'setup': fn('Setup'), 'play': fn('Play'), 'mod_init': callback, 'spawn': None,
        'start_handler': handler, 'actor_spawn': {a: fn('Arrive_' + a) for a in lives}, 'actor_lifetime': lives, 'managed': True,
    }

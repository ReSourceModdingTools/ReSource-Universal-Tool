# SPDX-License-Identifier: GPL-3.0-or-later
"""Parent Switch: space switching for Child Of constraints that never moves
anything in world space.

* Switch operator: changes which Child Of drives a bone/object, keys the
  influences as stepped (constant) keys, holds the frame before, and re-solves
  every affected key so the world-space motion is unchanged.
* Auto-compensation: any edit to a Child Of (influence, target, subtarget,
  mute, inverse, adding one) restores the previous world transform at once.
* Capture/Restore world motion: snapshot world motion over a range, edit the
  rig however you like, then re-key it back to the snapshot.
"""

import json

import bpy
from bpy.app.handlers import persistent
from bpy.props import BoolProperty, EnumProperty, IntProperty, PointerProperty, StringProperty
from bpy_extras import anim_utils
from mathutils import Euler, Matrix

from .unkeyed import Edits
from .weapon import wrapped_label

ALL_ROT = ("rotation_quaternion", "rotation_axis_angle", "rotation_euler")
_esc = bpy.utils.escape_identifier


def rot_path(t):
    return {"QUATERNION": "rotation_quaternion", "AXIS_ANGLE": "rotation_axis_angle"}.get(
        t.rotation_mode, "rotation_euler")


# --------------------------------------------------------------------------
# Owner: a pose bone or an object that can carry Child Of constraints
# --------------------------------------------------------------------------

class Owner:
    __slots__ = ("ob", "pb")

    def __init__(self, ob, pb=None):
        self.ob = ob
        self.pb = pb

    @property
    def t(self):
        return self.pb if self.pb is not None else self.ob

    @property
    def key(self):
        return (self.ob.name, self.pb.name if self.pb is not None else "")

    @property
    def label(self):
        return f"{self.ob.name}:{self.pb.name}" if self.pb is not None else self.ob.name

    @property
    def prefix(self):
        return f'pose.bones["{_esc(self.pb.name)}"].' if self.pb is not None else ""

    @property
    def group(self):
        return self.pb.name if self.pb is not None else "Object Transforms"

    def world(self):
        if self.pb is not None:
            return self.ob.matrix_world @ self.pb.matrix
        return self.ob.matrix_world.copy()

    def childofs(self):
        return [c for c in self.t.constraints if c.type == 'CHILD_OF']

    def depth(self):
        d, o = 0, self.ob
        while o.parent:
            d, o = d + 1, o.parent
        return d * 100000 + (len(self.pb.parent_recursive) + 1 if self.pb is not None else 0)

    # ---- animation data ----
    def fcurves(self):
        ad = self.ob.animation_data
        if not ad or not ad.action or ad.action_slot is None:
            return ()
        cb = anim_utils.action_get_channelbag_for_slot(ad.action, ad.action_slot)
        return cb.fcurves if cb else ()

    def fcurve(self, path, index=0):
        for fc in self.fcurves():
            if fc.data_path == path and fc.array_index == index:
                return fc
        return None

    def _frames(self, paths):
        return {int(round(kp.co.x)) for fc in self.fcurves() if fc.data_path in paths
                for kp in fc.keyframe_points}

    def transform_key_frames(self):
        return self._frames(self.transform_paths())

    def infl_path(self, c):
        return self.prefix + f'constraints["{_esc(c.name)}"].influence'

    def driven(self, c):
        """A driver sets this influence, so it can't be keyed here."""
        ad = self.ob.animation_data
        return bool(ad) and any(d.data_path == self.infl_path(c) for d in ad.drivers)

    def transform_paths(self):
        return {self.prefix + p for p in ("location", "scale") + ALL_ROT}

    def influence_paths(self):
        return {self.infl_path(c) for c in self.childofs()}

    def switch_key_frames(self):
        return self._frames(self.influence_paths())

    def has_anim(self):
        return bool(self.transform_key_frames() or self.switch_key_frames())

    def key_transforms(self, f, preserve=False):
        for p in ("location", rot_path(self.t), "scale"):
            if not preserve:
                self.t.keyframe_insert(p, frame=f, group=self.group)
                continue
            for i in range(len(getattr(self.t, p))):
                fc = self.fcurve(self.prefix + p, i)
                if fc is not None and len(fc.keyframe_points):
                    insert_key_preserving(fc, f)
                else:
                    self.t.keyframe_insert(p, index=i, frame=f, group=self.group)

    def key_influence(self, c, f, v, preserve=False, stepped=True):
        fc = self.fcurve(self.infl_path(c))
        if preserve and fc is not None and len(fc.keyframe_points):
            insert_key_preserving(fc, f)
        else:
            c.influence = v
            c.keyframe_insert("influence", frame=f, group=self.group)
            fc = self.fcurve(self.infl_path(c))
        if fc and stepped:
            for kp in fc.keyframe_points:
                if abs(kp.co.x - f) < 0.5:
                    kp.interpolation = 'CONSTANT'

    def delete_influence_keys(self, c, a, b):
        fc = self.fcurve(self.infl_path(c))
        if not fc:
            return
        kps = fc.keyframe_points
        for i in reversed(range(len(kps))):
            if a - 0.5 <= kps[i].co.x <= b + 0.5:
                kps.remove(kps[i])
        fc.update()


_AUTO = {'AUTO', 'AUTO_CLAMPED'}


def insert_key_preserving(fc, f):
    """Insert a key at frame f without changing the curve's shape anywhere
    (exact de Casteljau split of Bezier segments; neighbours' handles pinned)."""
    kps = fc.keyframe_points
    if any(abs(k.co.x - f) < 1e-4 for k in kps):
        return
    v = fc.evaluate(f)
    left = [k for k in kps if k.co.x < f]
    right = [k for k in kps if k.co.x > f]
    k0 = max(left, key=lambda k: k.co.x) if left else None
    k1 = min(right, key=lambda k: k.co.x) if right else None
    x0 = k0.co.x if k0 else None
    x1 = k1.co.x if k1 else None
    seg = k0.interpolation if k0 else None
    split = None
    if k0 and k1 and seg == 'BEZIER':
        p = [k0.co.copy(), k0.handle_right.copy(), k1.handle_left.copy(), k1.co.copy()]
        lerp = lambda a, b, t: a + (b - a) * t
        lo, hi = 0.0, 1.0
        for _ in range(60):
            t = (lo + hi) / 2
            q = [lerp(p[i], p[i + 1], t) for i in range(3)]
            r = [lerp(q[0], q[1], t), lerp(q[1], q[2], t)]
            if lerp(r[0], r[1], t).x < f:
                lo = t
            else:
                hi = t
        split = (q, r)
    saved = {}
    for k in (k0, k1):
        if k is not None:
            saved[k.co.x] = (k.handle_left.copy(), k.handle_right.copy())
    new = kps.insert(f, v, options={'FAST'})
    new_x = new.co.x
    by_x = {round(k.co.x, 4): k for k in kps}
    nk = by_x[round(new_x, 4)]
    for x, (hl, hr) in saved.items():
        k = by_x[round(x, 4)]
        for side in ("left", "right"):
            ht = getattr(k, f"handle_{side}_type")
            if ht in _AUTO:
                setattr(k, f"handle_{side}_type", 'ALIGNED')
            elif ht == 'VECTOR':
                setattr(k, f"handle_{side}_type", 'FREE')
        k.handle_left, k.handle_right = hl, hr
    if split:
        q, r = split
        by_x[round(x0, 4)].handle_right = q[0]
        by_x[round(x1, 4)].handle_left = q[2]
        nk.interpolation = 'BEZIER'
        nk.handle_left_type = nk.handle_right_type = 'ALIGNED'
        nk.handle_left, nk.handle_right = r[0], r[1]
    elif k0 and k1:
        nk.interpolation = seg
    elif k1:  # before first key: follow extrapolation
        nk.interpolation = 'LINEAR' if fc.extrapolation == 'LINEAR' else 'CONSTANT'
    else:     # after last key
        by_x[round(x0, 4)].interpolation = 'LINEAR' if fc.extrapolation == 'LINEAR' else 'CONSTANT'
        nk.interpolation = by_x[round(x0, 4)].interpolation
    fc.update()


def resolve_owner(key):
    ob = bpy.data.objects.get(key[0])
    if ob is None:
        return None
    if key[1]:
        pb = ob.pose.bones.get(key[1]) if ob.pose else None
        return Owner(ob, pb) if pb else None
    return Owner(ob)


def segment_end(o, start, scene):
    """Last frame a switch at `start` affects: up to the next switch key, else the end of the
    animation (last transform key or end of the scene/preview range, whichever is later)."""
    nxt = [k for k in o.switch_key_frames() if k > start]
    if nxt:
        return min(nxt) - 1
    last = scene.frame_preview_end if scene.use_preview_range else scene.frame_end
    return max([start, last] + [k for k in o.transform_key_frames() if k > start])


# --------------------------------------------------------------------------
# World-space solver (works through any constraint stack)
# --------------------------------------------------------------------------

def _close(a, b):
    return all(abs(a[i][j] - b[i][j]) <= 1e-5 * (1.0 + abs(b[i][j])) for i in range(4) for j in range(4))


def apply_basis(t, m):
    prev_e = t.rotation_euler.copy()
    prev_q = t.rotation_quaternion.copy()
    t.matrix_basis = m
    mode = t.rotation_mode
    if mode == 'QUATERNION':
        q = t.rotation_quaternion.copy()
        q.make_compatible(prev_q)
        t.rotation_quaternion = q
    elif mode != 'AXIS_ANGLE':
        t.rotation_euler = Euler(tuple(t.rotation_euler), mode).to_matrix().to_euler(mode, prev_e)


def solve(pairs, vl, rounds=32):
    """Set each owner's basis so its final (constrained) world matrix equals the target.

    final = K @ G(basis) for any left-acting constraint stack, so
    G_new = G @ F^-1 @ D is exact; blended/dependent cases converge by iteration.
    """
    pairs = sorted(pairs, key=lambda p: p[0].depth())
    for _ in range(rounds):
        bad = [(o, o.world(), d) for o, d in pairs]
        bad = [b for b in bad if not _close(b[1], b[2])]
        if not bad:
            return True
        for o, f, d in bad:
            t = o.t
            g = o.ob.convert_space(pose_bone=o.pb, matrix=t.matrix_basis, from_space='LOCAL', to_space='WORLD')
            apply_basis(t, o.ob.convert_space(pose_bone=o.pb, matrix=g @ f.inverted_safe() @ d,
                                              from_space='WORLD', to_space='LOCAL'))
        vl.update()
    return False


def pin_world(vl, per_frame, edits):
    """per_frame: {frame: [(owner, world_matrix)]}. Solves and keys frame by frame.
    Frames that already match get shape-preserving keys, so untouched motion stays identical."""
    ok = True
    for f in sorted(per_frame):
        edits.go(f, vl)
        pairs = per_frame[f]
        # A pose that is not keyed yet is not on the curve, so its key takes the pose itself.
        matched = {o.key for o, d in pairs if _close(o.world(), d)
                   and not (f == edits.frame and edits.has(o.ob, o.transform_paths()))}
        ok &= solve(pairs, vl)
        for o, _ in pairs:
            o.key_transforms(f, preserve=o.key in matched)
            if f == edits.frame:
                edits.drop(o.ob, o.transform_paths())
    return ok


# --------------------------------------------------------------------------
# Switch engine
# --------------------------------------------------------------------------

class Plan:
    """Keep the owner's world motion over [start, end] while its Child Of setup changes.

    new:     influences to key at `switch` (stepped), or None to leave influences alone.
    revert:  full pre-edit constraint state to restore for the snapshot (auto mode).
    apply:   full post-edit constraint state to put back after the snapshot (auto mode).
    """
    __slots__ = ("owner", "start", "end", "new", "switch", "infl_end", "revert", "apply", "frames", "bounds")

    def __init__(self, owner, start, end, new=None, switch=None, infl_end=None, revert=None, apply=None):
        self.owner, self.start, self.end, self.new = owner, start, end, new
        self.switch = start if switch is None else switch
        self.infl_end = end if infl_end is None else infl_end
        self.revert, self.apply = revert, apply
        self.frames, self.bounds = set(), set()


def full_state(o):
    return {c.name: (c.influence, c.mute, c.target.name if c.target else "", c.subtarget, c.inverse_matrix.copy())
            for c in o.childofs()}


def set_state(o, st, frame=None, influence=True):
    for c in o.childofs():
        s = st.get(c.name)
        if s is None:
            continue
        infl, mute, tname, sub, inv = s
        tgt = bpy.data.objects.get(tname) if tname else None
        if c.target != tgt:
            c.target = tgt
        if c.subtarget != sub:
            c.subtarget = sub
        if c.mute != mute:
            c.mute = mute
        c.inverse_matrix = inv
        if not influence:
            continue
        fc = o.fcurve(o.infl_path(c))
        if fc is not None and frame is not None:  # a key the edit just wrote at this frame goes back too
            for kp in fc.keyframe_points:
                if abs(kp.co.x - frame) < 0.5:
                    dy = infl - kp.co.y
                    kp.co.y += dy
                    kp.handle_left.y += dy
                    kp.handle_right.y += dy
            fc.update()
        c.influence = infl


def run_switch(scene, vl, plans, bake='KEYS', hold=True, restore=False):
    global _suspend
    _suspend += 1
    f0 = scene.frame_current
    edits = Edits(scene)
    try:
        for p in plans:
            o, s, e = p.owner, p.start, p.end
            fr = {s, e} | (set(range(s, e + 1)) if bake == 'EVERY'
                           else {k for k in o.transform_key_frames() if s <= k <= e})
            if p.new is not None:
                fr.add(p.switch)
                if hold:
                    fr.add(p.switch - 1)
                if restore:
                    fr.add(p.infl_end + 1)
            p.bounds = {f for f in fr if not s <= f <= e}
            p.frames = fr - p.bounds
            if p.revert:
                set_state(o, p.revert, f0)
                edits.drop(o.ob, o.influence_paths())

        snap = {}
        for f in sorted(set().union(*(p.frames | p.bounds for p in plans))):
            edits.go(f, vl)
            for p in plans:
                if f in p.frames or f in p.bounds:
                    o = p.owner
                    snap[f, o.key] = (o.world(), {c.name: c.influence for c in o.childofs()})

        # boundary frames first: shape-preserving keys, before anything inside the span moves
        for f in sorted(set().union(*(p.bounds for p in plans))):
            edits.go(f, vl)
            for p in plans:
                if f in p.bounds:
                    p.owner.key_transforms(f, preserve=True)

        for p in plans:
            o = p.owner
            if p.apply:
                set_state(o, p.apply, influence=False)
            for c in o.childofs():
                if o.driven(c):
                    continue
                if p.new is None:
                    if p.apply and c.name in p.apply and o.fcurve(o.infl_path(c)) is None:
                        c.influence = p.apply[c.name][0]
                    continue
                if hold:
                    o.key_influence(c, p.switch - 1, snap[p.switch - 1, o.key][1][c.name], preserve=True)
                if restore:
                    o.key_influence(c, p.infl_end + 1, snap[p.infl_end + 1, o.key][1][c.name],
                                    preserve=True, stepped=False)
                o.delete_influence_keys(c, p.switch, p.infl_end)
                o.key_influence(c, p.switch, p.new.get(c.name, snap[p.switch, o.key][1][c.name]))
            if p.new is not None:
                edits.drop(o.ob, o.influence_paths())

        per_frame = {}
        for p in plans:
            for f in p.frames:
                per_frame.setdefault(f, []).append((p.owner, snap[f, p.owner.key][0]))
        return pin_world(vl, per_frame, edits)
    finally:
        edits.go(f0, vl)
        _suspend -= 1
        refresh_cache(scene, vl)


# --------------------------------------------------------------------------
# Auto-compensation (watches Child Of edits)
# --------------------------------------------------------------------------

_cache = {}    # owner key -> (frame, sig, infl, world, full_state)
_pending = {}  # owner key -> (cached entry, scene name)
_suspend = 0


def state(o):
    cs = o.childofs()
    sig = tuple((c.name, c.mute, c.target.name if c.target else "", c.subtarget,
                 tuple(round(x, 4) for row in c.inverse_matrix for x in row)) for c in cs)
    infl = tuple(round(c.influence, 5) for c in cs)
    return sig, infl


def owners_of(ob, active):
    if ob.type == 'ARMATURE' and ob.pose:
        act = ob.data.bones.active
        for pb in ob.pose.bones:
            if (act is not None and pb.name == act.name) or any(c.type == 'CHILD_OF' for c in pb.constraints):
                yield Owner(ob, pb)
    if ob == active or any(c.type == 'CHILD_OF' for c in ob.constraints):
        yield Owner(ob)


def _entry(o, frame):
    return (frame, *state(o), o.world(), full_state(o))


def refresh_cache(scene, vl):
    active = vl.objects.active if vl else None
    frame = scene.frame_current
    for ob in scene.objects:
        for o in owners_of(ob, active):
            if o.key not in _pending:
                _cache[o.key] = _entry(o, frame)


def _user_changed(o, frame, scene):
    """True if an influence change came from the user rather than from F-curve evaluation."""
    autokey = scene.tool_settings.use_keyframe_insert_auto
    for c in o.childofs():
        if o.driven(c):
            continue
        fc = o.fcurve(o.infl_path(c))
        if fc is None:
            return True
        if abs(fc.evaluate(frame) - c.influence) > 1e-5:
            return True
        if autokey and any(abs(kp.co.x - frame) < 0.5 for kp in fc.keyframe_points):
            return True
    return False


@persistent
def _on_depsgraph(scene, depsgraph):
    if _suspend or not scene.psw.auto_compensate:
        return
    frame = scene.frame_current
    vl = depsgraph.view_layer
    active = vl.objects.active if vl else None
    hit = False
    for u in depsgraph.updates:
        if not isinstance(u.id, bpy.types.Object):
            continue
        for o in owners_of(u.id.original, active):
            k = o.key
            if k in _pending:
                continue
            sig, infl = state(o)
            old = _cache.get(k)
            if old and old[0] == frame and (old[1] != sig or (old[2] != infl and _user_changed(o, frame, scene))):
                _pending[k] = (old, scene.name)
                hit = True
            else:
                _cache[k] = _entry(o, frame)
    if hit:
        if bpy.app.timers.is_registered(_flush):
            bpy.app.timers.unregister(_flush)
        bpy.app.timers.register(_flush, first_interval=0.25)  # debounce slider drags


def _playing():
    wm = bpy.context.window_manager
    return any(win.screen.is_animation_playing for win in (wm.windows if wm else ()))


@persistent
def _on_frame(scene, depsgraph=None):
    """The first edit on a new frame is compared with how that frame was before it."""
    if _suspend or not scene.psw.auto_compensate or _playing():
        return
    refresh_cache(scene, depsgraph.view_layer if depsgraph else bpy.context.view_layer)


def compensate(scene, vl, o, old):
    """Undo the world-space jump an edit to o's Child Of constraints caused."""
    frame, old_sig, old_infl, old_world, old_full = old
    st = scene.psw
    sig, infl = state(o)
    new_full = full_state(o)
    keying = st.auto_key and (o.has_anim() or scene.tool_settings.use_keyframe_insert_auto)
    if keying and set(new_full) == set(old_full):
        seg = segment_end(o, frame, scene)
        new = {n: v[0] for n, v in new_full.items()} if infl != old_infl else None
        if sig == old_sig:   # influence only: stepped switch, motion kept until the next switch
            s, e = frame, seg
        else:                # target/inverse/mute affect every frame: keep the whole animation
            keys = o.transform_key_frames() | o.switch_key_frames() | {frame}
            s = min(keys | {scene.frame_start})
            e = max(keys | {scene.frame_end})
        run_switch(scene, vl, [Plan(o, s, e, new, frame, seg, old_full, new_full)],
                   bake=st.bake, hold=st.hold_before, restore=False)
        return
    global _suspend
    _suspend += 1
    try:
        solve([(o, old_world)], vl)
        if keying:
            o.key_transforms(frame)
    finally:
        _suspend -= 1


def _flush():
    global _suspend
    items = list(_pending.items())
    _pending.clear()
    wm = bpy.context.window_manager
    win = wm.windows[0] if wm and wm.windows else None
    done = False
    for key, (old, scene_name) in items:
        scene = bpy.data.scenes.get(scene_name)
        o = resolve_owner(key)
        if scene is None or o is None or scene.frame_current != old[0]:
            continue
        vl = win.view_layer if win and win.scene == scene else scene.view_layers[0]
        compensate(scene, vl, o, old)
        refresh_cache(scene, vl)
        done = True
    if done and win:
        with bpy.context.temp_override(window=win):
            bpy.ops.ed.undo_push(message="Parent Switch: keep world transform")
    return None


def _reset_later():
    wm = bpy.context.window_manager
    for win in (wm.windows if wm else ()):
        refresh_cache(win.scene, win.view_layer)
    return None


@persistent
def _on_reset(*_):
    _cache.clear()
    _pending.clear()
    if not bpy.app.timers.is_registered(_reset_later):
        bpy.app.timers.register(_reset_later, first_interval=0.1)


# --------------------------------------------------------------------------
# Settings, operators, UI
# --------------------------------------------------------------------------

class PSW_Settings(bpy.types.PropertyGroup):
    span: EnumProperty(name="Span", default='SEGMENT', items=[
        ('SEGMENT', "Until Next Switch", "From the current frame until the next switch"),
        ('RANGE', "Frame Range", "Only from Start to End")])
    frame_start: IntProperty(name="Start", default=1)
    frame_end: IntProperty(name="End", default=250)
    bake: EnumProperty(name="Keys", default='KEYS', items=[
        ('KEYS', "Existing Keys", "Only change frames that already have keys. The curves stay easy to edit"),
        ('EVERY', "Every Frame", "Set a key on every frame. Use it when the motion between keys must match exactly")])
    hold_before: BoolProperty(name="Hold Frame Before", default=True,
                              description="Set a key for the old parent 1 frame before the switch, so earlier motion stays the same")
    restore_after: BoolProperty(name="Restore After Range", default=True,
                                description="Go back to the old parent 1 frame after End")
    auto_compensate: BoolProperty(name="Stay in Place When I Edit a Parent", default=True,
                                  description="When you change a Child Of constraint yourself, for example its influence or target, "
                                              "the bone or object does not move")
    auto_key: BoolProperty(name="Key It Too", default=True,
                           description="Set keys for that correction when it is animated or Auto Keying is on")
    snapshot: StringProperty(options={'HIDDEN'})


def active_owner(context):
    pb = context.active_pose_bone if context.mode == 'POSE' else None
    if pb is not None:
        return Owner(pb.id_data, pb)
    return Owner(context.active_object) if context.active_object else None


def selected_owners(context):
    if context.mode == 'POSE':
        return [Owner(pb.id_data, pb) for pb in (context.selected_pose_bones or [])]
    return [Owner(ob) for ob in context.selected_objects]


def _range_frames(o, s, e, bake):
    if bake == 'EVERY':
        return set(range(s, e + 1))
    return {s, e} | {k for k in o.transform_key_frames() if s <= k <= e}


class PSW_OT_switch(bpy.types.Operator):
    """Switch parent space, keeping world motion (stepped influence keys + re-solved transform keys)"""
    bl_idname = "psw.switch"
    bl_label = "Switch Parent"
    bl_options = {'REGISTER', 'UNDO'}

    constraint: StringProperty(name="Constraint", description="Child Of on the active item to switch to; empty = World")

    def execute(self, context):
        scene, st = context.scene, context.scene.psw
        ref = None
        if self.constraint:
            act = active_owner(context)
            c = act.t.constraints.get(self.constraint) if act else None
            if c is None:
                self.report({'ERROR'}, f"No constraint '{self.constraint}' on the active item")
                return {'CANCELLED'}
            ref = (c.target, c.subtarget, c.name)
        plans, skipped = [], []
        f = scene.frame_current
        for o in selected_owners(context):
            cs = o.childofs()
            if not cs:
                continue
            if any(o.driven(c) for c in cs):
                skipped.append(f"{o.label} (a driver sets its parent)")
                continue
            pick = None
            if ref:
                m = ([c for c in cs if c.target == ref[0] and c.subtarget == ref[1]]
                     or [c for c in cs if c.name == ref[2]])
                if not m:
                    skipped.append(o.label)
                    continue
                pick = m[0].name
            new = {c.name: 1.0 if c.name == pick else 0.0 for c in cs}
            s, e = (f, segment_end(o, f, scene)) if st.span == 'SEGMENT' else (st.frame_start, st.frame_end)
            plans.append(Plan(o, s, max(s, e), new))  # switch = start, influence span = [start, end]
        if not plans:
            self.report({'WARNING'}, "Nothing to switch: " + (", ".join(skipped) or "no selected item has a Child Of constraint"))
            return {'CANCELLED'}
        ok = run_switch(scene, context.view_layer, plans, st.bake, st.hold_before,
                        st.span == 'RANGE' and st.restore_after)
        if skipped:
            self.report({'WARNING'}, "Skipped, no matching parent: " + ", ".join(skipped))
        if not ok:
            self.report({'WARNING'}, "Some frames could not be matched exactly (locked/limited channels?)")
        return {'FINISHED'}


class PSW_OT_scene_range(bpy.types.Operator):
    """Use the preview range (or scene range) as Start-End"""
    bl_idname = "psw.scene_range"
    bl_label = "Use Scene Range"
    bl_options = {'REGISTER', 'UNDO'}

    def execute(self, context):
        sc, st = context.scene, context.scene.psw
        pr = sc.use_preview_range
        st.frame_start = sc.frame_preview_start if pr else sc.frame_start
        st.frame_end = sc.frame_preview_end if pr else sc.frame_end
        return {'FINISHED'}


class PSW_OT_capture(bpy.types.Operator):
    """Remember the world-space motion of the selection over Start-End"""
    bl_idname = "psw.capture"
    bl_label = "Capture World Motion"

    def execute(self, context):
        scene, st = context.scene, context.scene.psw
        owners = selected_owners(context)
        if not owners:
            return {'CANCELLED'}
        frames = {o.key: _range_frames(o, st.frame_start, st.frame_end, st.bake) for o in owners}
        data, edits = {}, Edits(scene)
        for f in sorted(set().union(*frames.values())):
            edits.go(f, context.view_layer)
            for o in owners:
                if f in frames[o.key]:
                    data.setdefault("\t".join(o.key), {})[str(f)] = [x for row in o.world() for x in row]
        edits.go(edits.frame, context.view_layer)
        st.snapshot = json.dumps(data)
        self.report({'INFO'}, f"Captured {len(owners)} item(s)")
        return {'FINISHED'}


class PSW_OT_restore(bpy.types.Operator):
    """Re-key the captured items so their world-space motion matches the capture"""
    bl_idname = "psw.restore"
    bl_label = "Restore World Motion"
    bl_options = {'REGISTER', 'UNDO'}

    @classmethod
    def poll(cls, context):
        return bool(context.scene.psw.snapshot)

    def execute(self, context):
        global _suspend
        scene = context.scene
        per_frame = {}
        for k, frames in json.loads(scene.psw.snapshot).items():
            o = resolve_owner(tuple(k.split("\t")))
            if o is None:
                continue
            for f, flat in frames.items():
                per_frame.setdefault(int(f), []).append((o, Matrix([flat[i:i + 4] for i in range(0, 16, 4)])))
        edits = Edits(scene)
        _suspend += 1
        try:
            ok = pin_world(context.view_layer, per_frame, edits)
        finally:
            edits.go(edits.frame, context.view_layer)
            _suspend -= 1
            refresh_cache(scene, context.view_layer)
        if not ok:
            self.report({'WARNING'}, "Some frames could not be matched exactly")
        return {'FINISHED'}


def _clabel(c):
    if c.target is None:
        return f"{c.name} (no target)"
    return f"{c.target.name} › {c.subtarget}" if c.subtarget else c.target.name


class PSW_PT_panel(bpy.types.Panel):
    bl_idname = "PSW_PT_section"
    bl_label = "Parent Switch"
    bl_space_type = 'VIEW_3D'
    bl_region_type = 'UI'
    bl_category = "ReSource"
    bl_order = 2
    bl_options = {'DEFAULT_CLOSED'}

    def draw(self, context):
        lay, st = self.layout, context.scene.psw
        o = active_owner(context)
        if o is None:
            lay.label(text="Select a bone or an object", icon='INFO')
            return
        cs = o.childofs()
        lay.label(text=o.label, icon='BONE_DATA' if o.pb is not None else 'OBJECT_DATA')
        if not cs:
            wrapped_label(lay.column(align=True), context, "It has no parents to switch between. Add a Child Of constraint "
                          "for each parent, for example 1 for the hand and 1 for the weapon.")
            return
        lay.label(text=f"Follows from frame {context.scene.frame_current}:")
        col = lay.column(align=True)
        col.scale_y = 1.2
        for c in cs:
            on = c.influence > 0.5 and not c.mute
            col.operator("psw.switch", text=_clabel(c), icon='RADIOBUT_ON' if on else 'RADIOBUT_OFF', depress=on).constraint = c.name
        free = not any(c.influence > 0.5 and not c.mute for c in cs)
        col.operator("psw.switch", text="World (no parent)", icon='RADIOBUT_ON' if free else 'RADIOBUT_OFF', depress=free).constraint = ""
        part = lay.column(align=True)
        part.active = False
        ends = f"from frame {st.frame_start} to {st.frame_end}" if st.span == 'RANGE' else "until the next switch"
        wrapped_label(part, context, f"Click a parent to switch, {ends}. The motion stays the same and the keys are set for you.")
        head, body = lay.panel("PSW_options", default_closed=True)
        head.label(text="Options")
        if body:
            col = body.column()
            col.prop(st, "span", text="Lasts")
            if st.span == 'RANGE':
                self.frames(col, st)
                col.prop(st, "restore_after")
            col.prop(st, "bake", text="Correct")
            col.prop(st, "hold_before")
            col.separator()
            col.prop(st, "auto_compensate")
            sub = col.row()
            sub.active = st.auto_compensate
            sub.prop(st, "auto_key")
        head, body = lay.panel("PSW_motion", default_closed=True)
        head.label(text="Remember Motion")
        if body:
            wrapped_label(body.column(align=True), context, "Remember how the selection moves, change parents or constraints, "
                          "then bring the same motion back.")
            self.frames(body, st)
            row = body.row(align=True)
            row.operator("psw.capture", text="Remember", icon='REC')
            row.operator("psw.restore", text="Bring Back", icon='LOOP_BACK')

    @staticmethod
    def frames(layout, st):
        row = layout.row(align=True)
        row.prop(st, "frame_start")
        row.prop(st, "frame_end")
        row.operator("psw.scene_range", text="", icon='PREVIEW_RANGE')


class PSW_PT_bone_constraints(bpy.types.Panel):
    bl_label = "Parent Switch"
    bl_space_type = 'PROPERTIES'
    bl_region_type = 'WINDOW'
    bl_context = "bone_constraint"
    bl_order = 0
    draw = PSW_PT_panel.draw
    frames = staticmethod(PSW_PT_panel.frames)


class PSW_PT_object_constraints(bpy.types.Panel):
    bl_label = "Parent Switch"
    bl_space_type = 'PROPERTIES'
    bl_region_type = 'WINDOW'
    bl_context = "constraint"
    bl_order = 0
    draw = PSW_PT_panel.draw
    frames = staticmethod(PSW_PT_panel.frames)


classes = (PSW_Settings, PSW_OT_switch, PSW_OT_scene_range, PSW_OT_capture, PSW_OT_restore, PSW_PT_panel,
           PSW_PT_bone_constraints, PSW_PT_object_constraints)
_HANDLERS = ((bpy.app.handlers.depsgraph_update_post, _on_depsgraph),
             (bpy.app.handlers.frame_change_post, _on_frame),
             (bpy.app.handlers.animation_playback_post, _on_frame),
             (bpy.app.handlers.undo_post, _on_reset),
             (bpy.app.handlers.redo_post, _on_reset),
             (bpy.app.handlers.load_post, _on_reset))


def register():
    for c in classes:
        bpy.utils.register_class(c)
    bpy.types.Scene.psw = PointerProperty(type=PSW_Settings)
    for lst, fn in _HANDLERS:
        if fn not in lst:
            lst.append(fn)
    _on_reset()


def unregister():
    for lst, fn in _HANDLERS:
        if fn in lst:
            lst.remove(fn)
    for fn in (_flush, _reset_later):
        if bpy.app.timers.is_registered(fn):
            bpy.app.timers.unregister(fn)
    del bpy.types.Scene.psw
    for c in reversed(classes):
        bpy.utils.unregister_class(c)
    _cache.clear()
    _pending.clear()

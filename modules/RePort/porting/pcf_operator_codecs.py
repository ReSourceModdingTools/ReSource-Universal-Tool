"""Verified Source53 PCF operator codecs for S3 EFCT2 compiled records.

Shared native-backed families are implemented below. Other operators remain
explicit gaps; no effect is marked converted from a partial operator set.
"""

from collections import Counter
import json
import math
import os
import struct
import uuid

COMMON = {
    'operator start fadein': (3, 'f', 0x20, 0.0),
    'operator end fadein': (3, 'f', 0x24, 0.0),
    'operator start fadeout': (3, 'f', 0x28, 0.0),
    'operator end fadeout': (3, 'f', 0x2C, 0.0),
    'operator fade oscillate': (3, 'f', 0x30, 0.0),
    'operator time offset seed': (2, 'i', 0x34, 0),
    'operator time offset min': (3, 'f', 0x38, 0.0),
    'operator time offset max': (3, 'f', 0x3C, 0.0),
    'operator time scale seed': (2, 'i', 0x40, 0),
    'operator time scale min': (3, 'f', 0x44, 1.0),
    'operator time scale max': (3, 'f', 0x48, 1.0),
    'operator strength scale seed': (2, 'i', 0x4C, 0),
    'operator strength random scale min': (3, 'f', 0x50, 1.0),
    'operator strength random scale max': (3, 'f', 0x54, 1.0),
    'operator end cap state': (2, 'i', 0x58, -1),
}
RENDER_COMMON = {
    'Visibility input minimum': (3, 'f', 0x60, 0.0),
    'Visibility input maximum': (3, 'f', 0x64, 1.0),
    'Visibility Alpha Scale minimum': (3, 'f', 0x68, 0.0),
    'Visibility Alpha Scale maximum': (3, 'f', 0x6C, 1.0),
    'Visibility Radius Scale minimum': (3, 'f', 0x70, 1.0),
    'Visibility Radius Scale maximum': (3, 'f', 0x74, 1.0),
    'Visibility Radius FOV Scale base': (3, 'f', 0x78, 0.0),
    'Visibility Proxy Radius': (3, 'f', 0x7C, 1.0),
    'Visibility input distance minimum': (3, 'f', 0x80, 0.0),
    'Visibility input distance maximum': (3, 'f', 0x84, 0.0),
    'Visibility input dot minimum': (3, 'f', 0x88, 0.0),
    'Visibility input dot maximum': (3, 'f', 0x8C, 0.0),
    'Visibility Proxy Instant Zero': (4, 'B', 0x90, True),
    'Visibility Proxy Null Zone': (3, 'f', 0x94, 0.2),
    'Visibility Proxy Input Control Point Number': (2, 'i', 0x98, -1),
}

RENDER_PREFIX = COMMON | RENDER_COMMON
ALIASES = {'operator time strength random scale max': 'operator strength random scale max'}
# Titanfall 2's names of fields that the Season 3 layouts call otherwise. The order of the registrations in its client
# gives the pairs; Season 3's own copies of the same effects hold the same values there.
SOURCE_NAMES = {
    'position along epitrochoid': {
        'first dimension 0-2 (-1 disables)': 'first dimension',
        'second dimension 0-2 (-1 disables)': 'second dimension',
        'scale from conrol point (radius 1/radius 2/offset)': 'scale from conrol point',
    },
    'position along ring': {
        'Override CP (X/Y/Z *= Radius/Thickness/Speed)': 'scale CP',
        'Override CP 2 (X/Y/Z *= Pitch/Yaw/Roll)': 'angle scale CP',
    },
    'remap difference of sequential particle vector to scalar': {
        'difference minimum': 'input minimum',
        'difference maximum': 'input maximum',
        'output is scalar of initial random range': 'output is scalar of current value',
        'only active within specified difference': 'only active within specified input range',
        'also set ouput to previous particle': 'also set output to previous particle',
    },
    'render models': {
        'use animation': 'animated',
        'scale animation rate': 'scale animation rate by field',
        'attach to control point 0': 'use control point 0',
    },
}
# Defaults of the source game where the Season 3 layout has none. A source file leaves these out.
SOURCE_DEFAULTS = {
    'position along epitrochoid': {'radius 1': 40.0, 'radius 2': 24.0, 'point offset': 4.0, 'particle density': 10.0},
}
# Graph operators: DMX array kind (its item kind is 14 lower) and floats in a point.
GRAPHS = {'graph scalar': (23, 2), 'graph vector': (25, 4)}
LIFETIME = (('lifetime_min', 0.0), ('lifetime_max', 0.0), ('lifetime_random_exponent', 1.0))

# Native R2 field registrations (schema batch) and S3 copier/corpus contracts.
# Tuples: source key, DMX type, packed format, S3 payload offset, source default.
SCHEMAS = {
    'lifespan minimum velocity decay': (
        'Lifespan Minimum Velocity Decay',
        'operators',
        bytes(4),
        [('minimum velocity', 3, 'f', 0, 1.0)],
    ),
    'cull when crossing plane': (
        'Cull when crossing plane',
        'operators',
        bytes(20),
        [
            ('Control Point for point on plane', 2, 'i', 0, 0),
            ('Cull plane offset', 3, 'f', 4, 0.0),
            ('Plane Normal', 10, '3f', 8, (0.0, 0.0, 1.0)),
        ],
    ),
    'follow projectile arc (for use with weapons)': (
        'Follow Projectile Arc (for use with weapons)',
        'operators',
        bytes(20),
        [
            ('max path prediction duration', 3, 'f', 0, 2.0),
            ('scroll speed', 3, 'f', 4, 0.0),
            ('fade in dist', 3, 'f', 8, 0.0),
            ('fade out dist', 3, 'f', 12, 0.0),
            ('match arc endpoints exactly', 4, 'B', 16, True),
        ],
    ),
    'remap velocity to vector': (
        'Remap Velocity to Vector',
        'operators',
        bytes(12),
        [('output field', 2, 'i', 0, 0), ('normalize', 4, 'B', 4, False), ('scale factor', 3, 'f', 8, 1.0)],
    ),
    'remap scalar to vector': (
        'Remap Scalar to Vector',
        'initializers',
        bytes(60),
        [
            ('input field', 2, 'i', 0, 8),
            ('output field', 2, 'i', 4, 0),
            ('input minimum', 3, 'f', 8, 0.0),
            ('input maximum', 3, 'f', 12, 1.0),
            ('output minimum', 10, '3f', 16, (0.0, 0.0, 0.0)),
            ('output maximum', 10, '3f', 28, (1.0, 1.0, 1.0)),
            ('emitter lifetime start time (seconds)', 3, 'f', 40, -1.0),
            ('emitter lifetime end time (seconds)', 3, 'f', 44, -1.0),
            ('output is scalar of initial random range', 4, 'B', 48, False),
            ('control_point_number', 2, 'i', 52, 0),
            ('use local system', 4, 'B', 56, True),
        ],
    ),
    'constrain particles to a box': (
        'Constrain particles to a box',
        'constraints',
        bytes(24),
        [('min coords', 10, '3f', 0, (0.0, 0.0, 0.0)), ('max coords', 10, '3f', 12, (0.0, 0.0, 0.0))],
    ),
    'movement dampen relative to control point': (
        'Movement Dampen Relative to Control Point',
        'operators',
        bytes(12),
        [('control_point_number', 2, 'i', 0, 0), ('falloff range', 3, 'f', 4, 100.0), ('dampen scale', 3, 'f', 8, 1.0)],
    ),
    'lifespan minimum alpha decay': (
        'Lifespan Minimum Alpha Decay',
        'operators',
        bytes(4),
        [('minimum alpha', 3, 'f', 0, 0.0)],
    ),
    'stop effect after duration': (
        'Stop Effect after Duration',
        'operators',
        bytes(16),
        [
            ('Duration at which to Stop', 3, 'f', 0, 1.0),
            ('Control Point to Scale Duration', 2, 'i', 4, -1),
            ('Control Point Field X/Y/Z', 2, 'i', 8, 0),
            ('Destroy All Particles Immediately', 4, 'B', 12, False),
            ('Play End Cap Effect', 4, 'B', 13, True),
        ],
    ),
    'set control point to impact point': (
        'Set Control Point to Impact Point',
        'operators',
        bytes(160),
        [
            ('Control Point to Set', 2, 'i', 0, 1),
            ('Control Point to Trace From', 2, 'i', 4, 1),
            ('Trace Direction Override', 10, '3f', 8, (0.0, 0.0, 0.0)),
            ('Trace Update Rate', 3, 'f', 20, 0.5),
            ('Max Trace Length', 3, 'f', 24, 1024.0),
            ('Offset End Point Amount', 3, 'f', 28, 0.0),
            ('trace collision group', 5, '128s', 32, 'NONE'),
        ],
    ),
    'remap world cp to screen cp': (
        'Remap World CP to Screen CP',
        ('operators', 'initializers'),
        bytes(12),
        [
            ('input control point', 2, 'i', 0, 0),
            ('output control point', 2, 'i', 4, -1),
            ('max screen space coordinate', 3, 'f', 8, 1000.0),
        ],
    ),
    'set child control points from particle positions': (
        'Set child control points from particle positions',
        'operators',
        bytes(20),
        [
            ('Group ID to affect', 2, 'i', 0, 0),
            ('First control point to set', 2, 'i', 4, 0),
            ('# of control points to set', 2, 'i', 8, 1),
            ('first particle to copy', 2, 'i', 12, 0),
            ('set orientation', 4, 'B', 16, False),
        ],
    ),
    'movement rotate particle around axis': (
        'Movement Rotate Particle Around Axis',
        'operators',
        bytes(24),
        [
            ('Rotation Axis', 10, '3f', 0, (0.0, 0.0, 1.0)),
            ('Rotation Rate', 3, 'f', 12, 180.0),
            ('Control Point', 2, 'i', 16, 0),
            ('Use Local Space', 4, 'B', 20, False),
        ],
    ),
    'inherit attribute from parent particle': (
        'Inherit Attribute From Parent Particle',
        'operators',
        bytes(16),
        [
            ('Inherited Field', 2, 'i', 0, 3),
            ('Scale', 3, 'f', 4, 1.0),
            ('Random Parent Particle Distribution', 4, 'B', 8, False),
            ('Particle Increment Amount', 2, 'i', 12, 1),
        ],
    ),
    'position within box random': (
        'Position Within Box Random',
        'initializers',
        bytes(32),
        [
            ('min', 10, '3f', 0, (0.0, 0.0, 0.0)),
            ('max', 10, '3f', 12, (0.0, 0.0, 0.0)),
            ('control point number', 2, 'i', 24, 0),
            ('use local space', 4, 'B', 28, False),
        ],
    ),
    'vector random': (
        'Vector Random',
        'initializers',
        bytes(28),
        [
            ('min', 10, '3f', 0, (0.0, 0.0, 0.0)),
            ('max', 10, '3f', 12, (0.0, 0.0, 0.0)),
            ('output field', 2, 'i', 24, 0),
        ],
    ),
    'position along path random': (
        'Position Along Path Random',
        'initializers',
        bytes(28),
        [
            ('maximum distance', 3, 'f', 0, 0.0),
            ('start control point number', 2, 'i', 4, 0),
            ('end control point number', 2, 'i', 8, 0),
            ('bulge control 0=random 1=orientation of start pnt 2=orientation of end point', 2, 'i', 12, 0),
            ('bulge', 3, 'f', 16, 0.0),
            ('mid point position', 3, 'f', 20, 0.5),
        ],
    ),
    'set position between two control points': (
        'Set Position Between Two Control Points',
        'operators',
        bytes(40),
        [
            ('input minimum', 3, 'f', 0, 0.0),
            ('input maximum', 3, 'f', 4, 1.0),
            ('output minimum', 3, 'f', 8, 0.0),
            ('output maximum', 3, 'f', 12, 1.0),
            ('input field', 2, 'i', 16, 3),
            ('starting control point', 2, 'i', 20, 0),
            ('ending control point', 2, 'i', 24, 1),
            ('clamp delta factor', 10, '3f', 28, (1.0, 1.0, 1.0)),
        ],
    ),
    'oscillate scalar simple': (
        'Oscillate Scalar Simple',
        'operators',
        bytes(20),
        [
            ('oscillation field', 2, 'i', 0, 7),
            ('oscillation rate', 3, 'f', 4, 0.0),
            ('oscillation frequency', 3, 'f', 8, 1.0),
            ('oscillation multiplier', 3, 'f', 12, 2.0),
            ('oscillation start phase', 3, 'f', 16, 0.5),
        ],
    ),
    'lerp endcap scalar': (
        'Lerp EndCap Scalar',
        'operators',
        bytes(12),
        [('lerp time', 3, 'f', 0, 1.0), ('output field', 2, 'i', 4, 3), ('value to lerp to', 3, 'f', 8, 1.0)],
    ),
    'rotation basic': ('Rotation Basic', 'operators', bytes(1), []),
    'emit decal': (
        'Emit Decal',
        'renderers',
        bytes(136),
        [
            ('emission distance', 3, 'f', 0, 100.0),
            ('randomize orientation', 4, 'B', 4, True),
            ('use collision normal', 4, 'B', 5, True),
        ],
    ),
    'normal align to cp': ('Normal Align to CP', 'initializers', bytes(28), [('control_point_number', 2, 'i', 0, 0)]),
    'rotation yaw random': (
        'Rotation Yaw Random',
        'initializers',
        bytes(32),
        [
            ('yaw_offset_min', 3, 'f', 0, 0.0),
            ('yaw_offset_max', 3, 'f', 4, 360.0),
            ('yaw_initial', 3, 'f', 8, 0.0),
            ('yaw_random_exponent', 3, 'f', 24, 1.0),
        ],
    ),
    'rotation speed random': (
        'Rotation Speed Random',
        'initializers',
        bytes(32),
        [
            ('rotation_speed_random_min', 3, 'f', 0, 0.0),
            ('rotation_speed_random_max', 3, 'f', 4, 360.0),
            ('rotation_speed_constant', 3, 'f', 8, 0.0),
            ('rotation_speed_random_exponent', 3, 'f', 24, 1.0),
            ('randomly_flip_direction', 4, 'B', 28, True),
        ],
    ),
    'render_screen_velocity_rotate': (
        'render_screen_velocity_rotate',
        'renderers',
        bytes(8),
        [('rotate_rate(dps)', 3, 'f', 0, 0.0), ('forward_angle', 3, 'f', 4, -90.0)],
    ),
    'set control point positions': (
        'Set Control Point Positions',
        'operators',
        bytes(88),
        [
            (f'{name} Control Point Number', 2, 'i', i * 20, i + 1)
            for i, name in enumerate(('First', 'Second', 'Third', 'Fourth'))
        ]
        + [
            (f'{name} Control Point Parent', 2, 'i', i * 20 + 4, 0)
            for i, name in enumerate(('First', 'Second', 'Third', 'Fourth'))
        ]
        + [
            (f'{name} Control Point Location', 10, '3f', i * 20 + 8, v)
            for i, (name, v) in enumerate(
                zip(
                    ('First', 'Second', 'Third', 'Fourth'),
                    ((128.0, 0.0, 0.0), (0.0, 128.0, 0.0), (-128.0, 0.0, 0.0), (0.0, -128.0, 0.0)),
                )
            )
        ]
        + [
            ('Set positions in world space', 4, 'B', 80, False),
            ('Control Point to offset positions from', 2, 'i', 84, 0),
        ],
    ),
    'color lit per particle': (
        'Color Lit Per Particle',
        'initializers',
        bytes(48),
        [
            ('color1', 8, '4B', 24, (255, 255, 255, 255)),
            ('color2', 8, '4B', 28, (255, 255, 255, 255)),
            ('tint perc', 3, 'f', 32, 0.0),
            ('tint blend mode', 2, 'i', 36, 0),
            ('light amplification amount', 3, 'f', 40, 1.0),
            ('light sky scale', 3, 'f', 44, 1.0),
        ],
    ),
    'remap control point to scalar': (
        'Remap Control Point to Scalar',
        ('operators', 'initializers'),
        bytes(40),
        [
            ('emitter lifetime start time (seconds)', 3, 'f', 0, -1.0),
            ('emitter lifetime end time (seconds)', 3, 'f', 4, -1.0),
            ('input control point number', 2, 'i', 8, 0),
            ('input minimum', 3, 'f', 12, 0.0),
            ('input maximum', 3, 'f', 16, 1.0),
            ('input field 0-2 X/Y/Z', 2, 'i', 20, 0),
            ('output field', 2, 'i', 24, 3),
            ('output minimum', 3, 'f', 28, 0.0),
            ('output maximum', 3, 'f', 32, 1.0),
            ('output is scalar of initial random range', 4, 'B', 36, False),
        ],
    ),
    'remap control point to vector': (
        'Remap Control Point to Vector',
        'operators',
        bytes(72),
        [
            ('emitter lifetime start time (seconds)', 3, 'f', 0, -1.0),
            ('emitter lifetime end time (seconds)', 3, 'f', 4, -1.0),
            ('input control point number', 2, 'i', 8, 0),
            ('input minimum', 10, '3f', 12, (0.0, 0.0, 0.0)),
            ('input maximum', 10, '3f', 24, (0.0, 0.0, 0.0)),
            ('output field', 2, 'i', 36, 0),
            ('output minimum', 10, '3f', 40, (0.0, 0.0, 0.0)),
            ('output maximum', 10, '3f', 52, (0.0, 0.0, 0.0)),
            ('output is scalar of initial random range', 4, 'B', 64, False),
            ('output is scalar of current value', 4, 'B', 65, False),
            ('offset position', 4, 'B', 66, False),
            ('accelerate position', 4, 'B', 67, False),
            ('local space CP', 2, 'i', 68, -1),
        ],
    ),
    'remap distance to control point to scalar': (
        'Remap Distance to Control Point to Scalar',
        'operators',
        bytes(168),
        [
            ('distance minimum', 3, 'f', 0, 0.0),
            ('distance maximum', 3, 'f', 4, 128.0),
            ('output field', 2, 'i', 8, 3),
            ('output minimum', 3, 'f', 12, 0.0),
            ('output maximum', 3, 'f', 16, 1.0),
            ('control point', 2, 'i', 20, 0),
            ('ensure line of sight', 4, 'B', 24, False),
            ('LOS collision group', 5, '128s', 25, 'NONE'),
            ('Maximum Trace Length', 3, 'f', 156, -1.0),
            ('LOS Failure Scalar', 3, 'f', 160, 0.0),
            ('output is scalar of initial random range', 4, 'B', 164, False),
            ('output is scalar of current value', 4, 'B', 165, False),
            ('only active within specified distance', 4, 'B', 166, False),
        ],
    ),
    'remap distance between two control points to scalar': (
        'Remap Distance Between Two Control Points to Scalar',
        'operators',
        bytes(172),
        [
            ('distance minimum', 3, 'f', 0, 0.0),
            ('distance maximum', 3, 'f', 4, 128.0),
            ('output field', 2, 'i', 8, 3),
            ('output minimum', 3, 'f', 12, 0.0),
            ('output maximum', 3, 'f', 16, 1.0),
            ('starting control point', 2, 'i', 20, 0),
            ('ending control point', 2, 'i', 24, 1),
            ('ensure line of sight', 4, 'B', 28, False),
            ('LOS collision group', 5, '128s', 29, 'NONE'),
            ('Maximum Trace Length', 3, 'f', 160, -1.0),
            ('LOS Failure Scalar', 3, 'f', 164, 0.0),
            ('output is scalar of initial random range', 4, 'B', 168, False),
            ('output is scalar of current value', 4, 'B', 169, False),
        ],
    ),
    'collision via traces': (
        'Collision via traces',
        'constraints',
        bytes(188),
        [
            ('collision mode', 2, 'i', 0, 0),
            ('amount of bounce', 3, 'f', 8, 0.0),
            ('amount of slide', 3, 'f', 12, 0.0),
            ('bounce is proportional to incoming speed', 4, 'B', 16, False),
            ("Don't use deferred", 4, 'B', 17, False),
            ('radius scale', 3, 'f', 20, 1.0),
            ('brush only', 4, 'B', 24, False),
            ('collision group', 5, '128s', 25, 'NONE'),
            ('control point offset for fast collisions', 10, '3f', 156, (0.0, 0.0, 0.0)),
            ('control point movement distance tolerance', 3, 'f', 168, 5.0),
            ('kill particle on collision', 4, 'B', 172, False),
            ('Confirm Collision', 4, 'B', 173, False),
            ('minimum speed to kill on collision', 3, 'f', 176, -1.0),
            ('trace accuracy tolerance', 3, 'f', 184, 24.0),
        ],
    ),
    'position modify place on ground': (
        'Position Modify Place On Ground',
        'initializers',
        bytes(148),
        [
            ('offset', 3, 'f', 0, 0.0),
            ('max trace length', 3, 'f', 4, 128.0),
            ('collision group', 5, '128s', 8, 'NONE'),
            ('kill on no collision', 4, 'B', 144, False),
            ('include water', 4, 'B', 145, False),
            ('set normal', 4, 'B', 146, False),
        ],
    ),
    'pull towards control point': (
        'Pull towards control point',
        'forces',
        bytes(12),
        [
            ('amount of force', 3, 'f', 0, 0.0),
            ('falloff power', 3, 'f', 4, 2.0),
            ('control point number', 2, 'i', 8, 0),
        ],
    ),
    'random force': (
        'random force',
        'forces',
        bytes(24),
        [('min force', 10, '3f', 0, (0.0, 0.0, 0.0)), ('max force', 10, '3f', 12, (0.0, 0.0, 0.0))],
    ),
    'sequence two random': (
        'Sequence Two Random',
        'initializers',
        bytes(8),
        [('sequence_min', 2, 'i', 0, 0), ('sequence_max', 2, 'i', 4, 0)],
    ),
    'alpha fade in simple': (
        'Alpha Fade In Simple',
        'operators',
        bytes(4),
        [('proportional fade in time', 3, 'f', 0, 0.25)],
    ),
    'set cp position': (
        'Set CP Position',
        'initializers',
        bytes(16),
        [('output control point', 2, 'i', 0, -1), ('position', 10, '3f', 4, (0.0, 0.0, 0.0))],
    ),
    'position from parent particles': (
        'Position From Parent Particles',
        'initializers',
        bytes(12),
        [
            ('Inherited Velocity Scale', 3, 'f', 0, 0.0),
            ('Random Parent Particle Distribution', 4, 'B', 4, False),
            ('Particle Increment Amount', 2, 'i', 8, 1),
        ],
    ),
    'inherit initial value from parent particle': (
        'Inherit Initial Value From Parent Particle',
        'initializers',
        bytes(16),
        [
            ('Scale', 3, 'f', 0, 1.0),
            ('Inherited Field', 2, 'i', 4, 3),
            ('Particle Increment Amount', 2, 'i', 8, 1),
            ('Random Parent Particle Distribution', 4, 'B', 12, False),
        ],
    ),
    'scalar random': (
        'Scalar Random',
        'initializers',
        bytes(16),
        [
            ('min', 3, 'f', 0, 0.0),
            ('max', 3, 'f', 4, 0.0),
            ('exponent', 3, 'f', 8, 1.0),
            ('output field', 2, 'i', 12, 3),
        ],
    ),
    'ramp scalar linear simple': (
        'Ramp Scalar Linear Simple',
        'operators',
        bytes(16),
        [
            ('ramp field', 2, 'i', 0, 3),
            ('ramp rate', 3, 'f', 4, 0.0),
            ('start time', 3, 'f', 8, 0.0),
            ('end time', 3, 'f', 12, 1.0),
        ],
    ),
    'ramp scalar linear random': (
        'Ramp Scalar Linear Random',
        'operators',
        bytes(32),
        [
            ('ramp field', 2, 'i', 0, 3),
            ('ramp rate min', 3, 'f', 4, 0.0),
            ('ramp rate max', 3, 'f', 8, 0.0),
            ('start time min', 3, 'f', 12, 0.0),
            ('start time max', 3, 'f', 16, 0.0),
            ('end time min', 3, 'f', 20, 1.0),
            ('end time max', 3, 'f', 24, 1.0),
            ('start/end proportional', 4, 'B', 28, True),
        ],
    ),
    'rotation about 3d axis': (
        'Rotation about 3D Axis',
        'operators',
        bytes(28),
        [
            ('enable modulate by roll speed attribute', 4, 'B', 0, False),
            ('enable decay over time', 4, 'B', 1, False),
            ('starting spin rate in degrees per second', 3, 'f', 4, 360.0),
            ('decay time in lifetimes', 3, 'f', 8, 1.0),
            ('fully decayed spin rate', 3, 'f', 12, 0.0),
            ('model-space axis of rotation', 10, '3f', 16, (0.0, 0.0, 1.0)),
        ],
    ),
    'rotation orient relative to cp': (
        'Rotation Orient Relative to CP',
        'operators',
        bytes(16),
        [
            ('Rotation Offset', 3, 'f', 0, 0.0),
            ('Spin Strength', 3, 'f', 4, 1.0),
            ('Control Point', 2, 'i', 8, 0),
            ('rotation field', 2, 'i', 12, 4),
        ],
    ),
    'rotation spin yaw': (
        'Rotation Spin Yaw',
        'operators',
        bytes(16),
        [('yaw_rate_degrees', 2, 'i', 0, 0), ('yaw_stop_time', 3, 'f', 4, 0.0), ('yaw_rate_min', 2, 'i', 8, 0)],
    ),
    'lifetime from sequence': (
        'lifetime from sequence',
        'initializers',
        bytes(4),
        [('Frames Per Second', 3, 'f', 0, 30.0)],
    ),
    'remap model volume to cp': (
        'Remap Model Volume to CP',
        'operators',
        bytes(24),
        [
            ('input volume minimum in cubic units', 3, 'f', 4, 0.0),
            ('input volume maximum in cubic units', 3, 'f', 8, 128.0),
            ('output control point', 2, 'i', 12, -1),
            ('output minimum', 3, 'f', 16, 0.0),
            ('output maximum', 3, 'f', 20, 1.0),
        ],
    ),
    'set control point to player': (
        'Set Control Point To Player',
        'operators',
        bytes(20),
        [
            ('Control Point Number', 2, 'i', 0, 1),
            ('Control Point Offset', 10, '3f', 4, (0.0, 0.0, 0.0)),
            ('Use Eye Orientation', 4, 'B', 16, False),
        ],
    ),
    'set control points from particle positions': (
        'Set control points from particle positions',
        'operators',
        bytes(16),
        [
            ('First control point to set', 2, 'i', 0, 0),
            ('# of control points to set', 2, 'i', 4, 1),
            ('first particle to copy', 2, 'i', 8, 0),
            ('set orientation', 4, 'B', 12, False),
        ],
    ),
    'set per child control point from particle positions': (
        'Set per child control point from particle positions',
        'operators',
        bytes(20),
        [
            ('Group ID to affect', 2, 'i', 0, 0),
            ('control point to set', 2, 'i', 4, 0),
            ('# of children to set', 2, 'i', 8, 1),
            ('first particle to copy', 2, 'i', 12, 0),
            ('set orientation', 4, 'B', 16, False),
        ],
    ),
    'constrain distance to control point': (
        'Constrain distance to control point',
        'constraints',
        bytes(28),
        [
            ('minimum distance', 3, 'f', 0, 0.0),
            ('maximum distance', 3, 'f', 4, 100.0),
            ('control point number', 2, 'i', 8, 0),
            ('offset of center', 10, '3f', 12, (0.0, 0.0, 0.0)),
            ('global center point', 4, 'B', 24, False),
        ],
    ),
    'velocity set from control point': (
        'Velocity Set from Control Point',
        'initializers',
        bytes(20),
        [
            ('control point number', 2, 'i', 0, 0),
            ('comparison control point number', 2, 'i', 4, -1),
            ('local space control point number', 2, 'i', 8, -1),
            ('velocity scale', 3, 'f', 12, 1.0),
            ('direction only', 4, 'B', 16, False),
        ],
    ),
    'restart effect after duration': (
        'Restart Effect after Duration',
        'operators',
        bytes(24),
        [
            ('Minimum Restart Time', 3, 'f', 0, 0.0),
            ('Maximum Restart Time', 3, 'f', 4, 1.0),
            ('Control Point to Scale Duration', 2, 'i', 8, -1),
            ('Control Point Field X/Y/Z', 2, 'i', 12, 0),
            ('Child Group ID', 2, 'i', 20, 0),
            ('Only Restart Children', 4, 'B', 16, False),
            ('Kill particles on restart', 4, 'B', 17, False),
        ],
    ),
    'position modify warp random': (
        'Position Modify Warp Random',
        'initializers',
        bytes(40),
        [
            ('warp min', 10, '3f', 0, (1.0, 1.0, 1.0)),
            ('warp max', 10, '3f', 12, (1.0, 1.0, 1.0)),
            ('control point number', 2, 'i', 24, 0),
            ('warp transition time (treats min/max as start/end sizes)', 3, 'f', 28, 0.0),
            ('warp transition start time', 3, 'f', 32, 0.0),
            ('reverse warp (0/1)', 4, 'B', 36, False),
            ('use particle count instead of time', 4, 'B', 37, False),
        ],
    ),
    'set hitbox to closest hitbox': (
        'Set Hitbox to Closest Hitbox',
        'initializers',
        bytes(148),
        [
            ('control_point_number', 2, 'i', 0, 0),
            ('desired hitbox', 2, 'i', 8, -1),
            ('use control point', 4, 'B', 12, False),
            ('model hitbox scale', 3, 'f', 16, 1.0),
            ('hitbox set', 5, '128s', 20, 'effects'),
        ],
    ),
    'movement maintain position along path': (
        'Movement Maintain Position Along Path',
        'operators',
        bytes(44),
        [
            ('maximum distance', 3, 'f', 0, 0.0),
            ('bulge', 3, 'f', 4, 0.0),
            ('start control point number', 2, 'i', 8, 0),
            ('end control point number', 2, 'i', 12, 0),
            ('bulge control 0=random 1=orientation of start pnt 2=orientation of end point', 2, 'i', 16, 0),
            ('mid point position', 3, 'f', 20, 0.5),
            ('particles to map from start to end', 3, 'f', 24, 100.0),
            ('restart behavior (0 = bounce, 1 = loop )', 4, 'B', 28, True),
            ('use existing particle count', 4, 'B', 29, False),
            ('cohesion strength', 3, 'f', 32, 1.0),
            ('control point movement tolerance', 3, 'f', 36, 0.0),
        ],
    ),
    'emit_instantaneously by distance': (
        'emit_instantaneously by distance',
        'emitters',
        bytes(48),
        [
            ('emission_start_time', 3, 'f', 0, 0.0),
            ('emission_start_time max', 3, 'f', 4, -1.0),
            ('maximum emission per frame', 2, 'i', 16, -1),
            ('spacing', 3, 'f', 32, 100.0),
            ('minimum count', 2, 'i', 36, 2),
            ('control point A', 2, 'i', 40, 0),
            ('control point B', 2, 'i', 44, 1),
        ],
    ),
    'remap percentage between two control points to scalar': (
        'Remap Percentage Between Two Control Points to Scalar',
        'operators',
        bytes(32),
        [
            ('percentage minimum', 3, 'f', 0, 0.0),
            ('percentage maximum', 3, 'f', 4, 1.0),
            ('output field', 2, 'i', 8, 3),
            ('output minimum', 3, 'f', 12, 0.0),
            ('output maximum', 3, 'f', 16, 1.0),
            ('starting control point', 2, 'i', 20, 0),
            ('ending control point', 2, 'i', 24, 1),
            ('output is scalar of initial random range', 4, 'B', 28, False),
            ('output is scalar of current value', 4, 'B', 29, False),
            ('only active within input range', 4, 'B', 30, False),
            ('treat distance between points as radius', 4, 'B', 31, True),
        ],
    ),
    'remap speed to scalar': (
        'Remap Speed to Scalar',
        'operators',
        bytes(24),
        [
            ('input minimum', 3, 'f', 0, 0.0),
            ('input maximum', 3, 'f', 4, 1.0),
            ('output field', 2, 'i', 8, 3),
            ('output minimum', 3, 'f', 12, 0.0),
            ('output maximum', 3, 'f', 16, 1.0),
            ('output is scalar of initial random range', 4, 'B', 20, False),
            ('output is scalar of current value', 4, 'B', 21, False),
        ],
    ),
    'remap scalar': (
        'Remap Scalar',
        'operators',
        bytes(28),
        [
            ('input field', 2, 'i', 0, 7),
            ('input minimum', 3, 'f', 4, 0.0),
            ('input maximum', 3, 'f', 8, 1.0),
            ('output field', 2, 'i', 12, 3),
            ('output minimum', 3, 'f', 16, 0.0),
            ('output maximum', 3, 'f', 20, 1.0),
            ('input use absolute value', 4, 'B', 24, False),
            ('output is scalar of initial random range', 4, 'B', 25, False),
        ],
    ),
    'emit over distance': (
        'emit over distance',
        'emitters',
        bytes(24),
        [
            ('distance between emissions', 3, 'f', 0, 100.0),
            ('emission start time', 3, 'f', 4, 0.0),
            ('control point', 2, 'i', 8, 0),
            ('distance scale control point', 2, 'i', 12, -1),
            ('distance scale control point field', 2, 'i', 16, 0),
            ('base speed (added to real speed)', 3, 'f', 20, 0.0),
        ],
    ),
    'lerp initial scalar': (
        'Lerp Initial Scalar',
        'operators',
        bytes(16),
        [
            ('start time', 3, 'f', 0, 0.0),
            ('end time', 3, 'f', 4, 1.0),
            ('output field', 2, 'i', 8, 3),
            ('value to lerp to', 3, 'f', 12, 1.0),
        ],
    ),
    'remap initial scalar': (
        'remap initial scalar',
        'initializers',
        bytes(36),
        [
            ('input field', 2, 'i', 0, 8),
            ('output field', 2, 'i', 4, 3),
            ('input minimum', 3, 'f', 8, 0.0),
            ('input maximum', 3, 'f', 12, 1.0),
            ('output minimum', 3, 'f', 16, 0.0),
            ('output maximum', 3, 'f', 20, 1.0),
            ('emitter lifetime start time (seconds)', 3, 'f', 24, -1.0),
            ('emitter lifetime end time (seconds)', 3, 'f', 28, -1.0),
            ('output is scalar of initial random range', 4, 'B', 32, False),
            ('only active within specified input range', 4, 'B', 33, False),
        ],
    ),
    'position along path sequential': (
        'Position Along Path Sequential',
        'initializers',
        bytes(36),
        [
            ('start control point number', 2, 'i', 0, 0),
            ('end control point number', 2, 'i', 4, 0),
            ('bulge control 0=random 1=orientation of start pnt 2=orientation of end point', 2, 'i', 8, 0),
            ('bulge', 3, 'f', 12, 0.0),
            ('mid point position', 3, 'f', 16, 0.5),
            ('maximum distance', 3, 'f', 20, 0.0),
            ('particles to map from start to end', 3, 'f', 24, 100.0),
            ('use existing particle count', 4, 'B', 28, False),
            ('restart behavior (0 = bounce, 1 = loop )', 4, 'B', 29, True),
            ('Use sequential CP pairs between start and end point', 4, 'B', 30, False),
            ('Save Offset', 4, 'B', 31, False),
        ],
    ),
    'remap particle count to scalar': (
        'Remap Particle Count to Scalar',
        'initializers',
        bytes(28),
        [
            ('output field', 2, 'i', 4, 3),
            ('input minimum', 2, 'i', 8, 0),
            ('input maximum', 2, 'i', 12, 10),
            ('output minimum', 3, 'f', 16, 0.0),
            ('output maximum', 3, 'f', 20, 1.0),
            ('output is scalar of initial random range', 4, 'B', 24, False),
            ('only active within specified input range', 4, 'B', 25, False),
            ('from end of list', 4, 'B', 26, False),
        ],
    ),
    'alpha fade and decay for tracers': (
        'Alpha Fade and Decay for Tracers',
        'operators',
        bytes(24),
        [
            ('start_alpha', 3, 'f', 0, 1.0),
            ('end_alpha', 3, 'f', 4, 0.0),
            ('start_fade_in_time', 3, 'f', 8, 0.0),
            ('end_fade_in_time', 3, 'f', 12, 0.5),
            ('start_fade_out_time', 3, 'f', 16, 0.5),
            ('end_fade_out_time', 3, 'f', 20, 1.0),
        ],
    ),
    'render light source': (
        'Render light source',
        'renderers',
        bytes(24),
        [
            ('color scale', 3, 'f', 0, 1.0),
            ('color scale by alpha', 4, 'B', 4, False),
            ('radius scale', 3, 'f', 8, 1.0),
            ('is cockpit light', 4, 'B', 12, False),
            ('priority multiplier', 3, 'f', 16, 1.0),
            ('falloff halfway fraction', 3, 'f', 20, 0.3),
        ],
    ),
    'move particles between 2 control points': (
        'move particles between 2 control points',
        'initializers',
        bytes(28),
        [
            ('minimum speed', 3, 'f', 0, 1.0),
            ('maximum speed', 3, 'f', 4, 1.0),
            ('end spread', 3, 'f', 8, 0.0),
            ('start offset', 3, 'f', 12, 0.0),
            ('end offset', 3, 'f', 16, 0.0),
            ('end control point', 2, 'i', 20, 1),
            ('bias lifetime by trail length', 4, 'B', 24, False),
        ],
    ),
    'twist around axis': (
        'twist around axis',
        'forces',
        bytes(20),
        [
            ('amount of force', 3, 'f', 0, 0.0),
            ('twist axis', 10, '3f', 4, (0.0, 0.0, 1.0)),
            ('object local space axis 0/1', 4, 'B', 16, False),
        ],
    ),
    'oscillate vector': (
        'Oscillate Vector',
        'operators',
        bytes(84),
        [
            ('oscillation field', 2, 'i', 0, 0),
            ('oscillation rate min', 10, '3f', 4, (0.0, 0.0, 0.0)),
            ('oscillation rate max', 10, '3f', 16, (0.0, 0.0, 0.0)),
            ('oscillation frequency min', 10, '3f', 28, (1.0, 1.0, 1.0)),
            ('oscillation frequency max', 10, '3f', 40, (1.0, 1.0, 1.0)),
            ('proportional 0/1', 4, 'B', 52, True),
            ('start time min', 3, 'f', 56, 0.0),
            ('start time max', 3, 'f', 60, 0.0),
            ('end time min', 3, 'f', 64, 1.0),
            ('end time max', 3, 'f', 68, 1.0),
            ('start/end proportional', 4, 'B', 72, True),
            ('oscillation multiplier', 3, 'f', 76, 2.0),
            ('oscillation start phase', 3, 'f', 80, 0.5),
        ],
    ),
    'render models': (
        'Render models',
        'renderers',
        bytes(260) + struct.pack('<fii', 30.0, 0, 10) + bytes(535) + b'\1',
        [
            ('sequence 0 model', 5, '256s', 0, ''),
            ('animation rate', 3, 'f', 260, 30.0),
            ('orient model z to normal', 4, 'B', 272, False),
            ('Model-space yaw degrees', 3, 'f', 276, 0.0),
            ('Model-space pitch degrees', 3, 'f', 280, 0.0),
            ('Model-space roll degrees', 3, 'f', 284, 0.0),
            ('skin number', 2, 'i', 288, 0),
            ('update lighting while moving', 4, 'B', 807, True),
        ],
    ),
    'normal lock to control point': (
        'Normal Lock to Control Point',
        'operators',
        bytes(4),
        [('control_point_number', 2, 'i', 0, 0)],
    ),
    'alpha fade in random': (
        'Alpha Fade In Random',
        'operators',
        bytes(16),
        [
            ('fade in time min', 3, 'f', 0, 0.25),
            ('fade in time max', 3, 'f', 4, 0.25),
            ('fade in time exponent', 3, 'f', 8, 1.0),
            ('proportional 0/1', 4, 'B', 12, True),
        ],
    ),
    'oscillate scalar': (
        'Oscillate Scalar',
        'operators',
        bytes(52),
        [
            ('oscillation field', 2, 'i', 0, 7),
            ('oscillation rate min', 3, 'f', 4, 0.0),
            ('oscillation rate max', 3, 'f', 8, 0.0),
            ('oscillation frequency min', 3, 'f', 12, 1.0),
            ('oscillation frequency max', 3, 'f', 16, 1.0),
            ('proportional 0/1', 4, 'B', 20, True),
            ('start time min', 3, 'f', 24, 0.0),
            ('start time max', 3, 'f', 28, 0.0),
            ('end time min', 3, 'f', 32, 1.0),
            ('end time max', 3, 'f', 36, 1.0),
            ('start/end proportional', 4, 'B', 40, True),
            ('oscillation multiplier', 3, 'f', 44, 2.0),
            ('oscillation start phase', 3, 'f', 48, 0.5),
        ],
    ),
    'movement lock to bone': (
        'Movement Lock to Bone',
        'operators',
        bytes(140),
        [
            ('control_point_number', 2, 'i', 0, 0),
            ('lifetime fade start', 3, 'f', 4, 0.0),
            ('lifetime fade end', 3, 'f', 8, 0.0),
            ('hitbox set', 5, '128s', 12, 'effects'),
        ],
    ),
    'position on model random': (
        'Position on Model Random',
        'initializers',
        bytes(160),
        [
            ('control_point_number', 2, 'i', 0, 0),
            ('number of tries to be inside model. 0-5', 2, 'i', 4, 0),
            ('desired hitbox', 2, 'i', 8, -1),
            ('use current hitbox', 4, 'B', 12, False),
            ('model hitbox scale', 3, 'f', 16, 1.0),
            ('direction bias', 10, '3f', 20, (0.0, 0.0, 0.0)),
            ('hitbox set', 5, '128s', 32, 'effects'),
        ],
    ),
    'remap noise to scalar': (
        'Remap Noise to Scalar',
        'initializers',
        bytes(44),
        [
            ('output field', 2, 'i', 0, 3),
            ('absolute value', 4, 'B', 4, False),
            ('invert absolute value', 4, 'B', 5, False),
            ('time coordinate offset', 3, 'f', 8, 0.0),
            ('output minimum', 3, 'f', 12, 0.0),
            ('output maximum', 3, 'f', 16, 1.0),
            ('time noise coordinate scale', 3, 'f', 20, 0.1),
            ('spatial noise coordinate scale', 3, 'f', 24, 0.001),
            ('spatial coordinate offset', 10, '3f', 28, (0.0, 0.0, 0.0)),
            ('world time noise coordinate scale', 3, 'f', 40, 0.0),
        ],
    ),
    'emit noise': (
        'emit noise',
        'emitters',
        bytes(36),
        [
            ('emission_start_time', 3, 'f', 0, 0.0),
            ('emission_duration', 3, 'f', 4, 0.0),
            ('scale emission to used control points', 3, 'f', 8, 0.0),
            ('time noise coordinate scale', 3, 'f', 12, 0.1),
            ('time coordinate offset', 3, 'f', 16, 0.0),
            ('absolute value', 4, 'B', 20, False),
            ('invert absolute value', 4, 'B', 21, False),
            ('emission minimum', 3, 'f', 24, 0.0),
            ('emission maximum', 3, 'f', 28, 100.0),
            ('world time noise coordinate scale', 3, 'f', 32, 0.0),
        ],
    ),
    'turbulent force': (
        'turbulent force',
        'forces',
        bytes(64),
        [(f'Noise scale {i}', 3, 'f', i * 4, 1.0 if i == 0 else 0.0) for i in range(4)]
        + [(f'Noise amount {i}', 10, '3f', 16 + i * 12, (0.5**i,) * 3) for i in range(4)],
    ),
    'movement max velocity': (
        'Movement Max Velocity',
        'operators',
        bytes(12),
        [
            ('Maximum Velocity', 3, 'f', 0, 0.0),
            ('Override Max Velocity from this CP', 2, 'i', 4, -1),
            ('Override CP field', 2, 'i', 8, 0),
        ],
    ),
    'render_rope': (
        'render_rope',
        'renderers',
        bytes(52) + struct.pack('<f', 1000.0),
        [
            ('subdivision_count', 2, 'i', 0, 3),
            ('orientation', 2, 'i', 4, -1),
            ('texel_size', 3, 'f', 8, 4.0),
            ('texture_scroll_rate', 3, 'f', 12, 0.0),
            ('texture_offset', 3, 'f', 16, 0.0),
            ('scale CP start', 2, 'i', 20, -1),
            ('scale CP end', 2, 'i', 24, -1),
            ('scale texture by CP distance', 4, 'B', 28, False),
            ('scale scroll by CP distance', 4, 'B', 29, False),
            ('scale offset by CP distance', 4, 'B', 30, False),
            ('scale texture by particle distance', 4, 'B', 31, False),
            ('twist overlap workaround', 4, 'B', 32, True),
            ('twist squish', 4, 'B', 33, False),
            ('cull system when CP normal faces away from camera', 2, 'i', 36, -1),
            ('cull system starting at this recursion depth', 2, 'i', 40, -1),
            ('alpha erosion hardness', 3, 'f', 44, 0.0),
            ('post-multiply alpha with alpha alternate', 4, 'B', 48, False),
        ],
    ),
    'alpha fade out simple': (
        'Alpha Fade Out Simple',
        'operators',
        bytes(4),
        [('proportional fade out time', 3, 'f', 0, 0.25)],
    ),
    'velocity inherit from control point': (
        'Velocity Inherit from Control Point',
        'initializers',
        bytes(8),
        [('control point number', 2, 'i', 0, 0), ('velocity scale', 3, 'f', 4, 1.0)],
    ),
    'rotation spin roll': (
        'Rotation Spin Roll',
        'operators',
        bytes(16),
        [('spin_rate_degrees', 2, 'i', 0, 0), ('spin_rate_min', 2, 'i', 8, 0), ('spin_stop_time', 3, 'f', 4, 0.0)],
    ),
    'velocity noise': (
        'Velocity Noise',
        'initializers',
        bytes(84),
        [
            ('Absolute Value', 10, '3f', 0, (0.0, 0.0, 0.0)),
            ('Invert Abs Value', 10, '3f', 12, (0.0, 0.0, 0.0)),
            ('Spatial Coordinate Offset', 10, '3f', 24, (0.0, 0.0, 0.0)),
            ('Time Coordinate Offset', 3, 'f', 36, 0.0),
            ('output minimum', 10, '3f', 40, (0.0, 0.0, 0.0)),
            ('output maximum', 10, '3f', 52, (1.0, 1.0, 1.0)),
            ('Time Noise Coordinate Scale', 3, 'f', 64, 1.0),
            ('Spatial Noise Coordinate Scale', 3, 'f', 68, 0.01),
            ('Control Point Number', 2, 'i', 76, 0),
            ('Apply Velocity in Local Space (0/1)', 4, 'B', 80, False),
        ],
    ),
    'position along ring': (
        'Position Along Ring',
        'initializers',
        bytes(36) + struct.pack('<ff2i2f', -1.0, 0.0, -1, -1, -1.0, -1.0),
        [
            ('control point number', 2, 'i', 0, 0),
            ('initial radius', 3, 'f', 4, 0.0),
            ('thickness', 3, 'f', 8, 0.0),
            ('min initial speed', 3, 'f', 12, 0.0),
            ('max initial speed', 3, 'f', 16, 0.0),
            ('pitch', 3, 'f', 28, 0.0),
            ('even distribution', 4, 'B', 32, False),
            ('XY velocity only', 4, 'B', 40, True),
            ('even distribution count', 3, 'f', 36, -1.0),
        ],
    ),
    'rotation yaw flip random': (
        'Rotation Yaw Flip Random',
        'initializers',
        bytes(4),
        [('Flip Percentage', 3, 'f', 0, 0.5)],
    ),
    'velocity random': (
        'Velocity Random',
        'initializers',
        bytes(40),
        [
            ('control_point_number', 2, 'i', 0, 0),
            ('random_speed_min', 3, 'f', 4, 0.0),
            ('random_speed_max', 3, 'f', 8, 0.0),
            ('speed_in_local_coordinate_system_min', 10, '3f', 12, (0.0, 0.0, 0.0)),
            ('speed_in_local_coordinate_system_max', 10, '3f', 24, (0.0, 0.0, 0.0)),
        ],
    ),
    'alpha fade out random': (
        'Alpha Fade Out Random',
        'operators',
        bytes(20),
        [
            ('fade out time min', 3, 'f', 0, 0.25),
            ('fade out time max', 3, 'f', 4, 0.25),
            ('fade out time exponent', 3, 'f', 8, 1.0),
            ('proportional 0/1', 4, 'B', 12, True),
            ('ease in and out', 4, 'B', 13, True),
            ('fade bias', 3, 'f', 16, 0.5),
        ],
    ),
    'color fade': (
        'Color Fade',
        'operators',
        bytes(20),
        [
            ('color_fade', 8, '4B', 0, (255, 255, 255, 255)),
            ('fade_start_time', 3, 'f', 4, 0.0),
            ('fade_end_time', 3, 'f', 8, 1.0),
            ('ease_in_and_out', 4, 'B', 12, True),
            ('output field', 2, 'i', 16, 6),
        ],
    ),
    'trail length random': (
        'Trail Length Random',
        'initializers',
        bytes(12),
        [('length_min', 3, 'f', 0, 0.1), ('length_max', 3, 'f', 4, 0.1), ('length_random_exponent', 3, 'f', 8, 1.0)],
    ),
    'movement lock to control point': (
        'Movement Lock to Control Point',
        'operators',
        bytes(36),
        [
            ('control_point_number', 2, 'i', 0, 0),
            ('start_fadeout_min', 3, 'f', 4, 1.0),
            ('start_fadeout_max', 3, 'f', 8, 1.0),
            ('start_fadeout_exponent', 3, 'f', 12, 1.0),
            ('end_fadeout_min', 3, 'f', 16, 1.0),
            ('end_fadeout_max', 3, 'f', 20, 1.0),
            ('end_fadeout_exponent', 3, 'f', 24, 1.0),
            ('distance fade range', 3, 'f', 28, 0.0),
            ('lock rotation', 4, 'B', 32, False),
        ],
    ),
    'radius scale': (
        'Radius Scale',
        'operators',
        bytes(24),
        [
            ('start_time', 3, 'f', 0, 0.0),
            ('end_time', 3, 'f', 4, 1.0),
            ('radius_start_scale', 3, 'f', 8, 1.0),
            ('radius_end_scale', 3, 'f', 12, 1.0),
            ('ease_in_and_out', 4, 'B', 16, False),
            ('scale_bias', 3, 'f', 20, 0.5),
        ],
    ),
    'graph scalar': (
        'Graph Scalar',
        'operators',
        bytes(148) + struct.pack('<iff', -1, 0.0, 1.0),
        [
            ('graph loop', 4, 'B', 128, False),
            ('graph time', 3, 'f', 132, 1.0),
            ('graph time is in lifespans', 4, 'B', 136, True),
            ('output field', 2, 'i', 140, 3),
            ('output op', 2, 'i', 144, 0),
            ('output minimum', 3, 'f', 152, 0.0),
            ('output maximum', 3, 'f', 156, 1.0),
        ],
    ),
    'render_animated_sprites': (
        'render_animated_sprites',
        'renderers',
        bytes.fromhex(
            'cdcccc3d0000000000000000000000000000803f0000000002000000000000000000c841'
            'ffffffff0000000000000000ffffffffffffffff00000000000100000000803f'
        ),
        [
            ('animation rate', 3, 'f', 0, 0.1),
            ('animation_fit_lifetime', 4, 'B', 4, False),
            ('orientation_type', 2, 'i', 8, 0),
            ('flip texture coord u', 4, 'B', 20, False),
            ('flip texture coord v', 4, 'B', 21, False),
            ('orientation_2_axis', 2, 'i', 24, 2),
            ('orientation control point', 2, 'i', 36, -1),
            ('cull system when CP normal faces away from camera', 2, 'i', 48, -1),
            ('cull system starting at this recursion depth', 2, 'i', 52, -1),
            ('second sequence animation rate', 3, 'f', 40, 0.0),
            ('use animation rate as FPS', 4, 'B', 44, False),
            ('alpha erosion hardness', 3, 'f', 56, 0.0),
            ('post-multiply alpha with alpha alternate', 4, 'B', 60, False),
        ],
    ),
    'color random': (
        'Color Random',
        'initializers',
        bytes(60),
        [
            ('color1', 8, '4B', 24, (255, 255, 255, 255)),
            ('color2', 8, '4B', 28, (255, 255, 255, 255)),
            ('tint_perc', 3, 'f', 32, 0.0),
            ('tint update movement threshold', 3, 'f', 36, 32.0),
            ('tint control point', 2, 'i', 40, 0),
            ('output field', 2, 'i', 44, 6),
            ('tint blend mode', 2, 'i', 48, 0),
            ('light amplification amount', 3, 'f', 52, 1.0),
            ('light sky scale', 3, 'f', 56, 1.0),
        ],
    ),
    'alpha random': (
        'Alpha Random',
        'initializers',
        bytes(20),
        [('alpha_min', 2, 'i', 0, 255), ('alpha_max', 2, 'i', 4, 255), ('alpha_random_exponent', 3, 'f', 16, 1.0)],
    ),
    'rotation random': (
        'Rotation Random',
        'initializers',
        bytes(32),
        [
            ('rotation_offset_min', 3, 'f', 0, 0.0),
            ('rotation_offset_max', 3, 'f', 4, 360.0),
            ('rotation_initial', 3, 'f', 8, 0.0),
            ('rotation_random_exponent', 3, 'f', 24, 1.0),
            ('randomly_flip_direction', 4, 'B', 28, True),
        ],
    ),
    'sequence random': (
        'Sequence Random',
        'initializers',
        bytes(12),
        [
            ('sequence_min', 2, 'i', 0, 0),
            ('sequence_max', 2, 'i', 4, 0),
            ('shuffle', 4, 'B', 8, False),
            ('linear', 4, 'B', 9, False),
        ],
    ),
    'position modify offset random': (
        'Position Modify Offset Random',
        'initializers',
        bytes(32),
        [
            ('offset min', 10, '3f', 0, (0.0, 0.0, 0.0)),
            ('offset max', 10, '3f', 12, (0.0, 0.0, 0.0)),
            ('control_point_number', 2, 'i', 24, 0),
            ('offset in local space 0/1', 4, 'B', 28, False),
            ('offset proportional to radius 0/1', 4, 'B', 29, False),
        ],
    ),
    'emit_continuously': (
        'emit_continuously',
        'emitters',
        bytes(32),
        [
            ('emission_start_time', 3, 'f', 0, 0.0),
            ('emission_rate', 3, 'f', 4, 100.0),
            ('emission_duration', 3, 'f', 8, 0.0),
            ('scale emission to used control points', 3, 'f', 12, 0.0),
            ('use parent particles for emission scaling', 4, 'B', 16, False),
            ('emission count scale control point', 2, 'i', 20, -1),
            ('emission count scale control point field', 2, 'i', 24, 0),
            ('emit particles for killed parent particles', 4, 'B', 28, False),
        ],
    ),
    'position within sphere random': (
        'Position Within Sphere Random',
        'initializers',
        bytes(84),
        [
            ('distance_min', 3, 'f', 0, 0.0),
            ('distance_max', 3, 'f', 4, 0.0),
            ('distance_bias', 10, '3f', 8, (1.0, 1.0, 1.0)),
            ('distance_bias_absolute_value', 10, '3f', 20, (0.0, 0.0, 0.0)),
            ('control_point_number', 2, 'i', 32, 0),
            ('scale cp (distance/speed/local speed)', 2, 'i', 36, -1),
            ('speed_min', 3, 'f', 40, 0.0),
            ('speed_max', 3, 'f', 44, 0.0),
            ('speed_random_exponent', 3, 'f', 48, 1.0),
            ('speed_in_local_coordinate_system_min', 10, '3f', 60, (0.0, 0.0, 0.0)),
            ('speed_in_local_coordinate_system_max', 10, '3f', 72, (0.0, 0.0, 0.0)),
            ('bias in local system', 4, 'B', 52, False),
            ('randomly distribute to highest supplied Control Point', 4, 'B', 54, False),
            ('randomly distribution growth time', 3, 'f', 56, 0.0),
        ],
    ),
    'render_sprite_trail': (
        'render_sprite_trail',
        'renderers',
        bytes(56),
        [
            ('animation rate', 3, 'f', 0, 0.1),
            ('length fade in time', 3, 'f', 4, 0.0),
            ('max length', 3, 'f', 8, 2000.0),
            ('min length', 3, 'f', 12, 0.0),
            ('constrain radius to length', 4, 'B', 16, True),
            ('ignore delta time', 4, 'B', 17, False),
            ('flip texture coord u', 4, 'B', 36, False),
            ('flip texture coord v', 4, 'B', 37, False),
            ('tail color and alpha scale factor', 11, '4f', 20, (1.0, 1.0, 1.0, 1.0)),
            ('post-multiply alpha with alpha alternate', 4, 'B', 52, False),
            ('cull system when CP normal faces away from camera', 2, 'i', 40, -1),
            ('cull system starting at this recursion depth', 2, 'i', 44, -1),
            ('alpha erosion hardness', 3, 'f', 48, 0.0),
        ],
    ),
    'lifetime random': (
        'Lifetime Random',
        'initializers',
        bytes(12),
        [(k, 3, 'f', i * 4, v) for i, (k, v) in enumerate(LIFETIME)],
    ),
    'radius random': (
        'Radius Random',
        'initializers',
        struct.pack('<6f', 1, 1, 1, 0, 0, 1),
        [('radius_min', 3, 'f', 0, 1.0), ('radius_max', 3, 'f', 4, 1.0), ('radius_random_exponent', 3, 'f', 8, 1.0)],
    ),
    'movement basic': (
        'Movement Basic',
        'operators',
        bytes(20),
        [
            ('gravity', 10, '3f', 0, (0.0, 0.0, 0.0)),
            ('drag', 3, 'f', 12, 0.0),
            ('max constraint passes', 2, 'i', 16, 3),
        ],
    ),
    'alpha fade and decay': (
        'Alpha Fade and Decay',
        'operators',
        bytes(24),
        [
            ('start_alpha', 3, 'f', 0, 1.0),
            ('end_alpha', 3, 'f', 4, 0.0),
            ('start_fade_in_time', 3, 'f', 8, 0.0),
            ('end_fade_in_time', 3, 'f', 12, 0.5),
            ('start_fade_out_time', 3, 'f', 16, 0.5),
            ('end_fade_out_time', 3, 'f', 20, 1.0),
        ],
    ),
    'lifespan decay': ('Lifespan Decay', 'operators', bytes(1), []),
    'emit_instantaneously': (
        'emit_instantaneously',
        'emitters',
        bytes(48),
        [
            ('emission_start_time', 3, 'f', 0, 0.0),
            ('emission_start_time max', 3, 'f', 4, -1.0),
            ('num_to_emit_minimum', 2, 'i', 8, -1),
            ('num_to_emit', 2, 'i', 12, 100),
            ('emission count scale control point', 2, 'i', 20, -1),
            ('maximum emission per frame', 2, 'i', 16, -1),
            ('emission count scale control point field', 2, 'i', 24, 0),
            ('init creation time with current time', 4, 'B', 28, False),
        ],
    ),
}

S3_VARIANTS = {}


def _load_s3_profile():
    """Merge the native-RE S3 operator schema profile (efct_s3_operator_schemas.json) over SCHEMAS.

    The profile is generated from analysis of the Season 3 build and corpus checks.
    Profile layouts and default payloads take precedence; built-in special cases below
    still apply by name.
    """
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'efct_s3_operator_schemas.json')
    if not os.path.exists(path):
        return 0
    with open(path, encoding='utf-8') as handle:
        profile = json.load(handle)
    if profile.get('schema') != 'resource-efct-s3-operator-schemas-v1':
        raise ValueError('Unsupported EFCT operator schema profile')
    for key, entry in profile['operators'].items():
        key = key.casefold()
        groups = tuple(entry['groups'])
        prior = SCHEMAS.get(key)
        first = prior[1] if prior else groups[0]
        first = first[0] if isinstance(first, tuple) else first
        for group, variant in entry['variants'].items():
            fields = [
                (k, kind, fmt, off, tuple(d) if isinstance(d, list) else d)
                for k, kind, fmt, off, d in variant['fields']
            ]
            default = bytes.fromhex(variant['defaultHex'])
            if prior and group == first and len(prior[2]) == len(default):
                # The profile has 0 at bytes no field names. Season 3's own effects hold the built-in values there.
                named = {at for _, _, fmt, off, _ in fields for at in range(off, off + struct.calcsize('<' + fmt))}
                default = bytes(new if at in named else new or old for at, (new, old) in enumerate(zip(default, prior[2])))
            S3_VARIANTS[(key, group)] = (default, fields)
            if 'relocatedStrings' in variant:
                RELOCATED_STRINGS[(key, group)] = variant['relocatedStrings']
        primary = S3_VARIANTS.get((key, first)) or next(S3_VARIANTS[(key, g)] for g in entry['variants'])
        SCHEMAS[key] = (entry['efct'], groups if len(groups) > 1 else groups[0], *primary)
    return len(profile['operators'])


# (operator, group) -> profile relocatedStrings {name, offset, stride, count, defaults}: payload string
# blocks (page pointer + u64 size metadata) that the native RPak writer relocates.
RELOCATED_STRINGS = {}
S3_PROFILE_OPERATORS = _load_s3_profile()


class UnsupportedOperator(ValueError):
    def __init__(self, features):
        self.features = features
        super().__init__('; '.join(features))


# DMX vector kinds: vector2, vector3, vector4, qangle, quaternion.
VECTOR_WIDTH = {9: 2, 10: 3, 11: 4, 12: 3, 13: 4}


def value(row, kind, key):
    if row.get('type') != kind:
        raise ValueError(key + ': source type differs from native field schema')
    v = row.get('value')
    if kind == 3:
        if type(v) not in (int, float) or not math.isfinite(v):
            raise ValueError(key + ': finite float required')
        struct.pack('<f', v)
    elif kind == 2:
        if type(v) is not int or not -(2**31) <= v < 2**31:
            raise ValueError(key + ': signed32 value required')
    elif kind == 4 and type(v) is not bool:
        raise ValueError(key + ': bool required')
    elif kind == 5:
        if not isinstance(v, str) or '\0' in v:
            raise ValueError(key + ': NUL-free string required')
    elif kind == 8:
        if not isinstance(v, (list, tuple)) or len(v) != 4 or any(type(x) is not int or not 0 <= x <= 255 for x in v):
            raise ValueError(key + ': packed RGBA bytes required')
    elif kind in VECTOR_WIDTH:
        width = VECTOR_WIDTH[kind]
        if (
            not isinstance(v, (list, tuple))
            or len(v) != width
            or any(type(x) not in (int, float) or not math.isfinite(x) for x in v)
        ):
            raise ValueError(f'{key}: finite {width}-component vector required')
    return v


def compile_operator(element, group):
    attributes = dict(element['attributes'])
    name = attributes.get('functionName', {}).get('value')
    if attributes.get('functionName', {}).get('type') != 5 or not isinstance(name, str):
        raise UnsupportedOperator(['functionName: string required'])
    if 'mute' in attributes and value(attributes['mute'], 4, 'mute'):
        return {'name': name, 'sourceId': element['id'], 'muted': True, 'compiled': False}
    lname = name.casefold()
    schema = SCHEMAS.get(lname)
    if schema is None or group not in (schema[1] if isinstance(schema[1], tuple) else (schema[1],)):
        raise UnsupportedOperator(
            [
                f'{group}/{name}: no conversion schema available. '
                'Supply a compatible local efct_s3_operator_schemas.json in modules/RePort/porting'
            ]
        )
    target_name, _, base, fields = schema
    if (lname, group) in S3_VARIANTS:
        base, fields = S3_VARIANTS[(lname, group)]
    if lname == 'remap control point to scalar' and group == 'initializers':
        fields = [
            ('input control point number', 2, 'i', 0, 0),
            ('output field', 2, 'i', 4, 3),
            ('input field 0-2 X/Y/Z', 2, 'i', 8, 0),
            ('input minimum', 3, 'f', 12, 0.0),
            ('input maximum', 3, 'f', 16, 1.0),
            ('output minimum', 3, 'f', 20, 0.0),
            ('output maximum', 3, 'f', 24, 1.0),
            ('emitter lifetime start time (seconds)', 3, 'f', 28, -1.0),
            ('emitter lifetime end time (seconds)', 3, 'f', 32, -1.0),
            ('output is scalar of initial random range', 4, 'B', 36, False),
        ]
    renamed = {k.casefold(): v for k, v in SOURCE_NAMES.get(lname, {}).items()}
    for key in [k for k in attributes if k.casefold() in renamed]:
        attributes.setdefault(renamed[key.casefold()], attributes.pop(key))
    defaults = SOURCE_DEFAULTS.get(lname, {})
    fields = [(k, kind, fmt, off, defaults.get(k, d)) for k, kind, fmt, off, d in fields]
    # Source games differ in the letter case of the same field; the engine compares without it.
    spelled = {k.casefold(): k for k, *_ in fields}
    for key in [k for k in attributes if k not in spelled.values()]:
        known = spelled.get(key.casefold())
        if known and known not in attributes:
            attributes[known] = attributes.pop(key)
    allowed = {'functionName', 'mute', *(k for k, t, f, o, v in fields), *COMMON, *ALIASES}
    relocated = RELOCATED_STRINGS.get((lname, group))
    if relocated:
        allowed.update(f"{relocated['name']} {i}" for i in range(relocated['count']))
    if lname == 'render models':
        allowed.add('activity override')
    if lname in GRAPHS:
        allowed.add('graph')
    if group == 'initializers':
        allowed.add('run for killed parent particles')
    if group == 'renderers':
        allowed.update(RENDER_COMMON)
    features = [f'{name}/{key}: field mapping missing' for key in attributes if key not in allowed]
    # A source key bound to several native slots has no single verified destination.
    # Native defaults stay valid when the source omits it; an authored value cannot be placed.
    repeated = Counter(field[0] for field in fields)
    features += [
        f'{name}/{key}: ambiguous native field mapping'
        for key, count in repeated.items()
        if count > 1 and key in attributes
    ]
    if lname == 'render models':
        try:
            if 'activity override' in attributes and value(attributes['activity override'], 5, 'activity override'):
                raise ValueError('Render models: nonempty activity binding requires a native mapping')
            model = value(attributes.get('sequence 0 model', {}), 5, 'sequence 0 model').replace('/', '\\')
            parts = model.split('\\')
            if any(not p or p in ('.', '..') or ':' in p for p in parts):
                raise ValueError('Render models: safe relative model path required')
            if parts[0].casefold() in ('models', 'mdl'):
                parts = parts[1:]
            if not parts or not parts[-1].casefold().endswith(('.mdl', '.rmdl')):
                raise ValueError('Render models: model filename required')
            stem = parts[-1].rsplit('.', 1)[0]
            parts[-1] = stem + '.rmdl'
            attributes['sequence 0 model'] = {'type': 5, 'value': 'mdl\\' + '\\'.join(parts)}
        except (ValueError, TypeError) as error:
            features.append(str(error))
    for alias, key in ALIASES.items():
        if alias in attributes:
            if key in attributes and attributes[alias] != attributes[key]:
                features.append(f'{name}/{alias}: conflicting aliases')
            attributes[key] = attributes[alias]
    size = 112 if group == 'initializers' else 160 if group == 'renderers' else 96
    prefix = bytearray(size)
    payload = bytearray(base)
    if lname in GRAPHS and ('graph' in attributes or lname == 'graph scalar'):
        kind, width = GRAPHS[lname]
        try:
            graph = attributes.get('graph', {'type': 23, 'value': [[0.0, 0.0], [0.5, 1.0], [1.0, 0.0]]})
            if graph.get('type') != kind:
                raise ValueError(f'{name}: vector{width} graph required')
            points = graph['value']
            if not isinstance(points, list) or not 1 <= len(points) <= 16:
                raise ValueError(f'{name}: native graph requires 1..16 points')
            previous = -math.inf
            for i, point in enumerate(points):
                row = value({'type': kind - 14, 'value': point}, kind - 14, 'graph point')
                if row[0] < previous:
                    raise ValueError(f'{name}: graph coordinates must be ordered')
                struct.pack_into(f'<{width}f', payload, i * 4 * width, *row)
                previous = row[0]
        except (ValueError, TypeError, OverflowError, struct.error) as error:
            features.append(str(error))
    struct.pack_into(
        '<6H',
        prefix,
        0,
        0,
        len(payload),
        96 if group == 'renderers' else 0,
        96 if group == 'initializers' else 0,
        size,
        (size + len(payload) + 15) & ~15,
    )
    prefix[16:32] = uuid.UUID(element['id']).bytes_le
    for key, (kind, fmt, offset, default) in (RENDER_PREFIX if group == 'renderers' else COMMON).items():
        try:
            struct.pack_into(
                '<' + fmt, prefix, offset, value(attributes[key], kind, key) if key in attributes else default
            )
        except (ValueError, TypeError, OverflowError, struct.error) as error:
            features.append(str(error))
    if group == 'initializers':
        try:
            killed = (
                value(attributes['run for killed parent particles'], 4, 'run for killed parent particles')
                if 'run for killed parent particles' in attributes
                else True
            )
            struct.pack_into('<I', prefix, 96, int(killed))
        except (ValueError, TypeError) as error:
            features.append(str(error))
    for key, kind, fmt, offset, default in fields:
        try:
            v = value(attributes[key], kind, key) if key in attributes else default
            if kind == 5:
                if key in ('collision group', 'LOS collision group', 'trace collision group'):
                    v = v.casefold()
                v = v.encode('utf-8')
                if len(v) >= struct.calcsize('<' + fmt):
                    raise ValueError(key + ': string exceeds native fixed field')
            if key == 'max constraint passes' and not 0 <= v <= 256:
                raise ValueError('Constraint-pass count exceeds conversion budget')
            if key in ('num_to_emit', 'num_to_emit_minimum', 'maximum emission per frame') and not -1 <= v <= 1000000:
                raise ValueError('Emission count exceeds conversion budget')
            struct.pack_into('<' + fmt, payload, offset, *(v if kind == 8 or kind in VECTOR_WIDTH else (v,)))
        except (ValueError, TypeError, OverflowError, struct.error) as error:
            features.append(str(error))
    strings = []
    if relocated:
        defaults = relocated.get('defaults', [])
        for i in range(relocated['count']):
            key = f"{relocated['name']} {i}"
            try:
                text = value(attributes[key], 5, key) if key in attributes else defaults[i] if i < len(defaults) else ''
                if text:
                    encoded = text.encode('utf-8')
                    offset = relocated['offset'] + i * relocated['stride']
                    struct.pack_into('<Q', payload, offset + 8, len(encoded) + 1)
                    strings.append({'offset': offset, 'value': text})
            except (ValueError, TypeError) as error:
                features.append(str(error))
    if features:
        raise UnsupportedOperator(features)
    result = dict(
        name=target_name, prefixHex=prefix.hex(), payloadHex=payload.hex(), sourceId=element['id'], compiled=True
    )
    if strings:
        result['payloadStrings'] = strings
    return result


def compile_operator_batch(document):
    """Compile shared families once; collect every remaining field/family gap."""
    if document.get('schema') != 'resource-pcf-interchange-v1':
        raise ValueError('Expected parsed PCF interchange')
    rows = []
    failures = []
    muted = 0
    compiled = 0
    counts = Counter()
    for source in document['documents']:
        if not source.get('passed'):
            failures.append({'source': source['path'], 'feature': 'source parse failed'})
            continue
        by_id = {e['id']: e for e in source['elements']}
        # Systems commonly share operator elements; compile each (element, group) once.
        # compile_operator reads its element without mutating it, so results are reusable.
        cache = {}
        for system in source['elements']:
            if system['type'] != 'DmeParticleSystemDefinition':
                continue
            for group in ('initializers', 'operators', 'renderers', 'emitters', 'forces', 'constraints'):
                for reference in system['attributes'].get(group, {}).get('value', []):
                    if not isinstance(reference, dict) or reference.get('element') not in by_id:
                        failures.append(
                            {'system': system['name'], 'group': group, 'feature': 'unresolved operator reference'}
                        )
                        continue
                    op = by_id[reference['element']]
                    key = (reference['element'], group)
                    if key not in cache:
                        try:
                            cache[key] = (compile_operator(op, group), None)
                        except (ValueError, TypeError, OverflowError) as error:
                            # UnsupportedOperator is a ValueError carrying every gap.
                            features = error.features if isinstance(error, UnsupportedOperator) else [str(error)]
                            cache[key] = (None, features)
                    record, features = cache[key]
                    if record is not None:
                        muted += bool(record.get('muted'))
                        compiled += bool(record.get('compiled'))
                        rows.append({'system': system['name'], 'group': group, **record})
                    else:
                        for feature in features:
                            counts[feature] += 1
                            failures.append(
                                {'system': system['name'], 'group': group, 'sourceId': op['id'], 'feature': feature}
                            )
    return {
        'schema': 'resource-pcf-operator-compilation-v1',
        'stage': 'operator-compilation',
        'passed': not failures,
        'efctConverted': False,
        'compiledRecords': compiled,
        'mutedRecords': muted,
        'records': rows,
        'unsupportedFeatures': failures,
        'rankedGaps': [{'feature': name, 'records': n} for name, n in counts.most_common()],
    }

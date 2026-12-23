"""Original explicit TF2/S3 native named-contents translation.

Derived from the pinned binaries' script constant registrations through the
Universal Tool isolated decoder. Same numeric bits alone are not sufficient:
source BLOCKLIGHT0x400 and UNUSED_030x1000 collide with different S3 meanings
and deliberately have no automatic mapping.
"""

SOURCE_SHA256 = 'a5ca3a25c8ae56952a26141b0f6cdcb6c19086c8c39013f7cb345d5d723661af'
TARGET_SHA256 = '40e5bc721cd50341dfce0e7d32419f21d722d56ac2f46f00c83e08f4c1d3955f'
# Only names with independently observed identical source/target values.
COMMON = {
    'SOLID': 0x1,
    'WINDOW': 0x2,
    'AUX': 0x4,
    'GRATE': 0x8,
    'SLIME': 0x10,
    'WATER': 0x20,
    'WINDOW_NOCOLLIDE': 0x40,
    'OPAQUE': 0x80,
    'TESTFOGVOLUME': 0x100,
    'PHYSICSCLIP': 0x200,
    'NOGRAPPLE': 0x800,
    'IGNORE_NODRAW_OPAQUE': 0x2000,
    'MOVEABLE': 0x4000,
    'TEST_SOLID_BODY_SHOT': 0x8000,
    'PLAYERCLIP': 0x10000,
    'MONSTERCLIP': 0x20000,
    'OPERATOR_FLOOR': 0x40000,
    'BLOCKLOS': 0x80000,
    'NOCLIMB': 0x100000,
    'TITANCLIP': 0x200000,
    'BULLETCLIP': 0x400000,
    'OPERATORCLIP': 0x800000,
    'MONSTER': 0x2000000,
    'DEBRIS': 0x4000000,
    'DETAIL': 0x8000000,
    'TRANSLUCENT': 0x10000000,
    'HITBOX': 0x40000000,
}
SUPPORTED = 0
for _value in COMMON.values():
    SUPPORTED |= _value


def translate_tf2_contents_to_s3(mask):
    if type(mask) is not int or not 0 <= mask <= 0xFFFFFFFF:
        raise ValueError('Source contents must be an unsigned 32-bit integer')
    unknown = mask & ~SUPPORTED
    if unknown:
        raise ValueError(
            f'Source contents bits 0x{unknown:08x} have no verified same-name S3 mapping; BLOCKLIGHT/unused bits must '
            f'not become sound contents'
        )
    names = [f'CONTENTS_{name}' for name, value in COMMON.items() if mask & value]
    # This profile preserves named categories; no CONTENTS_SOLID is added.
    return dict(
        source_mask=mask,
        target_mask=mask,
        names=names,
        profile='tf2-to-s3-common-named-contents-v1',
        query_behavior_verified=False,
        limitation='Named native bit identities are mapped; contact, convex/triangle query policy and gameplay parity '
                   'need separate validation.',
    )

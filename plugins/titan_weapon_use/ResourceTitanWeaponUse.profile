# The places in r5apex.exe of Season 3 where a weapon asks whether its owner is a Titan before it may be used.
# Lines are NAME = OFFSET | BYTES THERE NOW | BYTES INSTEAD. The offset is from the start of the loaded program.
# All places must hold these bytes, or nothing is changed.

# Server, CWeaponX::CanAttack: call IsTitan, test, leave with "no" for a Titan. The jump goes.
server = 0x10075fc | ff 90 f0 02 00 00 84 c0 0f 85 92 00 00 00 | ff 90 f0 02 00 00 84 c0 0f 1f 44 00 00 90
# Client, the same check in the prediction: the jump to the rest of the check is always taken.
client = 0xa437b5 | ff 90 c0 04 00 00 84 c0 74 15 | ff 90 c0 04 00 00 84 c0 eb 15

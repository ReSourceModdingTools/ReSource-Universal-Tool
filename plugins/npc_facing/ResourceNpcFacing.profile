# The places in r5apex.exe of Season 3 where the test "does the NPC face its target" adds height and pitch.
# Titanfall 2 leaves both out. Each instruction becomes "the value is 0" (xorps REGISTER, REGISTER) and a nop.

# NAME = OFFSET | BYTES THERE | NEW BYTES
# The offset is from the start of the loaded program. All places must hold their bytes, or nothing is changed.
# Use of an ability, CAI_BaseNPC::ShouldUseOffhandWeapon
offhand_height = 0xe9c80e | f3 0f 5c af 58 04 00 00 | 0f 57 ed 0f 1f 44 00 00
offhand_pitch = 0xe9c8e7 | f3 41 0f 58 c2 | 0f 57 c0 66 90
# Choice of a hint place, CAI_Hint::HintMatchesCriteria
hint_height = 0xefdbc7 | f3 0f 5c ae 58 04 00 00 | 0f 57 ed 0f 1f 44 00 00
hint_pitch = 0xefdca5 | f3 0f 58 85 b0 02 00 00 | 0f 57 c0 0f 1f 44 00 00
# Shots on the move, CAI_MoveAndShootOverlay::RunShootWhileMove
move_height = 0xf0c4dc | f3 41 0f 5c 9e 58 04 00 00 | 0f 57 db 66 0f 1f 44 00 00
move_pitch = 0xf0c5ab | f3 41 0f 58 c3 | 0f 57 c0 66 90

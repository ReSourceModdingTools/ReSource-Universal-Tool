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
# May an arrival clip start, CAI_BaseNPC::ShouldUseArrivalSequence. Titanfall 2 (server.dll 0x318b50) also asks whether
# the NPC is really on the move, navigator +0xec here: his goal is older than 0.25 s and no start or stop clip plays.
# Season 3 keeps that value up to date but does not ask it here, so on a short way a Titan played the stop clip while
# he still turned, and his body jumped to the angle of the clip. The new function asks it; the rest is the same.
arrival_clip = 0xec65b0 | 4c 8b 81 28 5c 00 00 49 8b 50 40 80 ba c8 00 00 00 00 75 51 83 ba f8 00 00 00 00 74 48 41 8b 40 18 83 c0 fb 83 f8 02 76 3c 41 f7 80 58 01 00 00 00 01 00 00 75 2f 80 b9 02 5e 00 00 00 75 26 83 ba a8 00 00 00 ff 75 1d 80 b9 fc 63 00 00 00 75 11 48 8b 81 80 59 00 00 48 85 c0 74 05 83 38 28 74 03 b0 01 c3 32 c0 c3 cc cc cc cc cc cc cc cc | 4c 8b 81 28 5c 00 00 49 8b 50 40 80 ba c8 00 00 00 00 75 58 83 ba f8 00 00 00 00 74 4f 41 80 b8 ec 00 00 00 00 74 45 41 8b 40 18 83 c0 fb 83 f8 02 76 39 41 f6 80 59 01 00 00 01 75 2f 80 b9 02 5e 00 00 00 75 26 83 ba a8 00 00 00 ff 75 1d 80 b9 fc 63 00 00 00 75 11 48 8b 81 80 59 00 00 48 85 c0 74 05 83 38 28 74 03 b0 01 c3 30 c0 c3 cc

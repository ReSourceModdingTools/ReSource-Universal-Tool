# The places in r5apex.exe of Season 3 that ask for a free straight way over the navmesh.
# All 4 give no list for the polygons and accept a full one. The SDK does not go on after a full list, the plugin does.

# NAME = OFFSET | CALL OF THE RAY
# The offset is from the start of the loaded program. All places must hold their bytes, or nothing is changed.
# A special attack or a weapon that needs free ground, the launch check of the weapon
launch_check = 0xe9c3db | e8 60 00 0b 00
# An animation that moves the NPC, CAI_BaseNPC::TestSequenceMovement
sequence_movement = 0xebecbf | e8 7c d7 08 00
# An action of 2 characters such as an execution, both ways
synced_action_from = 0xedaada | e8 61 19 07 00
synced_action_to = 0xedac88 | e8 b3 17 07 00

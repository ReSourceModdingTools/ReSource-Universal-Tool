# What the ordnance input plugin needs to know. Lines are key=value.
# A mod names the weapons it handles in resource_requirements.json, in the list "ordnanceWeapons".
# Offsets in r5apex.exe of Season 3. The verify bytes are compared before anything is changed.
key_dispatch=0x242570
verify_key_dispatch=40 53 48 81 ec 20 04 00 00 4c 8b 19
class_name_getter=0xa263b0
verify_class_name_getter=48 8d 81 c0 16 00 00 c3
entity_list=0x1f33f58
entity_list_stride=32
local_player_handle=0x1732b04
# Handles in the weapon inventory of the player.
third_weapon_handle=0x16c8
offhand0_handle=0x16dc
offhand1_handle=0x16e0
weapon_class_name=0x16c0
weapon_class_name_bytes=128
# The weapon_type_flags setting of a weapon, and the bit WPT_GRENADE in it.
weapon_type_flags=0x1a40
grenade_type_flag=0x40
# Selecting a weapon slot, as weaponSelectPrimary2 does it (0x70b210); these bytes are its call for slot 2.
third_weapon_slot=4
select_slot=0x70b2a0
verify_select_slot=48 8b 05 69 54 bc 01 48 8d 0d 62 54 bc 01 33 d2 44 8d 42 02 ff 50 50 83 bb 60 40 00 00 02 74 11 48 8b 05
select_blocked=0x867f10
select_mode=0x7d1380
select_mode_blocked=3
select_locked=0x2184
select_unchecked=0x2c7c
select_state=0x4060
select_state_kept=2
input=0x22d0710
input_select_slot=0x50
input_select_done=0x58
held_button_count=512

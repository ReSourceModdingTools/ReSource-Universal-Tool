# What the ordnance input plugin needs to know. Lines are key=value.
# A mod names the weapons it handles in resource_requirements.json, in the list "ordnanceWeapons".
# These are the ids of mods from before that list: of those it handles every weapon. It can be left out.
weapon_mods=ResourceTitanfallOrdnance ResourceTitanfallPilotLoadouts ResourcePilotAbilities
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
held_button_count=512

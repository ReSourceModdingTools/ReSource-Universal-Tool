# The places in r5apex.exe of Season 3 where a weapon that may attack asks whether its owner is a Titan.
# A Titan is refused there. With this plugin only weapons of another class than titan_class are.

# "weaponClass" of the weapons a Titan may use, as in the weapon files of Titanfall 2.
titan_class = titan

# NAME = OFFSET | BYTES THERE | REGISTER WITH THE WEAPON | WEAPON TO ITS SETTINGS | PLACE OF THE CLASS IN THEM | TEXTS IN THEM
# The offset is from the start of the loaded program. The bytes begin with the 6 of the call that asks, the rest only
# has to match. All places must hold their bytes, or nothing is changed.
# Server, CWeaponX::CanAttack
server = 0x10075fc | ff 90 f0 02 00 00 84 c0 0f 85 92 00 00 00 | rbx | 0x15a8 | 0x25a | 0x6f8
# Client, the same check for the prediction
client = 0xa437b5 | ff 90 c0 04 00 00 84 c0 74 15 | rsi | 0x16b8 | 0x25a | 0x6e4

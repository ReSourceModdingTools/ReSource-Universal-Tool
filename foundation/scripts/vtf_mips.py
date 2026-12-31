"""Which stored mips of a VTF the game draws. Every VTF converter asks here."""

NOMIP = 0x100  # TEXTUREFLAGS_NOMIP


def drawn_mips(flags, stored):
    """A Source texture with NOMIP is drawn from its largest mip alone, whatever smaller ones the file holds.

    Color ramps have the flag: they are read at the brightness of a texel, which jumps from pixel to pixel, so a ramp
    with mips is read from its smallest ones and shows blocks of 2x2 pixels. Season 3 keeps 1 mip of the same textures.
    """
    return 1 if flags & NOMIP else stored

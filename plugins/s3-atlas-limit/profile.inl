// Byte-verified for the exact SHA-256 in profile.json; generated from that local executable.
struct Patch
{
    std::uint32_t rva;
    const char *before;
    const char *after;
};
constexpr Patch kPatches[] = {
    {0x2f4d17, "8d8800000f00", "8d8800001000"},
    {0x2f547a, "8d830000f1ff", "8d830000f0ff"},
    {0x2f5eea, "8d830000f1ff", "8d830000f0ff"},
    {0x2f9365, "8d830000f1ff", "8d830000f0ff"},
    {0x2f5480, "3d00200000", "3d00800000"},
    {0x2f5ef0, "3d00200000", "3d00800000"},
    {0x2f936b, "3d00200000", "3d00800000"},
    {0x2f5492, "0fb684d9060088ff", "0fb684d9060080ff"},
    {0x2f549a, "4c0fbf8cd9040088ff", "4c0fbf8cd9040080ff"},
    {0x2f8156, "4c8d9198f2030c", "4c8b91a0f2050c"},
    {0x2f977e, "4d8dab98f2030c", "4d8baba0f2050c"},
};
constexpr const char *kHostHash = "40e5bc721cd50341dfce0e7d32419f21d722d56ac2f46f00c83e08f4c1d3955f";
constexpr const char *kInitPrologue = "48895c240848896c2410";

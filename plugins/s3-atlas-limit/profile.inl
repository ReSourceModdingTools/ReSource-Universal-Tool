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
};
// Every instruction that addresses the stock image table directly. `operand` is where its 32-bit displacement begins.
// tests/atlas_limit_tests.py searches the game code for any that is missing here.
struct ImageSite
{
    std::uint32_t rva;
    const char *before;
    unsigned operand;
};
constexpr ImageSite kImageSites[] = {
    {0x2f8156, "4c8d9198f2030c", 3}, // Shared image lookup
    {0x2f977e, "4d8dab98f2030c", 3}, // Image job: picture
    {0x2f99e1, "4a8d0cc598f2030c", 4}, // Image job: mask
    {0x2f9f15, "410fb684cd9ff2030c", 5}, // Ellipse job: flags
    {0x2f9f21, "450fb7a4cd9cf2030c", 5}, // Ellipse job: picture
    {0x2f9f9a, "430fb68cdd9ef2030c", 5}, // Ellipse job: atlas
    {0x2faaaf, "410fb684d59ef2030c", 5}, // Camera job: atlas of the mask
    {0x2faac3, "410fb684d59ff2030c", 5}, // Camera job: flags of the mask
    {0x2faad5, "410fb78cd59cf2030c", 5}, // Camera job: mask
};
constexpr const char *kHostHash = "40e5bc721cd50341dfce0e7d32419f21d722d56ac2f46f00c83e08f4c1d3955f";
constexpr const char *kInitPrologue = "48895c240848896c2410";

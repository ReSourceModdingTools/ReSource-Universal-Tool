// Generated only from reviewed sites; unrelated candidate immediates excluded.
enum class Kind
{
    TrackerOffset,
    TrackerModuleOffset,
    TrackerFolded,
    TrackerRip,
    HashItemsRip,
    Capacity,
    MaterialRip,
    MaterialModuleOffset,
    FeedbackModuleOffset
};
struct Site
{
    std::uint32_t rva;
    const char *before;
    Kind kind;
    unsigned offset, size;
    std::uint32_t value;
};
constexpr std::uintptr_t kGlobals = 0x2723fb30, kMetadata = 0x27d40b30, kHashState = 0x27d57b70, kNativeInit = 0x442210;
constexpr Site kSites[] = {
    {0x43ceb8, "4f8b8ccc00108000", Kind::TrackerOffset, 4, 4, 0},
    {0x43d1be, "4e8b8cca00108000", Kind::TrackerOffset, 4, 4, 0},
    {0x43d46a, "41b800000200", Kind::Capacity, 2, 4, 131072},
    {0x43d48c, "81e5ffff0100", Kind::Capacity, 2, 4, 131071},
    {0x43d494, "480500560500", Kind::TrackerFolded, 2, 4, 0},
    {0x43d6ee, "496384300c108000", Kind::TrackerOffset, 4, 4, 12},
    {0x43d707, "4c8d8e08108000", Kind::TrackerOffset, 3, 4, 8},
    {0x43d9c0, "49638cd70c108000", Kind::TrackerOffset, 4, 4, 12},
    {0x43d9cd, "4183bcd708108000ff", Kind::TrackerOffset, 4, 4, 8},
    {0x43dc0f, "498d842400560500", Kind::TrackerFolded, 4, 4, 0},
    {0x43dc57, "4d8b8ccf00108000", Kind::TrackerOffset, 4, 4, 0},
    {0x43dc7b, "498b84cf00108000", Kind::TrackerOffset, 4, 4, 0},
    {0x442288, "488d0da1e85f27", Kind::TrackerRip, 3, 4, 0},
    {0x44229e, "c7058ce88f27ffff0100", Kind::Capacity, 6, 4, 131071},
    {0x4422b2, "c70580e88f2700000200", Kind::Capacity, 6, 4, 131072},
    {0x4422d8, "3dffff0100", Kind::Capacity, 1, 4, 131071},
    {0x4422df, "c70100000200", Kind::Capacity, 2, 4, 131072},
    {0x4422e5, "488d05b4589127", Kind::HashItemsRip, 3, 4, 0},
    {0x442307, "c7056358912700000200", Kind::Capacity, 6, 4, 131072},
    {0x440dc2, "4239bc393c0ba427", Kind::TrackerModuleOffset, 4, 4, 12},
    {0x440e29, "498d97380ba427", Kind::TrackerModuleOffset, 3, 4, 8},
    {0x440e47, "488d0ccd300ba427", Kind::TrackerModuleOffset, 4, 4, 0},
    {0x440ec6, "410fb694cf400ba427", Kind::TrackerModuleOffset, 5, 4, 16},
    {0x440ecf, "418b84cf380ba427", Kind::TrackerModuleOffset, 4, 4, 8},
    {0x440edf, "498b8ccf300ba427", Kind::TrackerModuleOffset, 4, 4, 0},
    {0x441031, "4c8d0cc5300ba427", Kind::TrackerModuleOffset, 4, 4, 0},
};
// What the SDK does with the trackers. "code" is found by the tracker field it names, at byte "operand"; ?? is any byte.
// The places to change are counted from the start of "code".
constexpr std::uint32_t kStockTrackers = 0x801000;
struct SdkPattern
{
    const char *code;
    unsigned operand;
    Site sites[2];
};
constexpr SdkPattern kSdkPatterns[] = {
    // cmp eax, capacity; jae; lea rcx, [rax+rax*2]; movzx eax, [trackers + type]
    {"3d000002000f83????????488d0c40410fb684c910108000",
     20,
     {{0, "3d00000200", Kind::Capacity, 1, 4, 131072}, {15, "410fb684c910108000", Kind::TrackerOffset, 5, 4, 16}}},
    // cmp [trackers + asset], r12d
    {"4439a4ca0c108000", 4, {{0, "4439a4ca0c108000", Kind::TrackerOffset, 4, 4, 12}}},
};
constexpr std::uintptr_t kMaterialRegistry = 0xc19a630, kMaterialBitmap = 0x27171d50;
constexpr Site kMaterialSites[] = {
    {0x3b4b7f, "488d0daa5ade0b", Kind::MaterialRip, 3, 4, 0},
    {0x3f5389, "498b84c530a6190c", Kind::MaterialModuleOffset, 4, 4, 0},
};
// Texture streaming feedback, GpuTexStream_DispatchAndReadbackFeedback 0x1403f4f80:
// u16 entry index per material id at RVA 0x271a9a00, 0xffff = no entry yet. The
// engine has room for 32768 ids; the entries themselves follow at 0x271b9a00, so
// a higher id read entry data and its request went to another material's textures.
constexpr Site kFeedbackSites[] = {
    {0x3f5266, "664189b445009a1a27", Kind::FeedbackModuleOffset, 5, 4, 0},
    {0x3f52a7, "410fb78c55009a1a27", Kind::FeedbackModuleOffset, 5, 4, 0},
    {0x3f52bd, "6641899c55009a1a27", Kind::FeedbackModuleOffset, 5, 4, 0},
};

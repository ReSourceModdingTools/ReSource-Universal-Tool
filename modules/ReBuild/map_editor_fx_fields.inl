// Included inside the editor's anonymous namespace.
namespace fx_fields
{
// Both link branches use "%llx".
bool valid_guid(std::string_view text)
{
    if (text.starts_with("0x") || text.starts_with("0X"))
        text.remove_prefix(2);
    if (text.empty())
        return false;
    std::uint64_t guid{};
    auto result = std::from_chars(text.data(), text.data() + text.size(), guid, 16);
    return result.ec == std::errc{} && result.ptr == text.data() + text.size();
}
} // namespace fx_fields

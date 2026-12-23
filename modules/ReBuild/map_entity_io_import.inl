// Inside recover_apex... after opening the world lumps. Loose sidecars are searched only when the BSP has a
// descriptor that is absent from a split map or unreadable. A fault costs the partition it concerns, never the map.
const auto descriptor = L.get(0x18);
std::vector<std::string> suffixes;
std::string original_order;
bool loose_sidecars = descriptor.empty() && u32(L.header, 16 + 0x18 * 16 + 4) != 0;
if (!descriptor.empty())
{
    const std::string raw(descriptor.begin(), descriptor.end());
    std::vector<std::string> problems;
    suffixes = entity_io::descriptor_names(raw, !L.get(P::entities).empty(), &problems);
    for (const auto &problem : problems)
        warnings.push_back("Entity partition list: " + problem + ".");
    loose_sidecars = !raw.starts_with("01");
    if (!loose_sidecars)
    {
        original_order = "01*";
        for (const auto &suffix : suffixes)
            original_order += " " + suffix;
    }
}
if (loose_sidecars)
{
    warnings.emplace_back("Missing or unreadable partition descriptor. Recovering loose sidecars in filename order. "
                          "Runtime order unknown.");
    const auto prefix = path.stem().string() + "_";
    std::error_code ec;
    for (const auto &file : std::filesystem::directory_iterator(path.parent_path(), ec))
    {
        const auto stem = file.path().stem().string();
        if (file.is_regular_file() && stem.starts_with(prefix) && stem.size() > prefix.size() &&
            _stricmp(file.path().extension().string().c_str(), ".ent") == 0)
            suffixes.push_back(stem.substr(prefix.size()));
    }
    std::sort(suffixes.begin(), suffixes.end());
}
std::size_t remaining = L.cap; // MapImportBudgets::bytes
for (const auto &suffix : suffixes)
{
    auto file = path.parent_path() / path.stem();
    file += "_" + suffix + ".ent";
    std::error_code file_error;
    if (!std::filesystem::is_regular_file(file, file_error))
    {
        warnings.push_back("Missing declared entity partition " + suffix +
                           ". Recovery incomplete. S3 requires this file.");
        continue;
    }
    try
    {
        auto bytes = read_all(file, remaining);
        entity_io::sidecar_header_bytes({reinterpret_cast<const char *>(bytes.data()), bytes.size()});
        remaining -= bytes.size();
        partitions.push_back({suffix, std::move(bytes)});
    }
    catch (const std::exception &fault)
    {
        warnings.push_back("Skipped entity partition " + suffix + ": " + fault.what() + ".");
    }
}

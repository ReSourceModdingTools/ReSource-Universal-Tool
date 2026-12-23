/* ReDirect: game-file gaps behind the animation list, in plain words. Included inside namespace skit by
   universal_redirect_ui.inl before universal_redirect_animpicker.inl. Derived only from loaded data: the rigs a
   model declares (its arig dependencies) and the asset index's per-file errors. */

/* Rigs (animation banks) the model declares whose package is not in `set`. model_animation_guids skips those
   silently, so their animations are missing from the list; the caller says so instead of showing a short list. */
std::size_t unloaded_animation_banks(std::span<const Package> set, const Asset &model)
{
    std::set<std::uint64_t> loaded;
    for (auto &p : set)
        for (auto &a : p.assets)
            if (a.type == "arig")
                loaded.insert(a.guid);
    /* Dependencies of other types that are not loaded are unknown here; only declared rig references count. */
    std::size_t missing = 0;
    if (model.type == "mdl_" && model.version == 10 && model.header.size == 120)
    {
        /* Same field model_animation_guids reads: rig GUID list at header +56, count at +64. */
        for (auto &p : set)
            for (auto &a : p.assets)
                if (&a == &model)
                {
                    const auto v = p.view();
                    v.require(model.header.offset, 120);
                    const auto count = v.u32(model.header.offset + 64);
                    if (!count)
                        return 0;
                    const auto page = v.u32(model.header.offset + 56), offset = v.u32(model.header.offset + 60);
                    if (page >= p.segments.size() || count > 1000000 ||
                        offset > p.segments[page].size || count * 8ull > p.segments[page].size - offset)
                        return 0;
                    for (std::uint32_t i = 0; i < count; ++i)
                        missing += !loaded.count(v.u64(p.segments[page].file_offset + offset + i * 8ull));
                    return missing;
                }
    }
    return missing;
}
std::string unloaded_banks_text(std::size_t n)
{
    return n ? "Some animations are in game files that could not be read, so they are not listed." : std::string();
}

/* Asset index: packages it could not read. The locator records "<path>: <reason>"; opening failures carry the
   operating-system cause (core.cpp read_range). `summary` is the plain line for the panel; `details` (1 file per
   line, full paths and causes) is for the tooltip and the job log only. */
struct IndexReadReport
{
    std::string summary, details;
};
IndexReadReport index_read_report(const rsr::LocatorProgress &progress)
{
    IndexReadReport r;
    if (!progress.rejected)
        return r;
    std::size_t denied = 0;
    for (auto &e : progress.errors)
    {
        r.details += e + "\n";
        if (e.find("Cannot open input") != std::string::npos)
            ++denied;
    }
    const auto n = progress.rejected;
    const auto files = std::to_string(n) + " of " + std::to_string(progress.discovered) + " game files";
    r.summary = denied == n ? files + " could not be opened: Windows denies access or another program has them open."
                            : files + " could not be read. Their models and animations are not listed.";
    return r;
}

// Included at publication after every other package (map_mod_package.cpp). When the mod relies on the plugin, the files
// the map VPK would carry are WRAP assets in a package of their own, and no VPK is written. The plugin reads that
// package from disk while the game has the map's level package loaded, so the game does not keep a 2nd copy of the map
// in memory.
if (!own_level)
    generated(level, made_level);
if (files_in_rpak)
{
    std::vector<const Input *> members;
    std::vector<WrapStream> streams;
    std::set<std::string> carried;
    for (const auto &input : inputs)
    {
        const auto route = lower(input.route);
        if (!archive_member(route))
            continue;
        need(!relocated_outputs.contains(input.route) && input.identity.bytes, "Unexpected map archive member");
        members.push_back(&input);
        carried.insert(route);
        streams.push_back({input.route, input.identity.bytes, [&o, &input](const auto &give) {
                               // The bytes that go in are hashed on the way, so the package holds what was admitted.
                               seek(input.handle.get(), 0);
                               Bytes buffer(1024 * 1024);
                               Hash hash;
                               for (auto left = input.identity.bytes; left;)
                               {
                                   cancelled(o);
                                   DWORD got{};
                                   const auto want =
                                       static_cast<DWORD>(std::min<std::uint64_t>(left, buffer.size()));
                                   need(ReadFile(input.handle.get(), buffer.data(), want, &got, nullptr) && got == want,
                                        "Cannot read " + input.route + " for the files package");
                                   hash.update({buffer.data(), got});
                                   give({buffer.data(), got});
                                   left -= got;
                               }
                               need(hash.finish() == input.identity.sha, input.route + " changed while it was packed");
                           }});
    }
    for (const auto *wanted : {&required_map_textures, &required_ai_settings})
        for (const auto &route : *wanted)
            need(carried.contains(lower(route)), "The files package lacks a file the map needs: " + route);
    need(!o.archive_map || !members.empty(), "The files package has no map file");
    FILETIME now{};
    GetSystemTimeAsFileTime(&now);
    const auto created = (std::uint64_t(now.dwHighDateTime) << 32) | now.dwLowDateTime;
    std::vector<ModRpakContents> named;
    if (!members.empty())
    {
        const auto files_pak = map_files_pak_name(o.map_name);
        const auto route = map_layout_folder("pakFolder") + files_pak;
        need(routes.insert(lower(route)).second, "Generated file collides with curated input");
        auto h = output(route);
        Hash whole;
        Digest expected;
        write_wrap_pak({}, streams, created, [&](std::span<const std::uint8_t> bytes) {
            whole.update(bytes);
            expected.bytes += bytes.size();
            while (!bytes.empty())
            {
                DWORD written{};
                const auto want = static_cast<DWORD>(std::min<std::size_t>(bytes.size(), 1024 * 1024));
                need(WriteFile(h.get(), bytes.data(), want, &written, nullptr) && written == want,
                     "Cannot write the files package of the map");
                bytes = bytes.subspan(want);
            }
        });
        expected.sha = whole.finish();
        verify(std::move(h), route, expected);
        named.push_back({files_pak, {}, o.map_name + ".rpak"});
        for (const auto *input : members)
            named.back().paths.push_back(input->route);
    }
    const auto presence = map_presence_pak_name(o.map_name);
    generated(map_layout_folder("pakFolder") + presence, map_presence_pak(o.map_name, created));
    rpaks.push_back(presence);
    every_map_paks.push_back(presence); // the game must see that the map exists before it opens it
    named.push_back({presence, map_presence_routes(o.map_name), {}});
    generated_text(mod_requirements_file, mod_requirements_json(named));
}

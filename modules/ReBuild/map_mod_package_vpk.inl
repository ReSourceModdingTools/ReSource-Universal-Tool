// Included at publication, using the same immutable handles, staged writes
// and digest verification as loose files. formats/vpk.cpp open_vpk, chunk_bytes.
// Installed S3 map directory VPKs (RespawnMapVpkNaming client and server sets of a retail map):
// maps BSP and ENT entries both use load flags 257 and texture flags 0. The map cubemaps
// (materials/maps/<map>/cubemaps.hdr.vtf) use load flags 257 and texture flag 0x400, as in the 15 retail client
// VPKs that carry one; the flag follows the VTF's own environment-map flag.
// Named textures and materials are always archived: the game reads them from the map VPK. The VMT entries of the
// installed VPKs use load flags 257 and texture flags 0 too. The map and its entities are archived
// when the mod asks for it (archive_map) and stay loose otherwise.
bool map_archive_written = false;
{
    Bytes tree;
    auto word = [&](std::uint64_t value, unsigned width) {
        for (unsigned i = 0; i < width; ++i)
            tree.push_back(std::uint8_t(value >> (8 * i)));
    };
    auto token = [&](std::string_view value) {
        tree.insert(tree.end(), value.begin(), value.end());
        tree.push_back(0);
    };
    std::vector<const Input *> members;
    std::uint64_t offset = 0;
    // Map files (maps/*.bsp, maps/*.ent) and named textures (materials/**.vtf:
    // cubemaps, cloud masks) are archived. S3 resolves a named texture that
    // misses the cache as materials/<name>.vtf through the mounted VPK, and a material as materials/<name>.vmt.
    for (std::string_view ext : {"bsp", "ent", "vtf", "vmt", "txt"})
    {
        std::map<std::string, std::vector<const Input *>> directories;
        for (const auto &input : inputs)
        {
            const std::string route = lower(input.route);
            const auto slash = route.rfind('/');
            if (slash == route.npos || !route.ends_with("." + std::string(ext)))
                continue;
            const auto directory = route.substr(0, slash);
            // NPC settings the map changes are always archived, with the flags of the 51 text entries in the
            // installed retail map VPKs (257, 0). The engine reads mounted VPKs before the game's loose files.
            if (ext == "txt"                     ? !required_ai_settings.contains(route)
                : ext == "vtf" || ext == "vmt" ? !named_material_file(route)
                                                : directory != "maps" || !o.archive_map)
                continue;
            need(!relocated_outputs.contains(input.route) && input.identity.bytes, "Unexpected map archive member");
            directories[directory].push_back(&input);
        }
        if (directories.empty())
            continue;
        token(ext);
        for (const auto &[directory, list] : directories)
        {
            token(directory);
            for (const auto *input : list)
            {
                const std::string route = lower(input->route);
                token(route.substr(directory.size() + 1, route.size() - directory.size() - 2 - ext.size()));
                word(input->identity.crc, 4);
                word(0, 2); // no preload
                // VTF header flags at +20; 0x4000 marks an environment map.
                const bool cube = ext == "vtf" && input->identity.bytes >= 24 &&
                                  (integer(part(input->handle.get(), 0, 24), 20, 4) & 0x4000);
                for (auto left = input->identity.bytes; left;)
                {
                    const auto n = std::min<std::uint64_t>(left, 1024 * 1024);
                    word(0, 2);
                    word(257, 4);
                    word(cube ? 0x400 : 0, 2);
                    word(offset, 8);
                    word(n, 8);
                    word(n, 8); // stored verbatim
                    left -= n;
                    offset += n;
                }
                word(0xffff, 2);
                members.push_back(input);
            }
            token("");
        }
        token("");
    }
    token("");
    for (const auto &wanted : required_map_textures)
        need(std::any_of(members.begin(), members.end(),
                         [&](const Input *member) { return lower(member->route) == wanted; }),
             "The map VPK lacks a texture the map names: " + wanted);
    for (const auto &wanted : required_ai_settings)
        need(std::any_of(members.begin(), members.end(),
                         [&](const Input *member) { return lower(member->route) == wanted; }),
             "The map VPK lacks NPC settings the map changes: " + wanted);
    need(!o.archive_map || !members.empty(), "Missing VPK map payload");
    if (!members.empty())
    {
    map_archive_written = true;
    Bytes entries;
    entries.swap(tree);
    word(RespawnMapVpkNaming::dir_signature, 4);
    word(RespawnMapVpkNaming::dir_version, 4);
    word(entries.size(), 4);
    word(0, 4);
    tree.insert(tree.end(), entries.begin(), entries.end());
    // Both contexts use precisely the same archive: it is stored once and linked under the other names. A volume that
    // refuses links gets a copy per name.
    using Naming = RespawnMapVpkNaming;
    const auto archive_route = [&](std::size_t i) {
        return "vpk/" + Naming::archive_name(Naming::contexts[i], o.map_name, 0);
    };
    for (std::size_t i = 0; i < Naming::contexts.size(); ++i)
        need(routes.insert(lower(archive_route(i))).second, "VPK archive route collision");
    std::vector<Handle> archives;
    archives.push_back(output(archive_route(0)));
    for (const auto *input : members)
        need(copy_stream(input->handle.get(), o, archives[0].get()) == input->identity.bytes, "VPK source changed");
    for (std::size_t i = 1; i < Naming::contexts.size(); ++i)
    {
        const auto rel = checked_relative(archive_route(i));
        if (link_handle(archives[0].get(), directories_created.at(lower(path_text(rel.parent_path()))), rel.filename()))
            continue;
        archives.push_back(output(archive_route(i)));
        need(copy_stream(archives[0].get(), o, archives.back().get()) == offset, "VPK archive copy is incomplete");
    }
    // Each stored archive is read back member by member against the admitted SHA-256 identities, while hashing the
    // whole archive for the manifest.
    std::vector<std::string> archive_sha(archives.size());
    map_parallel_for(archives.size(), {}, [&](std::size_t i) {
        const HANDLE h = archives[i].get();
        need(FlushFileBuffers(h) != 0, "Cannot flush staged package file");
        need(size(h) == offset, "Staged VPK archive size differs from its directory");
        seek(h, 0);
        Hash whole;
        Bytes buffer(1024 * 1024);
        for (const auto *input : members)
        {
            Hash member;
            for (auto left = input->identity.bytes; left;)
            {
                cancelled(o);
                DWORD got{};
                const auto want = static_cast<DWORD>(std::min<std::uint64_t>(left, buffer.size()));
                need(ReadFile(h, buffer.data(), want, &got, nullptr) && got == want, "Staged VPK readback failed");
                whole.update({buffer.data(), got});
                member.update({buffer.data(), got});
                left -= got;
            }
            need(member.finish() == input->identity.sha, "Staged VPK member differs from input");
        }
        archive_sha[i] = whole.finish();
    });
    for (const auto &sha : archive_sha)
        need(sha == archive_sha[0], "Staged VPK archive copies differ");
    const Digest expected_archive{offset, 0, archive_sha[0]};
    for (std::size_t i = 0; i < Naming::contexts.size(); ++i)
    {
        record(archive_route(i), expected_archive);
        generated("vpk/" + Naming::dir_name(Naming::contexts[i], o.map_name), tree);
    }
    for (auto &archive : archives)
        files.push_back(std::move(archive));
    }
}

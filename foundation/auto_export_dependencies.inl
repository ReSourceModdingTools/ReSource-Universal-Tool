// Automatic export-context discovery. Roots remain the user's original selection.
// Nearby package manifests are indexed once; only needed owner packages stay loaded.
struct AutoDependencyResolution
{
    std::vector<std::string> loaded, errors, decisions;
    std::vector<std::unique_ptr<NativeResourceLease>> leases;
    std::size_t indexed = 0, reused = 0;
    bool attempted = false, enabled = true;
    std::string json() const
    {
        std::ostringstream s;
        s << "{\"enabled\":" << (enabled ? "true" : "false") << ",\"attempted\":" << (attempted ? "true" : "false")
          << ",\"indexedPackages\":" << indexed << ",\"reusedPackages\":" << reused << ",\"loadedPackages\":[";
        bool comma = false;
        for (const auto &path : loaded)
        {
            if (comma)
                s << ',';
            comma = true;
            s << json_string(path);
        }
        s << "],\"discoveryWarnings\":[";
        comma = false;
        for (const auto &error : errors)
        {
            if (comma)
                s << ',';
            comma = true;
            s << json_string(error);
        }
        s << "],\"providerDecisions\":[";
        comma = false;
        for (const auto &decision : decisions)
        {
            if (comma)
                s << ',';
            comma = true;
            s << json_string(decision);
        }
        s << "]}";
        return s.str();
    }
};
struct DependencyNeed
{
    std::uint64_t guid = 0;
    std::string name;
};
std::string dependency_path_key(const fs::path &path)
{
    return lower(path_text(fs::weakly_canonical(path)));
}
std::string dependency_name_key(std::string name)
{
    std::replace(name.begin(), name.end(), '\\', '/');
    return lower(std::move(name));
}
std::vector<DependencyNeed> export_dependency_frontier(const std::vector<Package> &packages,
                                                       const std::vector<Ref> &roots, const Options &options)
{
    std::map<std::uint64_t, std::vector<Ref>> ids;
    std::map<std::string, std::vector<Ref>> names;
    for (std::size_t p = 0; p < packages.size(); ++p)
        for (std::size_t a = 0; a < packages[p].assets.size(); ++a)
        {
            const auto &asset = packages[p].assets[a];
            if (packages[p].format == "rpak" && asset.guid && !asset.part)
                ids[asset.guid].push_back({p, a});
            if (!asset.name.empty())
                names[dependency_name_key(asset.name)].push_back({p, a});
        }
    std::vector<Ref> queue = roots;
    std::set<Ref> visited(roots.begin(), roots.end());
    std::set<std::uint64_t> missing_ids;
    std::set<std::string> missing_names;
    std::size_t edges = 0;
    auto count_edge = [&] {
        if (++edges > options.dependency_edge_limit)
            throw Error("Dependency edge limit exceeded; export aborted before publication");
    };
    auto enqueue = [&](Ref child) {
        if (visited.insert(child).second)
        {
            if (queue.size() >= options.dependency_asset_limit)
                throw Error("Dependency asset-count limit exceeded; choose a narrower export scope");
            queue.push_back(child);
        }
    };
    for (std::size_t i = 0; i < queue.size(); ++i)
    {
        const auto ref = queue[i];
        const auto &package = packages[ref.package];
        const auto &asset = package.assets[ref.asset];
        auto add_id = [&](std::uint64_t id) {
            count_edge();
            if (!id)
                return;
            auto found = ids.find(id);
            if (found == ids.end())
            {
                missing_ids.insert(id);
                return;
            }
            for (auto child : found->second)
                enqueue(child);
        };
        auto add_name = [&](const std::string &name) {
            count_edge();
            auto key = dependency_name_key(name);
            if (key.empty())
                return;
            auto found = names.find(key);
            if (found == names.end())
            {
                missing_names.insert(key);
                return;
            }
            for (auto child : found->second)
                enqueue(child);
        };
        if (options.dependencies)
        {
            for (auto id : asset.dependencies)
                add_id(id);
            for (const auto &name : asset.dependency_names)
                add_name(name);
        }
        if (options.material_textures && asset.type == "matl")
            for (auto id : asset.dependencies)
            {
                auto found = ids.find(id);
                if (found == ids.end())
                    add_id(id);
                else
                    for (auto child : found->second)
                        if (packages[child.package].assets[child.asset].type == "txtr")
                            enqueue(child);
            }
        if (options.rig_sequences && package.format == "rpak" && (asset.type == "arig" || asset.type == "mdl_"))
            for (auto id : model_animation_guids(packages, package, asset))
                add_id(id);
        if (options.rig_sequences && (asset.type == "aseq" || asset.type == "asqd"))
            for (auto id : asset.dependencies)
            {
                auto found = ids.find(id);
                if (found != ids.end())
                    for (auto child : found->second)
                        if (packages[child.package].assets[child.asset].type == "aseq" ||
                            packages[child.package].assets[child.asset].type == "asqd")
                        {
                            count_edge();
                            enqueue(child);
                        }
            }
    }
    std::vector<DependencyNeed> result;
    for (auto id : missing_ids)
        result.push_back({id, {}});
    for (const auto &name : missing_names)
        result.push_back({0, name});
    return result;
}
AutoDependencyResolution resolve_export_dependencies(std::vector<Package> &packages, const std::vector<Ref> &roots,
                                                     const Options &options)
{
    AutoDependencyResolution result;
    result.enabled = options.auto_dependencies;
    if (!options.auto_dependencies || !(options.dependencies || options.material_textures || options.rig_sequences))
        return result;
    auto needs = export_dependency_frontier(packages, roots, options);
    if (needs.empty())
        return result;
    result.attempted = true;
    std::map<std::string, fs::path> directories;
    auto directory = [&](const fs::path &path) {
        std::error_code e;
        if (fs::is_directory(path, e))
            directories.try_emplace(dependency_path_key(path), fs::weakly_canonical(path));
    };
    for (const auto &package : packages)
    {
        auto parent = fs::absolute(package.path).parent_path();
        directory(parent);
        if (lower(path_text(parent.filename())) == "win64" &&
            lower(path_text(parent.parent_path().filename())) == "paks")
        {
            directory(parent.parent_path());
            directory(parent.parent_path().parent_path() / "vpk");
        }
    }
    for (const auto &root : options.dependency_roots)
        directory(path_utf8(root));
    std::set<std::string> loaded_paths, failed_paths;
    for (const auto &package : packages)
        loaded_paths.insert(dependency_path_key(package.path));
    std::array<wchar_t, 32768> module{};
    GetModuleFileNameW(nullptr, module.data(), DWORD(module.size()));
    const auto cache = options.cache_path.empty() ? fs::path(module.data()).parent_path() / "resource-assets.cache"
                                                  : path_utf8(options.cache_path);
    std::map<std::string, std::size_t> provider_priority;
    auto profile_path = fs::path(module.data()).parent_path().parent_path() / "foundation/profiles/research-dependencies.json";
    std::error_code profile_error;
    if (fs::is_regular_file(profile_path, profile_error))
    {
        auto bytes = read_file(profile_path);
        rapidjson::Document profiles;
        profiles.Parse(reinterpret_cast<const char *>(bytes.data()), bytes.size());
        if (!profiles.HasParseError() && profiles.IsObject() && profiles.HasMember("profiles") &&
            profiles["profiles"].IsArray())
            for (const auto &profile : profiles["profiles"].GetArray())
            {
                if (!profile.IsObject() || !profile.HasMember("rpakVersion") || !profile["rpakVersion"].IsUint() ||
                    !profile.HasMember("assetType") || !profile["assetType"].IsString() ||
                    !profile.HasMember("assetVersion") || !profile["assetVersion"].IsUint() ||
                    !profile.HasMember("packagePriority") || !profile["packagePriority"].IsArray())
                    continue;
                const auto rpak_version = profile["rpakVersion"].GetUint();
                const auto asset_version = profile["assetVersion"].GetUint();
                const std::string_view asset_type = profile["assetType"].GetString();
                bool matches = false;
                for (const auto &package : packages)
                {
                    if (package.format != "rpak" || package.version != rpak_version)
                        continue;
                    matches = std::any_of(package.assets.begin(), package.assets.end(), [&](const Asset &asset) {
                        return asset.type == asset_type && asset.version == asset_version;
                    });
                    if (matches)
                        break;
                }
                if (matches)
                {
                    std::size_t rank = 0;
                    for (const auto &name : profile["packagePriority"].GetArray())
                        if (name.IsString())
                            provider_priority.try_emplace(lower(name.GetString()), rank++);
                    break;
                }
            }
    }
    // The index of the installed game is up to date before it is searched.
    if (options.cache_path.empty())
        (void)wait_installed_asset_index();
    AssetLocator locator(cache);
    try
    {
        locator.load();
    }
    catch (const std::exception &e)
    {
        result.errors.push_back(std::string("Rebuilding asset index: ") + e.what());
    }
    locator.index(packages);
    // Index declared core providers before general discovery, including on cold
    // caches. This prevents a bootstrap duplicate from winning merely because it
    // happened to be indexed before the preferred stock source.
    std::vector<std::pair<std::size_t, fs::path>> profile_paths;
    for (const auto &[directory_key, root] : directories)
        for (const auto &[name, rank] : provider_priority)
        {
            const auto path = root / path_utf8(name);
            std::error_code e;
            if (fs::is_regular_file(path, e) && !loaded_paths.contains(dependency_path_key(path)))
                profile_paths.push_back({rank, path});
        }
    std::sort(profile_paths.begin(), profile_paths.end(), [](const auto &a, const auto &b) {
        if (a.first != b.first)
            return a.first < b.first;
        return path_text(a.second) < path_text(b.second);
    });
    // Only the providers before the selected package's own priority are core
    // prerequisites. Remaining packages are discovered on demand below.
    std::size_t selected_rank = SIZE_MAX;
    for (const auto &package : packages)
    {
        auto rank = provider_priority.find(lower(path_text(package.path.filename())));
        if (rank != provider_priority.end())
            selected_rank = std::min(selected_rank, rank->second);
    }
    std::vector<fs::path> prerequisites;
    for (const auto &[rank, path] : profile_paths)
        if (rank < selected_rank)
            prerequisites.push_back(path);
    MEMORYSTATUSEX available{sizeof(available)};
    GlobalMemoryStatusEx(&available);
    // Memory-safety budget derived from free physical memory; no fixed ceiling.
    const std::uint64_t cache_limit = available.ullAvailPhys / 5;
    std::mutex cache_mutex;
    std::map<fs::path, Package> decoded;
    std::uint64_t cached_bytes = 0;
    std::map<fs::path, std::vector<std::uint64_t>> deferred;
    std::size_t deferred_ids = 0;
    auto remember = [&](Package &&package) {
        auto cost = std::uint64_t(package.storage ? package.storage->size() : 0) + package.assets.size() * 512ull;
        std::lock_guard lock(cache_mutex);
        if (cost <= cache_limit - cached_bytes)
        {
            auto path = package.path;
            if (decoded.try_emplace(path, std::move(package)).second)
                cached_bytes += cost;
        }
    };
    auto scan_batch = [&](const auto &paths, LocatorScanOptions config) {
        std::set<std::uint64_t> ids;
        std::set<std::string> names;
        for (const auto &need : needs)
            if (need.guid)
                ids.insert(need.guid);
            else
                names.insert(need.name);
        if (names.empty())
            config.defer_patch = [&](const fs::path &path, std::vector<std::uint64_t> &&table) {
                for (auto id : table)
                    if (ids.contains(id))
                        return false;
                std::lock_guard lock(cache_mutex);
                if (deferred.try_emplace(path, std::move(table)).second)
                    deferred_ids += deferred.at(path).size();
                return true;
            };
        config.retain = [&](Package &&package, std::uint64_t) {
            for (const auto &asset : package.assets)
            {
                if (!ids.contains(asset.guid) && (names.empty() || !names.contains(dependency_name_key(asset.name))))
                    continue;
                remember(std::move(package));
                break;
            }
        };
        return locator.scan(paths, config, {}, [&](const LocatorProgress &p) {
            if (options.command == "export" && (!p.current.empty() || !p.completed) &&
                (p.completed % 32 == 0 || p.completed == p.discovered))
                std::cerr << "Indexing dependencies " << p.completed << "/" << p.discovered << '\n';
        });
    };
    auto open_provider = [&](const LocatorIdentity &source) {
        if (auto it = decoded.find(source.package); it != decoded.end())
        {
            Package package = std::move(it->second);
            cached_bytes -=
                std::uint64_t(package.storage ? package.storage->size() : 0) + package.assets.size() * 512ull;
            decoded.erase(it);
            return package;
        }
        return source.format == "rpak" ? open_rpak(source.package) : open_vpk(source.package);
    };
    if (!prerequisites.empty())
    {
        LocatorScanOptions scan_options;
        scan_options.workers = (std::max)(1u, options.threads);
        scan_options.recursive = false;
        scan_options.max_packages = (std::max<std::size_t>)(1, prerequisites.size());
        const auto progress = scan_batch(prerequisites, scan_options);
        result.indexed += progress.indexed;
        result.reused += progress.reused;
        for (const auto &e : progress.errors)
            result.errors.push_back(e);
    }
    std::vector<fs::path> small_packages, large_packages;
    bool enumerated = false, scanned_small = false, scanned_large = false;
    std::map<fs::path, std::string> path_keys;
    auto canonical_key = [&](const fs::path &path) -> const std::string & {
        auto [it, inserted] = path_keys.try_emplace(path);
        if (inserted)
            it->second = dependency_path_key(path);
        return it->second;
    };
    // RPAK patch chains: family.rpak, family(01).rpak, ... are 1 provider. Opening the newest
    // member reconstructs the whole chain (newest wins), so every member maps to it.
    struct ChainFamily
    {
        std::string stem;
        std::vector<fs::path> members;
        LocatorIdentity newest;
    };
    std::map<std::string, ChainFamily> chain_families;
    auto family_stem = [](const fs::path &file, int *index) {
        auto stem = path_text(file.stem());
        int number = 0;
        if (stem.size() > 4 && stem.back() == ')')
        {
            auto open = stem.rfind('(');
            if (open != std::string::npos && open + 1 < stem.size() - 1)
            {
                // Parse the patch index without std::stoi, which throws on long digit runs.
                bool digits = true;
                int value = 0;
                for (auto i = open + 1; digits && i < stem.size() - 1; ++i)
                {
                    const auto ch = static_cast<unsigned char>(stem[i]);
                    digits = std::isdigit(ch) != 0 && value <= ((std::numeric_limits<int>::max)() - (ch - '0')) / 10;
                    if (digits)
                        value = value * 10 + (ch - '0');
                }
                if (digits)
                {
                    number = value;
                    stem.resize(open);
                }
            }
        }
        if (index)
            *index = number;
        return stem;
    };
    auto chain_family = [&](const LocatorIdentity &source) -> const ChainFamily * {
        if (source.format != "rpak")
            return nullptr;
        const auto stem = family_stem(source.package, nullptr);
        const auto key = canonical_key(source.package.parent_path()) + "|" + lower(stem);
        auto [it, inserted] = chain_families.try_emplace(key);
        if (inserted)
        {
            it->second.stem = stem;
            int best = -1;
            std::error_code ec;
            for (const auto &entry : fs::directory_iterator(source.package.parent_path(), ec))
            {
                if (!entry.is_regular_file(ec) || lower(path_text(entry.path().extension())) != ".rpak")
                    continue;
                int index = 0;
                if (lower(family_stem(entry.path(), &index)) != lower(stem))
                    continue;
                it->second.members.push_back(entry.path());
                if (index > best)
                {
                    best = index;
                    it->second.newest =
                        LocatorIdentity{entry.path(), "rpak", fs::file_size(entry.path(), ec),
                                        std::int64_t(fs::last_write_time(entry.path(), ec).time_since_epoch().count())};
                }
            }
            if (best < 0)
                it->second.newest = source;
        }
        return &it->second;
    };
    auto scan = [&](bool all) {
        if (!enumerated)
        {
            enumerated = true;
            std::set<std::string> seen;
            for (const auto &[key, root] : directories)
            {
                std::error_code error;
                fs::directory_iterator it(root, fs::directory_options::skip_permission_denied, error), end;
                for (; !error && it != end; it.increment(error))
                {
                    if (!it->is_regular_file(error))
                        continue;
                    const auto path = it->path();
                    auto extension = lower(path_text(path.extension()));
                    if (extension != ".rpak" &&
                        (extension != ".vpk" || !lower(path_text(path.stem())).ends_with("_dir")))
                        continue;
                    if (!seen.insert(dependency_path_key(path)).second ||
                        loaded_paths.contains(dependency_path_key(path)))
                        continue;
                    const auto size = it->file_size(error);
                    if (error)
                        continue;
                    (size <= 16ull * 1024 * 1024 ? small_packages : large_packages).push_back(path);
                }
                if (error)
                    result.errors.push_back(path_text(root) + ": " + error.message());
            }
            auto order = [](const fs::path &a, const fs::path &b) {
                return path_text(a) < path_text(b);
            };
            std::sort(small_packages.begin(), small_packages.end(), order);
            std::sort(large_packages.begin(), large_packages.end(), order);
        }
        auto &paths = all ? large_packages : small_packages;
        LocatorScanOptions scan_options;
        scan_options.workers = (std::max)(1u, options.threads);
        scan_options.recursive = false;
        scan_options.max_packages = (std::max<std::size_t>)(1, paths.size());
        MEMORYSTATUSEX memory{sizeof(memory)};
        if (GlobalMemoryStatusEx(&memory))
            scan_options.resident_budget = memory.ullAvailPhys / 4;
        if (!paths.empty())
        {
            const auto progress = scan_batch(paths, scan_options);
            result.indexed += progress.indexed;
            result.reused += progress.reused;
            for (const auto &e : progress.errors)
                result.errors.push_back(e);
        }
        if (all)
            scanned_large = true;
        else
            scanned_small = true;
    };
    std::uint64_t retained = 0;
    MEMORYSTATUSEX memory{sizeof(memory)};
    GlobalMemoryStatusEx(&memory);
    const auto load_budget = memory.ullAvailPhys / 4;
    // 2 extra rounds cover the small and large index scans. Saturate so an unlimited
    // package limit (SIZE_MAX) does not wrap to a single round.
    const std::size_t round_limit = options.dependency_package_limit > SIZE_MAX - 2
                                        ? SIZE_MAX
                                        : options.dependency_package_limit + 2;
    for (std::size_t round = 0; round < round_limit && !needs.empty(); ++round)
    {
        std::map<std::string, LocatedAsset> owners;
        bool unresolved = false;
        std::vector<std::pair<DependencyNeed, std::vector<LocatedAsset>>> ambiguous;
        std::vector<std::uint64_t> queries;
        for (const auto &need : needs)
            queries.push_back(need.guid);
        auto batch = locator.find_guids(queries);
        for (std::size_t i = 0; i < needs.size(); ++i)
        {
            const auto &need = needs[i];
            if (!need.guid)
                batch[i] = locator.find_name(need.name);
            auto &candidates = batch[i].candidates;
            for (auto &candidate : candidates)
                if (auto family = chain_family(candidate.source))
                    candidate.source = family->newest;
            {
                std::set<std::string> seen;
                std::erase_if(candidates, [&](const LocatedAsset &candidate) {
                    return !seen.insert(canonical_key(candidate.source.package)).second;
                });
            }
            std::erase_if(candidates, [&](const LocatedAsset &candidate) {
                const auto &path = candidate.source.package;
                return !directories.contains(canonical_key(path.parent_path())) ||
                       loaded_paths.contains(canonical_key(path)) || failed_paths.contains(canonical_key(path));
            });
            if (candidates.empty())
            {
                unresolved = true;
                continue;
            }
            if (candidates.size() > 1)
            {
                std::size_t best = SIZE_MAX;
                std::vector<LocatedAsset> preferred;
                for (const auto &candidate : candidates)
                {
                    auto rank = provider_priority.find(lower(path_text(candidate.source.package.filename())));
                    if (rank == provider_priority.end() && candidate.source.format == "rpak")
                        rank = provider_priority.find(lower(family_stem(candidate.source.package, nullptr) + ".rpak"));
                    if (rank == provider_priority.end())
                        continue;
                    if (rank->second < best)
                    {
                        best = rank->second;
                        preferred.clear();
                    }
                    if (rank->second == best)
                        preferred.push_back(candidate);
                }
                if (preferred.size() == 1)
                {
                    result.decisions.push_back((need.guid ? "0x" + hex64(need.guid) : need.name) + ": selected " +
                                               path_text(preferred.front().source.package) +
                                               " using matching source profile");
                    candidates = std::move(preferred);
                }
                else
                {
                    ambiguous.push_back({need, std::move(candidates)});
                    continue;
                }
            }
            owners.try_emplace(canonical_key(candidates.front().source.package), candidates.front());
        }
        // First load unique owners. They often satisfy apparent ambiguities too.
        if (owners.empty() && !ambiguous.empty())
        {
            // Invert the relationship: open each provider once for all its claims.
            std::map<fs::path, std::vector<std::size_t>> claims;
            std::map<fs::path, LocatorIdentity> sources;
            // What each candidate of a claim holds, or why it cannot be read.
            struct Held
            {
                std::string signature, problem;
            };
            std::vector<std::map<fs::path, Held>> held(ambiguous.size());
            for (std::size_t i = 0; i < ambiguous.size(); ++i)
            {
                auto &candidates = ambiguous[i].second;
                // The smallest package first. Of 1 package its newest patch: it holds what the base has and what replaced it.
                std::map<std::wstring, std::uintmax_t> smallest;
                for (const auto &candidate : candidates)
                {
                    const auto [size, first] = smallest.try_emplace(package_family(candidate.source.package), candidate.source.size);
                    if (!first)
                        size->second = (std::min)(size->second, std::uintmax_t(candidate.source.size));
                }
                std::ranges::sort(candidates, {}, [&](const LocatedAsset &candidate) {
                    unsigned long patch = 0;
                    auto family = package_family(candidate.source.package, &patch);
                    const auto size = smallest.at(family);
                    return std::tuple(size, std::move(family), -long(patch));
                });
                for (const auto &candidate : candidates)
                {
                    sources.emplace(candidate.source.package, candidate.source);
                    claims[candidate.source.package].push_back(i);
                }
                owners.try_emplace(canonical_key(candidates.front().source.package), candidates.front());
            }
            for (const auto &[path, indices] : claims)
            {
                const auto &source = sources.at(path);
                if (source.size > load_budget / 3)
                {
                    for (const auto i : indices)
                        held[i][path].problem = "it is too large to compare in the free memory";
                    continue;
                }
                NativeResourceLease lease(
                    NativeResourceRequest{(std::max)(1u, options.threads), source.size * 3 + 16 * 1024 * 1024});
                auto probe = open_provider(source);
                if (fs::file_size(path) != source.size ||
                    std::int64_t(fs::last_write_time(path).time_since_epoch().count()) != source.modified)
                    throw Error("Dependency index became stale during duplicate verification");
                std::map<std::uint64_t, const Asset *> ids;
                std::map<std::string, const Asset *> names;
                for (const auto &entry : probe.assets)
                {
                    if (!entry.part && !ids.emplace(entry.guid, &entry).second)
                        ids[entry.guid] = nullptr;
                    auto name = dependency_name_key(entry.name);
                    if (!names.emplace(name, &entry).second)
                        names[name] = nullptr;
                }
                if (options.command == "export")
                    std::cerr << "Checking " << indices.size() << " claims in " << path_text(path.filename()) << '\n';
                std::vector<Held> found_here(indices.size());
                parallel_for_budgeted(
                    indices.size(), [](std::size_t) { return 128ull << 20; }, load_budget,
                    [&](std::size_t j) {
                        try
                        {
                            const auto &need = ambiguous[indices[j]].first;
                            const Asset *asset = nullptr;
                            if (need.guid)
                            {
                                auto found = ids.find(need.guid);
                                if (found == ids.end())
                                    throw Error("Dependency index lists an asset missing from " + path_text(path));
                                asset = found->second;
                            }
                            else
                            {
                                auto found = names.find(need.name);
                                if (found == names.end())
                                    throw Error("Dependency index lists an asset missing from " + path_text(path));
                                asset = found->second;
                            }
                            if (!asset)
                                throw Error("Ambiguous duplicate dependency inside source package");
                            ExportResult native;
                            try
                            {
                                native = probe.format == "rpak" ? export_contextual_rpak(packages, probe, *asset, false)
                                                                : export_vpk(probe, *asset, false);
                            }
                            catch (const std::exception &e)
                            {
                                throw Error("Cannot establish equivalent automatic dependency candidates for " +
                                            (need.guid ? "0x" + hex64(need.guid) : need.name) + ": " + e.what());
                            }
                            std::map<std::string, std::string> files;
                            for (const auto &file : native.files)
                                if (!files.emplace(file.path, sha256_hex(file.bytes)).second)
                                    throw Error("Duplicate native output route during dependency verification");
                            if (files.empty())
                                throw Error("Dependency candidate produced no native files");
                            std::ostringstream signature;
                            signature << asset->type << ':' << asset->version << ':' << asset->name << ';';
                            for (const auto &[path, digest] : files)
                                signature << json_string(path) << ':' << digest << ';';
                            auto deps = asset->dependencies;
                            std::sort(deps.begin(), deps.end());
                            for (auto id : deps)
                                signature << hex64(id) << ';';
                            auto references = asset->dependency_names;
                            std::sort(references.begin(), references.end());
                            for (const auto &name : references)
                                signature << json_string(name) << ';';
                            found_here[j].signature = signature.str();
                        }
                        catch (const std::exception &e)
                        {
                            found_here[j].problem = e.what();
                        }
                    },
                    lease.workers());
                for (std::size_t j = 0; j < indices.size(); ++j)
                    held[indices[j]][path] = std::move(found_here[j]);
                if (owners.contains(dependency_path_key(path)))
                    remember(std::move(probe));
            }
            // The first candidate that can be read is taken. One that differs is named, and the export goes on.
            owners.clear();
            for (std::size_t i = 0; i < ambiguous.size(); ++i)
            {
                const auto &[need, candidates] = ambiguous[i];
                const auto label = need.guid ? "0x" + hex64(need.guid) : need.name;
                const auto taken = std::find_if(candidates.begin(), candidates.end(), [&](const LocatedAsset &candidate) {
                    return held[i][candidate.source.package].problem.empty();
                });
                const auto &chosen = taken == candidates.end() ? candidates.front() : *taken;
                const auto &reference = held[i][chosen.source.package];
                owners.try_emplace(canonical_key(chosen.source.package), chosen);
                for (const auto &candidate : candidates)
                {
                    const auto &other = held[i][candidate.source.package];
                    if (!other.problem.empty())
                        result.decisions.push_back(label + ": " + path_text(candidate.source.package) +
                                                   " was not compared: " + other.problem);
                    else if (other.signature != reference.signature)
                        result.decisions.push_back(label + ": taken from " + path_text(chosen.source.package) + ". " +
                                                   path_text(candidate.source.package) + " has different content");
                }
            }
        }
        if (unresolved && owners.empty())
        {
            if (!scanned_small)
            {
                scan(false);
                continue;
            }
            if (!scanned_large)
            {
                scan(true);
                continue;
            }
            break;
        }
        for (const auto &[key, owner] : owners)
        {
            if (result.loaded.size() >= options.dependency_package_limit)
                throw Error("Dependency package-count limit exceeded; export aborted before publication");
            try
            {
                auto header = read_range(owner.source.package, 0, std::min<std::uint64_t>(128, owner.source.size));
                const View view{header};
                std::uint64_t estimate = owner.source.size * 3 + 16 * 1024 * 1024;
                if (owner.source.format == "rpak" && view.size() >= 128 && view.u16(4) == 8)
                {
                    estimate = std::max(owner.source.size, view.u64(48)) * 3 + std::uint64_t(view.u32(88)) * 512 +
                               16 * 1024 * 1024;
                    if (view.u16(80))
                        if (auto family = chain_family(owner.source))
                        {
                            std::uint64_t total = 0;
                            std::error_code ec;
                            for (const auto &member : family->members)
                                total += fs::file_size(member, ec);
                            estimate =
                                std::max(estimate, total * 3 + std::uint64_t(view.u32(88)) * 512 + 16 * 1024 * 1024);
                        }
                }
                if (estimate > load_budget - retained)
                    throw Error("Automatic dependency load exceeds available memory budget");
                auto lease = std::make_unique<NativeResourceLease>(NativeResourceRequest{1, estimate});
                auto package = open_provider(owner.source);
                if (fs::file_size(owner.source.package) != owner.source.size ||
                    std::int64_t(fs::last_write_time(owner.source.package).time_since_epoch().count()) !=
                        owner.source.modified)
                    throw Error("Dependency package changed during loading");
                locator.index(std::span<const Package>(&package, 1));
                packages.push_back(std::move(package));
                loaded_paths.insert(key);
                retained += estimate;
                result.leases.push_back(std::move(lease));
                result.loaded.push_back(path_text(owner.source.package));
            }
            catch (const std::exception &error)
            {
                failed_paths.insert(key);
                result.errors.push_back(path_text(owner.source.package) + ": " + error.what());
            }
        }
        needs = export_dependency_frontier(packages, roots, options);
        // A newly loaded owner may reference a previously unrelated patch.
        // Reconsider those manifests before choosing any new provider.
        if (!deferred.empty() && !needs.empty())
        {
            std::set<std::uint64_t> ids;
            for (const auto &need : needs)
                ids.insert(need.guid);
            std::vector<fs::path> retry;
            for (auto it = deferred.begin(); it != deferred.end();)
            {
                const auto &table = it->second;
                if (ids.contains(0) ||
                    std::any_of(table.begin(), table.end(), [&](auto id) { return ids.contains(id); }))
                {
                    retry.push_back(it->first);
                    deferred_ids -= table.size();
                    it = deferred.erase(it);
                }
                else
                    ++it;
            }
            if (!retry.empty())
            {
                LocatorScanOptions config;
                config.workers = (std::max)(1u, options.threads);
                const auto progress = scan_batch(retry, config);
                result.indexed += progress.indexed;
                result.reused += progress.reused;
                for (const auto &error : progress.errors)
                    result.errors.push_back(error);
            }
        }
    }
    if (!result.loaded.empty())
        refresh_contextual_eligibility(packages);
    if (const auto unsaved = locator.persist(); !unsaved.empty())
        result.errors.push_back("Asset index could not be saved: " + unsaved);
    return result;
}

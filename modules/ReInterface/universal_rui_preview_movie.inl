// Movies of RUI movie jobs, decoded by the game's own bink2w64.dll the way the engine does it
// (S3 opens, registers the planes and advances).
bool movie_file(const fs::path &path)
{
    return lower(path_text(path.extension())) == ".bik" || lower(path_text(path.extension())) == ".bk2";
}

// The library's exports that the engine calls. TF|2 and S3 ship the same one.
struct MovieLibrary
{
    struct Plane
    {
        void *texels = nullptr;
        std::int32_t wanted = 0;
        std::uint32_t pitch = 0;
    };
    // Luma, red chroma, blue chroma and coverage of each frame the decoder keeps.
    struct Frames
    {
        std::uint32_t count = 0, lumaWidth = 0, lumaHeight = 0, chromaWidth = 0, chromaHeight = 0, current = 0;
        Plane planes[2][4]{};
    };
    static_assert(sizeof(Plane) == 16 && offsetof(Frames, planes) == 24 && sizeof(Frames) == 152);

    void *(*open)(const void *, std::uint64_t) = nullptr;
    void (*close)(void *) = nullptr;
    void (*info)(void *, Frames *) = nullptr;
    void (*use)(void *, Frames *) = nullptr;
    int (*decode)(void *) = nullptr;
    void (*next)(void *) = nullptr;
    int (*wait)(void *) = nullptr;
    void (*tracks)(std::uint32_t, const std::uint32_t *) = nullptr;
    const char *(*problem)() = nullptr;

    // Loaded once from the configured game or audio codec folder, and kept: movies can outlive any preview.
    static const MovieLibrary &shared()
    {
        static std::mutex guard;
        static std::optional<MovieLibrary> library;
        const std::lock_guard lock(guard);
        if (!library)
        {
            std::vector<fs::path> folders;
            if (const auto game = rsr::map::environment_game_folder(); !game.empty())
                folders.insert(folders.end(), {game, game / "bin" / "x64_retail"});
            if (const auto codec = audio_codec_path(); !codec.empty())
                folders.push_back(codec.parent_path());
            HMODULE module = nullptr;
            for (const auto &folder : folders)
            {
                std::error_code failed;
                const auto path = fs::absolute(folder / "bink2w64.dll", failed);
                if (!module && !failed && fs::is_regular_file(path, failed))
                    module = LoadLibraryExW(path.c_str(), nullptr,
                                            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
            }
            if (!module)
                throw Error("A movie needs bink2w64.dll from TF|2 or Apex. Choose the game folder in Settings.");
            MovieLibrary found;
            const auto bind = [&](auto &entry, const char *name) {
                entry = reinterpret_cast<std::remove_reference_t<decltype(entry)>>(GetProcAddress(module, name));
                if (!entry)
                    throw Error(std::string("bink2w64.dll has no ") + name);
            };
            bind(found.open, "BinkOpen");
            bind(found.close, "BinkClose");
            bind(found.info, "BinkGetFrameBuffersInfo");
            bind(found.use, "BinkRegisterFrameBuffers");
            bind(found.decode, "BinkDoFrame");
            bind(found.next, "BinkNextFrame");
            bind(found.wait, "BinkWait");
            bind(found.tracks, "BinkSetSoundTrack");
            bind(found.problem, "BinkGetError");
            library = found;
        }
        return *library;
    }
};

// 1 playing movie: its open file, decoder and 4 textures. It starts over after its last frame.
struct Movie
{
    std::array<GpuTexture, 4> planes; // coverage has no view when the movie has none

    Movie(ID3D11Device *device, const fs::path &path) : library(MovieLibrary::shared())
    {
        try
        {
            start(device, path);
        }
        catch (...)
        {
            stop();
            throw;
        }
    }
    Movie(const Movie &) = delete;
    Movie &operator=(const Movie &) = delete;
    ~Movie() { stop(); }

    // Uploads the frame that is due. Drawing thread only.
    void advance(ID3D11DeviceContext *context)
    {
        if (!fresh)
        {
            if (library.wait(movie))
                return;
            library.decode(movie);
        }
        fresh = false;
        if (frames.current < frames.count)
            for (unsigned i = 0; i < planes.size(); ++i)
                if (planes[i].view)
                {
                    Microsoft::WRL::ComPtr<ID3D11Resource> texture;
                    planes[i].view->GetResource(&texture);
                    const auto &plane = frames.planes[frames.current][i];
                    context->UpdateSubresource(texture.Get(), 0, nullptr, plane.texels, plane.pitch, 0);
                }
        library.next(movie);
    }

  private:
    const MovieLibrary &library;
    HANDLE file = INVALID_HANDLE_VALUE, mapping = nullptr;
    const void *bytes = nullptr;
    void *movie = nullptr;
    MovieLibrary::Frames frames;
    std::vector<std::vector<std::uint8_t>> texels;
    bool fresh = true; // the first frame is decoded while opening

    void start(ID3D11Device *device, const fs::path &path)
    {
        const auto name = path_text(path.filename());
        file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (file != INVALID_HANDLE_VALUE)
            mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
        if (mapping)
            bytes = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
        if (!bytes)
            throw Error("Cannot read " + name);
        // The engine's flags: from memory, coverage plane, chosen sound tracks (none here), frames owned by the caller.
        constexpr std::uint64_t flags = 0x4104400;
        {
            // The track choice is global until the next open.
            static std::mutex opening;
            const std::lock_guard lock(opening);
            library.tracks(0, nullptr);
            movie = library.open(bytes, flags);
        }
        if (!movie)
        {
            const char *reason = library.problem();
            throw Error(name + ": " + (reason && *reason ? reason : "not a Bink movie"));
        }
        std::uint32_t size[2];
        std::memcpy(size, movie, sizeof(size));
        library.info(movie, &frames);
        if (!frames.count || frames.count > std::size(frames.planes))
            throw Error(name + ": this bink2w64.dll keeps its frames in another layout");
        for (unsigned frame = 0; frame < frames.count; ++frame)
            for (unsigned i = 0; i < planes.size(); ++i)
            {
                auto &plane = frames.planes[frame][i];
                if (!plane.wanted)
                    continue;
                const bool chroma = i == 1 || i == 2;
                constexpr std::uint32_t alignment = 16; // of rows and of the first texel
                plane.pitch = ((chroma ? frames.chromaWidth : frames.lumaWidth) + alignment - 1) & ~(alignment - 1);
                auto &store = texels.emplace_back(
                    std::size_t(plane.pitch) * (chroma ? frames.chromaHeight : frames.lumaHeight) + alignment);
                const auto at = reinterpret_cast<std::uintptr_t>(store.data());
                plane.texels = store.data() + (alignment - at % alignment) % alignment;
            }
        library.use(movie, &frames);
        for (unsigned i = 0; i < planes.size(); ++i)
        {
            if (!frames.planes[0][i].wanted)
                continue;
            const unsigned shift = i == 1 || i == 2;
            const CD3D11_TEXTURE2D_DESC layout(DXGI_FORMAT_R8_UNORM, std::max(1u, size[0] >> shift),
                                               std::max(1u, size[1] >> shift), 1, 1);
            Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
            if (FAILED(device->CreateTexture2D(&layout, nullptr, &texture)) ||
                FAILED(device->CreateShaderResourceView(texture.Get(), nullptr, &planes[i].view)))
                throw Error(name + ": cannot create the movie's textures");
            planes[i].width = layout.Width;
            planes[i].height = layout.Height;
            planes[i].slices = 1;
            planes[i].format = layout.Format;
        }
        if (!planes[0].view || !planes[1].view || !planes[2].view)
            throw Error(name + ": the movie has no colour planes");
        library.decode(movie);
    }

    void stop()
    {
        if (movie)
            library.close(movie);
        if (bytes)
            UnmapViewOfFile(bytes);
        if (mapping)
            CloseHandle(mapping);
        if (file != INVALID_HANDLE_VALUE)
            CloseHandle(file);
        movie = nullptr;
        bytes = nullptr;
        mapping = nullptr;
        file = INVALID_HANDLE_VALUE;
    }
};

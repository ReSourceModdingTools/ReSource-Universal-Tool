// Headless test pages (reshader, redesign, material-balls gallery).
// Merge 2026-12-19 split (research/merge-20261219/SPEC.md). Owner: P9 designer preview and workspace core. Included by universal_shader_ui.inl in a fixed order.

/* ---------------------------------------------------------------- headless page renders (ui-kit-self-test) */
/* RSR_UI_KIT_PAGE=reshader: the RePort Shaders lane with the files named by RUT_CAPTURE_OPEN, or empty; variant 2 is
   the Uber buffer workspace.
   RSR_UI_KIT_PAGE=redesign: variants 0-3 are the material designer fixtures (material_designer_capture: 0 material,
   1 empty slots, 2 particle, 3 opaque), 4 the TF|2 convert flow in the RePort Materials lane. */
void shader_test_fixture(ShaderWorkspace &w)
{
    w.uberDoc.Parse(
        R"({"bytes":48,"fields":[{"name":"c_albedoTint","offset":0,"length":12,"value":"1, 0.86, 0.7",)"
        R"("editable":true},{"name":"c_emissiveTint","offset":12,"length":12,"value":"0, 0, 0","editable":true},)"
        R"({"name":"c_glossScale","offset":24,"length":4,"value":"0.85","editable":true},{"name":"c_specIntensity",)"
        R"("offset":28,"length":4,"value":"0.4","editable":true},{"name":"c_normalStrength","offset":32,"length":4,)"
        R"("value":"1.2","editable":true},{"name":"c_detailTiling","offset":36,"length":4,"value":"4",)"
        R"("editable":true},{"name":"c_alphaTestReference","offset":40,"length":4,"value":"0.5","editable":true},)"
        R"({"name":"c_useDetail","offset":44,"length":4,"value":"true","editable":true}]})");
    w.edits.SetObject();
    ++w.uberRev;
}
void shader_ui_test_page(int variant, int frame, bool design)
{
    auto &s = state();
    if (!s.loaded)
        load(s);
    auto &w = shader_workspace();
    /* reshader: the conversion workspace now lives in the RePort Shaders lane (variant 2 is Buffers); redesign:
       the material designer fixtures 0-3, variant 4 the TF|2 convert flow in the RePort Materials lane. */
    const bool convertMaterial = design && variant == 4;
    const int page = convertMaterial ? ReportMaterialsPage
                     : design        ? MaterialsPage
                     : variant == 2  ? BuffersPage
                                     : ReportShadersPage;
    s.page = page;
    s.tool = page == ReportShadersPage     ? catalog_tool_index(s, "shaders")
             : page == ReportMaterialsPage ? catalog_tool_index(s, "materials")
             : page == BuffersPage         ? catalog_tool_index(s, "material-buffer")
                                           : catalog_tool_index(s, "materials");
    if (frame == 0 && design && !convertMaterial)
        material_designer_capture(variant);
    else if (frame == 0)
    {
        w = ShaderWorkspace{};
        if (page == BuffersPage)
        {
            shader_load_batch(w, shader_home() / "example.json");
            shader_select_job(w, 0);
            shader_test_fixture(w);
        }
        else
            report_capture_open(s, page);
    }
    static double total = 0, worst = 0;
    const auto begin = std::chrono::steady_clock::now();
    if (convertMaterial)
        report_materials_lane(s);
    else if (design)
        material_designer_ui(s);
    else if (variant == 2)
        material_buffer_ui(s);
    else
        shader_converter_ui(s);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
    if (frame == 0)
    {
        total = worst = 0;
    }
    else if (frame >= 4)
    {
        total += ms;
        worst = std::max(worst, ms);
    }
    if (frame == 11)
        std::fprintf(stderr, "%s page variant %d: %.3f ms average, %.3f ms worst (frames 4 to 11)\n",
                     design ? "redesign" : "reshader", variant, total / 8, worst);
}
void reshader_ui_test_page(int variant, int frame)
{
    shader_ui_test_page(variant, frame, false);
}
void redesign_ui_test_page(int variant, int frame)
{
    shader_ui_test_page(variant, frame, true);
}
const bool shaderTestPagesRegistered = (ui::register_test_page("reshader", &reshader_ui_test_page),
                                        ui::register_test_page("redesign", &redesign_ui_test_page), true);

/* RSR_UI_KIT_PAGE=material-balls: renders the material preview gallery headless (shared GPU material preview on the
   render thread) to RSR_MATERIAL_GALLERY_PNG. RSR_MATERIAL_GALLERY_SETS lists texture-set folders separated by ';'.
   Roles come from the DDS formats: BC5 normal, sRGB colour albedo (second one specular), BC4 gloss then AO. */
/* GPU gallery: RSR_MATERIAL_GALLERY_RPAK lists packages separated by ';' (first holds the materials, the rest
   shared textures); RSR_MATERIAL_GALLERY_NAMES lists name fragments separated by ',' (first match each);
   RSR_MATERIAL_GALLERY_LIST writes every material name of the first package; RSR_MATERIAL_PREVIEW_PROOF=1 runs
   the hibernation proof after the gallery. Renders through the shared native material preview. */
std::string shader_env(const char *name)
{
    return rsr::env_setting_text(name);
}
std::vector<std::string> shader_split(const std::string &text, char sep)
{
    std::vector<std::string> out;
    size_t at = 0;
    while (at <= text.size())
    {
        auto end = text.find(sep, at);
        if (end == std::string::npos)
            end = text.size();
        if (end > at)
            out.push_back(text.substr(at, end - at));
        at = end + 1;
    }
    return out;
}
void material_gallery_gpu()
{
    using Microsoft::WRL::ComPtr;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    if (ui::thumbnails_device())
    {
        device = ui::thumbnails_device();
        context = ui::thumbnails_context();
    }
    else
    {
        try
        {
            auto gpu = create_map_hardware_device(D3D11_CREATE_DEVICE_BGRA_SUPPORT);
            device = gpu.device;
            context = gpu.context;
        }
        catch (const std::exception &e)
        {
            std::fprintf(stderr, "gallery: %s\n", e.what());
            return;
        }
    }
    std::vector<fs::path> packs;
    for (auto &p : shader_split(shader_env("RSR_MATERIAL_GALLERY_RPAK"), ';'))
        packs.push_back(path_utf8(p));
    const auto all = material_preview_list(packs.front());
    std::fprintf(stderr, "gallery: %zu materials in %s\n", all.size(), path_text(packs.front()).c_str());
    if (auto list = shader_env("RSR_MATERIAL_GALLERY_LIST"); !list.empty())
    {
        std::ofstream f(path_utf8(list));
        for (auto &[g, n] : all)
            f << n << "\n";
    }
    std::vector<std::pair<std::uint64_t, std::string>> picks;
    for (auto &frag : shader_split(shader_env("RSR_MATERIAL_GALLERY_NAMES"), ','))
    {
        for (auto &m : all)
            if (m.second.find(frag) != std::string::npos)
            {
                picks.push_back(m);
                break;
            }
    }
    const int envSide = std::atoi(shader_env("RSR_MATERIAL_GALLERY_SIDE").c_str());
    const unsigned side = envSide >= 64 ? unsigned(envSide) : 512u;
    const unsigned cols = 4, rows = unsigned((picks.size() * 2 + cols - 1) / cols);
    if (!rows)
        return;
    std::vector<std::uint8_t> sheet(size_t(side * cols) * side * rows * 4, 0);
    const auto begin = std::chrono::steady_clock::now();
    for (size_t i = 0; i < picks.size() * 2; ++i)
    {
        MaterialPreviewRequest r;
        r.packages = packs;
        r.guid = picks[i / 2].first;
        r.shape = i % 2 ? MaterialPreviewShape::Cube : MaterialPreviewShape::Sphere;
        r.side = side;
        const auto t0 = std::chrono::steady_clock::now();
        auto img = material_preview_render_now(r, device.Get(), context.Get());
        std::fprintf(stderr, "gallery %zu: %s [%s] %s %.0f ms\n", i, picks[i / 2].second.c_str(), img.family.c_str(),
                     img.error.empty() ? "ok" : img.error.c_str(),
                     std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        const unsigned cx = unsigned(i) % cols, cy = unsigned(i) / cols;
        for (unsigned y = 0; y < img.image.height && y < side; ++y)
            std::memcpy(&sheet[((size_t(cy * side + y)) * side * cols + cx * side) * 4],
                        &img.image.rgba[size_t(y) * img.image.width * 4], size_t(std::min(img.image.width, side)) * 4);
    }
    std::fprintf(stderr, "gallery: %zu renders at %u px in %.0f ms\n", picks.size() * 2, side,
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count());
    if (auto out = shader_env("RSR_MATERIAL_GALLERY_PNG"); !out.empty())
    {
        const auto png = encode_texture_png(side * cols, side * rows, sheet);
        std::ofstream f(path_utf8(out), std::ios::binary);
        f.write(reinterpret_cast<const char *>(png.data()), std::streamsize(png.size()));
    }
    // RSR_MATERIAL_GALLERY_MODELS: model name fragments (',') from the same packages, drawn with their own materials.
    if (auto frags = shader_split(shader_env("RSR_MATERIAL_GALLERY_MODELS"), ','); !frags.empty())
    {
        auto set = std::make_shared<std::vector<Package>>();
        for (auto &p : packs)
            set->push_back(open_rpak_mapped(p));
        std::vector<const Asset *> models;
        for (auto &frag : frags)
            for (auto &a : set->front().assets)
                if (a.type == "mdl_" && a.name.find(frag) != std::string::npos)
                {
                    models.push_back(&a);
                    break;
                }
        const unsigned mrows = unsigned((models.size() + cols - 1) / cols);
        std::vector<std::uint8_t> msheet(size_t(side * cols) * side * std::max(mrows, 1u) * 4, 0);
        for (size_t i = 0; i < models.size(); ++i)
        {
            MaterialPreviewRequest r;
            r.package_set = set;
            r.model_package = &set->front();
            r.model_asset = models[i];
            r.side = side;
            const auto t0 = std::chrono::steady_clock::now();
            auto img = material_preview_render_now(r, device.Get(), context.Get());
            std::fprintf(stderr, "gallery model %zu: %s %s %.0f ms\n", i, models[i]->name.c_str(),
                         img.error.empty() ? "ok" : img.error.c_str(),
                         std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
            const unsigned cx = unsigned(i) % cols, cy = unsigned(i) / cols;
            for (unsigned y = 0; y < img.image.height && y < side; ++y)
                std::memcpy(&msheet[((size_t(cy * side + y)) * side * cols + cx * side) * 4],
                            &img.image.rgba[size_t(y) * img.image.width * 4],
                            size_t(std::min(img.image.width, side)) * 4);
        }
        if (auto out = shader_env("RSR_MATERIAL_GALLERY_MODEL_PNG"); !out.empty() && mrows)
        {
            const auto png = encode_texture_png(side * cols, side * mrows, msheet);
            std::ofstream f(path_utf8(out), std::ios::binary);
            f.write(reinterpret_cast<const char *>(png.data()), std::streamsize(png.size()));
        }
        material_preview_hibernate();
    }
    if (const int cycles = std::atoi(shader_env("RSR_MATERIAL_PREVIEW_PROOF").c_str()); cycles > 0 && !picks.empty())
    {
        MaterialPreviewRequest r;
        r.packages = packs;
        r.guid = picks.front().first;
        r.side = 256;
        try
        {
            for (int c = 0; c < cycles; ++c)
                std::fprintf(stderr, "%s", material_preview_hibernation_proof(device.Get(), context.Get(), r).c_str());
        }
        catch (const std::exception &e)
        {
            std::fprintf(stderr, "%s\nmaterial-preview hibernation proof: FAIL\n", e.what());
        }
    }
    if (const int bench = std::atoi(shader_env("RSR_MATERIAL_PREVIEW_BENCH").c_str()); bench > 0)
    {
        try
        {
            std::fprintf(stderr, "%s",
                         material_preview_benchmark(device.Get(), context.Get(), packs, unsigned(bench)).c_str());
        }
        catch (const std::exception &e)
        {
            std::fprintf(stderr, "bench failed: %s\n", e.what());
        }
    }
    material_preview_hibernate();
}
void material_gallery_test_page(int variant, int frame)
{
    (void)variant;
    if (frame != 0)
        return;
    if (!shader_env("RSR_MATERIAL_GALLERY_RPAK").empty())
    {
        material_gallery_gpu();
        return;
    }
    char *sets = nullptr;
    char *out = nullptr;
    if (const char *v = rsr::env_setting("RSR_MATERIAL_GALLERY_SETS"))
        sets = _strdup(v);
    if (const char *v = rsr::env_setting("RSR_MATERIAL_GALLERY_PNG"))
        out = _strdup(v);
    std::vector<ShaderMaterialPreview> items;
    std::vector<std::string> names;
    if (sets)
    {
        std::string list = sets;
        std::free(sets);
        size_t at = 0;
        while (at <= list.size())
        {
            auto end = list.find(';', at);
            if (end == std::string::npos)
                end = list.size();
            const auto dir = list.substr(at, end - at);
            at = end + 1;
            if (dir.empty())
                continue;
            ShaderMaterialPreview mp;
            std::error_code ec;
            std::vector<fs::path> files;
            for (auto &e : fs::directory_iterator(path_utf8(dir), ec))
                if (lower(path_text(e.path().extension())) == ".dds")
                    files.push_back(e.path());
            std::sort(files.begin(), files.end());
            for (auto &f : files)
            {
                try
                {
                    ui::ThumbSource src;
                    src.file = f;
                    const auto info = ui::texture_source_info(src);
                    const auto file = path_text(f, false);
                    std::fprintf(stderr, "gallery %s: %s %ux%u srgb=%d\n", file.c_str(), info.format.c_str(),
                                 info.width, info.height, int(info.srgb));
                    if (info.format.find("BC5") != std::string::npos)
                    {
                        if (mp.normal.empty())
                            mp.normal = file;
                    }
                    else if (info.format.find("BC4") != std::string::npos)
                    {
                        if (mp.gloss.empty())
                            mp.gloss = file;
                        else if (mp.ao.empty())
                            mp.ao = file;
                    }
                    else if (mp.albedo.empty())
                        mp.albedo = file;
                    else if (mp.spec.empty())
                        mp.spec = file;
                }
                catch (const std::exception &e)
                {
                    std::fprintf(stderr, "gallery skip %s\n", e.what());
                }
            }
            items.push_back(mp);
            names.push_back(dir);
            auto cube = mp;
            cube.shape = 1;
            items.push_back(cube);
            names.push_back(dir + " cube");
        }
    }
    {
        ShaderMaterialPreview clay;
        items.push_back(clay);
        names.push_back("missing textures");
        ShaderMaterialPreview tinted;
        tinted.tint[0] = 1.f;
        tinted.tint[1] = .55f;
        tinted.tint[2] = .3f;
        tinted.gloss_scale = 1.4f;
        items.push_back(tinted);
        names.push_back("uber tint only");
    }
    const unsigned side = 448, cols = std::min<unsigned>(4, unsigned(items.size())),
                   rows = (unsigned(items.size()) + cols - 1) / cols;
    std::vector<std::uint8_t> sheet(size_t(side * cols) * side * rows * 4, 0);
    const auto begin = std::chrono::steady_clock::now();
    // GPU studio render on this (render) thread; thumbnail workers would wait on the render thread. GPU failures are
    // reported, never replaced.
    for (size_t i = 0; i < items.size(); ++i)
    {
        ui::RgbaImage img;
        const auto &mp = items[i];
        try
        {
            auto r = material_preview_render_now(shader_gpu_request(mp, side));
            if (r.cancelled)
            {
                std::fprintf(stderr, "gallery item %zu skipped (GPU render cancelled: %s)\n", i, r.error.c_str());
                continue;
            }
            if (!r.error.empty() || r.image.rgba.empty())
            {
                std::fprintf(stderr, "gallery item %zu: GPU render failed (%s)\n", i,
                             r.error.empty() ? "empty image" : r.error.c_str());
                continue;
            }
            else
                img = std::move(r.image);
        }
        catch (const std::exception &e)
        {
            std::fprintf(stderr, "gallery render failed: %s\n", e.what());
            continue;
        }
        const unsigned cx = unsigned(i) % cols, cy = unsigned(i) / cols;
        for (unsigned y = 0; y < img.height && y < side; ++y)
            std::memcpy(&sheet[((size_t(cy * side + y)) * side * cols + cx * side) * 4],
                        &img.rgba[size_t(y) * img.width * 4], size_t(std::min(img.width, side)) * 4);
        std::fprintf(stderr, "gallery item %zu: %s\n", i, names[i].c_str());
    }
    std::fprintf(stderr, "gallery: %zu materials at %u px in %.0f ms (GPU, render thread)\n", items.size(), side,
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count());
    if (out)
    {
        const auto png = encode_texture_png(side * cols, side * rows, sheet);
        std::ofstream f(path_utf8(out), std::ios::binary);
        f.write(reinterpret_cast<const char *>(png.data()), std::streamsize(png.size()));
        std::free(out);
    }
}
const bool materialGalleryRegistered = (ui::register_test_page("material-balls", &material_gallery_test_page), true);

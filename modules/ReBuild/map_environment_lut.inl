// Static global entity state observed in ResourceTF2MenuLighting/maps/*_env.ent.
// No guessed distance curve, scripted fades or fourth-slot priority. An exclusive correction scales the others by
// 1 - its weight; the order among several exclusive ones is not known.
struct EnvironmentLuts
{
    struct Entry
    {
        std::filesystem::path path; // file to load; empty when edited colors start from the neutral table
        float weight{};
        bool exclusive{};
        std::optional<color_lut::Grade> grade{};
        bool same_table(const Entry &o) const { return path == o.path && grade == o.grade; }
    };
    std::array<Entry, 3> entries{};
    unsigned count{};
    std::string warning;

    void collect(const Entity &e)
    {
        namespace fs = std::filesystem;
        auto value = [&](const char *key, double fallback) {
            double n{};
            auto raw = e.property(key);
            return raw.empty() ? fallback : environment_lights::parse(raw, {&n}) ? n : -2.;
        };
        if (value("StartDisabled", 0) == 1 || value("enabled", 1) == 0)
            return;
        const double weight = value("maxweight", 0);
        const double exclusive = value("exclusive", 0);
        if ((exclusive != 0 && exclusive != 1) || value("minfalloff", 0) != -1 || value("maxfalloff", 0) != -1 ||
            value("StartDisabled", 0) != 0 || value("enabled", 1) != 1 || weight < 0 || weight > 1 ||
            e.property("maxweight").empty())
        {
            warning = "Only static global corrections with explicit weight are previewed.";
            return;
        }
        if (weight == 0)
            return;
        if (count == entries.size())
        {
            warning = "Only three HDR corrections can be previewed.";
            return;
        }
        if (exclusive == 1 && std::any_of(entries.begin(), entries.begin() + count,
                                          [](const Entry &entry) { return entry.exclusive; }))
        {
            warning = "Only one exclusive correction can be previewed.";
            return;
        }
        Entry entry{{}, float(weight), exclusive == 1};
        try
        {
            auto name = color_lut::route(e.property("filename"));
            if (!color_lut::is_hdr(name))
                throw Error("Only .raw_hdr corrections are previewed.");
            if (color_lut::graded(e))
            {
                entry.grade = color_lut::read_grade(e);
                name = e.property(color_lut::base_key);
                if (!name.empty())
                    name = color_lut::route(name);
            }
            if (!name.empty())
            {
                const auto root = map::environment_game_folder();
                if (root.empty())
                    throw Error("Set the game folder to preview HDR corrections.");
                entry.path = color_lut::find_loose(root, name);
                if (entry.path.empty())
                    throw Error(name + " is not in the game folder or an installed mod.");
            }
        }
        catch (const std::exception &error)
        {
            warning = error.what();
            return;
        }
        entries[count++] = std::move(entry);
    }
};

struct EnvironmentLutGpu
{
    struct Slot
    {
        std::optional<EnvironmentLuts::Entry> loaded;
        ComPtr<ID3D11ShaderResourceView> view;
        void load(ID3D11Device *device, const EnvironmentLuts::Entry &entry)
        {
            if (loaded && loaded->same_table(entry))
                return;
            view.Reset();
            loaded = entry;
            // The engine checks the length and uploads from +4,
            // 33 cubed DXGI format 24, pitch 0x84 and slice pitch 0x1104.
            Bytes bytes;
            try
            {
                bytes = entry.path.empty() ? color_lut::neutral()
                                           : color_lut::to_hdr(read_file(entry.path), path_text(entry.path.extension()));
                if (entry.grade)
                    bytes = color_lut::bake(bytes, *entry.grade);
            }
            catch (const std::exception &)
            {
                return; // bind reports the empty view
            }
            D3D11_TEXTURE3D_DESC desc{};
            desc.Width = desc.Height = desc.Depth = color_lut::hdr_size;
            desc.MipLevels = 1;
            desc.Format = DXGI_FORMAT_R10G10B10A2_UNORM;
            desc.Usage = D3D11_USAGE_IMMUTABLE;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA data{bytes.data() + color_lut::hdr_header, 132, 4356};
            ComPtr<ID3D11Texture3D> tex;
            if (SUCCEEDED(device->CreateTexture3D(&desc, &data, &tex)))
                device->CreateShaderResourceView(tex.Get(), nullptr, &view);
        }
    };
    std::array<Slot, 3> slots;
    bool failed{};
    void bind(ID3D11Device *device, ID3D11DeviceContext *context, const EnvironmentLuts &luts, float *weights)
    {
        ID3D11ShaderResourceView *views[3]{};
        float sum = 0, others = 1;
        for (unsigned i = 0; i < luts.count; ++i)
            if (luts.entries[i].exclusive)
                others = 1 - luts.entries[i].weight;
        failed = false;
        for (unsigned i = 0; i < luts.count; ++i)
        {
            const auto &entry = luts.entries[i];
            slots[i].load(device, entry);
            views[i] = slots[i].view.Get();
            if (!views[i])
            {
                failed = true;
                continue;
            }
            weights[i] = entry.exclusive ? entry.weight : entry.weight * others;
            sum += weights[i];
        }
        // Color correction upload.
        if (sum > 1)
            for (unsigned i = 0; i < 3; ++i)
                weights[i] /= sum;
        context->PSSetShaderResources(2, 3, views);
    }
};

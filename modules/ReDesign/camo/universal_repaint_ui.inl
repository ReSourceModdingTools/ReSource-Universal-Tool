namespace repaint
{
using systems::gap;
using systems::heading;
using systems::pane;
using systems::secondary_text;
using systems::text;
using ui::Icon;
constexpr const char *ops[] = {"palette", "model", "material"};
constexpr const char *titles[] = {"Create palette", "Apply to model", "Build material"};
constexpr const char *verbs[] = {"Build palette", "Apply to model", "Build material"};
constexpr const char *tool = "source-customization";
constexpr const char *prefix = "source-customization/";
struct Workspace
{
    int tab = 0, selected = 0, mesh = 0, light = 0, orbit = 0;
    bool command = false, sample = false;
    bool openAdvanced = false; // asked for by a tutorial step
    bool busy = false; // preview, model or layer thumbnails still loading this frame (--ui-capture waits on it)
    std::map<std::string, std::string> suggestions;
    std::string package, profileError, profileKey;
    std::string paletteReport, reportKey;
    int reportedLayers = 0;
    unsigned width = 0, height = 0, mips = 0, format = 0;
    float zoom = 1;
    ui::ThumbKey rendered = 0, modelKey = 0;
    std::shared_ptr<const ModelPreview> model;
    std::future<std::shared_ptr<const ModelPreview>> pending;
    std::string modelError;
    GpuTexture texture;
    std::string previewError;
    struct Layer
    {
        ui::ThumbKey key = 0;
        std::atomic<bool> ready = false;
        std::shared_ptr<ui::RgbaImage> pixels;
        std::string error;
    };
    std::shared_ptr<Layer> layer;
} w;

std::string pathKey(int tab, const char *k)
{
    return std::string(prefix) + ops[tab] + "/" + k;
}
std::string &fieldValue(State &s, int tab, const char *k)
{
    return s.values[pathKey(tab, k)];
}
fs::path absolutePath(const std::string &p)
{
    return root() / path_utf8(p);
}
std::string filename(const std::string &p)
{
    return path_text(path_utf8(p).filename(), false);
}
std::string padded(int i)
{
    return (i < 10 ? "0" : "") + std::to_string(i);
}
int number(const std::string &v)
{
    if (v.empty() || v.size() > 9 || v.find_first_not_of("0123456789") != std::string::npos)
        return -1;
    return std::atoi(v.c_str());
}
void suggest(State &s, int n, const char *key, const std::string &next)
{
    auto path = pathKey(n, key);
    auto &current = s.values[path];
    if (current == w.suggestions[path])
        current = w.suggestions[path] = next;
}
void selectLayer(State &s, int i);
void setTab(int i);
/* --ui-capture real content (shared env contract). RUT_CAPTURE_OPEN=<path>[;<path>...] fills the fields the GUI's
   own pickers fill: DDS files are the palette sources (Add DDS files), an RPAK is the preview package (Advanced), an
   RMDL is the model (Apply to model), a JSON is the material metadata (Build material; the model's GUID map when a
   model is open). RUT_CAPTURE_SELECT selects the first palette layer whose file name contains the text, like a tile
   click; with a package and no metadata it fills the source GUID of the package's first material whose name contains
   it, like typing that GUID. The tab follows the inputs: model, else material, else palette. Returns false when
   neither variable is set (the fixture below is used). */
bool captureReal(State &s)
{
    const auto open = rsr::env_setting_text("RUT_CAPTURE_OPEN");
    const auto select = lower(rsr::env_setting_text("RUT_CAPTURE_SELECT"));
    if (open.empty() && select.empty())
        return false;
    w.sample = false;
    std::string sources, model, metadata;
    for (std::size_t at = 0; at <= open.size();)
    {
        auto end = open.find(';', at);
        if (end == std::string::npos)
            end = open.size();
        const auto path = open.substr(at, end - at);
        at = end + 1;
        if (path.empty())
            continue;
        const auto ext = lower(path_text(path_utf8(path).extension(), false));
        if (ext == ".dds")
            sources += (sources.empty() ? "" : "\n") + path;
        else if (ext == ".rpak" && w.package.empty())
            w.package = path;
        else if (ext == ".rmdl" && model.empty())
            model = path;
        else if (ext == ".json" && metadata.empty())
            metadata = path;
        else
            s.error = "RePaint does not open " + filename(path);
    }
    if (!sources.empty())
        fieldValue(s, 0, "source") = sources;
    if (!model.empty())
    {
        fieldValue(s, 1, "source") = model;
        if (!metadata.empty())
            fieldValue(s, 1, "metadata") = metadata;
    }
    else if (!metadata.empty())
        fieldValue(s, 2, "metadata") = metadata;
    std::string guid;
    if (!select.empty() && model.empty() && metadata.empty() && !w.package.empty())
        try
        {
            const auto pkg = open_rpak_mapped(absolutePath(w.package));
            for (const auto &a : pkg.assets)
                if (a.type == "matl" && lower(a.name).find(select) != std::string::npos)
                {
                    char text[24];
                    std::snprintf(text, sizeof(text), "0x%016llX", static_cast<unsigned long long>(a.guid));
                    guid = text;
                    break;
                }
            if (guid.empty())
                s.error = "No material in " + filename(w.package) + " matches " + select;
        }
        catch (const std::exception &e)
        {
            s.error = e.what();
        }
    if (!guid.empty())
        fieldValue(s, 2, "source_guid") = guid;
    setTab(!model.empty() ? 1 : !metadata.empty() || !guid.empty() ? 2 : 0);
    if (w.tab)
        w.mesh = 2; // Model / Source: the native game shader view
    const auto paths = system_lines(fieldValue(s, 0, "source"));
    int layer = 0;
    if (!select.empty())
        for (int i = 0; i < int(paths.size()); ++i)
            if (lower(filename(paths[i])).find(select) != std::string::npos)
            {
                layer = i;
                break;
            }
    if (!paths.empty())
        selectLayer(s, layer);
    return true;
}
// --ui-capture: true while the preview, model or layer thumbnails are still loading.
bool loading()
{
    return w.busy || w.pending.valid();
}
void sample(State &s)
{
    if (captureReal(s))
        return;
    w.tab = 2;
    w.selected = 2;
    w.sample = true;
    fieldValue(s, 0, "source") = "Default.dds\nTundra.dds\nEmber.dds\nWoodland.dds\nMarine.dds";
    fieldValue(s, 0, "output") = "build/field.dds";
    fieldValue(s, 1, "source") = "pilot_helmet.rmdl";
    fieldValue(s, 1, "layers") = "5";
    fieldValue(s, 1, "metadata") = "materials_by_guid.json";
    fieldValue(s, 1, "output") = "build/pilot_helmet.rmdl";
    fieldValue(s, 2, "metadata") = "pilot_helmet.json";
    fieldValue(s, 2, "layer") = "2";
    fieldValue(s, 2, "uber") = "pilot_helmet.uber";
    fieldValue(s, 2, "shader") = "camo_patched.json";
    fieldValue(s, 2, "palette_guid") = "0x7d36be412ac6e890";
    fieldValue(s, 2, "source_guid") = "0xe918ac74bfaef852";
    suggest(s, 2, "output", "build/layer_002_skn.json");
}
std::shared_ptr<ui::RgbaImage> sampleLayer(int index)
{
    static const unsigned colors[][4] = {{0x1d2126, 0x333a42, 0x586066, 0x74797d},
                                         {0x2f3d4b, 0x728899, 0xb2bec3, 0xdee0da},
                                         {0x191e25, 0x444c53, 0xd7521b, 0xdfcfab},
                                         {0x1a251d, 0x455536, 0x7f854d, 0xbca979},
                                         {0x152437, 0x2a4e6f, 0x4885a6, 0xaac7d0}};
    auto img = std::make_shared<ui::RgbaImage>();
    img->width = img->height = 1024;
    img->rgba.resize(1024 * 1024 * 4);
    auto hash = [](unsigned x, unsigned y) {
        unsigned a = x * 1597334677u ^ y * 3812015801u;
        a = (a ^ (a >> 16)) * 0x45d9f3bu;
        return float(a ^ (a >> 16)) / 4294967296.f;
    };
    auto noise = [&](float x, float y) {
        unsigned a = unsigned(x), b = unsigned(y);
        x -= a;
        y -= b;
        return (hash(a, b) * (1 - x) + hash(a + 1, b) * x) * (1 - y) +
               (hash(a, b + 1) * (1 - x) + hash(a + 1, b + 1) * x) * y;
    };
    for (unsigned y = 0; y < 1024; ++y)
        for (unsigned x = 0; x < 1024; ++x)
        {
            float u = std::floor((x + .32f * y) / 8) / 30 + index * 13 + 1.6f,
                  v = std::floor((y + 1024 - .32f * x) / 8) / 30;
            float f = noise(u * 3, v * 4) * .52f + noise(u * 7, v * 8) * .26f + noise(u * 16, v * 18) * .15f +
                      noise(u * 30, v * 30) * .07f;
            auto c = colors[index % 5][f < .423f ? 0 : f < .518f ? 1 : f < .602f ? 2 : 3];
            auto p = &img->rgba[(y * 1024 + x) * 4];
            for (int j = 0; j < 3; ++j)
                p[j] = std::uint8_t(((c >> (16 - j * 8)) & 255) + (hash(x, y) - .5f) * 19);
            p[3] = 255;
        }
    return img;
}
void checkProfile(const std::vector<std::string> &paths)
{
    if (w.sample)
    {
        w.width = w.height = 2048;
        w.format = 98;
        w.mips = 12;
        return;
    }
    std::string key;
    for (auto &p : paths)
        key += std::to_string(ui::thumb_key_file(absolutePath(p))) + ";";
    if (key == w.profileKey)
        return;
    w.profileKey = key;
    w.width = 0;
    w.profileError.clear();
    std::vector<uint64_t> first;
    for (auto &name : paths)
    {
        auto path = absolutePath(name);
        std::ifstream in(path, std::ios::binary);
        uint32_t h[37]{};
        if (!in.read(reinterpret_cast<char *>(h), sizeof h) || h[0] != 0x20534444 || h[1] != 124 ||
            h[21] != 0x30315844 || h[33] != 3 || (h[34] & 4) || h[35] != 1 || !h[3] || !h[4])
        {
            w.profileError = "Expected one DX10 2D texture in " + filename(name);
            break;
        }
        std::error_code ec;
        auto bytes = fs::file_size(path, ec);
        std::vector<uint64_t> info = {h[4], h[3], h[7], h[32], h[36], bytes};
        if (ec || bytes <= sizeof h || (!first.empty() && info != first))
        {
            w.profileError = "Texture profile mismatch in " + filename(name);
            break;
        }
        first = info;
        w.width = h[4];
        w.height = h[3];
        w.mips = h[7];
        w.format = h[32];
    }
}
void detect(State &s, int n, const std::vector<std::string> &sources)
{
    auto get = [&](const char *k) {
        return fieldValue(s, n, k);
    };
    if (n == 0)
    {
        checkProfile(sources);
        if (!sources.empty())
            suggest(s, n, "output", path_text(path_utf8(sources.front()).replace_extension(".palette.dds"), false));
        return;
    }
    if (w.sample)
        return;
    if (n == 1)
    {
        auto report = w.paletteReport;
        auto palette = fieldValue(s, 0, "output");
        if (report.empty() && !palette.empty())
            report = palette + ".json";
        auto key = report.empty() ? std::string{} : std::to_string(ui::thumb_key_file(absolutePath(report)));
        if (w.reportKey != key)
        {
            w.reportKey = key;
            w.reportedLayers = 0;
            try
            {
                J data;
                if (!report.empty())
                    data.Parse(read(absolutePath(report)).c_str());
                if (data.IsObject() && data.HasMember("layers") && data["layers"].IsArray())
                    w.reportedLayers = int(data["layers"].Size());
            }
            catch (const std::exception &)
            {
            }
        }
        int layers = w.reportedLayers ? w.reportedLayers : int(sources.size());
        suggest(s, n, "layers", layers > 0 ? std::to_string(layers) : "");
        if (!get("source").empty())
        {
            auto src = path_utf8(get("source"));
            suggest(s, n, "output", path_text(fs::path(src).replace_extension(".camo.rmdl"), false));
            auto map = src.parent_path() / "materials_by_guid.json";
            std::error_code ec;
            suggest(s, n, "metadata", fs::is_regular_file(root() / map, ec) ? path_text(map, false) : "");
        }
        return;
    }
    auto meta = path_utf8(get("metadata"));
    if (meta.empty())
    {
        for (auto key : {"uber", "shader", "source_guid", "palette_guid", "output"})
            suggest(s, n, key, "");
        return;
    }
    auto sibling = [&](const char *key, fs::path path) {
        std::error_code ec;
        suggest(s, n, key, fs::is_regular_file(root() / path, ec) ? path_text(path, false) : "");
    };
    sibling("uber", fs::path(meta).replace_extension(".uber"));
    sibling("shader", meta.parent_path() / "camo_patched.json");
    static std::string last;
    static J doc;
    auto stamp = std::to_string(ui::thumb_key_file(root() / meta));
    if (stamp != last)
    {
        last = stamp;
        doc.SetNull();
        try
        {
            doc.Parse(read(root() / meta).c_str());
        }
        catch (const std::exception &)
        {
        }
    }
    auto prop = [&](const char *key) {
        return doc.IsObject() && doc.HasMember(key) && doc[key].IsUint64() ? json(doc[key]) : str(doc, key);
    };
    suggest(s, n, "source_guid", prop("sourceGuid").empty() ? prop("guid") : prop("sourceGuid"));
    suggest(s, n, "palette_guid", prop("paletteGuid"));
    int layer = number(get("layer"));
    auto type = prop("shaderType");
    if (layer >= 0 && layer < 255 &&
        type.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") == std::string::npos)
    {
        std::string name =
            "layer_" + std::to_string(1000 + layer).substr(1) + (type.empty() ? "" : "_" + type) + ".json";
        suggest(s, n, "output", path_text(meta.parent_path() / "camo" / name, false));
    }
}

bool button(const char *label, Icon icon, float width, float height, bool selected = false, bool primary = false)
{
    const auto &t = ui::tok();
    float z = ui::met().scale;
    auto p = ImGui::GetCursorScreenPos();
    auto d = ImGui::GetWindowDrawList();
    bool click = ImGui::InvisibleButton(label, {width, height});
    bool hover = ImGui::IsItemHovered();
    ImVec2 end{p.x + width, p.y + height};
    if (primary || selected || hover)
        d->AddRectFilled(p, end, primary ? t.accent : hover ? t.hover : t.accent_soft, primary ? 5 * z : 0);
    if (selected)
        d->AddRectFilled({p.x, end.y - 2 * z}, end, t.accent);
    auto color = primary ? t.on_accent : selected || hover ? t.text : t.dim;
    auto size = ImGui::CalcTextSize(label);
    float offset = icon == Icon::None ? 0 : 27 * z;
    float x = p.x + (width - size.x - offset) * .5f;
    if (offset)
        ui::draw_icon(d, icon, {x + 9 * z, p.y + height * .5f}, 18 * z, color);
    d->AddText({x + offset, p.y + (height - size.y) * .5f}, color, label);
    return click;
}
void input(const char *id, std::string &value, bool file = true, bool save = false, float height = 39)
{
    float z = ui::met().scale;
    auto &t = ui::tok();
    ImGui::PushID(id);
    auto p = ImGui::GetCursorScreenPos();
    float width = ImGui::GetContentRegionAvail().x;
    ImVec2 end{p.x + width, p.y + height * z};
    auto d = ImGui::GetWindowDrawList();
    d->AddRectFilled(p, end, t.bg, 5 * z);
    d->AddRect(p, end, t.line, 5 * z);
    ui::push_font_mono();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {10 * z, (height * z - ImGui::GetFontSize()) * .5f});
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0, 0, 0, 0));
    ImGui::SetNextItemWidth(width - (file ? 38 * z : 0));
    ImGui::InputText("##value", &value);
    RSR_TUT_STRING_N("repaint.field.", id, &value);
    tip(value.c_str());
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    ui::pop_font();
    if (file)
    {
        ImGui::SameLine(0, 0);
        const bool browse = ImGui::InvisibleButton("browse", {38 * z, height * z});
        RSR_TUT_TARGET_N("repaint.browse.", id);
        if (browse)
        {
            auto chosen = pick(false, save);
            if (!chosen.empty())
                value = chosen;
        }
        ui::draw_icon(d, Icon::Folder, {end.x - 19 * z, p.y + height * z * .5f}, 18 * z,
                      ImGui::IsItemHovered() ? t.accent : t.dim);
    }
    ImGui::PopID();
}
void step(int i, const char *name, const char *status, bool good)
{
    float z = ui::met().scale;
    auto &t = ui::tok();
    auto d = ImGui::GetWindowDrawList();
    auto p = ImGui::GetCursorScreenPos();
    ImVec2 c{p.x + 13 * z, p.y + 13 * z};
    d->AddCircleFilled(c, 12 * z, t.accent_soft);
    d->AddCircle(c, 12 * z, t.accent);
    ui::push_font_mono();
    auto n = std::to_string(i);
    auto size = ImGui::CalcTextSize(n.c_str());
    d->AddText({c.x - size.x / 2, c.y - size.y / 2}, t.text, n.c_str());
    ui::pop_font();
    ui::push_font_semibold();
    d->AddText({p.x + 36 * z, c.y - ImGui::GetFontSize() / 2}, t.text, name);
    ui::pop_font();
    ui::push_font_small();
    auto label = good ? status : "Needs input";
    float x = p.x + ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(label).x;
    if (good)
        ui::draw_icon(d, Icon::Check, {x - 15 * z, c.y}, 17 * z, t.ok);
    d->AddText({x, c.y - ImGui::GetFontSize() / 2}, good ? t.ok : t.accent, label);
    ui::pop_font();
    const ImVec2 corner{p.x + ImGui::GetContentRegionAvail().x, p.y + 26 * z};
    RSR_TUT_TARGET_RECT_N("repaint.step.", n, p, corner);
    gap(34);
}
void sourcesList(std::string &raw, std::vector<std::string> paths)
{
    float z = ui::met().scale;
    bool changed = false;
    if (!paths.empty())
    {
        pane("sources", 0, std::min(150.f, 34.f * paths.size()) * z, 0, 0, ui::tok().panel);
        RSR_TUT_TARGET_WINDOW("repaint.sources");
        for (int i = 0; i < int(paths.size()); ++i)
        {
            ImGui::PushID(i);
            float width = ImGui::GetContentRegionAvail().x;
            const auto stem = path_text(path_utf8(paths[i]).stem(), false);
            const bool replace = ImGui::Button(filename(paths[i]).c_str(), {width - 68 * z, 32 * z});
            RSR_TUT_TARGET_N("repaint.source.", stem);
            if (replace)
            {
                auto f = pick();
                if (!f.empty())
                {
                    paths[i] = f;
                    changed = true;
                }
            }
            tip(paths[i].c_str());
            ImGui::SameLine(0, 1);
            const bool up = ui::icon_button("up", Icon::ChevronUp, "Move up");
            RSR_TUT_CONTROL_N("repaint.up.", stem);
            if (up && i)
            {
                std::swap(paths[i], paths[i - 1]);
                changed = true;
            }
            ImGui::SameLine(0, 1);
            const bool remove = ui::icon_button("remove", Icon::Close, "Remove");
            RSR_TUT_CONTROL_N("repaint.remove.", stem);
            if (remove)
            {
                paths.erase(paths.begin() + i);
                changed = true;
            }
            ImGui::PopID();
            gap(2);
            if (changed)
                break;
        }
        ImGui::EndChild();
    }
    const bool add = ui::link_button("Add DDS files", Icon::Plus);
    RSR_TUT_TARGET("repaint.add");
    if (add)
    {
        // Common item dialog: no fixed-size name buffer, so large selections are never dropped.
        auto chosen = PackingOriginal::pick(false, false, true, L"*.dds");
        if (!chosen.empty())
        {
            paths.insert(paths.end(), chosen.begin(), chosen.end());
            changed = true;
        }
    }
    if (changed)
    {
        raw.clear();
        for (auto &path : paths)
        {
            if (!raw.empty())
                raw += '\n';
            raw += path;
        }
    }
}
// One tab switch for the header and the Advanced popup, so both reset the log view and preview shape.
void setTab(int i)
{
    w.tab = i;
    w.command = false;
    w.mesh = 0;
}
std::string layerLabel(const std::vector<std::string> &paths, int i)
{
    return padded(i) + "   " + path_text(path_utf8(paths[i]).stem(), false);
}
void selectLayer(State &s, int i)
{
    w.selected = i;
    if (w.tab == 2)
    {
        fieldValue(s, 2, "layer") = std::to_string(i);
        if (w.sample)
            fieldValue(s, 2, "output") = "build/layer_" + std::to_string(1000 + i).substr(1) + "_skn.json";
    }
}
// Returns the missing-field message so the footer reuses this frame's run snapshot.
std::string work(State &s, const V &action, const std::vector<std::string> &paths, float height)
{
    int n = w.tab;
    const bool paletteReady = !paths.empty() && paths.size() <= 255 && w.profileError.empty();
    float z = ui::met().scale;
    auto &t = ui::tok();
    auto get = [&](const char *k) -> std::string & {
        return fieldValue(s, n, k);
    };
    const char *names[] = {"Create a camo palette", "Apply a palette to a model", "Build a camo material"};
    const char *desc[] = {"Pack matching DDS files into one texture array without recompressing them.",
                          "Add one skin per non-default layer and keep the original skins and geometry.",
                          "Bind one palette layer to a material and save a separate variant for the model."};
    heading(names[n]);
    gap(6);
    text(desc[n], t.dim);
    gap(n ? 16.f : 10.f);
    if (!n)
    {
        step(1, "Order source textures", "Added", !paths.empty());
        sourcesList(get("source"), paths);
        gap(8);
        step(2, "Check texture profiles", "Matched", paletteReady);
        secondary_text(w.profileError.empty() ? "Default texture first, 1 to 255 layers" : w.profileError);
    }
    else if (n == 1)
    {
        step(1, "Choose a model", "Selected", !get("source").empty());
        input("source", get("source"));
        gap(6);
        secondary_text("Native S3 RMDL54 with a camo family");
        gap(16);
        step(2, "Match material slots", "Selected", !get("metadata").empty());
        input("metadata", get("metadata"));
        gap(6);
        secondary_text("GUID map from the model export");
    }
    else
    {
        step(1, "Choose a material", w.sample ? "Loaded" : "Selected", !get("metadata").empty());
        input("metadata", get("metadata"));
        gap(6);
        secondary_text(w.sample ? "Camo override enabled" : "Choose metadata with camo override enabled.");
        gap(16);
        int index = number(get("layer"));
        step(2, "Select a palette layer", "Selected", index >= 0 && index < 255);
        if (paths.empty())
            input("layer", get("layer"), false);
        else
        {
            std::string label = filename(fieldValue(s, 0, "output")) + "    /    " +
                                (index >= 0 && index < int(paths.size()) ? layerLabel(paths, index) : get("layer"));
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {12 * z, (39 * z - ImGui::GetFontSize()) * .5f});
            ImGui::SetNextItemWidth(-FLT_MIN);
            const bool list = ImGui::BeginCombo("##layer", label.c_str());
            RSR_TUT_TARGET("repaint.layer_box");
            if (list)
            {
                for (int i = 0; i < int(paths.size()); ++i)
                    if (ImGui::Selectable(layerLabel(paths, i).c_str(), i == index))
                        selectLayer(s, i);
                ImGui::EndCombo();
            }
            ImGui::PopStyleVar();
        }
        gap(6);
        secondary_text(paths.empty() ? "Enter a layer index from 0 to 254." : "Select a thumbnail to compare layers.");
    }
    gap(n ? 16.f : 10.f);
    auto run = systems::snapshot(s, s.tool, s.action);
    auto error = systems::missing(action, run);
    int count = n ? number(get(n == 1 ? "layers" : "layer")) : 0;
    bool ready = error.empty() && !get("output").empty() &&
                 (n == 0   ? paletteReady
                  : n == 1 ? count >= 1 && count <= 255
                           : count >= 0 && count < 255);
    auto result = s.systemResults.find(run.id);
    bool done = result != s.systemResults.end() && result->second.first == run;
    bool active = s.activeSystem && *s.activeSystem == run,
         queued =
             std::any_of(s.queue.begin(), s.queue.end(), [&](auto &job) { return job.system && *job.system == run; });
    step(3, "Save output",
         active   ? "Running"
         : queued ? "Queued"
         : done   ? (result->second.second ? "Failed" : "Built")
                  : "Ready",
         ready);
    input("output", get("output"), true, true);
    gap(9);
    ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(), height - 56 * z));
    float width = ImGui::GetContentRegionAvail().x;
    auto pos = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddRectFilled(pos, {pos.x + 143 * z, pos.y + 39 * z}, t.raised, 5 * z);
    const bool advanced = button("Advanced", Icon::Sliders, 143 * z, 39 * z);
    RSR_TUT_CONTROL("repaint.advanced");
    if (advanced || w.openAdvanced)
        ImGui::OpenPopup("Advanced");
    w.openAdvanced = false;
    ImGui::SameLine(0, 12 * z);
    ImGui::BeginDisabled(!ready || w.sample);
    const bool build = button(verbs[n], Icon::Play, width - 155 * z, 39 * z, false, true);
    RSR_TUT_TARGET("repaint.build");
    if (build)
    {
        enqueue(s, arguments(s));
        w.command = false;
    }
    ImGui::EndDisabled();
    ImGui::SetNextWindowSize({650 * z, std::min(720 * z, ImGui::GetIO().DisplaySize.y * .86f)});
    // A modal would block the tutorial card, so while a tutorial runs the same content is a plain popup.
    if (ui::tutorial::g_live)
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, {.5f, .5f});
    if (ui::tutorial::g_live ? ImGui::BeginPopup("Advanced") : ImGui::BeginPopupModal("Advanced", nullptr))
    {
        RSR_TUT_TARGET_WINDOW("repaint.advanced_window");
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {8 * z, 8 * z});
        for (int i = 0; i < 3; ++i)
        {
            if (i)
                ImGui::SameLine();
            const bool go = ImGui::Button(titles[i]);
            RSR_TUT_CONTROL_N("repaint.advanced_tab.", ops[i]);
            if (go)
            {
                setTab(i);
                ImGui::CloseCurrentPopup();
            }
        }
        for (auto &f : action["fields"].GetArray())
            systems::field(s, f, run.id);
        heading("Additional arguments");
        ImGui::InputTextMultiline("##extra", &s.extra, {-1, 60 * z});
        RSR_TUT_STRING("repaint.extra", &s.extra);
        heading("Preview package (optional)");
        input("package", w.package);
        if (n == 1)
            secondary_text("Model: inspect with its packaged materials");
        if (n == 2)
            secondary_text("Source: game shader   Sphere or Cube: compare layers");
        const bool copyCommand = ImGui::Button("Copy command");
        RSR_TUT_TARGET("repaint.copy_command");
        if (copyCommand)
            ImGui::SetClipboardText(systems::command(s).c_str());
        ImGui::SameLine();
        const bool copyLog = ImGui::Button("Copy log");
        RSR_TUT_TARGET("repaint.copy_log");
        if (copyLog)
        {
            std::scoped_lock lock(s.mutex);
            ImGui::SetClipboardText(s.systemsOutput[tool].c_str());
        }
        if (!w.sample)
        {
            heading("Job queue");
            RSR_TUT_TARGET("repaint.jobs");
            job_status_row(s);
        }
        const bool finished = ImGui::Button("Done");
        RSR_TUT_CONTROL("repaint.advanced_done");
        if (finished)
            ImGui::CloseCurrentPopup();
        ImGui::PopStyleVar();
        ImGui::EndPopup();
    }
    return error;
}
void preview(State &s, const std::vector<std::string> &paths, float width, float height)
{
    float z = ui::met().scale;
    auto &t = ui::tok();
    int index = w.tab == 2 ? number(fieldValue(s, 2, "layer")) : w.selected;
    w.busy = false;
    if (!w.tab && w.mesh > 1)
        w.mesh = 0;
    bool native = w.mesh > 1;
    // Apply to model: a non-default layer (layer 0 keeps skin 0) is previewed on the model itself.
    const bool modelLayer = native && w.tab == 1 && index > 0 && index < int(paths.size());
    bool layer = (!native && index >= 0 && index < int(paths.size())) || modelLayer;
    pane("previewbar", width, 46 * z, 16, 7, t.panel);
    ImGui::AlignTextToFramePadding();
    heading(native && w.tab == 1 ? "Model preview" : "Material preview");
    ImGui::SameLine(0, 22 * z);
    ui::icon(Icon::Sphere, t.ok);
    ImGui::SameLine(0, 6 * z);
    secondary_text(layer ? "GPU layer preview" : "GPU game shaders");
    ImGui::SameLine(width - 293 * z);
    ImGui::SetNextItemWidth(108 * z);
    ImGui::Combo("##shape", &w.mesh,
                 w.tab == 1   ? "Sphere\0Cube\0Model\0"
                 : w.tab == 2 ? "Sphere\0Cube\0Source\0"
                              : "Sphere\0Cube\0");
    RSR_TUT_INT("repaint.shape", &w.mesh);
    ImGui::SameLine(0, 8 * z);
    ImGui::SetNextItemWidth(118 * z);
    ImGui::Combo("##light", &w.light, "Studio\0Daylight\0Rim light\0");
    RSR_TUT_INT("repaint.light", &w.light);
    ImGui::SameLine(0, 8 * z);
    const bool resetView = ui::icon_button("reset", Icon::Refresh, "Reset view");
    RSR_TUT_CONTROL("repaint.reset_view");
    if (resetView)
    {
        w.orbit = 0;
        w.light = 0;
        w.zoom = 1;
    }
    ImGui::EndChild();
    float stage = height - 158 * z;
    pane("scene", width, stage, 0, 0, t.bg);
    RSR_TUT_TARGET_WINDOW("repaint.scene");
    MaterialPreviewRequest req;
    req.shape = w.mesh == 1 ? MaterialPreviewShape::Cube : MaterialPreviewShape::Sphere;
    req.aspect = std::max(1.f, width / stage);
    req.side = unsigned(std::max({640.f, stage, width}));
    req.lighting = w.light;
    req.orbit = w.orbit;
    if (layer)
        req.layer_key = w.sample ? ui::thumb_key(paths[index]) : ui::thumb_key_file(absolutePath(paths[index]));
    if (w.tab && (!layer || modelLayer))
    {
        if (w.tab == 2)
        {
            auto &guid = fieldValue(s, 2, "source_guid");
            req.guid =
                std::strtoull(guid.c_str(), nullptr, guid.find_first_of("abcdefABCDEF") != std::string::npos ? 16 : 0);
        }
        else if (!fieldValue(s, 1, "source").empty())
        {
            auto path = absolutePath(fieldValue(s, 1, "source"));
            auto revision = ui::thumb_key_file(path);
            if (w.pending.valid() && w.pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
            {
                try
                {
                    w.model = w.pending.get();
                }
                catch (const std::exception &e)
                {
                    w.modelError = e.what();
                }
            }
            if (revision != w.modelKey && !w.pending.valid())
            {
                w.modelKey = revision;
                w.model.reset();
                w.modelError.clear();
                w.pending = std::async(std::launch::async, [path]() -> std::shared_ptr<const ModelPreview> {
                    return load_loose_model(path);
                });
            }
            if (revision == w.modelKey)
                req.model = w.model;
        }
        if (!w.package.empty())
            req.packages.push_back(absolutePath(w.package));
        else
            req.package_set = s.ruiPackages;
    }
    if (layer || ((req.guid || req.model) && (req.package_set || !req.packages.empty())))
    {
        material_preview_tick();
        if (layer && (!w.layer || w.layer->key != req.layer_key))
        {
            w.layer = std::make_shared<Workspace::Layer>();
            w.layer->key = req.layer_key;
            if (w.sample)
            {
                w.layer->pixels = sampleLayer(index);
                w.layer->ready = true;
            }
            else
                ui::thumbnails_post(
                    [result = w.layer, path = absolutePath(paths[index])] {
                        try
                        {
                            ui::ThumbSource source;
                            source.file = path;
                            result->pixels = std::make_shared<ui::RgbaImage>(ui::decode_texture_mip(source, 0));
                        }
                        catch (const std::exception &e)
                        {
                            result->error = e.what();
                        }
                        result->ready = true;
                    },
                    true);
        }
        auto key = material_preview_key(req);
        if (layer && w.layer->ready)
            req.layer = w.layer->pixels;
        if (key != w.rendered && (!layer || req.layer))
        {
            auto result = w.sample ? std::make_shared<const MaterialPreviewImage>(material_preview_render_now(req))
                                   : material_preview_poll(req);
            if (result && !result->cancelled)
            {
                w.previewError = result->error;
                w.rendered = key;
                auto &img = result->image;
                if (w.previewError.empty() && img.width)
                    w.texture = upload_dds(ui::thumbnails_device(), atlas_dds(img.width, img.height, img.rgba, false));
            }
        }
        if (key != w.rendered || (layer && !w.layer->ready))
            w.busy = true;
        auto p = ImGui::GetCursorScreenPos();
        auto d = ImGui::GetWindowDrawList();
        ImGui::InvisibleButton("orbit", {width, stage});
        if (ImGui::IsItemActive())
            w.orbit = ((w.orbit + int(ImGui::GetIO().MouseDelta.x)) % 360 + 360) % 360; // one key per angle
        if (ImGui::IsItemHovered())
            w.zoom = std::clamp(w.zoom + ImGui::GetIO().MouseWheel * .1f, .6f, 2.f);
        auto error = layer && w.layer->ready ? w.layer->error : std::string{};
        if (error.empty() && key == w.rendered)
            error = w.previewError;
        if (!error.empty() || !w.texture.GetSRV() || (layer && !req.layer))
        {
            d->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {p.x + 20 * z, p.y + stage * .4f}, t.dim,
                       error.empty() ? "Preparing material preview..." : error.c_str(), nullptr, width - 40 * z);
        }
        else
        {
            auto image = ImTextureRef((ImTextureID)(intptr_t)w.texture.GetSRV());
            float size = std::max(width, stage) * w.zoom, x = p.x + (width - size) * .5f,
                  y = p.y + (stage - size) * .5f;
            d->AddImage(image, {x, y}, {x + size, y + size});
            if (size < width)
            {
                d->AddImage(image, {p.x, y}, {x, y + size}, {0, 0}, {.001f, 1});
                d->AddImage(image, {x + size, y}, {p.x + width, y + size}, {.999f, 0}, {1, 1});
            }
        }
    }
    else
    {
        ImGui::SetCursorPos({24 * z, stage * .45f});
        if (w.tab == 1 && !w.modelError.empty())
            secondary_text(w.modelError);
        else if (w.tab == 1 && w.pending.valid())
            secondary_text("Loading model...");
        else if (!native)
            secondary_text("Add DDS files in Create palette to preview a layer.");
        if (w.tab)
        {
            ImGui::SetCursorPosX(24 * z);
            secondary_text(w.tab == 2 ? "Select a package in Advanced and enter the source GUID."
                                      : "Choose a model and a package containing its materials in Advanced.");
        }
    }
    ImGui::EndChild();
    pane("tiles", width, 112 * z, 16, 10, t.bg);
    RSR_TUT_TARGET_WINDOW("repaint.tiles");
    float tile = (width - 32 * z - 40 * z) / 5;
    for (int i = 0; i < int(paths.size()); ++i)
    {
        if (i % 5)
            ImGui::SameLine(0, 10 * z);
        ImGui::PushID(i);
        auto p = ImGui::GetCursorScreenPos();
        auto d = ImGui::GetWindowDrawList();
        const bool chosen = ImGui::InvisibleButton("tile", {tile, 88 * z});
        RSR_TUT_CONTROL_N("repaint.tile.", path_text(path_utf8(paths[i]).stem(), false));
        if (chosen)
            selectLayer(s, i);
        tip(paths[i].c_str());
        if (ImGui::IsItemVisible())
        {
            ImVec2 end{p.x + tile, p.y + 88 * z};
            d->AddRectFilled(p, end, index == i ? t.accent_soft : t.raised, 5 * z);
            d->AddRect(p, end, index == i || ImGui::IsItemHovered() ? t.accent : t.line, 5 * z, 0, 2 * z);
            ImVec2 start{p.x + 5 * z, p.y + 5 * z}, finish{end.x - 5 * z, p.y + 58 * z};
            if (w.sample)
            {
                static std::map<int, GpuTexture> examples;
                auto &tex = examples[i];
                if (!tex.GetSRV())
                {
                    auto img = sampleLayer(i);
                    tex = upload_dds(ui::thumbnails_device(), atlas_dds(img->width, img->height, img->rgba, false));
                }
                d->AddImage(ImTextureRef((ImTextureID)(intptr_t)tex.GetSRV()), start, finish, {0, .28f}, {1, .72f});
            }
            else
            {
                auto file = absolutePath(paths[i]);
                auto thumb = ui::thumbnail(
                    ui::thumb_key_file(file),
                    [&] {
                        ui::ThumbSource src;
                        src.file = file;
                        return src;
                    },
                    ui::ThumbSize::Large);
                if (thumb.ready)
                    d->AddImage(thumb.texture, start, finish, {0, .28f}, {1, .72f});
                else if (thumb.pending)
                    w.busy = true;
            }
            ui::push_font_small();
            auto label = layerLabel(paths, i);
            ImGui::RenderTextClipped({p.x + 3 * z, p.y + 58 * z}, end, label.c_str(), nullptr, nullptr, {.5f, .5f});
            ui::pop_font();
        }
        ImGui::PopID();
        if (i % 5 == 4 && i + 1 < int(paths.size()))
            gap(6);
    }
    ImGui::EndChild();
}
void details(State &s, int n, int count, float height)
{
    float z = ui::met().scale;
    auto &t = ui::tok();
    heading(n ? "Detected values" : "Texture profile");
    ImGui::SameLine(ImGui::GetWindowWidth() - 103 * z);
    secondary_text(n ? "Editable" : "From DDS");
    gap(13);
    auto row = [&](const char *k, const char *name, bool file = false) {
        secondary_text(name);
        gap(2);
        input(k, fieldValue(s, n, k), file, false, 31);
        gap(5);
    };
    if (n == 2)
    {
        row("uber", "Uber data", true);
        row("shader", "Shader profile", true);
        row("palette_guid", "Palette GUID");
        row("source_guid", "Source GUID");
    }
    if (n == 1)
    {
        secondary_text("Palette report (optional)");
        gap(2);
        input("report", w.paletteReport, true, false, 31);
        gap(5);
        row("layers", "Layer count");
    }
    if (n)
        row("namespace", "Namespace");
    if (!n)
    {
        text("Layers     " + std::to_string(count));
        gap(15);
        if (w.width)
        {
            text("Dimensions     " + std::to_string(w.width) + " x " + std::to_string(w.height));
            gap(15);
            text(std::string("Format     ") + ui::dxgi_format_name(w.format));
            gap(15);
            text("Mip levels     " + std::to_string(w.mips));
            gap(15);
            text("Texture type     2D");
            gap(15);
            text("Recompression     Off");
        }
    }
    if (n == 1)
    {
        heading("Skin mapping");
        RSR_TUT_TARGET("repaint.skins");
        gap(6);
        secondary_text("Layer 0 keeps skin 0. Build a matching material for each added skin.");
        if (!skinMap.empty() && mappedOutput == fieldValue(s, n, "output"))
        {
            gap(7);
            pane("mapping", 0, 95 * z, 0, 0, t.panel);
            text(skinMap);
            ImGui::EndChild();
        }
    }
    auto out = fieldValue(s, n, "output");
    std::vector<std::string> files;
    if (!out.empty())
        files = outputs(out, n == 2);
    ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(), height - (n == 2 ? 131 : 108) * z));
    ImGui::Separator();
    gap(6);
    heading("Expected files");
    RSR_TUT_TARGET("repaint.files");
    ImGui::SameLine(ImGui::GetWindowWidth() - 155 * z);
    ImGui::BeginDisabled(out.empty() || w.sample);
    const bool folder = ui::link_button("Open folder", Icon::Folder);
    RSR_TUT_TARGET("repaint.open_folder");
    if (folder)
    {
        auto dir = absolutePath(out).parent_path();
        if (INT_PTR(ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
            s.error = "Cannot open " + path_text(dir, false);
    }
    ImGui::EndDisabled();
    gap(5);
    for (auto &f : files)
    {
        ui::icon(Icon::File, t.dim);
        ImGui::SameLine(0, 8 * z);
        auto name = filename(f);
        ui::push_font_mono();
        bool wide = ImGui::CalcTextSize(name.c_str()).x > ImGui::GetContentRegionAvail().x;
        if (wide)
            ui::pop_font();
        text(name);
        if (!wide)
            ui::pop_font();
        tip(f.c_str());
        gap(6);
    }
}
void activity(State &s, int n, float width, float height)
{
    float z = ui::met().scale;
    auto &t = ui::tok();
    pane("logbar", width, 42 * z, 16, 0, t.panel);
    const bool live = button("Live log", Icon::None, 92 * z, 42 * z, !w.command);
    RSR_TUT_CONTROL("repaint.log_tab.log");
    if (live)
        w.command = false;
    ImGui::SameLine(0, 6 * z);
    const bool showCommand = button("Command", Icon::None, 110 * z, 42 * z, w.command);
    RSR_TUT_CONTROL("repaint.log_tab.command");
    if (showCommand)
        w.command = true;
    ImGui::SameLine(width - 251 * z);
    ImGui::AlignTextToFramePadding();
    secondary_text(w.sample ? "Sample" : s.activeSystem && s.activeSystem->id.starts_with(prefix) ? "Running" : "");
    ImGui::SameLine(width - 132 * z);
    const bool resetLog = button("Reset log", Icon::None, 115 * z, 42 * z);
    RSR_TUT_TARGET("repaint.reset_log");
    if (resetLog)
    {
        std::scoped_lock lock(s.mutex);
        s.systemsOutput[tool].clear();
        std::erase_if(s.systemsEvents, [](const auto &e) { return e.id.starts_with(prefix); });
    }
    ImGui::EndChild();
    const auto columns = rsr::ui::pane_sides(
        ImGui::GetCursorScreenPos(), {width, height - 42 * z}, {},
        {w.command ? nullptr : "repaint.verify", width * .355f, rsr::ui::pane_list_least()},
        rsr::ui::pane_list_least(), 1);
    pane("events", columns.rest, height - 42 * z, 23, 6, t.bg);
    RSR_TUT_TARGET_WINDOW("repaint.events");
    ui::push_font_mono();
    if (w.command)
        text(systems::command(s));
    else
    {
        auto line = [&](const std::string &time, const std::string &name, const std::string &msg) {
            text(time, t.dim);
            ImGui::SameLine(120 * z);
            text(name, t.accent);
            ImGui::SameLine(240 * z);
            text(msg);
            gap(4);
        };
        if (w.sample && n == 2)
        {
            line("10:24:00", "Material", "pilot_helmet.json loaded with camo override");
            line("10:24:01", "Shader", "Palette slot 8 matched to the shader profile");
            line("10:24:02", "Output", fieldValue(s, n, "output"));
            line("10:24:03", "Status", "Ready to build material. No files written.");
        }
        else
        {
            bool any = false;
            for (auto &e : s.systemsEvents)
                if (e.id.starts_with(prefix))
                {
                    line(e.time, e.id.substr(std::strlen(prefix)), e.message);
                    any = true;
                }
            if (!any)
                secondary_text("No camo jobs yet.");
            std::string log;
            {
                std::scoped_lock lock(s.mutex);
                log = s.systemsOutput[tool];
            }
            if (!log.empty())
                text(log);
            if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY())
                ImGui::SetScrollHereY(1.f);
        }
    }
    ui::pop_font();
    ImGui::EndChild();
    if (!w.command)
    {
        ImGui::SameLine(0, 1);
        pane("verify", 0, height - 42 * z, 22, 12, t.bg);
        RSR_TUT_TARGET_WINDOW("repaint.after_build");
        heading("After the build");
        gap(6);
        const char *hints[] = {"Check the layer order in the JSON report", "Check the skin map in the model report",
                               "Check the asset route in the report"};
        rsr::ui::hint(hints[n]);
        ImGui::EndChild();
    }
}
/* Interactive tutorials (app/tutorials/tut_repaint.cpp). Requests only fill fields with example paths from the tutorial
   workspace and change the view; every build is the user's own click. The view, and the fields when the examples were
   loaded, return to what they were when the tutorial ends. */
struct TutorialBefore
{
    int tab, selected, mesh, light, orbit;
    float zoom;
    bool command;
    bool practice = false; // the fields below were replaced by the examples
    std::map<std::string, std::string> values, suggestions;
    std::string package, paletteReport, extra;
};
std::optional<TutorialBefore> before;
void tutorial_restore(State &s)
{
    if (!before)
        return;
    const auto b = std::move(*before);
    before.reset();
    if (b.practice)
    {
        // Own DDS files that were added to the practice list are kept.
        std::string added;
        for (const auto &p : system_lines(fieldValue(s, 0, "source")))
            if (!ui::tutorial::in_workspace(absolutePath(p)))
                added += "\n" + p;
        std::erase_if(s.values, [](const auto &entry) { return entry.first.starts_with(prefix); });
        for (const auto &[k, v] : b.values)
            s.values[k] = v;
        w.suggestions = b.suggestions;
        w.package = b.package;
        w.paletteReport = b.paletteReport;
        s.extra = b.extra;
        if (!added.empty())
        {
            auto &source = fieldValue(s, 0, "source");
            source += source.empty() ? added.substr(1) : added;
        }
    }
    w.tab = b.tab;
    w.selected = b.selected;
    w.mesh = b.mesh;
    w.light = b.light;
    w.orbit = b.orbit;
    w.zoom = b.zoom;
    w.command = b.command;
}
void tutorial_keep(State &s)
{
    if (!before)
        before = TutorialBefore{w.tab, w.selected, w.mesh, w.light, w.orbit, w.zoom, w.command, false, {}, {}, {}, {}, {}};
    ui::tutorial::on_exit([&s] { tutorial_restore(s); });
}
int tutorial_tab(const std::string &name)
{
    for (int i = 0; i < 3; ++i)
        if (name == ops[i])
            return i;
    return w.tab;
}
void tutorial_requests(State &s)
{
    if (const char *wanted = RSR_TUT_REQUEST("repaint.load_example")) // "tab;extra layer,extra layer"
    {
        const std::string text = wanted;
        const auto at = text.find(';');
        tutorial_keep(s);
        if (!before->practice)
        {
            before->practice = true;
            for (const auto &[k, v] : s.values)
                if (k.starts_with(prefix))
                    before->values[k] = v;
            before->suggestions = w.suggestions;
            before->package = w.package;
            before->paletteReport = w.paletteReport;
            before->extra = s.extra;
        }
        std::erase_if(s.values, [](const auto &entry) { return entry.first.starts_with(prefix); });
        w.suggestions.clear();
        w.package.clear();
        w.paletteReport.clear();
        s.extra.clear();
        // A practice build from an earlier run does not count as built.
        std::erase_if(s.systemResults, [](const auto &entry) {
            const auto out = entry.second.first.fields.find("output");
            return entry.first.starts_with(prefix) && out != entry.second.first.fields.end() &&
                   ui::tutorial::in_workspace(absolutePath(out->second));
        });
        auto example = [](const std::string &file) {
            return path_text(ui::tutorial::example(("repaint/" + file).c_str()), false);
        };
        std::string layers = "practice_default,practice_sand,practice_forest,practice_night";
        if (at != std::string::npos)
            layers += "," + text.substr(at + 1);
        std::istringstream in(layers);
        auto &source = fieldValue(s, 0, "source");
        for (std::string name; std::getline(in, name, ',');)
            source += (source.empty() ? "" : "\n") + example("palette/" + name + ".dds");
        fieldValue(s, 1, "source") = example("model/practice_crate.rmdl");
        fieldValue(s, 2, "metadata") = example("material/practice_crate.json");
        setTab(tutorial_tab(text.substr(0, at)));
        w.selected = w.light = w.orbit = 0;
        w.zoom = 1;
    }
    if (const char *wanted = RSR_TUT_REQUEST("repaint.show")) // "tab=model;layer=2;shape=0;command=1;advanced=1;view=reset"
    {
        tutorial_keep(s);
        std::istringstream in(wanted);
        for (std::string part; std::getline(in, part, ';');)
        {
            const auto at = part.find('=');
            const auto name = part.substr(0, at), value = at == std::string::npos ? std::string() : part.substr(at + 1);
            if (name == "tab" && tutorial_tab(value) != w.tab)
                setTab(tutorial_tab(value));
            else if (name == "layer" && before->practice)
                selectLayer(s, std::max(0, number(value)));
            else if (name == "shape")
                w.mesh = std::max(0, number(value));
            else if (name == "command")
                w.command = value == "1";
            else if (name == "advanced")
                w.openAdvanced = value == "1";
            else if (name == "view")
            {
                w.light = w.orbit = 0;
                w.zoom = 1;
            }
        }
    }
}
void tutorial_states(State &s, const std::vector<std::string> &paths)
{
    if (!ui::tutorial::g_live)
        return;
    const bool open = before && before->practice && !paths.empty();
    const auto run = systems::snapshot(s, s.tool, s.action);
    const auto result = s.systemResults.find(run.id);
    const bool done = open && result != s.systemResults.end() && result->second.first == run && !result->second.second;
    RSR_TUT_STATE("repaint.idle", !s.running && s.queue.empty() && !s.activeSystem);
    RSR_TUT_STATE("repaint.example_open", open);
    RSR_TUT_STATE("repaint.on.palette", w.tab == 0);
    RSR_TUT_STATE("repaint.on.model", w.tab == 1);
    RSR_TUT_STATE("repaint.on.material", w.tab == 2);
    RSR_TUT_STATE("repaint.mismatch", open && w.tab == 0 && !w.profileError.empty());
    RSR_TUT_STATE("repaint.matched", open && w.tab == 0 && w.profileError.empty());
    RSR_TUT_STATE("repaint.layer_chosen", open && w.tab == 2 && number(fieldValue(s, 2, "layer")) >= 0);
    RSR_TUT_STATE("repaint.built_palette", done && w.tab == 0);
    RSR_TUT_STATE("repaint.built_model", done && w.tab == 1);
    RSR_TUT_STATE("repaint.built_material", done && w.tab == 2);
    RSR_TUT_STATE("repaint.turned", w.orbit != 0);
    RSR_TUT_STATE("repaint.zoomed", w.zoom != 1);
    RSR_TUT_STATE("repaint.command_shown", w.command);
}
void draw(State &s)
{
    auto &t = ui::tok();
    float z = ui::met().scale;
    tutorial_requests(s);
    ui::Module next = ui::Module::RePaint;
    ui::area_header_begin("camo-header", ui::Module::ReDesign, &next);
    redesign_tabs(ui::Module::RePaint, next);
    ui::area_header_end();
    if (next != ui::Module::RePaint)
    {
        switch_module(s, next);
        return;
    }
    auto selected = systems::find(s, tool, ops[w.tab]);
    if (!selected.valid())
    {
        text("Source Camo & Materials is missing from catalog.json.");
        return;
    }
    s.tool = selected.tool;
    s.action = selected.index;
    auto &action = s.catalog["tools"][s.tool]["actions"][s.action];
    for (auto &f : action["fields"].GetArray())
        value(s, f);
    int n = w.tab;
    rsr::ui::palette::set_context("repaint");
    auto paths = system_lines(fieldValue(s, 0, "source"));
    detect(s, n, paths);
    tutorial_states(s, paths);
    if (w.selected >= int(paths.size()))
        w.selected = 0;
    auto avail = ImGui::GetContentRegionAvail();
    float width = std::max(1320 * z, avail.x), height = std::max(675 * z, avail.y);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0);
    bool scroll = width > avail.x || height > avail.y;
    if (scroll)
        ImGui::BeginChild("repaint-scroll", {0, 0}, 0, ImGuiWindowFlags_HorizontalScrollbar);
    pane("repaint", width, height, 0, 0, t.line);
    pane("header", width, 54 * z, 20, 0, t.raised);
    Icon icons[] = {Icon::Layers, Icon::Cube, Icon::Sphere};
    for (int i = 0; i < 3; ++i)
    {
        if (i)
            ImGui::SameLine(0, 8 * z);
        ImGui::SetCursorPosY(0);
        const bool go = button(titles[i], icons[i], 185 * z, 54 * z, i == n);
        RSR_TUT_CONTROL_N("repaint.tab.", ops[i]);
        if (go)
            setTab(i);
    }
    ImGui::SameLine(width - 330 * z);
    ImGui::SetCursorPosY(16 * z);
    ui::icon(Icon::Folder, t.dim);
    ImGui::SameLine(0, 10 * z);
    text(w.sample ? "TF|2 / Pilot gear" : filename(s.projectFile));
    RSR_TUT_TARGET("repaint.project");
    if (w.sample)
    {
        ImGui::SameLine(0, 26 * z);
        text("Sample project", t.accent);
    }
    ImGui::EndChild();
    ImGui::Dummy({0, 1});
    const float form = rsr::ui::pane_form_least();
    const auto at = ImGui::GetCursorScreenPos();
    const auto rows = rsr::ui::pane_sides(at, {width, height - 86 * z - 2}, {},
                                          {"repaint.log", std::min(164 * z, height * .22f), 42 * z + form / 4}, form, 1,
                                          true);
    const float body = rows.rest, log = rows.second;
    const auto columns = rsr::ui::pane_sides(at, {width, body}, {"repaint.work", width * .28f, form},
                                             {"repaint.details", width * .24f, form}, form, 1);
    const float left = columns.first, center = columns.rest, right = columns.second;
    pane("work", left, body, 21, 17, t.panel);
    RSR_TUT_TARGET_WINDOW("repaint.work");
    auto missing = work(s, action, paths, body);
    ImGui::EndChild();
    ImGui::SameLine(0, 1);
    pane("preview", center, body, 0, 0, t.panel);
    preview(s, paths, center, body);
    ImGui::EndChild();
    ImGui::SameLine(0, 1);
    pane("details", right, body, 17, 8, t.panel);
    RSR_TUT_TARGET_WINDOW("repaint.details");
    details(s, n, int(paths.size()), body);
    ImGui::EndChild();
    ImGui::Dummy({0, 1});
    activity(s, n, width, log);
    ImGui::Dummy({0, 1});
    pane("footer", width, 0, 18, 5, t.raised);
    RSR_TUT_TARGET_WINDOW("repaint.footer");
    ui::icon(Icon::Check, t.ok);
    ImGui::SameLine(0, 10 * z);
    secondary_text(s.running ? "Running" : "Ready");
    ImGui::SameLine(0, 30 * z);
    secondary_text(titles[n]);
    if (w.sample)
    {
        ImGui::SameLine(width - 230 * z);
        secondary_text("Capture sample data");
    }
    else if (!missing.empty())
    {
        ImGui::SameLine(0, 30 * z);
        secondary_text(missing);
    }
    ImGui::EndChild();
    ImGui::EndChild();
    if (scroll)
        ImGui::EndChild();
    ImGui::PopStyleVar(2);
}
} // namespace repaint

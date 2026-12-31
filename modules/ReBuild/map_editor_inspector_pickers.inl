// Fields shared by the inspector, the model picker's placement box and the tool panels: packages of a model, skin
// tiles, X Y Z number rows, and a picker for every key that names an asset or an entity. Declared in
// map_editor_internal.hpp; included by map_editor_inspector.inl.
namespace inspector_pickers
{
namespace
{
namespace tk = tool_kit;
namespace kit = rsr::ui;

std::string plain_name(std::string_view name)
{
    std::string out(name);
    for (auto &c : out)
        c = c == '\\' ? '/' : char(std::tolower(static_cast<unsigned char>(c)));
    return out;
}
// 1 line that never runs past the pane; the tooltip has the whole text when it was cut.
void fitted_line(const std::string &text, ImU32 color)
{
    const auto at = ImGui::GetCursorScreenPos();
    const ImVec2 size{std::max(1.f, ImGui::GetContentRegionAvail().x), ImGui::GetTextLineHeight()};
    kit::text_fit(ImGui::GetWindowDrawList(), at, at.x + size.x, color, text.c_str());
    ImGui::Dummy(size);
    if (ImGui::CalcTextSize(text.c_str()).x > size.x)
        tk::tip(text.c_str());
}
// The value of a closed picker: image, name and a second line; the whole row opens and closes the choices.
bool picker_row(const char *id, const std::string &name, const std::string &detail, bool open,
                const std::function<ImTextureRef(float, bool &)> &image, bool arrow = true)
{
    const auto &t = kit::tok();
    const auto &m = kit::met();
    const auto at = ImGui::GetCursorScreenPos();
    const float width = std::max(1.f, ImGui::GetContentRegionAvail().x), side = m.thumb, height = side + m.space_xs * 2;
    const bool clicked = ImGui::InvisibleButton(id, {width, height});
    const bool hovered = ImGui::IsItemHovered();
    if (!ImGui::IsItemVisible())
        return clicked;
    auto *d = ImGui::GetWindowDrawList();
    d->AddRectFilled(at, {at.x + width, at.y + height}, hovered && arrow ? t.hover : t.raised, m.radius_m);
    d->AddRect(at, {at.x + width, at.y + height}, open ? t.accent : t.line, m.radius_m);
    float x = at.x + m.space_xs;
    if (image)
    {
        bool has = false;
        const ImVec2 low{x, at.y + m.space_xs}, high{x + side, at.y + m.space_xs + side};
        const auto texture = image(side, has);
        d->AddRectFilled(low, high, t.bg, m.radius_s);
        if (has)
            d->AddImageRounded(texture, low, high, {0, 0}, {1, 1}, IM_COL32_WHITE, m.radius_s);
        x += side + m.space_s;
    }
    const float right = at.x + width - (arrow ? m.space_xl : m.space_xs), line = ImGui::GetTextLineHeight();
    const float top = at.y + (height - (detail.empty() ? line : line * 2)) * .5f;
    kit::text_fit(d, {x, top}, right, t.text, name.c_str());
    if (!detail.empty())
        kit::text_fit(d, {x, top + line}, right, t.dim, detail.c_str());
    if (arrow)
        kit::draw_icon(d, open ? kit::Icon::ChevronDown : kit::Icon::ChevronRight,
                       {at.x + width - m.space_m, at.y + height * .5f}, ImGui::GetFontSize() * .75f, t.dim);
    return clicked;
}
// The 1 picker whose choices are unfolded.
std::string &open_picker()
{
    static std::string owner;
    return owner;
}

// ------------------------------------------------------------------ packages
const std::vector<std::string> &packages_of(const std::string &model)
{
    static std::unordered_map<std::string, std::vector<std::string>> packages;
    static std::uint64_t revision = ~std::uint64_t{};
    std::lock_guard lock(map_assets_mutex());
    if (revision != map_assets_catalog_revision())
    {
        revision = map_assets_catalog_revision();
        packages.clear();
        for (const auto &entry : map_assets_catalog())
        {
            if (entry.kind != MapAssetKind::Model || entry.package.empty())
                continue;
            auto &names = packages[plain_name(entry.name)];
            auto file = path_text(path_utf8(entry.package).filename(), false);
            if (std::find(names.begin(), names.end(), file) == names.end())
                names.push_back(std::move(file));
        }
    }
    static const std::vector<std::string> none;
    const auto it = packages.find(plain_name(model));
    return it == packages.end() ? none : it->second;
}

// ------------------------------------------------------------------ skins
std::string skin_name(const ModelPreview &model, std::size_t i)
{
    if (i < model.skin_names.size() && !model.skin_names[i].empty())
        return model.skin_names[i];
    return i ? "Skin " + std::to_string(i) : std::string("Default");
}
// The model wearing 1 of its skins. The thumbnail renderer draws family 0, so another skin is a copy with that family
// first; copies live while their tiles are drawn.
std::shared_ptr<const ModelPreview> wearing(const std::shared_ptr<const ModelPreview> &model, std::size_t skin)
{
    if (!skin || skin >= model->skin_families.size())
        return model;
    struct Skins
    {
        std::shared_ptr<const ModelPreview> source;
        std::map<std::size_t, std::shared_ptr<const ModelPreview>> worn;
        int frame{};
    };
    static std::vector<Skins> cache;
    const int now = ImGui::GetFrameCount();
    std::erase_if(cache, [&](const Skins &c) { return c.frame < now - 1; });
    auto it = std::find_if(cache.begin(), cache.end(), [&](const Skins &c) { return c.source == model; });
    if (it == cache.end())
        it = cache.insert(cache.end(), Skins{model, {}, now});
    it->frame = now;
    auto &copy = it->worn[skin];
    if (!copy)
    {
        auto own = std::make_shared<ModelPreview>(*model);
        own->skin_families[0] = model->skin_families[skin];
        copy = std::move(own);
    }
    return copy;
}

// ------------------------------------------------------------------ asset names
const std::unordered_map<std::string, ValueKind> &asset_names(State &s)
{
    static std::unordered_map<std::string, ValueKind> names;
    static std::array<std::uint64_t, 4> built{~std::uint64_t{}, 0, 0, 0};
    refresh_authoring_catalog(s);
    const std::array<std::uint64_t, 4> now{s.catalog_assets_revision, s.model_catalog.size(), s.effect_catalog.size(),
                                           s.material_names.size()};
    if (built == now)
        return names;
    built = now;
    names.clear();
    for (const auto &name : s.material_names)
        names.emplace(plain_name(name), ValueKind::Material);
    for (const auto &name : s.effect_catalog)
        names.emplace(plain_name(name), ValueKind::Effect);
    for (const auto &name : s.model_catalog)
        names.emplace(plain_name(name), ValueKind::Model);
    return names;
}
} // namespace

std::string package_summary(const std::string &model)
{
    const auto &names = packages_of(model);
    if (names.empty())
        return {};
    return names.size() == 1 ? names.front() : names.front() + " and " + std::to_string(names.size() - 1) + " more";
}

void model_card(const std::string &model, const char *detail, ID3D11Device *device)
{
    picker_row("##card", tk::leaf(model), detail, false,
               [&](float edge, bool &has) {
                   auto *view = tk::model_thumbnail(device, model, edge);
                   has = view != nullptr;
                   return ImTextureRef(reinterpret_cast<ImTextureID>(view));
               },
               false);
    tk::tip(model.c_str());
}

void package_rows(const std::string &model)
{
    if (model.empty() || model.front() == '*')
        return;
    std::vector<std::string> names = packages_of(model);
    if (names.empty())
    {
        std::lock_guard lock(map_assets_mutex());
        if (const auto loaded = map_assets_get_model(model))
            if (const auto file = map_assets_model_package(loaded.get()); !file.empty())
                names.push_back(path_text(file.filename(), false));
    }
    ImGui::PushID("packages");
    ImGui::PushID(model.c_str());
    ImGui::TextDisabled("RPAK");
    tk::tip("Loaded packages that hold this model");
    if (names.empty())
    {
        ImGui::SameLine();
        fitted_line("Not in a loaded package", kit::tok().dim);
    }
    auto *storage = ImGui::GetStateStorage();
    const auto key = ImGui::GetID("all");
    bool all = storage->GetBool(key);
    // 2 rows and the rest folded behind their count.
    const std::size_t brief = 2;
    for (std::size_t i = 0; i < names.size(); ++i)
    {
        if (i == brief && !all)
            break;
        ImGui::Bullet();
        fitted_line(names[i], kit::tok().text);
    }
    if (names.size() > brief)
    {
        const auto more = all ? std::string("Show fewer") : "and " + std::to_string(names.size() - brief) + " more";
        if (ImGui::SmallButton(more.c_str()))
            storage->SetBool(key, !all);
    }
    ImGui::PopID();
    ImGui::PopID();
}

bool path_line(const std::string &owner, std::string &value, const char *hint)
{
    static std::string editing, text;
    static bool focus = false;
    ImGui::PushID("path");
    ImGui::PushID(owner.c_str());
    bool entered = false;
    if (editing != owner)
    {
        const auto at = ImGui::GetCursorScreenPos();
        const ImVec2 size{std::max(1.f, ImGui::GetContentRegionAvail().x), ImGui::GetTextLineHeight()};
        if (ImGui::InvisibleButton("show", size))
        {
            editing = owner;
            text = value;
            focus = true;
        }
        const auto &t = kit::tok();
        const bool hovered = ImGui::IsItemHovered();
        // The end of a path names the asset, so the middle is what gives way.
        const auto shown = value.empty() ? std::string(hint)
                           : ImGui::CalcTextSize(value.c_str()).x > size.x ? kit::elide_path(value, size.x)
                                                                           : value;
        kit::text_fit(ImGui::GetWindowDrawList(), at, at.x + size.x, hovered ? t.text : t.dim, shown.c_str());
        tk::tip(value.empty() ? "Click to type a path" : (value + "\nClick to type a path").c_str());
    }
    else
    {
        if (focus)
            ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(-FLT_MIN);
        entered = ImGui::InputTextWithHint("##typed", hint, &text, ImGuiInputTextFlags_EnterReturnsTrue);
        const bool done = entered || (!focus && ImGui::IsItemDeactivated());
        focus = false;
        if (entered)
        {
            entered = value != text;
            value = text;
        }
        if (done)
            editing.clear();
    }
    ImGui::PopID();
    ImGui::PopID();
    return entered;
}

bool skin_field(const std::string &owner, const std::string &model, const std::string &current, std::string &picked,
                ID3D11Device *device)
{
    std::shared_ptr<const ModelPreview> loaded;
    MapAssetStatus status;
    {
        std::lock_guard lock(map_assets_mutex());
        map_assets_request_model(model);
        loaded = map_assets_get_model(model);
        if (!loaded)
            status = map_assets_status(model, MapAssetKind::Model);
    }
    if (!loaded)
    {
        ImGui::TextWrapped("%s", model.empty()             ? "Pick a model to see its skins"
                                 : !status.blocker.empty() ? status.blocker.c_str()
                                 : status.pending          ? "Loading model..."
                                                           : "Model unavailable");
        return false;
    }
    const std::size_t count = std::max<std::size_t>(1, loaded->skin_families.size());
    std::size_t at = 0;
    const auto parsed = std::from_chars(current.data(), current.data() + current.size(), at);
    const bool known = current.empty() || (parsed.ec == std::errc{} && parsed.ptr == current.data() + current.size() &&
                                           at < count);
    const std::string key = "skin-" + owner;
    ImGui::PushID(key.c_str());
    const bool open = open_picker() == key;
    auto image = [&](std::size_t skin, float edge) {
        return tk::model_thumbnail(device, wearing(loaded, skin), edge);
    };
    auto texture = [](ID3D11ShaderResourceView *view) { return ImTextureRef(reinterpret_cast<ImTextureID>(view)); };
    if (picker_row("##skin", known ? skin_name(*loaded, at) : "Skin " + current + " is not in this model",
                   std::to_string(count) + (count == 1 ? " skin" : " skins"), open, [&](float edge, bool &has) {
                       auto *view = known ? image(at, edge) : nullptr;
                       has = view != nullptr;
                       return texture(view);
                   }))
        open_picker() = open ? std::string{} : key;
    bool changed = false;
    if (open)
    {
        const float edge = tk::tile_edge();
        const int columns = std::max(1, tk::tile_columns(edge));
        for (std::size_t i = 0; i < count; ++i)
        {
            if (i % std::size_t(columns))
                ImGui::SameLine();
            ImGui::PushID(int(i));
            // Only tiles in sight are rendered.
            auto *view =
                ImGui::IsRectVisible({edge, tk::tile_height(edge)}) ? image(i, tk::tile_image_edge(edge)) : nullptr;
            if (tk::image_tile("tile", texture(view), view != nullptr, skin_name(*loaded, i).c_str(), known && i == at,
                               edge, kit::Icon::Cube, false, tk::tile_caption_lines, false,
                               [&](float big) { return texture(image(i, big)); }))
            {
                picked = std::to_string(i);
                changed = !known || i != at;
                open_picker().clear();
            }
            ImGui::PopID();
        }
    }
    ImGui::PopID();
    return changed;
}

int number_cells(std::span<const char *const> letters, double *values, float speed, double low, int digits, bool live,
                 const char *tooltip, bool axis_colors, const char *unit, const char *idle)
{
    static ImGuiID held = 0;
    static std::vector<double> pending;
    static const ImU32 colors[] = {IM_COL32(224, 108, 108, 255), IM_COL32(124, 196, 106, 255),
                                   IM_COL32(104, 156, 240, 255)};
    const auto row = ImGui::GetID("row");
    const float gap = kit::met().space_s, count = float(letters.size());
    const float cell = std::max(1.f, (ImGui::GetContentRegionAvail().x - gap * (count - 1)) / count);
    const double high = std::numeric_limits<double>::max();
    int edited = -1;
    bool active = false;
    for (std::size_t i = 0; i < letters.size(); ++i)
    {
        if (i)
            ImGui::SameLine(0, gap);
        ImGui::PushID(int(i));
        const float letter = *letters[i] ? ImGui::CalcTextSize(letters[i]).x + kit::met().space_xs : 0;
        if (letter > 0)
        {
            ImGui::AlignTextToFramePadding();
            ImGui::PushStyleColor(ImGuiCol_Text, axis_colors ? colors[i % std::size(colors)] : kit::tok().dim);
            ImGui::TextUnformatted(letters[i]);
            ImGui::PopStyleColor();
            ImGui::SameLine(0, kit::met().space_xs);
        }
        double value = !live && held == row && i < pending.size() ? pending[i] : values[i];
        ImGui::SetNextItemWidth(std::max(1.f, cell - letter));
        // Rounded while it is only shown, in steps of the last digit while it is dragged, every digit while it is typed.
        const auto item = ImGui::GetID("##v");
        const bool typing = ImGui::TempInputIsActive(item), dragging = !typing && ImGui::GetActiveID() == item;
        std::string format;
        if (typing)
            format = "%.15g";
        else if (dragging)
            format = "%." + std::to_string(digits) + "f" + unit;
        else if (idle)
            format = idle;
        else
        {
            auto text = map::property_sheet::rounded(value, digits);
            for (int more = digits + 1; text == "0" && value != 0 && more <= std::numeric_limits<double>::digits10; ++more)
                text = map::property_sheet::rounded(value, more); // a small value never reads as 0
            const auto point = text.find('.');
            format = "%." + std::to_string(point == text.npos ? 0 : text.size() - point - 1) + "f" + unit;
        }
        const bool moved = ImGui::DragScalar("##v", ImGuiDataType_Double, &value, speed, &low, &high, format.c_str());
        if (!typing && ImGui::TempInputIsActive(item))
            if (auto *text = ImGui::GetInputTextState(item))
                text->ReloadUserBufAndSelectAll(); // the field opened with the rounded text
        if (moved && std::isfinite(value))
        {
            if (live)
            {
                values[i] = value;
                edited = int(i);
            }
            else
            {
                if (held != row)
                {
                    held = row;
                    pending.assign(values, values + letters.size());
                }
                pending[i] = value;
            }
        }
        active |= ImGui::IsItemActive();
        if (!live && ImGui::IsItemDeactivatedAfterEdit() && held == row)
        {
            std::copy(pending.begin(), pending.end(), values);
            edited = int(i);
            held = 0;
        }
        tk::tip(tooltip);
        ImGui::PopID();
    }
    if (!live && held == row && !active)
        held = 0;
    return edited;
}

int number_row(const char *id, const char *label, std::span<const char *const> letters, double *values, float speed,
               double low, const char *format, bool live, const char *tooltip,
               bool axis_colors)
{
    ImGui::PushID(id);
    fitted_line(label, kit::tok().dim);
    tk::tip(tooltip);
    const int edited = number_cells(letters, values, speed, low, ImParseFormatPrecision(format, 2), live, tooltip,
                                    axis_colors);
    ImGui::PopID();
    return edited;
}

ValueKind value_kind(State &s, std::string_view classname, std::string_view key, const std::string &value)
{
    if (!value.empty() && value.front() == '*')
        return ValueKind::Text; // a brush model of this map
    for (const auto *row : rb_class_key_rows_s3(classname, key))
    {
        if (row->role == "model")
            return ValueKind::Model;
        if (row->role == "material")
            return ValueKind::Material;
        if (row->role == "particle_effect")
            return ValueKind::Effect;
        if (row->role == "target")
            return ValueKind::Target;
    }
    // Any other key: what its value names in the loaded packages. Asset names are paths, so numbers never match.
    if (value.find_first_of("/\\") == std::string::npos)
        return ValueKind::Text;
    const auto &names = asset_names(s);
    const auto it = names.find(plain_name(value));
    return it == names.end() ? ValueKind::Text : it->second;
}

bool value_field(State &s, const std::string &owner, std::string_view classname, std::string_view key,
                 std::string &value, ID3D11Device *device, bool &drawn)
{
    const auto kind = value_kind(s, classname, key, value);
    drawn = kind != ValueKind::Text;
    if (!drawn)
        return false;
    const std::string name = "value-" + owner + "-" + std::string(key);
    ImGui::PushID(name.c_str());
    ImGui::BeginGroup(); // beside a label, every row of the picker keeps the value column
    bool changed = false;
    if (kind == ValueKind::Model)
    {
        if (std::string picked; blend_paint::model_field(s, name, value, picked, device) && !picked.empty())
        {
            value = picked;
            changed = true;
        }
        changed |= path_line(name, value, "No model");
    }
    else if (kind == ValueKind::Material)
    {
        changed = blend_paint::material_field(name, "Choose material", value, tk::MaterialRole::Any);
        changed |= path_line(name, value, "No material");
    }
    else
    {
        const bool effect = kind == ValueKind::Effect;
        const bool open = open_picker() == name;
        const auto shown = value.empty() ? std::string(effect ? "Choose effect" : "Choose entity")
                           : effect      ? tk::leaf(value)
                                         : value;
        if (effect ? picker_row("##value", shown, value, open,
                                [&](float edge, bool &has) {
                                    if (value.empty() || !device)
                                        return ImTextureRef{};
                                    const auto tile =
                                        map_particle_tile(device, value, unsigned(edge), unsigned(edge), false);
                                    has = tile.image != nullptr;
                                    return ImTextureRef(reinterpret_cast<ImTextureID>(tile.image));
                                })
                   : picker_row("##value", shown, {}, open, {}))
            open_picker() = open ? std::string{} : name;
        if (open && effect)
        {
            refresh_authoring_catalog(s);
            changed = tk::effect_browser("effects", value, s.effect_catalog, device);
        }
        else if (open)
        {
            std::map<std::string, std::string> targets;
            for (const auto &e : s.editor.document().entities)
                if (const auto target = e.property("targetname"); !target.empty())
                    targets.emplace(target, e.property("classname"));
            if (targets.empty())
                ImGui::TextWrapped("No entity in this map has a name yet");
            if (!value.empty() && ImGui::Selectable("None"))
            {
                value.clear();
                changed = true;
            }
            for (const auto &[target, cls] : targets)
            {
                if (ImGui::Selectable(target.c_str(), target == value) && target != value)
                {
                    value = target;
                    changed = true;
                }
                tk::tip(cls.c_str());
            }
            changed |= path_line(name, value, "Type a name");
        }
        if (changed)
            open_picker().clear();
    }
    ImGui::EndGroup();
    ImGui::PopID();
    return changed;
}
} // namespace inspector_pickers

 // map_editor_prop_entities.inl: the class placed models get
namespace quick_presets_ui // map_editor_presets_browser.inl: the shared Presets browser drawn atop this page
{
void browser(State &s, ID3D11Device *device);
void save_generator(State &s);
}
namespace brush_presets
{
// Last-used building parameters, persisted with the editor's ImGui settings.
std::string remembered_building;
void initialize_preferences()
{
    if (!ImGui::GetCurrentContext() || ImGui::FindSettingsHandler("ReSourceBuildingTemplate"))
        return;
    ImGuiSettingsHandler handler;
    handler.TypeName = "ReSourceBuildingTemplate";
    handler.TypeHash = ImHashStr(handler.TypeName);
    handler.ReadOpenFn = [](ImGuiContext *, ImGuiSettingsHandler *, const char *) -> void * {
        remembered_building.clear();
        return &remembered_building;
    };
    handler.ReadLineFn = [](ImGuiContext *, ImGuiSettingsHandler *, void *, const char *line) {
        if (*line)
        {
            remembered_building += line;
            remembered_building += '\n';
        }
    };
    handler.WriteAllFn = [](ImGuiContext *, ImGuiSettingsHandler *, ImGuiTextBuffer *out) {
        if (remembered_building.empty())
            return;
        out->append("[ReSourceBuildingTemplate][Last]\n");
        out->append(remembered_building.c_str());
        out->append("\n");
    };
    ImGui::AddSettingsHandler(&handler);
}
void remember(const Options &o)
{
    auto text = serialize_building(o);
    if (text != remembered_building)
    {
        remembered_building = std::move(text);
        ImGui::MarkIniSettingsDirty();
    }
}
Assets editor_assets()
{
    Assets a;
    a.model = [](const std::string &name) {
        Resolved r;
        if (auto model = map_assets_get_model(name))
        {
            r.state = Resolved::Ready;
            r.low = {model->bounds_min[0], model->bounds_min[1], model->bounds_min[2]};
            r.high = {model->bounds_max[0], model->bounds_max[1], model->bounds_max[2]};
            return r;
        }
        auto status = map_assets_status(name, MapAssetKind::Model);
        if (!status.requested && !map_assets_request_model(name))
        {
            r.why = "no loaded package has this model.";
            return r;
        }
        if (status.pending || !status.requested || status.blocker.empty())
            r.state = Resolved::Pending;
        else
            r.why = status.blocker;
        return r;
    };
    a.material = [](const std::string &name) {
        auto m = map_material_surface(name);
        Resolved r;
        r.state = m.usable ? Resolved::Ready : m.pending ? Resolved::Pending : Resolved::Unusable;
        r.why = m.reason;
        r.high = {double(m.size[0]), double(m.size[1]), 0};
        return r;
    };
    return a;
}
void open(State &s, int kind /* = -1 */)
{
    activate_authoring(s, AuthoringMode::None);
    s.authoring_page = page;
    s.trigger_preview = false;
    s.place = {};
    auto &p = s.presets;
    p.arm = false;
    if (kind >= 0)
    {
        p.editing = true;
        p.options = defaults(Kind(kind));
        std::string ignored;
        if (kind == Building && !remembered_building.empty())
            parse_building(remembered_building, p.options, ignored);
    }
    p.visible = p.dirty = true;
    focus_prop_tab(s, PropTab::Authoring);
}
bool write_file(const std::filesystem::path &target, const std::string &bytes, std::string &status)
{
    auto temp = target;
    temp += L"." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(GetTickCount64()) + L".tmp";
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), std::streamsize(bytes.size()));
    out.close();
    if (!out || !MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        DeleteFileW(temp.c_str());
        status = "Could not save the template. Check that the folder can be written to and has free space.";
        return false;
    }
    status = "Saved " + filename(target);
    return true;
}
// .rbrush stores generated geometry; .rbuilding stores a building parameter set.
void file(Panel &p, bool save, std::string &status)
{
    const bool building = save && p.options.kind == Building;
    wchar_t path[32768]{};
    OPENFILENAMEW dialog{sizeof(dialog)};
    dialog.lpstrFile = path;
    dialog.nMaxFile = 32768;
    dialog.lpstrFilter = !save      ? L"ReBuild templates (*.rbrush;*.rbuilding)\0*.rbrush;*.rbuilding\0\0"
                         : building ? L"ReBuild building template (*.rbuilding)\0*.rbuilding\0\0"
                                    : L"ReBuild brush template (*.rbrush)\0*.rbrush\0\0";
    dialog.lpstrDefExt = building ? L"rbuilding" : L"rbrush";
    dialog.Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    if (!(save ? rsr::dialogs::save_file(&dialog) : rsr::dialogs::open_file(&dialog)))
        return;
    std::filesystem::path target(path);
    const bool is_building = !_wcsicmp(target.extension().c_str(), L".rbuilding");
    if (save ? is_building != building : !is_building && _wcsicmp(target.extension().c_str(), L".rbrush"))
    {
        status = building ? "Choose a .rbuilding file." : "Choose a .rbrush file.";
        return;
    }
    std::string bytes;
    if (save)
    {
        if (building)
            bytes = serialize_building(p.options);
        else
        {
            Document doc = Editor{}.document();
            for (auto b : p.preview.brushes)
            {
                b.id = doc.next_id++;
                doc.entities.front().brushes.push_back(std::move(b));
            }
            if (!serialize_project(doc, bytes, status))
                return;
        }
        write_file(target, bytes, status);
    }
    else
    {
        std::ifstream in(target, std::ios::binary | std::ios::ate);
        auto size = in.tellg();
        if (size <= 0 || std::uint64_t(size) > bytes.max_size())
        {
            status = filename(target) + " is empty or cannot be read. Choose another file.";
            return;
        }
        bytes.resize(size_t(size));
        in.seekg(0);
        if (!in.read(bytes.data(), std::streamsize(bytes.size())))
        {
            status = "Could not read " + filename(target) + ". Check that no other program has it open.";
            return;
        }
        if (is_building)
        {
            Options o;
            if (!parse_building(bytes, o, status))
                return;
            o.count = p.options.count;
            o.axis = p.options.axis;
            o.pitch = p.options.pitch;
            p.options = std::move(o);
            p.visible = p.dirty = true;
            status = "Loaded " + filename(target);
            return;
        }
        Document doc;
        if (!parse_project(bytes, doc, status))
            return;
        if (doc.entities.size() != 1 || !doc.terrains.empty())
        {
            status = filename(target) + " also holds entities or terrain. A template file holds brushes only; open it as a map instead.";
            return;
        }
        if (capture(p, std::move(doc.entities.front().brushes), false, status))
            status = "Loaded " + filename(target);
    }
}
enum Slot
{
    ModelSlot,
    FacadeSlot,
    BandSlot,
    RoofSlot
};
std::string short_name(const std::string &path)
{
    auto slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}
// shown: the logical edge the image is drawn at (models render 1:1 at it).
ID3D11ShaderResourceView *thumbnail(ID3D11Device *device, int slot, const std::string &value, float shown)
{
    if (value.empty())
        return nullptr;
    if (slot != ModelSlot) // the shared lit render through the material's own game shader (picker tiles' path)
        return static_cast<ID3D11ShaderResourceView *>(tool_kit::material_thumbnail(value, shown).image);
    auto model = map_assets_get_model(value);
    if (!model || !device)
        return nullptr;
    return map_model_thumbnail(device, model, map_assets_catalog_revision(), std::uint64_t(ImGui::GetFrameCount()),
                               ModelThumbnailPose::reference, {}, {}, 0, tool_kit::thumbnail_pixels(shown))
        .image;
}
// Building material slot: what it covers above the shared material picker, which opens beside the pane; accepts
// browser drags.
void material_slot(State &s, const char *id, const char *role, const char *choose, std::string &value)
{
    auto &p = s.presets;
    ImGui::PushID(id);
    ImGui::BeginGroup();
    ImGui::TextDisabled("%s", role);
    if (tool_kit::material_picker("material", choose, value, tool_kit::MaterialRole::World))
        p.dirty = p.visible = true;
    ImGui::EndGroup();
    if (ImGui::BeginDragDropTarget())
    {
        if (auto *payload = ImGui::AcceptDragDropPayload(map_asset_payload_type))
        {
            MapAssetSelection selection;
            std::string error;
            if (!decode_map_asset_drop(payload->Data, size_t(payload->DataSize), selection, error))
                s.status = error;
            else if (selection.kind != MapBrowserAssetKind::Material)
                s.status = "Drop a game material here.";
            else
            {
                value = selection.authoring_path;
                p.dirty = p.visible = true;
            }
        }
        ImGui::EndDragDropTarget();
    }
    ImGui::PopID();
}
// First asset the building still needs, as {slot, tier}; slot -1 when complete.
std::pair<int, int> missing_asset(const Panel &p, const Assets &assets)
{
    auto &b = p.options.building;
    bool floors = false;
    for (size_t i = 0; i < b.tiers.size(); ++i)
    {
        auto &t = b.tiers[i];
        floors |= !t.model;
        if (t.model && (t.asset.empty() || assets.model(t.asset).state == Resolved::Unusable))
            return {ModelSlot, int(i)};
    }
    auto bad = [&](const std::string &m) {
        return m.empty() || assets.material(m).state == Resolved::Unusable;
    };
    if (floors && bad(b.facade))
        return {FacadeSlot, -1};
    if (floors && b.band > 0 && bad(b.band_material))
        return {BandSlot, -1};
    if (b.roof > 0 && bad(b.roof_material))
        return {RoofSlot, -1};
    return {-1, -1};
}
void building_panel(State &s, ID3D11Device *device, const std::function<void(const char *, int &, int, int)> &number)
{
    auto &p = s.presets;
    auto &o = p.options;
    auto &b = o.building;
    ImGui::SeparatorText("Tiers, bottom to top");
    for (size_t i = 0; i < b.tiers.size(); ++i)
    {
        auto &t = b.tiers[i];
        ImGui::PushID(int(i));
        ImGui::TextDisabled("%s %zu", tier_role(i, b.tiers.size()), i + 1);
        const char *made_of[] = {"Model", "Brush floors"};
        int kind = t.model ? 0 : 1;
        if (rsr::ui::segmented("##made-of", &kind, made_of, 2))
        {
            t.model = kind == 0;
            p.dirty = true;
        }
        if (t.model)
        {
            // Real model thumbnails of the map's models; a pick arms the building hologram once it is complete.
            if (std::string picked; blend_paint::model_field(s, "tier-model-" + std::to_string(i), t.asset, picked, device))
            {
                t.asset = picked;
                p.dirty = p.arm = true;
            }
            number("Copies", t.repeat, 1, std::numeric_limits<int>::max());
            ImGui::SameLine();
            number("Rotation", t.yaw, 0, 359);
            if (Resolved r; !t.asset.empty() && (r = editor_assets().model(t.asset)).state == Resolved::Ready)
                ImGui::TextDisabled("Each copy is %.1f high", r.high.z - r.low.z);
        }
        else
        {
            number("Floors", t.repeat, 1, std::numeric_limits<int>::max());
            ImGui::SameLine();
            number("Floor height", t.height, 1, 65536);
            number("Setback", t.inset, 0, 65536);
            ImGui::SetItemTooltip("How far the walls of this tier stand back from the edge of the building");
        }
        ImGui::BeginDisabled(i == 0);
        const bool lower = ImGui::SmallButton("Move down");
        ImGui::SetItemTooltip("Swaps this tier with the one below it");
        ImGui::EndDisabled();
        if (lower && i > 0)
        {
            std::swap(b.tiers[i], b.tiers[i - 1]);
            p.dirty = true;
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(i + 1 >= b.tiers.size());
        const bool higher = ImGui::SmallButton("Move up");
        ImGui::SetItemTooltip("Swaps this tier with the one above it");
        ImGui::EndDisabled();
        if (higher && i + 1 < b.tiers.size())
        {
            std::swap(b.tiers[i], b.tiers[i + 1]);
            p.dirty = true;
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(b.tiers.size() < 2);
        const bool gone = ImGui::SmallButton("Remove");
        ImGui::EndDisabled();
        if (b.tiers.size() < 2 && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("A building needs at least 1 tier");
        if (gone && b.tiers.size() > 1)
        {
            b.tiers.erase(b.tiers.begin() + std::ptrdiff_t(i));
            p.dirty = true;
            ImGui::PopID();
            break;
        }
        ImGui::PopID();
    }
    if (ImGui::Button("Add tier", {-1, 0}))
    {
        // A new tier copies the one below the crown, so it can become a setback section.
        auto at = b.tiers.size() > 1 ? b.tiers.end() - 1 : b.tiers.end();
        auto copy = b.tiers.empty() ? Tier{} : *(at - (at == b.tiers.begin() ? 0 : 1));
        b.tiers.insert(at, std::move(copy));
        p.dirty = true;
    }
    bool floors = false;
    for (auto &t : b.tiers)
        floors |= !t.model;
    ImGui::SeparatorText("Size, walls and roof");
    number("Width", o.width, 1, 65536);
    ImGui::SameLine();
    number("Depth", o.depth, 1, 65536);
    if (s.geometry().selected && ImGui::Button("Take the size of the selection", {-1, 0}))
    {
        auto lo = s.geometry().low, hi = s.geometry().high;
        o.width = std::max(1, int(std::lround(hi.x - lo.x)));
        o.depth = std::max(1, int(std::lround(hi.y - lo.y)));
        p.origin = {(lo.x + hi.x) / 2, (lo.y + hi.y) / 2, lo.z};
        p.dirty = p.visible = true;
    }
    if (floors)
    {
        material_slot(s, "facade", "Facade and windows", "Choose a facade", b.facade);
        number("Band height", b.band, 0, 65536);
        ImGui::SameLine();
        number("Ledge", b.ledge, 0, 65536);
        if (b.band > 0)
            material_slot(s, "band", "Floor band", "Choose a floor band", b.band_material);
    }
    number("Roof cap", b.roof, 0, 65536);
    if (b.roof > 0)
        material_slot(s, "roof", "Roof", "Choose a roof", b.roof_material);
    // Elevation preview: the stack as it will be placed, top first.
    if (p.error.empty() && !p.dirty)
    {
        ImGui::SeparatorText("What it is made of, top to bottom");
        const float side = ImGui::GetFrameHeight() * 1.5f;
        if (b.roof > 0)
        {
            if (auto *image = thumbnail(device, RoofSlot, b.roof_material, side))
            {
                ImGui::Image((ImTextureID)(intptr_t)image, {side, side});
                ImGui::SameLine();
            }
            ImGui::Text("Roof cap  %d", b.roof);
        }
        for (size_t i = b.tiers.size(); i-- > 0;)
        {
            auto &t = b.tiers[i];
            if (auto *image = thumbnail(device, t.model ? ModelSlot : FacadeSlot, t.model ? t.asset : b.facade, side))
            {
                ImGui::Image((ImTextureID)(intptr_t)image, {side, side});
                ImGui::SameLine();
            }
            if (t.model)
                ImGui::Text("%s  %d x %s", tier_role(i, b.tiers.size()), t.repeat, short_name(t.asset).c_str());
            else
                ImGui::Text("%s  %d x floor %d, setback %d", tier_role(i, b.tiers.size()), t.repeat, t.height, t.inset);
        }
    }
}
// Starts the preset's placement hologram, or refreshes it after the panel regenerated the preset.
void hologram(State &s, bool start)
{
    auto &p = s.presets;
    std::vector<Brush> brushes;
    std::vector<Entity> entities;
    // The chosen class is kept: any model can be a static prop (the map build packs a static-prop version
    // of a model compiled without the static-prop flag).
    payload(p, model_place_class(s), brushes, entities);
    if (start)
        begin_placement(s, std::move(brushes), std::move(entities), PlaceHologram::BrushPreset);
    else if (s.place.source == PlaceHologram::BrushPreset && placing(s))
        update_placement(s, std::move(brushes), std::move(entities));
    else
        return;
    s.place.finish = [fits = p.preview.fits](std::vector<Brush> &world, std::vector<Entity> &,
                                             const std::function<Vec3(Vec3)> &to_world) {
        refit(fits, world, to_world);
    };
}
void panel(State &s, ID3D11Device *device, bool can_edit)
{
    auto &p = s.presets;
    p.frame = ImGui::GetFrameCount();
    // One shared browser of every preset of brushes, models or both; picking a shape opens its settings below.
    quick_presets_ui::browser(s, device);
    if (ImGui::Button("Models and materials of game maps", {-1, 0}))
    {
        s.authoring_page = preset_pool::page;
        return;
    }
    auto &ids = s.editor.selection();
    ImGui::BeginDisabled(ids.empty());
    const bool from_selection = ImGui::Button("Copy selected brushes");
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", ids.empty() ? "Select brushes in the map first"
                                            : "Makes a template of the selected brushes, to place or save");
    if (from_selection)
    {
        std::unordered_set<ObjectId> wanted(ids.begin(), ids.end());
        std::vector<Brush> source;
        if (!ids.empty())
            for (auto &b : s.editor.document().entities.front().brushes)
                if (wanted.contains(b.id))
                    source.push_back(b);
        if (source.empty() || source.size() != ids.size())
            s.status = "Only brushes of the world can become a template. Take entities and their brushes out of the selection.";
        else if (capture(p, std::move(source), true, s.status))
        {
            p.editing = true;
            s.status = "Copied. Press Place brushes, then click in the map.";
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Open file..."))
    {
        file(p, false, s.status);
        p.editing |= p.dirty;
    }
    if (p.editing && !place_ui::details_shown(s))
        settings(s, device, can_edit);
}
using NumberField = std::function<void(const char *, int &, int, int)>;
NumberField number_field(Panel &p)
{
    return [&p](const char *label, int &v, int lo, int hi) {
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .47f);
        if (ImGui::DragInt(label, &v, 1, lo, hi, "%d", ImGuiSliderFlags_AlwaysClamp))
        {
            v = std::clamp(v, lo, hi);
            p.dirty = p.visible = true;
        }
    };
}
void dimension_fields(State &s, const NumberField &number)
{
    auto &p = s.presets;
    auto &o = p.options;
    ImGui::SeparatorText("Dimensions");
    number("Width", o.width, 1, 16384);
    number("Depth", o.depth, 1, 16384);
    number("Height", o.height, 1, 16384);
    if (o.kind == Door || o.kind == Window || o.kind == Room)
        number("Thickness", o.thickness, 1, 1024);
    if (o.kind == Room && ImGui::Checkbox("Roof", &o.roof))
        p.dirty = true;
    if (o.kind == Steps)
    {
        number("Steps", o.steps, 1, 128);
        if (ImGui::Checkbox("Smooth ramp", &o.ramp))
            p.dirty = true;
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Adds an invisible ramp so players and NPCs do not bounce on every step. Bullets and "
                              "grenades still hit the steps.");
        if (o.ramp && o.steps > 1 && !p.dirty && p.error.empty() &&
            p.preview.brushes.size() == std::size_t(o.steps) * std::size_t(o.count))
            ImGui::TextDisabled("These stairs are too steep for a ramp");
    }
    ImGui::SeparatorText("Material");
    tool_kit::material_picker("shape-material", "Choose a material", s.material, tool_kit::MaterialRole::World);
}
void repeat_fields(Panel &p, const NumberField &number)
{
    auto &o = p.options;
    ImGui::SeparatorText("Repeat");
    number("Copies", o.count, 1, 128);
    if (o.count > 1)
    {
        for (int i = 0; i < 3; ++i)
        {
            if (i)
                ImGui::SameLine();
            if (ImGui::RadioButton(i == 0 ? "X" : i == 1 ? "Y" : "Z (stack)", &o.axis, i))
                p.dirty = true;
        }
        number("Spacing", o.pitch, 0, 65536);
        ImGui::TextDisabled("0 uses the template size");
    }
}
void place(State &s, Options options)
{
    auto &p = s.presets;
    p.editing = p.arm = false;
    p.options = std::move(options);
    const auto assets = editor_assets();
    if (generate(p, s.material, &assets))
        hologram(s, true);
    else
        s.status = p.error;
}
void placed_settings(State &s)
{
    auto &p = s.presets;
    const auto number = number_field(p);
    dimension_fields(s, number);
    repeat_fields(p, number);
    if (p.dirty || p.material != s.material)
    {
        const auto assets = editor_assets();
        if (generate(p, s.material, &assets))
            hologram(s, false);
    }
    if (!p.error.empty())
        ImGui::TextWrapped("%s", p.error.c_str());
}
void settings(State &s, ID3D11Device *device, bool can_edit)
{
    auto &p = s.presets;
    auto &o = p.options;
    rsr::ui::section_title(names[o.kind]);
    ImGui::SameLine(ImGui::GetContentRegionMax().x - ui::met().icon_button);
    if (ui::icon_button("##close-shape", ui::Icon::Close, "Close"))
    {
        p.editing = p.arm = false;
        return;
    }
    const NumberField number = number_field(p);
    const bool building = o.kind == Building;
    if (building)
        building_panel(s, device, number);
    else if (o.kind != Custom)
        dimension_fields(s, number);
    else
        ImGui::TextWrapped("%zu copied brushes. They keep their materials.", p.custom.size());
    repeat_fields(p, number);
    ImGui::SeparatorText("Position");
    ImGui::SetNextItemWidth(-1);
    double pos[] = {p.origin.x, p.origin.y, p.origin.z};
    if (ImGui::DragScalarN("##base", ImGuiDataType_Double, pos, 3, std::max(1.f, s.grid), nullptr, nullptr, "%.2f"))
    {
        p.origin = {pos[0], pos[1], pos[2]};
        p.visible = true;
    }
    ImGui::Checkbox("Preview", &p.visible);
    const auto assets = editor_assets();
    if (p.dirty || p.pending || p.material != s.material)
    {
        generate(p, s.material, &assets);
        p.visible = true;
        if (building)
            remember(o);
        if (p.error.empty())
            hologram(s, false);
    }
    // Saving goes into the shared Presets browser; the file export keeps the .rbrush and .rbuilding formats.
    auto save_row = [&] {
        const float half = (ImGui::GetContentRegionAvail().x - ui::met().space_xs) * .5f;
        if (ImGui::Button("Save as my template", {half, 0}))
            quick_presets_ui::save_generator(s);
        ImGui::SameLine(0, ui::met().space_xs);
        if (ImGui::Button("Export file", {half, 0}))
            file(p, true, s.status);
    };
    bool has_models = false;
    if (building)
        for (auto &t : o.building.tiers)
            has_models |= t.model;
    if (has_models)
    {
        model_picker::remember_place_class(s);
        model_placement_control(s);
    }
    if (building)
    {
        // Never place untextured shells: a missing or non-visible asset is named here and picked above.
        auto [slot, tier] = missing_asset(p, assets);
        if (slot >= 0)
        {
            const char *what = slot == ModelSlot    ? "Choose a model for tier "
                               : slot == FacadeSlot ? "Choose a facade"
                               : slot == BandSlot   ? "Choose a floor band"
                                                    : "Choose a roof";
            std::string label = what;
            if (slot == ModelSlot)
                label += std::to_string(tier + 1);
            if (!p.error.empty())
                ImGui::TextWrapped("%s", p.error.c_str());
            ImGui::TextDisabled("%s above, then the building can be placed", label.c_str()); // every asset is picked from its own thumbnail
            save_row();
            return;
        }
    }
    if (!p.error.empty())
    {
        ImGui::TextWrapped("%s", p.error.c_str());
        if (building)
            save_row();
        return;
    }
    // A shape picked in the browser arms its hologram the moment it has generated.
    if (p.arm && can_edit && !p.pending)
    {
        p.arm = false;
        hologram(s, true);
    }
    const auto span = p.preview.high - p.preview.low;
    if (building)
        ImGui::TextDisabled("%zu brushes, %zu models, %.1f high", p.preview.brushes.size(), p.preview.props.size(),
                            span.z);
    else
        ImGui::TextDisabled("%zu brushes, %.1f high", p.preview.brushes.size(), span.z);
    ImGui::BeginDisabled(!can_edit);
    if (ImGui::Button(building ? "Place building" : "Place brushes", {-1, 0}))
        hologram(s, true);
    ImGui::SetItemTooltip("Then click in the map. R turns, Shift keeps placing, Esc cancels");
    if (!building)
        RSR_TUT_TARGET("rebuild.create.presets.place");
    if (can_edit)
        place_drag_source(s, building ? "Building" : "Brushes", [&] { hologram(s, true); });
    if (!building && ImGui::Button("Create at this position", {-1, 0}))
    {
        if (insert(s.editor, p, s.status, model_place_class(s)))
        {
            const size_t n = p.preview.brushes.size() + p.preview.props.size();
            p.visible = false;
            s.move_tool = true;
            s.trigger_preview = false;
            s.selected_face.reset();
            changed(s);
            s.status = "Created " + std::to_string(n) + " objects. 1 Undo removes them all.";
        }
    }
    ImGui::EndDisabled();
    save_row();
}
bool active(const State &s)
{
    return s.authoring_page == page && s.presets.frame >= ImGui::GetFrameCount() - 1;
}
}

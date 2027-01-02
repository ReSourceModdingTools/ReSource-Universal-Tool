/* The Material tab as it opens: the materials of the game at the left, the live preview over the textures in the middle,
   the settings most materials need at the right. "More settings" opens the full workspace (MdSimple::details), which
   holds every other command. Both work on the same material. */
void redesign_set_state_word(J &state, const char *key, std::uint64_t word)
{
    auto &v = state[key];
    if (v.IsString())
    {
        char text[24];
        std::snprintf(text, sizeof text, "0x%llX", static_cast<unsigned long long>(word));
        v.SetString(text, state.GetAllocator());
    }
    else
        v.SetUint64(word);
}
/* Two-sided is said twice: the cull mode in bits 1 and 2 of the rasterizer flags (1 draws both sides, 3 hides the back)
   and glue flag bit 7. Both follow the switch; the other bits stay. */
void redesign_render_states(ShaderWorkspace &w)
{
    constexpr std::uint64_t cullBits = 3u << 1, noCull = 1u << 7;
    J state, reference;
    state.Parse(w.renderState.c_str());
    if (state.HasParseError())
        return;
    const auto raster = redesign_state_word(state, "rasterizerFlags"), glue = redesign_state_word(state, "glueFlags"),
               glue2 = redesign_state_word(state, "glueFlags2");
    const unsigned cull = raster ? material_rasterizer_cull(std::uint16_t(*raster)) : 0;
    if (!cull && !glue && !glue2)
        return;
    look::heading("Render states");
    if (glue2)
    {
        constexpr std::uint64_t noShadows = 1u << 3;
        bool cast = !(*glue2 & noShadows);
        if (look::toggle("Cast shadows", &cast))
        {
            redesign_set_state_word(state, "glueFlags2", cast ? *glue2 & ~noShadows : *glue2 | noShadows);
            w.renderState = json(state);
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("A model has no shadow only when none of its materials cast one");
    }
    if (cull)
    {
        bool both = cull == 1;
        if (look::toggle("Two-sided", &both))
        {
            std::uint64_t mode = 1;
            if (!both)
            {
                // The side the game material hides, when it hides one.
                reference.Parse(w.reference.c_str());
                const auto was = reference.HasParseError() ? std::nullopt : redesign_state_word(reference, "rasterizerFlags");
                mode = was ? material_rasterizer_cull(std::uint16_t(*was)) : 0;
                if (mode < 2)
                    mode = 3;
            }
            redesign_set_state_word(state, "rasterizerFlags", (*raster & ~cullBits) | mode << 1);
            if (glue)
                redesign_set_state_word(state, "glueFlags", both ? *glue | noCull : *glue & ~noCull);
            w.renderState = json(state);
        }
    }
    if (glue)
    {
        const char *const said = material_draws_translucent(std::uint32_t(*glue)) ? "Yes, set by the shader" : "No, set by the shader";
        look::field("Translucent", ImGui::CalcTextSize(said).x / look::sc());
        ImGui::TextUnformatted(said);
    }
}
/* Only the name has to be known before anything is written; MdSaveTarget finds the package and the folder. */
bool redesign_target_known(State &s)
{
    return !shader_field(s, "material") || !shader_value(s, "material").empty();
}
void redesign_save(State &s, ShaderWorkspace &w, bool pack)
{
    auto &v = redesign_simple();
    v.pack = pack;
    if (redesign_target_known(s))
        w.cmd = pack ? ShaderCmd::SavePack : ShaderCmd::SaveProject;
    else
        v.openPack = true;
}
void redesign_popups(State &s, ShaderWorkspace &w)
{
    auto &v = redesign_simple();
    const auto &m = ui::met();
    constexpr const char *target = "Package and folder", *revert = "Revert all changes";
    if (std::exchange(v.openPack, false))
        ImGui::OpenPopup(target);
    if (std::exchange(v.openRevert, false))
        ImGui::OpenPopup(revert);
    ImGui::SetNextWindowSize({560 * m.scale, 0});
    if (ImGui::BeginPopupModal(target, nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings))
    {
        for (const char *name : {"material", "package", "output"})
            shader_option(s, name);
        ImGui::PushTextWrapPos(0);
        ImGui::TextDisabled("Without a package, it gets the name of the material. Without a folder, or when the folder "
                            "is there already, RUT makes a new one.");
        ImGui::PopTextWrapPos();
        const float width = look::share(2);
        if (ui::primary_button(v.pack ? "Pack into RPAKs" : "Save", ui::Icon::RePackage, {width, 0},
                               redesign_target_known(s)))
        {
            w.cmd = v.pack ? ShaderCmd::SavePack : ShaderCmd::SaveProject;
            ImGui::CloseCurrentPopup();
        }
        redesign_tip(redesign_target_known(s), "Give the material a name first");
        ImGui::SameLine();
        if (ui::secondary_button("Cancel", ui::Icon::None, {width, 0}) || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::SetNextWindowSize({460 * m.scale, 0});
    if (ImGui::BeginPopupModal(revert, nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings))
    {
        ImGui::TextWrapped("The textures, parameters and render states go back to those of the game material. "
                           "Your image files stay as they are.");
        const float width = look::share(2);
        if (ui::primary_button("Revert all", ui::Icon::Refresh, {width, 0}))
        {
            for (auto &tex : w.textures)
                tex.dds.clear();
            if (w.edits.MemberCount())
            {
                w.edits.RemoveAllMembers();
                ++w.uberRev;
            }
            w.cmd = ShaderCmd::ResetReference;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ui::secondary_button("Cancel", ui::Icon::None, {width, 0}) || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}
/* Returns the kind of material to go on with: Material, Particle or Opaque. */
int redesign_simple_header(State &s, ShaderWorkspace &w)
{
    auto &v = redesign_simple();
    const auto &m = ui::met();
    int flow = w.materialTab;
    ui::Module next = ui::Module::ReDesign;
    ui::area_header_begin("redesign-simple-hdr", ui::Module::ReDesign, &next);
    if (ui::header_menu_begin("File"))
    {
        if (ImGui::MenuItem("Open design..."))
            w.fields["md-command"] = "open-design";
        if (ImGui::MenuItem("Save design..."))
            w.fields["md-command"] = "save-design";
        if (ImGui::MenuItem("Open material file...", nullptr, false, flow == 0))
            w.cmd = ShaderCmd::LoadMaterial;
        ImGui::Separator();
        static const char *const flows[] = {"Material", "Particle", "Opaque"};
        for (int i = 0; i < 3; ++i)
            if (ImGui::MenuItem(flows[i], nullptr, flow == i))
                flow = i;
        ImGui::Separator();
        if (ImGui::MenuItem("Validate material", nullptr, false, flow == 0))
            w.cmd = ShaderCmd::Validate;
        if (ImGui::MenuItem("Package and folder..."))
        {
            v.pack = true;
            v.openPack = true;
        }
        if (ImGui::MenuItem("Log"))
        {
            v.details = w.props = true;
            w.designTab = 3;
        }
        if (ImGui::MenuItem("More settings"))
            v.details = true;
        ui::header_menu_end();
    }
    if (shader_field(s, "material"))
    {
        auto &name = shader_value(s, "material");
        ImGui::SetNextItemWidth(
            std::clamp(ImGui::CalcTextSize(name.c_str()).x + 2 * m.space_m, 160 * m.scale, 340 * m.scale));
        ImGui::InputTextWithHint("##material-name", "Material name", &name);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("The name of the material");
    }
    redesign_tabs(ui::Module::ReDesign, next);
    ui::HeaderTail tail;
    tail.secondary_label = "Save";
    tail.primary_label = "Pack into RPAKs";
    tail.primary_icon = ui::Icon::RePackage;
    tail.primary_tooltip = "Save the material and pack it into RPAKs";
    const int r = ui::area_header_end(tail);
    if (r & ui::HeaderSecondaryClicked)
        redesign_save(s, w, false);
    if (r & ui::HeaderPrimaryClicked)
        redesign_save(s, w, true);
    if (next != ui::Module::ReDesign)
        w.pendingModule = int(next);
    return flow;
}
void redesign_simple_list(ShaderWorkspace &w, ImVec2 size)
{
    const auto &m = ui::met();
    look::begin_area("redesign-simple-list", size, true);
    redesign_library_index(w);
    look::heading("Materials", w.library_items.empty() ? "" : std::to_string(w.library_items.size()), true);
    ui::search_field("##simple-filter", w.filter, int(sizeof w.filter), "Search materials", nullptr,
                     ImGui::GetContentRegionAvail().x);
    redesign_library_status();
    static std::vector<int> shown;
    static std::string filter;
    static std::uint64_t version = 0, shownVersion = 0;
    static look::Rows rows;
    if (version != w.libraryVersion || filter != w.filter)
    {
        version = w.libraryVersion;
        filter = w.filter;
        shown.clear();
        ++shownVersion;
        for (int i = 0; i < int(w.library_items.size()); ++i)
            if (contains_nocase(w.library_items[i].label.c_str(), w.filter) ||
                contains_nocase(w.library_items[i].family.c_str(), w.filter))
                shown.push_back(i);
    }
    ImGui::BeginChild("rows");
    if (shown.empty() && !w.library_items.empty())
        ImGui::TextUnformatted("No material has this name. Clear the search to see all of them.");
    constexpr float high = 76;
    const float gap = 8 * m.scale;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {gap, gap});
    const auto texts = [&](size_t line) {
        const auto &it = w.library_items[shown[line]];
        return std::pair{it.label.substr(it.label.find_last_of("/\\") + 1), it.family};
    };
    rows.draw(shown.size(), shownVersion, high, gap, texts, [&](size_t line) {
            const auto &it = w.library_items[shown[line]];
            const auto name = texts(line).first;
            std::string failure;
            ImGui::PushID(shown[line]);
            if (look::row("row", name, it.family, it.name == w.referenceName, high, [&](ImVec2 a, ImVec2 b) {
                    MaterialPreviewRequest req;
                    if (!shader_native_request(it, MaterialPreviewShape::Sphere, req))
                        return;
                    const auto pixels =
                        unsigned(std::ceil((b.x - a.x) * ImGui::GetIO().DisplayFramebufferScale.x));
                    const auto res = material_preview_thumb(req, pixels);
                    if (res.ready)
                        look::dl()->AddImage(res.texture, a, b);
                    else if (res.failed)
                    {
                        failure = material_preview_failure(req, pixels);
                        ui::missing_picture(look::dl(), a, b);
                    }
                    else
                        w.previewPending = true;
                }))
            {
                w.cmd = ShaderCmd::LoadLibrary;
                w.cmdArg = shown[line];
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s%s%s", it.label.c_str(), failure.empty() ? "" : "\n", failure.c_str());
            ImGui::PopID();
        });
    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::EndChild();
}
ui::ThumbResult redesign_slot_thumb(ShaderWorkspace &w, const DesignSlot &slot)
{
    if (!slot.path->empty())
        return ui::thumbnail(shader_thumb_key(w, *slot.path), [&] {
            ui::ThumbSource src;
            src.file = path_utf8(*slot.path);
            src.label = *slot.path;
            return src;
        });
    if (slot.guid)
        return ui::thumbnail(shader_game_thumb_key(slot.guid), [&] { return shader_game_thumb_source(w, slot.guid); });
    return {};
}
void redesign_pick(ShaderWorkspace &w, const std::vector<DesignSlot> &slots, int i)
{
    w.slot = i;
    w.cmd = ShaderCmd::PickSlot;
    w.cmdArg = slots[i].texture;
}
void redesign_simple_bench(ShaderWorkspace &w, const std::vector<DesignSlot> &slots, ImVec2 size)
{
    const float s = look::sc(), gap = 14 * s;
    look::begin_area("redesign-simple-bench", size, true, 24);
    const ImVec2 a = ImGui::GetWindowPos();
    look::fill(a, {a.x + size.x, a.y + 3 * s}, look::kEdge);
    ImGui::BeginChild("cards", {0, 0}, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    if (slots.empty())
        ImGui::TextWrapped("%s", w.materialTab == 0 ? "Choose a material to see its textures"
                                                    : "The textures of the shader show here");
    const ImVec2 at = ImGui::GetCursorScreenPos();
    for (int i = 0; i < int(slots.size()); ++i)
    {
        const auto &slot = slots[i];
        const bool empty = slot.path->empty() && !slot.guid;
        char caption[40];
        redesign_caption(caption, sizeof caption, slot.role);
        ImGui::PushID(i);
        ImGui::SetCursorScreenPos({at.x + float(i) * (160 * s + gap), at.y});
        const bool hit = look::card("card", caption, slot.path->empty() ? "" : "Yours", w.slot == i, {160 * s, 176 * s},
                                    [&](ImVec2 p, ImVec2 q) {
                                        if (empty)
                                        {
                                            const auto note = look::type(look::Face::Body, 16);
                                            const std::string text = "Choose or drop";
                                            look::text(note, {(p.x + q.x - look::width(note, text)) * .5f, p.y}, q.y - p.y,
                                                       look::kPanelDim, text);
                                            return;
                                        }
                                        if (!ImGui::IsRectVisible(p, q))
                                            return;
                                        const auto res = redesign_slot_thumb(w, slot);
                                        const float side = std::min(q.x - p.x, q.y - p.y);
                                        const ImVec2 c{(p.x + q.x - side) * .5f, (p.y + q.y - side) * .5f};
                                        if (res.ready)
                                            look::dl()->AddImage(res.texture, c, {c.x + side, c.y + side});
                                        else if (res.failed)
                                            ui::missing_picture(look::dl(), p, q);
                                        else
                                            w.previewPending = true;
                                    });
        const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
        if (hit && empty)
            redesign_pick(w, slots, i);
        else if (hit)
            w.slot = i;
        if (hovered && ui::drag_active())
            w.dropSlot = i;
        else if (hovered && !empty)
        {
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                redesign_simple().large = true;
            ImGui::SetTooltip("%s", slot.path->empty() ? shader_game_texture_name(w, slot.guid).c_str() : slot.path->c_str());
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::EndChild();
}
/* The model of the preview: the chosen one while it uses the material, else the first. */
const MaterialModel *redesign_model(const std::vector<MaterialModel> &models)
{
    const auto it = std::find_if(models.begin(), models.end(),
                                 [&](const MaterialModel &each) { return each.name == redesign_simple().model; });
    return it != models.end() ? &*it : models.empty() ? nullptr : &models.front();
}
void redesign_simple_models(ShaderWorkspace &w, const ShaderLibraryItem &material)
{
    auto &v = redesign_simple();
    const auto &m = ui::met();
    const auto &found = models_with_material(material.guid);
    look::heading("Models using this material", found.reading ? "" : std::to_string(found.models.size()));
    if (found.models.empty())
    {
        w.previewPending |= found.reading;
        ImGui::PushTextWrapPos(0);
        ImGui::TextDisabled("%s", found.reading         ? "Reading the models"
                                  : found.error.empty() ? "None in the installed game"
                                                        : found.error.c_str());
        ImGui::PopTextWrapPos();
        ImGui::Dummy({0, m.space_xs});
        return;
    }
    constexpr float high = 64;
    const float gap = 6 * m.scale, line = high * m.scale + gap;
    const auto *shown = v.onModel ? redesign_model(found.models) : nullptr;
    static look::Rows rows;
    static std::string shownFor;
    static std::uint64_t version = 0;
    std::string now = w.referenceName + (found.reading ? "*" : "") + std::to_string(found.models.size());
    if (shownFor != now)
        shownFor = std::move(now), ++version;
    const auto texts = [&](size_t i) {
        const auto &full = found.models[i].name;
        const auto cut = full.find_last_of("/\\") + 1, dot = full.rfind('.');
        return std::pair{full.substr(cut, dot == std::string::npos || dot < cut ? dot : dot - cut), full.substr(0, cut ? cut - 1 : 0)};
    };
    // 3 and a half, so that a longer list looks like one.
    const float all = rows.version == version ? rows.tops.back() : float(found.models.size()) * line;
    ImGui::BeginChild("material-models", {0, std::min(3.5f * line, all)});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {gap, gap});
    rows.draw(found.models.size(), version, high, gap, texts, [&](size_t i) {
            const auto &model = found.models[i];
            const auto [name, folder] = texts(i);
            ImGui::PushID(int(i));
            if (look::row("row", name, folder, shown == &model, high, [&](ImVec2 a, ImVec2 b) {
                              MaterialPreviewRequest r;
                              std::string error;
                              if (!material_model_request(model, r, error))
                              {
                                  if (error.empty())
                                      w.previewPending = true;
                                  else
                                      ui::missing_picture(look::dl(), a, b);
                                  return;
                              }
                              const auto thumb = material_preview_thumb(r, unsigned(std::max(1.f, b.x - a.x)));
                              if (thumb.ready)
                                  look::dl()->AddImage(thumb.texture, a, b);
                              else if (thumb.failed)
                                  ui::missing_picture(look::dl(), a, b);
                              else
                                  w.previewPending = true;
                          }))
            {
                v.model = model.name;
                v.onModel = true;
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", model.name.c_str());
            ImGui::PopID();
        });
    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::Dummy({0, m.space_xs});
}
void redesign_simple_centre(ShaderWorkspace &w, const std::vector<DesignSlot> &slots, ImVec2 size)
{
    auto &v = redesign_simple();
    const auto &m = ui::met();
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const bool back = ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !ImGui::GetIO().WantTextInput &&
                      !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup);
    if (v.large && redesign_sync_view(w, slots))
    {
        ImGui::BeginChild("redesign-simple-texture", size, 0, ImGuiWindowFlags_NoScrollbar);
        if (ui::secondary_button("Back to the material", ui::Icon::ChevronLeft) || back)
            v.large = false;
        ui::texture_inspector("redesign-simple-inspector", w.view, ImGui::GetContentRegionAvail());
        ImGui::EndChild();
        return;
    }
    if (v.full && back)
        v.full = false;
    // The bench holds 1 line of cards, its padding and the bar that scrolls them.
    const float bench = v.full ? 0.f : std::round((176 + 2 * 14) * m.scale + ImGui::GetStyle().ScrollbarSize);
    const float h = std::max(1.f, size.y - bench);
    ImGui::BeginChild("redesign-simple-stage", {size.x, h}, 0,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    shader_stage("##simple-stage", w, {size.x, h});
    const float bar = m.control_h + 2 * m.space_m;
    const auto *ref = w.materialTab == 0 ? shader_current_reference(w) : nullptr;
    const auto *model = ref ? redesign_model(models_with_material(ref->guid).models) : nullptr;
    const ImVec2 at{o.x, o.y + bar}, area{size.x, std::max(1.f, h - bar)};
    MaterialPreviewRequest request;
    std::string error;
    if (!model || !v.onModel)
        redesign_preview(w, slots, at, area, w.mesh);
    else if (material_model_request(*model, request, error))
        redesign_preview(w, slots, at, area, w.mesh, &request);
    else
    {
        w.previewPending |= error.empty();
        const std::string said = error.empty() ? "Opening the model" : "The model did not open. " + error;
        ImGui::SetCursorScreenPos({at.x + m.space_l, at.y + area.y * .5f});
        ImGui::PushTextWrapPos(size.x - m.space_l);
        ImGui::TextUnformatted(said.c_str());
        ImGui::PopTextWrapPos();
    }
    ImGui::SetCursorScreenPos({o.x + m.space_l, o.y + m.space_m});
    static const char *const shapes[] = {"Model", "Sphere", "Cube"};
    static const ui::Icon icons[] = {ui::Icon::ReMDL, ui::Icon::Sphere, ui::Icon::Cube};
    const int skip = model ? 0 : 1; // no Model without one
    int shape = (model && v.onModel ? 0 : 1 + w.mesh) - skip;
    if (ui::segmented("shape", &shape, shapes + skip, 3 - skip, icons + skip))
    {
        v.onModel = model ? shape == 0 : v.onModel;
        if (shape + skip)
            w.mesh = shape + skip - 1;
    }
    static float fullW = 0;
    ImGui::SetCursorScreenPos({o.x + size.x - m.space_l - fullW, o.y + m.space_m});
    if (ui::secondary_button(v.full ? "Back" : "Full view", v.full ? ui::Icon::ChevronLeft : ui::Icon::Maximize))
        v.full = !v.full;
    fullW = ImGui::GetItemRectSize().x;
    ImGui::EndChild();
    if (bench > 0)
    {
        ImGui::SetCursorScreenPos({o.x, o.y + h});
        redesign_simple_bench(w, slots, {size.x, bench});
    }
}
/* "W x H" of the texture of the chosen slot, empty until it is read. */
std::string redesign_texture_size(ShaderWorkspace &w, const std::vector<DesignSlot> &slots)
{
    auto &v = redesign_simple();
    if (!redesign_sync_view(w, slots))
        return {};
    if (v.sizeOf != w.viewPath)
    {
        unsigned width = 0, height = 0;
        if (w.view.source.dds)
        {
            try
            {
                const auto info = ui::texture_source_info(w.view.source);
                width = info.width;
                height = info.height;
            }
            catch (const std::exception &)
            {
                return "Cannot be read"; // View large says why
            }
        }
        else
        {
            const auto res = redesign_slot_thumb(w, slots[w.slot]);
            width = res.width;
            height = res.height;
        }
        if (!width)
            return {};
        v.sizeOf = w.viewPath;
        v.sizeText = std::to_string(width) + " x " + std::to_string(height);
    }
    return v.sizeText;
}
void redesign_simple_settings(State &s, ShaderWorkspace &w, const std::vector<DesignSlot> &slots, ImVec2 size)
{
    auto &v = redesign_simple();
    const auto &m = ui::met();
    const int tab = w.materialTab;
    look::begin_area("redesign-simple-settings", size, false, 24);
    const float foot = m.button_h + ImGui::GetStyle().ItemSpacing.y;
    ImGui::BeginChild("scroll", {0, std::max(1.f, ImGui::GetContentRegionAvail().y - foot)});
    if (!slots.empty())
    {
        const auto &slot = slots[w.slot];
        const bool own = !slot.path->empty(), any = own || slot.guid;
        char caption[40];
        redesign_caption(caption, sizeof caption, slot.role);
        look::ticket("Selected texture", any ? redesign_texture_size(w, slots) : "Empty", caption);
        const float width = look::share(3);
        if (ui::secondary_button(any ? "Replace" : "Choose", ui::Icon::None, {width, 0}))
            redesign_pick(w, slots, w.slot);
        ImGui::SameLine();
        if (ui::secondary_button("View large", ui::Icon::None, {width, 0}, any))
            v.large = true;
        redesign_tip(any, "This slot has no texture yet");
        ImGui::SameLine();
        if (ui::secondary_button("Clear", ui::Icon::None, {width, 0}, own))
            slot.path->clear();
        redesign_tip(own, any ? "This is the texture of the game" : "This slot has no texture yet",
                     "Takes your texture out. Your file stays");
        ImGui::Dummy({0, m.space_xs});
    }
    if (const auto *ref = tab == 0 ? shader_current_reference(w) : nullptr)
        redesign_simple_models(w, *ref);
    look::heading("Material");
    if (tab == 0)
        shader_option(s, "type");
    if (tab == 1)
        redesign_tint(w);
    else
    {
        md_shader_source(s, w);
        look::heading("Parameters", shader_has_fields(w) ? std::to_string(w.uberDoc["fields"].Size()) : "");
        if (shader_has_fields(w))
            shader_uber_fields(w, true);
        const float width = look::share(2);
        const bool canLoad = shader_field(s, "shaderset") && !shader_value(s, "shaderset").empty();
        if (ui::secondary_button("Load parameters", ui::Icon::None, {width, 0}, canLoad))
            w.cmd = ShaderCmd::LoadUber;
        redesign_tip(canLoad, "Choose File above and its shader set (.msw) first");
        ImGui::SameLine();
        if (ui::secondary_button("Edit parameters", ui::Icon::None, {width, 0}))
            w.cmd = ShaderCmd::EditUber;
        ImGui::Dummy({0, m.space_xs});
    }
    if (tab == 0)
        redesign_render_states(w);
    ImGui::EndChild();
    const float width = look::share(2);
    const bool changed =
        w.edits.MemberCount() || w.renderState != w.reference ||
        std::any_of(w.textures.begin(), w.textures.end(), [](const auto &tex) { return !tex.dds.empty(); });
    if (ui::secondary_button("Revert all", ui::Icon::Refresh, {width, 0}, tab != 1 && changed))
        v.openRevert = true;
    redesign_tip(tab != 1 && changed, tab == 1 ? "A particle material does not start from a game material"
                                               : "Nothing has been changed yet");
    ImGui::SameLine();
    if (ui::secondary_button("More settings", ui::Icon::None, {width, 0}))
        v.details = true;
    ImGui::EndChild();
}
void redesign_draw_simple(State &s, ShaderWorkspace &w)
{
    const auto &m = ui::met();
    const ImVec2 origin = ImGui::GetCursorScreenPos(), avail = ImGui::GetContentRegionAvail();
    const float headerH = m.header_h + m.strip_h, statusH = std::round(m.row_h * .8f);
    const float h = std::max(120.f, avail.y - headerH - statusH);
    ImGui::BeginChild("redesign-simple-toolbar", {avail.x, headerH}, 0,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    // A change of kind waits until the page is drawn, so every control sees the same slots.
    const int flow = redesign_simple_header(s, w);
    ImGui::EndChild();
    const auto slots = redesign_slots(s, w);
    w.slot = std::clamp(w.slot, 0, std::max(0, int(slots.size()) - 1));
    const ImVec2 top{origin.x, origin.y + headerH};
    const bool full = redesign_simple().full;
    const auto panes = ui::pane_sides(
        top, {avail.x, h}, {full ? nullptr : "redesign.simple.list", 320 * m.scale, ui::pane_list_least()},
        {full ? nullptr : "redesign.simple.settings", 440 * m.scale, ui::pane_props_least()}, ui::pane_form_least());
    if (!full)
    {
        ImGui::SetCursorScreenPos(top);
        redesign_simple_list(w, {panes.first, h});
    }
    ImGui::SetCursorScreenPos({top.x + panes.first, top.y});
    redesign_simple_centre(w, slots, {panes.rest, h});
    if (!full)
    {
        ImGui::SetCursorScreenPos({top.x + panes.first + panes.rest, top.y});
        redesign_simple_settings(s, w, slots, {panes.second, h});
    }
    ImGui::SetCursorScreenPos({origin.x, top.y + h});
    shader_status_bar(s, w, statusH, true);
    redesign_popups(s, w);
    if (flow != w.materialTab)
    {
        w.materialTab = flow;
        w.designTab = 0;
    }
}

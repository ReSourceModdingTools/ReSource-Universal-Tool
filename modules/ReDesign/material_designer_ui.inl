// Material designer UI (legacy ReDesign layout and game material library).
// Merge 2026-12-19 split (research/merge-20261219/SPEC.md). Owner: P8 material designer UI. Included by universal_shader_ui.inl in a fixed order.

/* ---------------------------------------------------------------- ReDesign (ui3 M7, design 4.6) */
bool shader_native_request(const ShaderLibraryItem &it, MaterialPreviewShape shape, MaterialPreviewRequest &r)
{
    if (it.packs.empty() || !it.guid)
        return false;
    r.packages = it.packs;
    r.guid = it.guid;
    r.shape = shape;
    return true;
}
/* Adds the texture names the material's own shader declares ($textureTypes), so its slots show what they hold. */
std::string shader_name_slots(const std::string &text, const std::vector<MaterialTextureSlot> &slots)
{
    J doc;
    doc.Parse(text.c_str());
    if (doc.HasParseError() || !doc.IsObject() || doc.HasMember("$textureTypes"))
        return text;
    auto &a = doc.GetAllocator();
    V types(rapidjson::kObjectType);
    for (const auto &slot : slots)
        if (slot.guid && !slot.name.empty())
            types.AddMember(V(std::to_string(slot.slot).c_str(), a), V(slot.name.c_str(), a), a);
    doc.AddMember("$textureTypes", types, a);
    return json(doc);
}
void shader_load_library(State &s, ShaderWorkspace &w, int index, bool adopt)
{
    if (index < 0 || index >= int(w.library_items.size()))
        return;
    auto &it = w.library_items[index];
    if (!it.family.empty() && shader_field(s, "type")) // Buffers loads the shared material through its own tool
        shader_value(s, "type") = it.family;
    auto job = std::make_shared<ShaderRefJob>();
    job->family = it.family;
    job->name = it.name;
    job->adopt = adopt;
    w.refJob = job;
    w.referenceName = it.name;
    rsr::map::Worker([job, packs = it.packs, guid = it.guid] {
        try
        {
            std::vector<Package> loaded;
            for (const auto &p : packs)
                loaded.push_back(open_rpak_mapped(p));
            for (const auto &pkg : loaded)
                for (const auto &a : pkg.assets)
                {
                    if (a.guid != guid)
                        continue;
                    auto out = export_material(pkg, a);
                    for (auto &f : out.files)
                        if (lower(path_text(path_utf8(f.path).extension())) == ".json")
                        {
                            job->text = shader_name_slots({f.bytes.begin(), f.bytes.end()},
                                                          material_texture_slots(loaded, pkg, a));
                            job->done = true;
                            return;
                        }
                    throw Error("This material could not be read from the game files");
                }
            throw Error("This material is no longer in the game files. Open RUT again to read them anew");
        }
        catch (const std::exception &e)
        {
            job->error = e.what();
        }
        job->done = true;
    }).detach();
}
ShaderLibraryItem *shader_current_reference(ShaderWorkspace &w)
{
    for (auto &it : w.library_items)
        if (it.name == w.referenceName)
            return &it;
    return nullptr;
}
void stage_asset(State &, const std::string &, bool);
bool redesign_texture_file(const std::string &path)
{
    const auto ext = lower(path_text(path_utf8(path).extension()));
    return ext == ".dds" || ext == ".png" || ext == ".tga";
}

float redesign_row_wrap(float width)
{
    const auto &m = ui::met();
    return std::max(1.f, width - (m.space_s + m.thumb + m.space_m) - m.space_m);
}
float redesign_row_height(const char *title, float width)
{
    const auto &m = ui::met();
    const float textH = ImGui::CalcTextSize(title, nullptr, false, redesign_row_wrap(width)).y;
    return std::max(m.thumb, textH + m.type_small + m.space_xs) + 2 * m.space_s;
}
// Wrap long asset names at their actual available width. Only request visible thumbnails.
bool redesign_row(ui::ThumbRow row, const char *path, const ShaderLibraryItem *item = nullptr)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    // Preview failure reason (missing package or the renderer's error) replaces the subtitle and leads the tooltip.
    std::string failure;
    if (item && ImGui::IsRectVisible({ImGui::GetContentRegionAvail().x, m.thumb}))
    {
        MaterialPreviewRequest req;
        if (shader_native_request(*item, MaterialPreviewShape::Sphere, req))
        {
            const auto pixels = unsigned(std::ceil(m.thumb * ImGui::GetIO().DisplayFramebufferScale.x));
            const auto res = material_preview_thumb(req, pixels);
            ui::apply_thumb(row, res);
            if (res.failed)
                failure = material_preview_failure(req, pixels);
        }
        if (!failure.empty())
        {
            row.status = failure.c_str();
            row.status_tone = ui::Tone::Err;
        }
    }
    const float width = ImGui::GetContentRegionAvail().x;
    const float inset = m.space_s + m.thumb + m.space_m;
    const float wrap = redesign_row_wrap(width);
    const char *title = row.title;
    const char *subtitle = row.status ? row.status : row.subtitle;
    const float textH = ImGui::CalcTextSize(title, nullptr, false, wrap).y;
    const float h = redesign_row_height(title, width);
    const auto pos = ImGui::GetCursorScreenPos();
    const auto &clip = ImGui::GetCurrentWindow()->ClipRect;
    const bool partial = h * 2 < clip.GetHeight() && (pos.y < clip.Min.y || pos.y + h > clip.Max.y);
    if (partial || !ImGui::IsRectVisible({width, h}))
    {
        ImGui::Dummy({width, h});
        return false;
    }
    const bool pressed = ImGui::InvisibleButton("row", {std::max(1.f, width), h});
    const bool hover = ImGui::IsItemHovered();
    auto *draw = ImGui::GetWindowDrawList();
    if (row.selected || hover)
        draw->AddRectFilled(pos, {pos.x + width, pos.y + h}, row.selected ? t.accent_soft : t.hover, m.radius_m);
    const float y = pos.y + (h - textH - m.type_small - m.space_xs) * .5f;
    draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {pos.x + inset, y}, t.text, title, nullptr, wrap);
    const auto color = !row.status                        ? t.dim
                       : row.status_tone == ui::Tone::Err ? t.err
                       : row.status_tone == ui::Tone::Ok  ? t.ok
                                                          : t.accent;
    ui::push_font_small();
    ui::text_fit(draw, {pos.x + inset, y + textH + m.space_xs}, pos.x + width - m.space_s, color, subtitle);
    ui::pop_font();
    if (hover)
    {
        if (failure.empty())
            ImGui::SetTooltip("%s", path);
        else
            ImGui::SetTooltip("%s\n%s", path, failure.c_str());
    }
    if (row.has_texture)
        draw->AddImage(row.texture, {pos.x, pos.y + (h - m.thumb) * .5f},
                       {pos.x + m.thumb, pos.y + (h + m.thumb) * .5f});
    else
        ui::draw_icon(draw, row.icon, {pos.x + m.thumb * .5f, pos.y + h * .5f}, m.thumb * .6f, t.dim);
    return pressed;
}
/* Brings the rows up to date with the library RUT makes from the installed game (formats/material_references.hpp); the
   first use starts making it. Shared by the list, the starting type and --ui-capture. */
void redesign_library_index(ShaderWorkspace &w)
{
    const auto version = material_references_status().version; // first: a read that ends meanwhile is taken next time
    const auto references = material_references();
    if (w.libraryVersion == version)
        return;
    w.libraryVersion = version;
    w.library_items.clear();
    if (!references)
        return;
    std::set<std::string> names;
    for (const auto &r : *references)
    {
        ShaderLibraryItem item;
        item.family = r.group.family;
        item.label = item.name = r.group.material;
        if (!names.insert(item.name).second) // the same material in a package with another shader
            names.insert(item.name += " " + hex64(r.group.shader_set));
        item.guid = r.group.guid;
        item.packs = r.packages;
        w.library_items.push_back(std::move(item));
    }
}
/* How far the library is, why there is none, or which game materials it lacks. */
void redesign_library_status()
{
    const auto now = material_references_status();
    if (now.reading)
    {
        rsr::ui::hint("Reading game materials");
        if (now.total)
        {
            rsr::ui::hint((std::to_string(now.done) + " of " + std::to_string(now.total) + " packages").c_str());
            ui::progress_bar(float(now.done) / float(now.total));
        }
    }
    else if (!now.failure.empty())
        rsr::ui::hint(("The game materials could not be read. " + now.failure).c_str());
    else if (!now.notice.empty())
        ui::chip("Some materials could not be read", ui::Tone::Warn, true, now.notice.c_str());
}
// Screen rectangle of the rows drawn since the mark was made, for tutorial highlights.
struct MdTutMark
{
    ImVec2 min = ImGui::GetCursorScreenPos();
    ImVec2 max() const
    {
        return {min.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y};
    }
};
void redesign_library(ShaderWorkspace &w, ImVec2 size)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.panel);
    ImGui::BeginChild("library", size, ImGuiChildFlags_AlwaysUseWindowPadding);
    RSR_TUT_TARGET_WINDOW("redesign.library");
    if (ui::section_title("Materials", -1, ui::Icon::Folder, "Open material file"))
        w.cmd = ShaderCmd::LoadMaterial;
    ui::search_field("##filter", w.filter, sizeof(w.filter), "Filter", nullptr, ImGui::GetContentRegionAvail().x);
    ImGui::Dummy({0, m.space_xs});
    ImGui::BeginChild("assets");
    redesign_library_index(w);
    redesign_library_status();
    auto &rows = w.libraryRows;
    const float width = ImGui::GetContentRegionAvail().x, font = ImGui::GetFontSize();
    if (rows.version != w.libraryVersion || rows.width != width || rows.font != font || rows.filter != w.filter)
    {
        rows = {w.libraryVersion, width, font, w.filter, {}, {0.f}};
        for (int i = 0; i < int(w.library_items.size()); ++i)
        {
            const auto &it = w.library_items[i];
            if (!contains_nocase(it.label.c_str(), w.filter) && !contains_nocase(it.family.c_str(), w.filter))
                continue;
            rows.items.push_back(i);
            rows.top.push_back(rows.top.back() + redesign_row_height(it.label.c_str(), width) +
                               ImGui::GetStyle().ItemSpacing.y);
        }
    }
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const auto &clip = ImGui::GetCurrentWindow()->ClipRect;
    const auto after = std::upper_bound(rows.top.begin(), rows.top.end(), clip.Min.y - origin.y);
    for (auto at = std::size_t(std::max<std::ptrdiff_t>(0, after - rows.top.begin() - 1));
         at < rows.items.size() && origin.y + rows.top[at] < clip.Max.y; ++at)
    {
        const int i = rows.items[at];
        const auto &it = w.library_items[i];
        ImGui::SetCursorScreenPos({origin.x, origin.y + rows.top[at]});
        ui::ThumbRow row;
        row.title = it.label.c_str();
        row.subtitle = it.family.c_str();
        row.icon = ui::Icon::Sphere;
        row.selected = it.name == w.referenceName;
        ImGui::PushID(i);
        if (redesign_row(row, it.packs.empty() ? "" : path_text(it.packs.front()).c_str(), &it))
        {
            w.cmd = ShaderCmd::LoadLibrary;
            w.cmdArg = i;
        }
        ImGui::PopID();
    }
    ImGui::SetCursorScreenPos(origin);
    ImGui::Dummy({width, rows.top.back()});
    ImGui::EndChild();
    ImGui::EndChild();
    ImGui::PopStyleColor();
}
struct DesignSlot
{
    const char *role;
    std::string *path;
    int texture;
    bool required;
    std::uint64_t guid = 0;
    int key = -1; // texture slot number, -1 for the flow's single source slot
};
std::vector<DesignSlot> redesign_slots(State &s, ShaderWorkspace &w)
{
    if (auto *special = shader_special_slot(s, w))
        return {{"albedo", special, -1, w.materialTab == 1, 0, -1}};
    std::vector<DesignSlot> slots;
    slots.reserve(w.textures.size());
    for (auto &tex : w.textures)
        slots.push_back({tex.role.c_str(), &tex.dds, int(slots.size()), tex.status == "Required", tex.guid, tex.slot});
    /* Game textures load from the packages of the reference the material came from (cached per reference). */
    if (auto *ref = shader_current_reference(w); ref && !ref->packs.empty())
    {
        auto &c = *w.gameTextures;
        if (c.uiPaths != ref->packs)
        {
            c.uiPaths = ref->packs;
            std::scoped_lock lock(c.load);
            c.paths = ref->packs;
            c.packages.clear();
            std::scoped_lock r(c.results);
            c.dds.clear();
            c.names.clear();
        }
    }
    return slots;
}
std::string shader_guid_text(std::uint64_t guid)
{
    char text[24];
    std::snprintf(text, sizeof(text), "0x%016llX", static_cast<unsigned long long>(guid));
    return text;
}
ui::ThumbKey shader_game_thumb_key(std::uint64_t guid)
{
    return ui::thumb_key("game-texture:" + shader_guid_text(guid));
}
ui::ThumbSource shader_game_thumb_source(ShaderWorkspace &w, std::uint64_t guid)
{
    ui::ThumbSource src;
    src.label = shader_guid_text(guid);
    src.render = [c = w.gameTextures, guid](unsigned side) {
        const auto bytes = shader_game_texture_dds(*c, guid);
        if (!bytes)
            return ui::RgbaImage{};
        ui::ThumbSource s;
        s.dds = bytes;
        const auto info = ui::texture_source_info(s);
        unsigned mip = 0;
        while (mip + 1 < info.mips && std::max(info.width >> (mip + 1), info.height >> (mip + 1)) >= side)
            ++mip;
        return ui::decode_texture_mip(s, mip);
    };
    return src;
}
std::string shader_game_texture_name(ShaderWorkspace &w, std::uint64_t guid)
{
    auto &c = *w.gameTextures;
    std::scoped_lock lock(c.results);
    const auto it = c.names.find(guid);
    return it == c.names.end() || it->second.empty() ? shader_guid_text(guid) : it->second;
}
void redesign_caption(char *out, size_t size, const char *role)
{
    std::snprintf(out, size, "%s", role && *role ? role : "Texture");
    if (out[0] >= 'a' && out[0] <= 'z')
        out[0] = char(out[0] - 32);
    if (!std::strcmp(out, "Ao"))
        std::snprintf(out, size, "Ambient occlusion");
}
void redesign_slot_strip(ShaderWorkspace &w, const std::vector<DesignSlot> &slots, float height)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.panel);
    ImGui::BeginChild("slots", {0, height}, ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    RSR_TUT_TARGET_WINDOW("redesign.strip");
    {
        auto *d = ImGui::GetWindowDrawList();
        const ImVec2 p = ImGui::GetWindowPos();
        d->AddLine(p, {p.x + ImGui::GetWindowWidth(), p.y}, t.line);
    }
    const int n = int(slots.size());
    int filled = 0;
    for (int i = 0; i < n; ++i)
        if (!slots[i].path->empty() || slots[i].guid)
            ++filled;
    ImGui::SetCursorPos({m.space_l, m.space_s});
    ImGui::BeginGroup();
    ui::push_font_title();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("TEXTURE SLOTS");
    ui::pop_font();
    ImGui::SameLine(0, m.space_m);
    char count[32];
    std::snprintf(count, sizeof(count), "%d of %d", filled, n);
    ui::chip(count, ui::Tone::Dim);
    ImGui::EndGroup();
    if (w.materialTab == 0 && ImGui::GetWindowWidth() > 600 * m.scale)
    {
        ImGui::SameLine(0, m.space_l);
        if (ui::link_button("Read slots from shader", ui::Icon::Link))
            w.cmd = ShaderCmd::ReflectSlots;
        RSR_TUT_TARGET("redesign.strip.reflect");
        ImGui::SameLine(0, m.space_l);
        if (ui::link_button("Add slot", ui::Icon::Plus))
            w.cmd = ShaderCmd::AddSlot;
        RSR_TUT_CONTROL("redesign.strip.add");
    }
    const float top = ImGui::GetCursorPosY() + m.space_xs;
    const float stripHeight = height - top;
    const float fullHeight = stripHeight - m.space_m;
    const bool scroll = 2 * m.space_l + n * (std::round(fullHeight * .90f) + m.gutter) > ImGui::GetWindowWidth();
    const float cardH = std::max(60.f, fullHeight - (scroll ? ImGui::GetStyle().ScrollbarSize : 0.f));
    const float cardW = std::round(cardH * .90f);
    ImGui::SetCursorPos({0, top});
    ImGui::BeginChild("strip", {0, stripHeight}, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    if (n == 0)
    {
        ImGui::SetCursorPos({m.space_l, 0});
        ui::drop_zone("first-slot", "Drop", {cardW, cardH});
        if (ImGui::IsItemClicked())
        {
            w.cmd = ShaderCmd::PickSlot;
            w.cmdArg = -1;
        }
    }
    for (int i = 0; i < n; ++i)
    {
        ImGui::SetCursorPos({m.space_l + i * (cardW + m.gutter), 0});
        ImGui::PushID(i);
        char caption[40];
        redesign_caption(caption, sizeof(caption), slots[i].role);
        const auto &path = *slots[i].path;
        const bool game = path.empty() &&
                          slots[i].guid; // the reference material's own game texture until the user assigns a file
        if (path.empty() && !game)
        {
            ImGui::BeginGroup();
            const float capH = m.type_small + ImGui::GetStyle().ItemSpacing.y;
            if (ui::drop_zone("drop", "Drop", {cardW, cardH - capH}))
                w.dropSlot = i;
            const bool click = ImGui::IsItemClicked();
            RSR_TUT_TARGET_N("redesign.empty.", std::to_string(i));
            if (ImGui::IsItemHovered() && !ui::drag_active())
                ImGui::SetTooltip("Choose a DDS texture for this slot");
            ui::push_font_small();
            const ImVec2 ts = ImGui::CalcTextSize(caption);
            ImGui::SetCursorPosX(m.space_l + i * (cardW + m.gutter) + std::max(0.f, (cardW - ts.x) * .5f));
            ImGui::PushStyleColor(ImGuiCol_Text, slots[i].required ? t.warn : t.dim);
            ImGui::TextUnformatted(caption);
            ImGui::PopStyleColor();
            ui::pop_font();
            ImGui::EndGroup();
            if (click)
            {
                w.slot = i;
                w.cmd = ShaderCmd::PickSlot;
                w.cmdArg = slots[i].texture;
            }
        }
        else
        {
            ui::ThumbCard card;
            card.caption = caption;
            card.icon = ui::Icon::Texture;
            card.selected = w.slot == i;
            const ui::ThumbResult res =
                game ? ui::thumbnail(shader_game_thumb_key(slots[i].guid),
                                           [&] { return shader_game_thumb_source(w, slots[i].guid); })
                           : ui::thumbnail(shader_thumb_key(w, path), [&] {
                                 ui::ThumbSource src;
                                 src.file = path_utf8(path);
                                 src.label = path;
                                 return src;
                             });
            ui::apply_thumb(card, res);
            if (res.pending)
                w.previewPending = true;
            if (res.failed)
                card.tone = ui::Tone::Err;
            if (ui::thumb_card("card", card, {cardW, cardH}))
                w.slot = i;
            RSR_TUT_CONTROL_N("redesign.card.", std::to_string(i));
            if (ui::drag_active() && ImGui::IsItemHovered())
                w.dropSlot = i;
            if (ImGui::IsItemHovered())
            {
                if (game)
                    ImGui::SetTooltip("%s\n%s\nTexture of the game material. Drop a DDS to replace it",
                                      shader_game_texture_name(w, slots[i].guid).c_str(),
                                      shader_guid_text(slots[i].guid).c_str());
                else
                    ImGui::SetTooltip("%s\nClick to inspect, right-click for more", path.c_str());
            }
            if (w.slot == i && RSR_TUT_DO("redesign.open_slot_menu"))
                ImGui::OpenPopup("slot-menu");
            if (ImGui::BeginPopupContextItem("slot-menu"))
            {
                RSR_TUT_EVENT("redesign.slot_menu_open");
                if (ImGui::MenuItem("Replace texture..."))
                {
                    w.cmd = ShaderCmd::PickSlot;
                    w.cmdArg = slots[i].texture;
                    w.slot = i;
                }
                if (!game && ImGui::MenuItem("Clear slot"))
                    slots[i].path->clear();
                ImGui::EndPopup();
            }
        }
        ImGui::PopID();
    }
    if (n)
    {
        ImGui::SetCursorPos({m.space_l + n * (cardW + m.gutter), 0});
        ImGui::Dummy({m.space_l, 1});
    }
    ImGui::EndChild();
    ImGui::EndChild();
    ImGui::PopStyleColor();
}
/* A flag word of the render state. The JSON holds it as "0x6" or as a number; it is written back the way it came. */
std::optional<std::uint64_t> redesign_state_word(const V &state, const char *key)
{
    if (!state.IsObject() || !state.HasMember(key))
        return {};
    const auto &v = state[key];
    if (v.IsUint64())
        return v.GetUint64();
    if (!v.IsString() || !v.GetStringLength())
        return {};
    char *end = nullptr;
    const auto word = std::strtoull(v.GetString(), &end, 0);
    if (*end)
        return {};
    return word;
}
/* The numbers of a parameter; empty when its text holds none. */
std::vector<double> redesign_parameter(std::string_view text)
{
    std::vector<double> out;
    while (!text.empty())
    {
        const auto from = text.find_first_not_of(" ,\t");
        if (from == text.npos)
            break;
        text.remove_prefix(from);
        const std::string word(text.substr(0, text.find_first_of(" ,\t")));
        text.remove_prefix(word.size());
        char *end = nullptr;
        const double value = word == "true" ? 1 : word == "false" ? 0 : std::strtod(word.c_str(), &end);
        if (end && (*end || end == word.c_str()))
            return {};
        out.push_back(value);
    }
    return out;
}
/* The edited material as a look for the game material it started from. */
MaterialPreviewOverride redesign_override(ShaderWorkspace &w, std::uint64_t material)
{
    MaterialPreviewOverride look;
    look.material = material;
    for (const auto &texture : w.textures)
        if (texture.enabled && !texture.dds.empty() && texture.slot >= 0)
            look.textures.push_back({unsigned(texture.slot), path_utf8(texture.dds), nullptr, false});
    const auto add = [&](const char *name, const char *text) {
        if (auto values = redesign_parameter(text); !values.empty())
            look.parameters.push_back({name, std::move(values)});
    };
    // Without a file the fields are the empty layout of the shader, so only what was typed counts.
    if (shader_has_fields(w) && !shader_value(state(), "uber").empty())
    {
        for (const auto &field : w.uberDoc["fields"].GetArray())
            if (field.HasMember("name") && field["name"].IsString())
                add(field["name"].GetString(), shader_uber_value(w, field));
    }
    else if (w.edits.IsObject())
        for (auto edit = w.edits.MemberBegin(); edit != w.edits.MemberEnd(); ++edit)
            if (edit->value.IsString())
                add(edit->name.GetString(), edit->value.GetString());
    J now, was;
    now.Parse(w.renderState.c_str());
    was.Parse(w.reference.c_str());
    if (!now.HasParseError() && !was.HasParseError())
    {
        const auto flags = redesign_state_word(now, "rasterizerFlags"), before = redesign_state_word(was, "rasterizerFlags");
        if (flags && flags != before)
            look.cull = material_rasterizer_cull(std::uint16_t(*flags));
    }
    return look;
}
/* The live material on a sphere (mesh 0) or cube (1), or on a model that uses it. Shared by the short and the full view. */
void redesign_preview(ShaderWorkspace &w, const std::vector<DesignSlot> &slots, ImVec2 at, ImVec2 area, int mesh,
                      const MaterialPreviewRequest *model = nullptr)
{
    const int n = int(slots.size());
    w.avg.reset();
    shader_update_tint(w);
    ImVec4 tint = w.ballTint;
    if (w.materialTab == 1)
    {
        float c[4];
        for (int i = 0; i < 4; ++i)
        {
            const auto &v = w.fields["tint" + std::to_string(i)];
            c[i] = v.empty() ? 1.f : float(std::atof(v.c_str()));
        }
        tint.x *= c[0];
        tint.y *= c[1];
        tint.z *= c[2];
    }
    /* A material that starts from a game material is drawn by the game's shader, with the user's textures, parameters
       and culling in it. Without one there is no shader to draw with, so the texture renderer shows the textures. */
    MaterialPreviewRequest native;
    auto *ref = w.materialTab == 0 ? shader_current_reference(w) : nullptr;
    if (ref && model)
        native = *model;
    if (ref && (model || shader_native_request(
                             *ref, mesh == 1 ? MaterialPreviewShape::Cube : MaterialPreviewShape::Sphere, native)))
    {
        if (auto look = redesign_override(w, ref->guid); look.textures.size() + look.parameters.size() + look.cull)
            native.overrides.push_back(std::move(look));
        ImGui::SetCursorScreenPos(at);
        shader_live_view("design-native", native, w.orbit, w.light, area, false);
        ImGui::SetCursorScreenPos({at.x, at.y + area.y});
        ImGui::Dummy({0, 0});
    }
    else
    {
        static ShaderPreviewView pv;
        ShaderMaterialPreview mp;
        mp.shape = mesh;
        mp.closeup = true;
        for (int i = 0; i < n; ++i)
        {
            const std::string role = slots[i].role;
            auto &path = *slots[i].path;
            if (path.empty() ||
                (slots[i].texture >= 0 && !w.textures[slots[i].texture].enabled))
                continue;
            if (role == "albedo" && mp.albedo.empty())
                mp.albedo = path;
            else if (role == "normal")
                mp.normal = path;
            else if (role == "gloss")
                mp.gloss = path;
            else if (role == "specular" || role == "spec")
                mp.spec = path;
            else if (role == "ao")
                mp.ao = path;
        }
        mp.tint[0] = tint.x / .72f;
        mp.tint[1] = tint.y / .70f;
        mp.tint[2] = tint.z / .67f;
        mp.gloss_scale = std::clamp(w.ballGloss / .45f, .2f, 2.f);
        if (!mp.albedo.empty())
            mp.gloss_scale = 1.f;
        shader_preview_update(pv, mp, "Material preview");
        ImGui::SetCursorScreenPos(at);
        shader_preview_draw("design-ball", pv, area);
    }
}
/* Points w.view at the texture of the chosen slot. False while the slot has none, or its game texture is still read. */
bool redesign_sync_view(ShaderWorkspace &w, const std::vector<DesignSlot> &slots)
{
    const int n = int(slots.size());
    const std::string *path = n ? slots[w.slot].path : nullptr;
    char caption[40];
    redesign_caption(caption, sizeof(caption), n ? slots[w.slot].role : "texture");
    /* A slot without an assigned file inspects the reference's game texture once a thumbnail worker has read it. */
    const std::uint64_t guid = n && path && path->empty() ? slots[w.slot].guid : 0;
    std::shared_ptr<const std::vector<std::uint8_t>> gameDds;
    if (guid)
    {
        auto &c = *w.gameTextures;
        std::scoped_lock lock(c.results);
        if (const auto it = c.dds.find(guid); it != c.dds.end())
            gameDds = it->second;
    }
    const std::string identity = gameDds ? "game-texture:" + shader_guid_text(guid) : path ? *path : std::string{};
    if (!gameDds && (!path || path->empty()))
        return false;
    if (identity != w.viewPath || w.viewName != caption)
    {
        w.viewPath = identity;
        w.view = ui::TextureView{};
        w.viewName = caption;
        w.view.name = w.viewName.c_str();
        if (gameDds)
        {
            w.view.key = shader_game_thumb_key(guid);
            w.view.source.dds = gameDds;
            w.view.source.label = shader_game_texture_name(w, guid);
        }
        else
        {
            w.view.key = shader_thumb_key(w, *path);
            w.view.source.file = path_utf8(*path);
            w.view.source.label = *path;
        }
    }
    return true;
}
void redesign_centre(State &s, ShaderWorkspace &w, ImVec2 size)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    ImGui::BeginChild("design-centre", size, ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const ImVec2 centreAt = ImGui::GetCursorScreenPos();
    const auto rows = ui::pane_sides(
        centreAt, size, {},
        {"redesign.textures", std::clamp(size.y * .26f, 140 * m.scale, 232 * m.scale), 3 * m.row_h + m.space_m},
        m.header_h + m.chip_h + 4 * m.row_h, ImGui::GetStyle().ItemSpacing.y, true);
    const float stripH = rows.second, topH = rows.rest;
    auto slots = redesign_slots(s, w);
    const int n = int(slots.size());
    if (w.slot >= n)
        w.slot = n ? n - 1 : 0;
    // Leave room for the inspector channels, export controls and histogram on smaller displays.
    const bool inspecting = n && (!slots[w.slot].path->empty() || slots[w.slot].guid);
    const float half = std::floor(size.x * .5f);
    const float ballW = ui::pane_edge(
        "redesign.preview", ui::PaneSide::Left, centreAt, {size.x, topH},
        inspecting ? std::min(half, std::max(265 * m.scale, size.x - 470 * m.scale)) : half,
        std::min(half, 2 * m.label_w), size.x - std::min(half, 2 * m.label_w));
    ImGui::BeginChild("ball", {ballW, topH}, ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    RSR_TUT_TARGET_WINDOW("redesign.preview");
    {
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const ImRect bb = shader_stage("##stage", w, {ballW, topH});
        redesign_preview(w, slots, {bb.Min.x, bb.Min.y + m.header_h},
                         {ballW, topH - m.header_h - m.chip_h - m.space_m * 2}, w.mesh);
        ImGui::SetCursorScreenPos({origin.x + m.space_m, origin.y + m.space_s});
        static const char *const meshes[] = {"Sphere", "Cube"};
        static const ui::Icon icons[] = {ui::Icon::Sphere, ui::Icon::Cube};
        ui::segmented("mesh", &w.mesh, meshes, 2, icons);
        ImGui::SetCursorScreenPos({origin.x + m.space_m, bb.Max.y - m.chip_h - m.space_m});
        ImGui::BeginGroup();
        const auto &material = shader_field(s, "material") ? shader_value(s, "material") : w.fields["material"];
        const char *name = material.empty() ? "Unnamed material" : shader_file_name(material);
        char text[32];
        std::snprintf(text, sizeof(text), n == 1 ? "1 texture" : "%d textures", n);
        std::string info = material.empty() ? name : material;
        if (w.materialTab == 0 && !w.referenceName.empty())
            info += "\nMade from " + w.referenceName;
        if ((w.materialTab == 0 || w.materialTab == 2) && shader_field(s, "shaderset"))
        {
            const auto &set = shader_value(s, "shaderset");
            if (!set.empty())
                info += "\nShader set " + set;
        }
        ui::push_font_small();
        const float room =
            ballW - 2 * m.space_m - 4 * m.space_s - ImGui::GetStyle().ItemSpacing.x - ImGui::CalcTextSize(text).x;
        std::string display = name;
        if (ImGui::CalcTextSize(name).x > room)
        {
            const char *end = nullptr;
            ImGui::GetFont()->CalcTextSizeA(ImGui::GetFontSize(), std::max(1.f, room - ImGui::CalcTextSize("...").x), 0,
                                            name, nullptr, &end);
            display.assign(name, end);
            display += "...";
        }
        ui::pop_font();
        if (ui::chip(display.c_str(), ui::Tone::Neutral, false, info.c_str()) && w.materialTab == 0)
        {
            w.designTab = 1;
            w.props = true;
        }
        RSR_TUT_CONTROL("redesign.name_chip");
        ImGui::SameLine();
        ui::chip(text, ui::Tone::Dim);
        ImGui::EndGroup();
    }
    ImGui::EndChild();
    ImGui::SameLine(0, 0);
    ImGui::BeginChild("inspect", {size.x - ballW, topH}, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    RSR_TUT_TARGET_WINDOW("redesign.inspect");
    {
        auto *d = ImGui::GetWindowDrawList();
        const ImVec2 p = ImGui::GetCursorScreenPos();
        d->AddLine(p, {p.x, p.y + topH}, t.line);
        char caption[40];
        redesign_caption(caption, sizeof(caption), n ? slots[w.slot].role : "texture");
        if (redesign_sync_view(w, slots))
        {
            const float inspectorH = std::max(topH, 320 * m.scale);
            const float scrollbar = ImGui::GetStyle().ScrollbarSize;
            const float inspectorW = std::max(450 * m.scale, size.x - ballW - (topH < inspectorH ? scrollbar : 0.f));
            ui::texture_inspector("design-inspector", w.view, {inspectorW, inspectorH});
        }
        else
        {
            ImGui::SetCursorScreenPos({p.x + m.space_xl, p.y + topH * .22f});
            char label[80];
            std::snprintf(label, sizeof(label), n ? "Drop or choose a texture for %s" : "No texture slots yet",
                          caption);
            const float zoneWidth = size.x - ballW - m.space_xl * 2;
            const bool compact = ImGui::CalcTextSize(label).x + ImGui::GetFontSize() + m.space_m > zoneWidth;
            if (ui::drop_zone("inspect-drop", compact ? "Drop" : label, {zoneWidth, topH * .5f}) && n)
                w.dropSlot = w.slot;
            if (compact && ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", label);
            if (ImGui::IsItemClicked())
            {
                w.cmd = ShaderCmd::PickSlot;
                w.cmdArg = n ? slots[w.slot].texture : -1;
            }
            RSR_TUT_TARGET("redesign.inspect.empty");
        }
    }
    ImGui::EndChild();
    redesign_slot_strip(w, slots, stripH);
    ImGui::EndChild();
}
void shader_designer_open(State &, const std::string &designJson); // shader_designer_ui.inl (P6)
/* Shader source: the reference game material's own shader, a shaderset file, or a shader built in the shader
   designer (handed over through material_designer_open_shader). */
void md_shader_source(State &s, ShaderWorkspace &w)
{
    const auto &m = ui::met();
    auto &d = material_designer();
    static const char *const ids[] = {"game", "file", "design"};
    static const char *const labels[] = {"Game", "File", "Designed"};
    static const ui::Icon icons[] = {ui::Icon::Sphere, ui::Icon::File, ui::Icon::Graph};
    const auto kind = md_shader_kind(s, w);
    int k = kind == "file" ? 1 : kind == "design" ? 2 : 0;
    ui::prop_label("Shader");
    if (ui::segmented("shader-kind", &k, labels, 3, icons))
    {
        w.fields["shader-kind"] = ids[k];
        if (k == 0 && shader_field(s, "shaderset"))
            shader_value(s, "shaderset").clear();
    }
    if (k == 0)
    {
        auto *ref = shader_current_reference(w);
        ImGui::PushStyleColor(ImGuiCol_Text, ui::tok().dim);
        ImGui::TextWrapped("%s", ref ? ("Shader of " + ref->label).c_str()
                                     : "Choose a material in the list first");
        ImGui::PopStyleColor();
    }
    else if (k == 1)
    {
        const MdTutMark mark;
        shader_option(s, "shaderset");
        RSR_TUT_TARGET_RECT("redesign.field.shaderset", mark.min, mark.max());
    }
    else
    {
        const auto &set = shader_field(s, "shaderset") ? shader_value(s, "shaderset") : std::string{};
        ImGui::PushStyleColor(ImGuiCol_Text, ui::tok().dim);
        ImGui::TextWrapped("%s", set.empty() ? "You have no designed shader yet. Make one in ReShader" : set.c_str());
        ImGui::PopStyleColor();
        if (ui::secondary_button(d.shaderDesign.empty() ? "Design a shader" : "Edit in ReShader", ui::Icon::ReShader,
                                 {-FLT_MIN, 0}))
            shader_designer_open(s, d.shaderDesign);
    }
    {
        const MdTutMark mark;
        shader_option(s, "uber");
        RSR_TUT_TARGET_RECT("redesign.field.uber", mark.min, mark.max());
    }
    ImGui::Dummy({0, m.space_xs});
}
/* The tint of a particle material. */
void redesign_tint(ShaderWorkspace &w)
{
    ui::prop_label("Tint");
    float c[4];
    for (int i = 0; i < 4; ++i)
    {
        auto &v = w.fields["tint" + std::to_string(i)];
        if (v.empty())
            v = "1";
        c[i] = float(std::atof(v.c_str()));
    }
    if (ImGui::ColorEdit4("##tint", c,
                          ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR |
                              ImGuiColorEditFlags_AlphaPreviewHalf))
    {
        char b[32];
        for (int i = 0; i < 4; ++i)
        {
            std::snprintf(b, sizeof(b), "%.4g", c[i]);
            w.fields["tint" + std::to_string(i)] = b;
        }
    }
    RSR_TUT_TARGET("redesign.tint");
}
void redesign_material_tab(State &s, ShaderWorkspace &w)
{
    const auto &m = ui::met();
    const int tab = w.materialTab;
    ui::section_title("Material");
    if (tab == 0)
    {
        const MdTutMark mark;
        shader_option(s, "type");
        RSR_TUT_TARGET_RECT("redesign.field.type", mark.min, mark.max());
    }
    {
        const MdTutMark mark;
        shader_option(s, "material");
        RSR_TUT_TARGET_RECT("redesign.field.material", mark.min, mark.max());
    }
    {
        const MdTutMark mark;
        shader_option(s, "package");
        RSR_TUT_TARGET_RECT("redesign.field.package", mark.min, mark.max());
    }
    {
        const MdTutMark mark;
        shader_option(s, "output");
        RSR_TUT_TARGET_RECT("redesign.field.output", mark.min, mark.max());
    }
    if (tab == 0 || tab == 2)
        md_shader_source(s, w);
    if (tab == 1)
        redesign_tint(w);
    if (tab == 0 || tab == 2)
    {
        ImGui::Dummy({0, m.space_m});
        const MdTutMark mark;
        if (ui::section_title("Parameters", shader_has_fields(w) ? int(w.uberDoc["fields"].Size()) : -1,
                              ui::Icon::Refresh, "Load parameters"))
            w.cmd = ShaderCmd::LoadUber;
        shader_uber_fields(w, true);
        RSR_TUT_TARGET_RECT("redesign.uber", mark.min, mark.max());
        ImGui::Dummy({0, m.space_xs});
        if (ui::secondary_button("Edit parameters", ui::Icon::Buffers, {-FLT_MIN, 0}))
            w.cmd = ShaderCmd::EditUber;
    }
}
void redesign_state_tab(State &s, ShaderWorkspace &w)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    const int tab = w.materialTab;
    ui::section_title("Render states");
    if (tab == 0)
    {
        const auto family = shader_value(s, "type");
        redesign_library_index(w);
        if (w.library_items.empty())
            redesign_library_status();
        if (!w.library_items.empty())
        {
            const MdTutMark mark;
            ui::prop_label("Game materials");
            if (ImGui::BeginCombo("##library",
                                  w.referenceName.empty() ? "Choose a material" : w.referenceName.c_str()))
            {
                // The library is ordered by family.
                const auto of = std::ranges::equal_range(w.library_items, family, {}, &ShaderLibraryItem::family);
                const int first = int(of.begin() - w.library_items.begin());
                ImGuiListClipper clipper;
                clipper.Begin(int(of.size()));
                while (clipper.Step())
                    for (int i = first + clipper.DisplayStart; i < first + clipper.DisplayEnd; ++i)
                    {
                        ImGui::PushID(i);
                        if (ImGui::Selectable(w.library_items[i].label.c_str(),
                                              w.library_items[i].name == w.referenceName))
                        {
                            w.cmd = ShaderCmd::LoadLibrary;
                            w.cmdArg = i;
                        }
                        ImGui::PopID();
                    }
                ImGui::EndCombo();
            }
            RSR_TUT_TARGET_RECT("redesign.state.library", mark.min, mark.max());
        }
        if (ui::secondary_button("Open material file", ui::Icon::Folder))
            w.cmd = ShaderCmd::LoadMaterial;
        if (ui::secondary_button("Reset to the game material", ui::Icon::Refresh))
            w.cmd = ShaderCmd::ResetReference;
        ImGui::SameLine();
        if (ui::icon_button("popout", ui::Icon::Maximize, "Open in a larger window"))
            w.statePopout = true;
        ImGui::Checkbox("Show as text (JSON)", &w.stateJson);
        RSR_TUT_TARGET("redesign.state.advanced");
        if (w.stateJson)
        {
            ui::push_font_mono();
            ImGui::InputTextMultiline("##render-state", &w.renderState,
                                      {-FLT_MIN, std::max(160.f, ImGui::GetContentRegionAvail().y - m.space_l)});
            RSR_TUT_TARGET("redesign.state.json");
            ui::pop_font();
        }
        else
        {
            J state;
            state.Parse(w.renderState.c_str());
            const MdTutMark mark;
            if (state.IsObject() && properties(state, state.GetAllocator(), "Render states"))
                w.renderState = json(state);
            RSR_TUT_TARGET_RECT("redesign.state.list", mark.min, mark.max());
        }
        (void)family;
    }
    else if (tab == 1)
    {
        ui::prop_label("Fog");
        static const char *const fog[] = {"height", "vector"};
        int f = w.fields["particle-fog"] == "vector" ? 1 : 0;
        if (ui::segmented("fog", &f, fog, 2))
            w.fields["particle-fog"] = fog[f];
        bool clip = w.fields["particle-clip"] == "true";
        ui::prop_label("Clip distance");
        if (ImGui::Checkbox("##clip", &clip))
            w.fields["particle-clip"] = clip ? "true" : "false";
        RSR_TUT_TARGET("redesign.clip");
    }
    else if (tab == 2)
    {
        const MdTutMark mark;
        if (ui::section_header("External passes (optional)", 5, true))
        {
            int i = 0;
            for (auto label : {"Depth shadow", "Depth prepass", "Variance shadow map", "Tight shadow", "Color pass"})
                shader_input(label, w.fields["pass" + std::to_string(i++)]);
        }
        RSR_TUT_TARGET_RECT("redesign.passes", mark.min, mark.max());
    }
    else
    {
        shader_option(s, "fog");
        shader_option(s, "clip");
    }
}
/* Slot source switch for slots the reference material has a game texture for: File (DDS) or Game (that texture). */
void md_slot_source(ShaderWorkspace &w, int key, int index, bool hasGame)
{
    auto &fileFlag = w.fields["slot-file-" + std::to_string(key)];
    auto *tex = index >= 0 && key >= 0 && index < int(w.textures.size()) ? &w.textures[index] : nullptr;
    if (!hasGame || !tex)
        return;
    static const char *const labels[] = {"File", "Game"};
    static const ui::Icon icons[] = {ui::Icon::File, ui::Icon::Sphere};
    int current = tex->dds.empty() && fileFlag != "true" ? 1 : 0;
    ui::prop_label("Source");
    if (ui::segmented("source", &current, labels, 2, icons))
    {
        fileFlag = current == 1 ? "" : "true";
        if (current == 1)
            tex->dds.clear();
    }
}
void redesign_textures_tab(State &s, ShaderWorkspace &w)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    const int tab = w.materialTab;
    ui::section_title("Textures", shader_special_slot(s, w) ? 1 : int(w.textures.size()));
    if (auto *special = shader_special_slot(s, w))
    {
        {
            const MdTutMark mark;
            shader_input(tab == 1 ? "Albedo DDS" : "Albedo", *special, true);
            if (tab == 1)
                RSR_TUT_TARGET_RECT("redesign.particle_dds", mark.min, mark.max());
        }
        return;
    }
    if (tab == 0 || tab == 2)
    {
        if (ui::secondary_button("Read slots from shader", ui::Icon::Link))
            w.cmd = ShaderCmd::ReflectSlots;
        if (ui::secondary_button("Add texture slot", ui::Icon::Plus))
            w.cmd = ShaderCmd::AddSlot;
    }
    int remove = -1;
    for (size_t i = 0; i < w.textures.size(); ++i)
    {
        auto &tex = w.textures[i];
        ImGui::PushID(int(i));
        ImGui::Dummy({0, m.space_xs});
        ImGui::BeginDisabled(tex.status == "Required");
        ImGui::Checkbox("##enabled", &tex.enabled);
        if (int(i) == w.slot)
            RSR_TUT_TARGET("redesign.row.use");
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip(tex.status == "Required" ? "The shader needs this texture" : "Use this slot");
        ImGui::SameLine();
        ui::push_font_semibold();
        ImGui::Text("Slot %d", tex.slot);
        ui::pop_font();
        if (!tex.status.empty())
        {
            ImGui::SameLine();
            ui::chip(tex.status.c_str(),
                     tex.status == "Required" ? (tex.dds.empty() ? ui::Tone::Warn : ui::Tone::Ok) : ui::Tone::Dim);
        }
        if (tab != 2)
        {
            ImGui::SameLine(
                std::max(ImGui::GetCursorPosX(), ImGui::GetWindowContentRegionMax().x - ImGui::GetFrameHeight()));
            if (ui::icon_button("remove", ui::Icon::Trash, "Remove slot"))
                remove = int(i);
            if (int(i) == w.slot)
                RSR_TUT_TARGET("redesign.row.remove");
        }
        ui::prop_label("Role");
        ImGui::InputText("##role", &tex.role);
        if (int(i) == w.slot)
            RSR_TUT_TARGET("redesign.row.role");
        md_slot_source(w, tex.slot, int(i), tex.guid != 0);
        if ((!tex.dds.empty() || !tex.guid || w.fields["slot-file-" + std::to_string(tex.slot)] == "true"))
        {
            ui::prop_label("DDS");
            ImGui::SetNextItemWidth(-ImGui::GetFrameHeight() - m.space_s);
            ImGui::InputText("##dds", &tex.dds);
            if (int(i) == w.slot)
                RSR_TUT_TARGET("redesign.row.dds");
            ImGui::SameLine(0, m.space_s);
            if (rsr::browse_icon(false, "dds-texture", "Choose a DDS texture"))
            {
                auto p = pick();
                if (!p.empty())
                    tex.dds = p;
            }
        }
        else
        {
            ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
            ImGui::TextWrapped("%s", shader_game_texture_name(w, tex.guid).c_str());
            ImGui::PopStyleColor();
        }
        if (tex.enabled && tex.status == "Required" && tex.dds.empty() && !tex.guid)
        {
            ImGui::PushStyleColor(ImGuiCol_Text, t.warn);
            ImGui::TextWrapped("The %s texture is missing. Choose a DDS file.", tex.role.c_str());
            ImGui::PopStyleColor();
        }
        ImGui::PopID();
    }
    if (remove >= 0)
    {
        w.textures.erase(w.textures.begin() + remove);
        if (w.slot >= int(w.textures.size()))
            w.slot = std::max(0, int(w.textures.size()) - 1);
    }
}
void redesign_advanced_tab(State &s, ShaderWorkspace &w)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    const int tab = w.materialTab;
    ui::section_title("Advanced");
    const bool found = !pack_tool_seen(s).empty();
    const MdTutMark packMark;
    ui::prop_label("RePackage");
    ui::chip(found ? "Found" : "Missing", found ? ui::Tone::Ok : ui::Tone::Warn, true,
             "Packs the saved material into an RPAK");
    shader_input("RePackage executable", s.deps["repackage"], true);
    RSR_TUT_TARGET_RECT("redesign.repackage", packMark.min, packMark.max());
    if (tab == 0)
    {
        ImGui::Dummy({0, m.space_m});
        if (ui::section_header("Render states as text (JSON)", -1, false))
        {
            ui::push_font_mono();
            ImGui::InputTextMultiline("##state-json", &w.renderState, {-FLT_MIN, 220});
            ui::pop_font();
        }
    }
    ImGui::Dummy({0, m.space_m});
    const MdTutMark logMark;
    ui::section_title("Log", int(w.logLines.size()));
    ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
    (void)t;
    ImGui::PopStyleColor();
    shader_log_view(w, std::max(140.f, ImGui::GetContentRegionAvail().y - m.space_s));
    RSR_TUT_TARGET_RECT("redesign.log", logMark.min, logMark.max());
    {
        const MdTutMark mark;
        results(s);
        if (mark.max().y > mark.min.y)
            RSR_TUT_TARGET_RECT("redesign.result", mark.min, mark.max());
    }
}
/* The page opens short; "More settings" shows the full workspace. Both work on the same material. */
struct MdSimple
{
    bool details = false, full = false, large = false; // all settings; the preview alone; the chosen texture alone
    bool onModel = true;       // the preview shows a model that uses the material, when there is one
    std::string model;         // its name; the first of the list when it doesn't use the material
    bool openPack = false, openRevert = false, pack = false; // pack: the open question ends in packing, not only saving
    std::string sizeOf, sizeText; // the texture the size was read from
};
MdSimple &redesign_simple()
{
    static MdSimple v;
    return v;
}
int redesign_header(ShaderWorkspace &w)
{
    ui::Module next = ui::Module::ReDesign;
    ui::area_header_begin("redesign-header", ui::Module::ReDesign, &next);
    const int tab = w.materialTab;
    if (ui::header_menu_begin("Material"))
    {
        if (ImGui::MenuItem("Open material file...", nullptr, false, tab == 0))
            w.cmd = ShaderCmd::LoadMaterial;
        RSR_TUT_TARGET("redesign.menu.load_material");
        if (ImGui::MenuItem("Reset to the game material", nullptr, false, tab == 0))
            w.cmd = ShaderCmd::ResetReference;
        if (ImGui::MenuItem("Open in a larger window", nullptr, false, tab == 0))
            w.statePopout = true;
        RSR_TUT_CONTROL("redesign.menu.popout");
        ImGui::Separator();
        if (ImGui::MenuItem("Validate material", nullptr, false, tab == 0))
            w.cmd = ShaderCmd::Validate;
        if (ImGui::MenuItem("Save"))
            w.cmd = ShaderCmd::SaveProject;
        RSR_TUT_TARGET("redesign.menu.save_project");
        if (ImGui::MenuItem("Pack into RPAKs"))
            w.cmd = ShaderCmd::SavePack;
        ImGui::Separator();
        if (ImGui::MenuItem("Open design..."))
            w.fields["md-command"] = "open-design";
        RSR_TUT_TARGET("redesign.menu.open_design");
        if (ImGui::MenuItem("Save design..."))
            w.fields["md-command"] = "save-design";
        RSR_TUT_TARGET("redesign.menu.save_design");
        ui::header_menu_end();
    }
    if (ui::header_menu_begin("Textures"))
    {
        if (ImGui::MenuItem("Read slots from shader", nullptr, false, tab == 0))
            w.cmd = ShaderCmd::ReflectSlots;
        if (ImGui::MenuItem("Add texture slot", nullptr, false, tab == 0))
            w.cmd = ShaderCmd::AddSlot;
        if (ImGui::MenuItem("Texture list"))
        {
            w.props = true;
            w.designTab = 2;
        }
        RSR_TUT_CONTROL("redesign.menu.texture_list");
        ui::header_menu_end();
    }
    if (ui::header_menu_begin("Parameters"))
    {
        if (ImGui::MenuItem("Load parameters", nullptr, false, tab == 0 || tab == 2))
            w.cmd = ShaderCmd::LoadUber;
        if (ImGui::MenuItem("Edit parameters", nullptr, false, tab == 0 || tab == 2))
            w.cmd = ShaderCmd::EditUber;
        ui::header_menu_end();
    }
    if (ui::header_menu_begin("View"))
    {
        if (ImGui::MenuItem("Fewer settings"))
            redesign_simple().details = false;
        if (ImGui::MenuItem("Library", "T", w.library))
            w.library = !w.library;
        RSR_TUT_CONTROL("redesign.menu.library");
        if (ImGui::MenuItem("Properties", "N", w.props))
            w.props = !w.props;
        RSR_TUT_CONTROL("redesign.menu.properties");
        if (ImGui::MenuItem("Cube preview", nullptr, w.mesh == 1))
            w.mesh = w.mesh == 1 ? 0 : 1;
        RSR_TUT_CONTROL("redesign.menu.cube");
        ui::header_menu_end();
    }
    ui::header_gap();
    redesign_tabs(ui::Module::ReDesign, next);
    static const char *const flows[] = {"Material", "Particle", "Opaque"};
    static const ui::Icon flowIcons[] = {ui::Icon::Material, ui::Icon::Sun, ui::Icon::Cube};
    int flow = tab;
    ui::segmented("workflow", &flow, flows, 3, flowIcons);
    if (tab == 0 &&
        ImGui::GetWindowPos().x + ImGui::GetWindowWidth() - ImGui::GetItemRectMax().x > 520 * ui::met().scale)
    {
        ImGui::SameLine();
        if (ui::secondary_button("Validate", ui::Icon::Check))
            w.cmd = ShaderCmd::Validate;
    }
    ui::header_gap();
    ui::HeaderTail tail;
    tail.log_label = w.logLabel;
    tail.primary_label = "Pack into RPAKs";
    tail.primary_icon = ui::Icon::RePackage;
    tail.primary_tooltip = "Save the material and pack it into RPAKs";
    const int r = ui::area_header_end(tail);
    if (r & ui::HeaderPrimaryClicked)
        w.cmd = ShaderCmd::SavePack;
    if (r & ui::HeaderLogClicked)
    {
        w.props = true;
        w.designTab = 3;
    }
    if (next != ui::Module::ReDesign)
        w.pendingModule = int(next);
    return flow;
}
#include "material_designer_simple.inl"
/* Catalog default of the materials `type` field, else its first choice with a reference in the reference library. */
std::string md_default_material_type(State &s, const ShaderWorkspace &w)
{
    const V *field = shader_field(s, "type");
    if (!field || !field->IsObject())
        return {};
    if (field->HasMember("default") && (*field)["default"].IsString() && (*field)["default"].GetStringLength())
        return (*field)["default"].GetString();
    if (!field->HasMember("choices") || !(*field)["choices"].IsArray())
        return {};
    for (const auto &choice : (*field)["choices"].GetArray())
        if (choice.IsString() && std::any_of(w.library_items.begin(), w.library_items.end(),
                                             [&](const auto &it) { return it.family == choice.GetString(); }))
            return choice.GetString();
    return {};
}
/* ---- interactive tutorials (research/tutorials/API.md). The page is borrowed for practice files: the first request
   copies everything it may change, and the copy goes back when the tutorial ends. */
struct MdTutorialCopy
{
    int materialTab, lastTab, designTab, mesh, slot, orbit, light;
    MaterialPreviewOrbit cam;
    std::string filter, renderState, reference, referenceName;
    bool library, props, stateJson, statePopout, showAllFields;
    std::vector<ShaderWorkspace::Texture> textures, materialTextures, opaqueTextures;
    std::map<std::string, std::string> fields, values;
    J uberDoc, edits;
    MaterialDesigner designer;
};
struct MdTutorial
{
    bool active = false, valid = false;
    std::string preset, output; // practice material on the page; output folder when the step began
    MaterialPreviewOrbit cam;
    int orbit = 0, light = 0, slot = 0;
    std::size_t slots = 0, finished = 0, stepFinished = 0, discardUntil = 0;
};
MdTutorial &md_tutorial()
{
    static MdTutorial t;
    return t;
}
// Workspace fields this page owns; the map is shared with the shader and buffer pages.
bool md_own_field(const std::string &key)
{
    for (const char *prefix : {"native-material-", "shader-kind", "tint", "particle-", "pass", "slot-", "opaque-", "material"})
        if (key.starts_with(prefix))
            return true;
    return false;
}
// Catalog values this page writes: the material fields, and the buffer fields "Load parameters" fills in.
bool md_own_value(const std::string &key)
{
    return key.starts_with("materials/create/") || key.starts_with(std::string(page_catalog_tool(BuffersPage)) + "/");
}
// True while the page holds work that is neither a saved design nor practice content.
bool md_unsaved(State &s, ShaderWorkspace &w)
{
    if (md_tutorial().active)
        return false;
    auto own = [](const std::string &path) { return !path.empty() && !ui::tutorial::in_workspace(path_utf8(path)); };
    // A saved or opened design is compared as a whole. Before that, a typed name is work and the name that came with a
    // game material is not.
    const auto name = shader_field(s, "material") ? shader_value(s, "material") : std::string{};
    bool work = !material_designer().savedWork.empty() || (!name.empty() && name != w.fields["material"]) ||
                own(w.fields["particle-source"]) ||
                (w.edits.MemberCount() && shader_parameters_of_material(s, w)) || // else ReShader asks about them
                w.renderState != w.reference;
    for (const auto *list : {&w.textures, &w.materialTextures, &w.opaqueTextures})
        for (const auto &t : *list)
            work |= own(t.dds);
    if (!work)
        return false;
    try
    {
        return md_design_json(s, w) != material_designer().savedWork;
    }
    catch (const std::exception &)
    {
        return true; // text that does not parse yet is still work
    }
}
void md_tutorial_restore(State &s, ShaderWorkspace &w, const MdTutorialCopy &c)
{
    w.materialTab = c.materialTab;
    w.lastTab = c.lastTab;
    w.designTab = c.designTab;
    w.mesh = c.mesh;
    w.slot = c.slot;
    w.orbit = c.orbit;
    w.light = c.light;
    w.cam = c.cam;
    std::snprintf(w.filter, sizeof(w.filter), "%s", c.filter.c_str());
    w.renderState = c.renderState;
    w.reference = c.reference;
    w.referenceName = c.referenceName;
    w.library = c.library;
    w.props = c.props;
    w.stateJson = c.stateJson;
    w.statePopout = c.statePopout;
    w.showAllFields = c.showAllFields;
    w.textures = c.textures;
    w.materialTextures = c.materialTextures;
    w.opaqueTextures = c.opaqueTextures;
    std::erase_if(w.fields, [](const auto &f) { return md_own_field(f.first); });
    w.fields.insert(c.fields.begin(), c.fields.end());
    std::erase_if(s.values, [&](const auto &v) { return md_own_value(v.first); });
    s.values.insert(c.values.begin(), c.values.end());
    w.uberDoc.CopyFrom(c.uberDoc, w.uberDoc.GetAllocator());
    w.edits.CopyFrom(c.edits, w.edits.GetAllocator());
    ++w.uberRev;
    material_designer() = c.designer;
    w.refJob.reset();
    w.droppedTextures.clear();
    w.cmd = ShaderCmd::None;
    // A practice job still running must not write its slots or fields into the restored material.
    const auto pending = s.queue.size() + (s.running ? 1 : 0);
    md_tutorial() = {};
    if (pending)
        md_tutorial().discardUntil = s.completed + pending;
}
void md_tutorial_begin(State &s, ShaderWorkspace &w)
{
    auto c = std::make_shared<MdTutorialCopy>();
    c->materialTab = w.materialTab;
    c->lastTab = w.lastTab;
    c->designTab = w.designTab;
    c->mesh = w.mesh;
    c->slot = w.slot;
    c->orbit = w.orbit;
    c->light = w.light;
    c->cam = w.cam;
    c->filter = w.filter;
    c->renderState = w.renderState;
    c->reference = w.reference;
    c->referenceName = w.referenceName;
    c->library = w.library;
    c->props = w.props;
    c->stateJson = w.stateJson;
    c->statePopout = w.statePopout;
    c->showAllFields = w.showAllFields;
    c->textures = w.textures;
    c->materialTextures = w.materialTextures;
    c->opaqueTextures = w.opaqueTextures;
    for (const auto &f : w.fields)
        if (md_own_field(f.first))
            c->fields.insert(f);
    for (const auto &v : s.values)
        if (md_own_value(v.first))
            c->values.insert(v);
    c->uberDoc.CopyFrom(w.uberDoc, c->uberDoc.GetAllocator());
    c->edits.CopyFrom(w.edits, c->edits.GetAllocator());
    c->designer = material_designer();
    md_tutorial().active = true;
    ui::tutorial::on_exit([c] { md_tutorial_restore(state(), shader_workspace(), *c); });
}
void material_designer_open_material(State &s, const std::string &material);
void material_designer_drop(State &s, const std::vector<std::string> &files);
std::string md_example(const std::string &name)
{
    return name.empty() ? std::string{} : path_text(ui::tutorial::example(("redesign/" + name).c_str()));
}
// Puts a practice material on the page. The same one stays as it is unless a fresh copy is asked for.
void md_tutorial_preset(State &s, ShaderWorkspace &w, const std::string &name, bool fresh)
{
    auto &t = md_tutorial();
    const int flow = name == "particle" ? 1 : name == "opaque" ? 2 : 0;
    if (t.preset == name && !fresh)
    {
        md_set_flow(w, flow);
        return;
    }
    t.preset = name;
    w.uberDoc.SetObject();
    w.edits.SetObject();
    w.selectedField = -1;
    w.showAllFields = false;
    ++w.uberRev;
    material_designer().pendingUber.clear();
    for (const char *key : {"output", "uber", "shaderset"})
        if (shader_field(s, key))
            shader_value(s, key).clear();
    md_set_flow(w, flow);
    if (name == "design" || name == "reference")
    {
        w.textures.clear();
        w.fields["shader-kind"] = "game";
        material_designer_open_material(s, md_example(name == "design" ? "practice_design.json" : "tutorial_reference.json"));
        if (name == "design")
            shader_value(s, "uber") = md_example("practice.uber");
        w.fields["native-material-initialized"] = "true";
        return;
    }
    for (const char *key : {"material", "package"})
        if (shader_field(s, key))
            shader_value(s, key).clear();
    w.fields["material"].clear();
    if (flow == 2)
    {
        w.textures.clear();
        w.fields["opaque-slots-for"].clear();
        for (int i = 0; i < 5; ++i)
            w.fields["pass" + std::to_string(i)].clear();
        return;
    }
    for (const char *key : {"particle-source", "particle-fog", "particle-clip"})
        w.fields[key].clear();
    for (int i = 0; i < 4; ++i)
        w.fields["tint" + std::to_string(i)] = "1";
}
/* One tutorial request: words separated by ';', each `name` or `name=value`, done in order with the page's own
   functions. A step's opening request also marks the point its result is measured from. */
void md_tutorial_apply(State &s, ShaderWorkspace &w, const char *request, bool opening)
{
    auto &t = md_tutorial();
    if (!t.active)
    {
        if (md_unsaved(s, w))
            return; // the tutorial tells the user to save first
        md_tutorial_begin(s, w);
    }
    std::vector<std::pair<std::string, std::string>> words;
    std::stringstream in(request);
    for (std::string word; std::getline(in, word, ';');)
    {
        const auto at = word.find('=');
        words.emplace_back(word.substr(0, at), at == std::string::npos ? std::string{} : word.substr(at + 1));
    }
    const bool fresh = std::any_of(words.begin(), words.end(), [](const auto &x) { return x.first == "fresh"; });
    auto index = [](const std::string &v, std::initializer_list<const char *> names) {
        int i = 0;
        for (const char *n : names)
        {
            if (v == n)
                return i;
            ++i;
        }
        return 0;
    };
    try
    {
        for (const auto &[name, v] : words)
        {
            const bool on = v == "1";
            if (name == "design" || name == "reference" || name == "particle" || name == "opaque")
                md_tutorial_preset(s, w, name, fresh);
            else if (name == "tab")
            {
                w.props = true;
                w.designTab = index(v, {"material", "state", "textures", "log"});
            }
            else if (name == "settings")
                w.props = on;
            else if (name == "library")
                w.library = on;
            else if (name == "filter")
                std::snprintf(w.filter, sizeof(w.filter), "%s", v.c_str());
            else if (name == "flow")
            {
                md_set_flow(w, index(v, {"material", "particle", "opaque"}));
                w.designTab = 0;
            }
            else if (name == "mesh")
                w.mesh = on;
            else if (name == "view")
                w.framePreview();
            else if (name == "turn")
                w.cam.yaw += .8f;
            else if (name == "light")
                w.cam.light += .8f;
            else if (name == "zoom")
                w.cam.zoom *= 1.3f;
            else if (name == "step")
                w.orbit = (w.orbit + 1) % 12;
            else if (name == "slot")
                w.slot = std::atoi(v.c_str());
            else if (name == "json")
                w.stateJson = on;
            else if (name == "popout")
                w.statePopout = on;
            else if (name == "fields")
                w.showAllFields = v == "all";
            else if (name == "reference_name")
                w.referenceName = v;
            else if (name == "kind")
            {
                w.fields["shader-kind"] = v;
                if (v == "game" && shader_field(s, "shaderset"))
                    shader_value(s, "shaderset").clear();
            }
            else if (name == "material" || name == "package" || name == "type")
                shader_value(s, name.c_str()) = v;
            else if (name == "output" || name == "shaderset" || name == "uber")
                shader_value(s, name.c_str()) = md_example(v);
            else if (name == "picture")
                w.fields["particle-source"] = md_example(v);
            else if (name == "pass0")
                w.fields["pass0"] = v;
            else if (name == "tint")
            {
                std::stringstream parts(v);
                int i = 0;
                for (std::string part; i < 4 && std::getline(parts, part, ',');)
                    w.fields["tint" + std::to_string(i++)] = part;
            }
            else if (name == "surface")
            {
                J rules;
                rules.Parse(w.renderState.c_str());
                if (rules.IsObject())
                {
                    shader_string(rules, rules.GetAllocator(), "surfaceProp", v);
                    w.renderState = json(rules);
                }
            }
            else if (name == "field")
            {
                const auto at = v.find(':');
                shader_string(w.edits, w.edits.GetAllocator(), v.substr(0, at).c_str(), v.substr(at + 1));
                ++w.uberRev;
            }
            else if (name == "dds")
            {
                const auto at = v.find(':');
                for (auto &tex : w.textures)
                    if (tex.slot == std::atoi(v.c_str()))
                        tex.dds = md_example(v.substr(at + 1));
            }
            else if (name == "drop")
            {
                std::vector<std::string> files;
                std::stringstream parts(v);
                for (std::string part; std::getline(parts, part, ',');)
                    files.push_back(md_example(part));
                material_designer_drop(s, files);
            }
            else if (name == "spare")
            {
                // A slot the shader did not list: free to switch off or remove.
                if (w.textures.empty() || !w.textures.back().status.empty() || !w.textures.back().dds.empty())
                {
                    ShaderWorkspace::Texture spare;
                    spare.slot = w.textures.empty() ? 0 : w.textures.back().slot + 1;
                    w.textures.push_back(spare);
                }
                w.slot = int(w.textures.size()) - 1;
            }
            else if (name == "enabled" && w.slot >= 0 && w.slot < int(w.textures.size()))
                w.textures[w.slot].enabled = on;
            else if (name == "command" && v == "remove" && w.slot >= 0 && w.slot < int(w.textures.size()))
            {
                w.textures.erase(w.textures.begin() + w.slot);
                w.slot = std::max(0, w.slot - 1);
            }
            else if (name == "command")
                w.cmd = v == "reflect" ? ShaderCmd::ReflectSlots
                        : v == "uber"  ? ShaderCmd::LoadUber
                        : v == "reset" ? ShaderCmd::ResetReference
                                       : w.cmd;
        }
    }
    catch (const std::exception &e)
    {
        s.error = e.what();
    }
    if (!opening)
        return;
    t.output = shader_field(s, "output") ? shader_value(s, "output") : std::string{};
    t.cam = w.cam;
    t.orbit = w.orbit;
    t.light = w.light;
    t.slot = w.slot;
    t.slots = w.textures.size();
    t.stepFinished = s.completed;
    t.valid = false;
}
// Finished jobs: reads a practice report even when its text repeats, and skips a practice job that outlived its tutorial.
void md_tutorial_jobs(State &s, ShaderWorkspace &w)
{
    auto &t = md_tutorial();
    const std::size_t finished = s.completed;
    auto &seen = w.reportSeen[shader_page_slot(s.page)];
    if (t.discardUntil)
    {
        seen = shader_report_stamp(s);
        if (finished >= t.discardUntil)
            t.discardUntil = 0;
    }
    if (finished == t.finished)
        return;
    t.finished = finished;
    if (!t.active || t.discardUntil)
        return;
    seen = 0;
    J d;
    t.valid = finished > t.stepFinished && report(s, d) && flag(d, "valid");
}
void md_tutorial_frame(State &s, ShaderWorkspace &w)
{
    md_tutorial_jobs(s, w);
    RSR_TUT_STATE("redesign.unsaved", md_unsaved(s, w));
    if (const char *arg = RSR_TUT_REQUEST("redesign.prepare"))
        md_tutorial_apply(s, w, arg, true);
    if (const char *arg = RSR_TUT_REQUEST("redesign.set"))
        md_tutorial_apply(s, w, arg, false);
    const auto &t = md_tutorial();
    auto text = [&](const char *key) { return shader_field(s, key) ? shader_value(s, key) : std::string{}; };
    auto field = [&](const char *key) {
        const auto it = w.fields.find(key);
        return it == w.fields.end() ? std::string{} : it->second;
    };
    auto made = [&](const fs::path &file) {
        std::error_code ec;
        const auto output = path_utf8(text("output"));
        return s.completed > t.stepFinished && !output.empty() && ui::tutorial::in_workspace(output) &&
               fs::is_regular_file(output / file, ec);
    };
    auto filled = [&](int i) { return i >= 0 && i < int(w.textures.size()) && !w.textures[i].dds.empty(); };
    auto tab = [&](int i) { return w.props && w.designTab == i; };
    RSR_TUT_STATE("redesign.tab_state", tab(1));
    RSR_TUT_STATE("redesign.tab_textures", tab(2));
    RSR_TUT_STATE("redesign.tab_log", tab(3));
    RSR_TUT_STATE("redesign.flow_particle", w.lastTab == 1);
    RSR_TUT_STATE("redesign.flow_opaque", w.lastTab == 2);
    RSR_TUT_STATE("redesign.view_turned", w.cam.yaw != t.cam.yaw || w.cam.pitch != t.cam.pitch);
    RSR_TUT_STATE("redesign.light_moved", w.cam.light != t.cam.light);
    RSR_TUT_STATE("redesign.zoomed", w.cam.zoom != t.cam.zoom);
    RSR_TUT_STATE("redesign.stepped", w.orbit != t.orbit || w.light != t.light);
    RSR_TUT_STATE("redesign.cube", w.mesh == 1);
    RSR_TUT_STATE("redesign.library_hidden", !w.library);
    RSR_TUT_STATE("redesign.settings_hidden", !w.props);
    RSR_TUT_STATE("redesign.filtered", w.filter[0] != 0);
    RSR_TUT_STATE("redesign.filter_empty", w.filter[0] == 0);
    RSR_TUT_STATE("redesign.palette_open", ui::palette::is_open());
    RSR_TUT_STATE("redesign.reference_loaded",
                  w.referenceName == path_text(ui::tutorial::example("redesign/tutorial_reference.json").filename(), false));
    RSR_TUT_STATE("redesign.state_reset", w.renderState == w.reference);
    RSR_TUT_STATE("redesign.state_changed", w.renderState != w.reference);
    RSR_TUT_STATE("redesign.simple_list", !w.stateJson);
    RSR_TUT_STATE("redesign.popout_open", w.statePopout);
    RSR_TUT_STATE("redesign.slot_chosen", w.slot != t.slot);
    RSR_TUT_STATE("redesign.chosen_filled", filled(w.slot));
    RSR_TUT_STATE("redesign.first_filled", filled(0));
    RSR_TUT_STATE("redesign.all_filled", !w.textures.empty() && std::all_of(w.textures.begin(), w.textures.end(),
                                                                           [](const auto &x) { return !x.dds.empty(); }));
    RSR_TUT_STATE("redesign.slot_added", w.textures.size() > t.slots);
    RSR_TUT_STATE("redesign.slot_removed", w.textures.size() < t.slots);
    RSR_TUT_STATE("redesign.slot_off", w.slot >= 0 && w.slot < int(w.textures.size()) && !w.textures[w.slot].enabled);
    RSR_TUT_STATE("redesign.slots_known", std::any_of(w.textures.begin(), w.textures.end(),
                                                      [](const auto &x) { return !x.status.empty(); }));
    RSR_TUT_STATE("redesign.named", !text("material").empty());
    RSR_TUT_STATE("redesign.packaged", !text("package").empty());
    RSR_TUT_STATE("redesign.both_names", !text("material").empty() && !text("package").empty());
    RSR_TUT_STATE("redesign.output_set", !text("output").empty());
    RSR_TUT_STATE("redesign.output_changed", !text("output").empty() && text("output") != t.output);
    RSR_TUT_STATE("redesign.kind_file", field("shader-kind") == "file");
    RSR_TUT_STATE("redesign.shaderset_set", !text("shaderset").empty());
    RSR_TUT_STATE("redesign.uber_set", !text("uber").empty());
    RSR_TUT_STATE("redesign.fields_loaded", shader_has_fields(w));
    RSR_TUT_STATE("redesign.field_changed", w.edits.MemberCount() > 0);
    RSR_TUT_STATE("redesign.all_fields", w.showAllFields);
    RSR_TUT_STATE("redesign.particle_picture", !field("particle-source").empty());
    RSR_TUT_STATE("redesign.tinted", field("tint0") != "1" || field("tint1") != "1" || field("tint2") != "1" ||
                                         field("tint3") != "1");
    RSR_TUT_STATE("redesign.particle_ready", w.materialTab == 1 && !text("material").empty() &&
                                                 !text("package").empty() && !field("particle-source").empty() &&
                                                 !text("output").empty() &&
                                                 ui::tutorial::in_workspace(path_utf8(text("output"))));
    RSR_TUT_STATE("redesign.pass_set", !field("pass0").empty());
    RSR_TUT_STATE("redesign.validated", t.valid);
    RSR_TUT_STATE("redesign.saved", made("build.json"));
    RSR_TUT_STATE("redesign.packed", made(fs::path("output") / path_utf8(text("package") + ".rpak")));
}
void material_creator_ui(State &s)
{
    auto &w = shader_workspace();
    w.previewPending = false; // set again this frame by any preview or slot texture still loading
    if (w.refJob && w.refJob->done)
    {
        const auto job = std::move(w.refJob);
        w.refJob.reset();
        if (job->error.empty())
        {
            try
            {
                shader_apply_reference(w, job->text, job->family, job->name);
                if (job->adopt)
                    shader_adopt_reference(s, w, job->text);
            }
            catch (const std::exception &e)
            {
                s.error = e.what();
            }
        }
        else
            s.error = job->error;
    }
    // The designer authors through the catalog "materials" tool's create action, found by id (never s.tool = page).
    const int createAction = md_bind_catalog(s);
    if (createAction < 0)
    {
        ImGui::TextUnformatted("Part of RUT is missing. Install RUT again.");
        return;
    }
    shader_register_palette();
    ui::palette::set_context("redesign");
    shader_sync_log(s, w);
    md_tutorial_frame(s, w);
    md_set_flow(w, w.materialTab);
    const int tab = w.materialTab;
    if (w.fields["native-material-initialized"].empty())
    {
        w.fields["native-material-initialized"] = "true";
        w.defaultReference = true;
    }
    /* Starting type: the saved/current catalog value, else the catalog default, else the first catalog choice the
       reference library has a reference for. The reference and its state come from that library entry, as soon as the
       library is there and unless a reference was chosen meanwhile. */
    if (w.defaultReference)
    {
        redesign_library_index(w);
        if (w.refJob || !w.referenceName.empty() || w.renderState != "{}" || w.cmd == ShaderCmd::LoadLibrary)
            w.defaultReference = false;
        else if (!w.library_items.empty() || !material_references_status().reading)
        {
            w.defaultReference = false;
            auto &type = shader_value(s, "type");
            if (type.empty())
                type = md_default_material_type(s, w);
            for (int i = 0; i < int(w.library_items.size()); ++i)
                if (w.library_items[i].family == type)
                {
                    shader_load_library(s, w, i, false);
                    break;
                }
        }
    }
    /* Opaque slots are reflected from the chosen shaderset (shader-native slots), once per shaderset. */
    if (tab == 2 && w.textures.empty() && shader_field(s, "shaderset"))
        if (const auto &set = shader_value(s, "shaderset"); !set.empty() && w.fields["opaque-slots-for"] != set &&
                                                            w.cmd == ShaderCmd::None)
        {
            w.fields["opaque-slots-for"] = set;
            w.cmd = ShaderCmd::ReflectSlots;
        }
    try
    {
        for (const auto &path : w.droppedTextures)
        {
            if (w.dropSlot >= 0 && w.dropSlot < int(w.textures.size()))
            {
                w.slot = w.dropSlot;
                w.textures[w.slot].dds = path;
            }
            else
                shader_assign_texture(s, w, path);
            w.dropSlot = -1;
        }
        w.droppedTextures.clear();
        w.dropSlot = -1;
        shader_poll_report(s, w);
        md_apply_uber(w);
        md_run_command(s, w);
        shader_run_command(s, w);
    }
    catch (const std::exception &e)
    {
        s.error = e.what();
    }
    if (w.pendingSpace >= 0 || w.pendingModule >= 0)
    {
        shader_apply_pending(s, w);
        return;
    }
    ImGui::PushID("redesign");
    if (!redesign_simple().details && !md_tutorial().active) // the tutorials explain the full workspace
    {
        try
        {
            redesign_draw_simple(s, w);
        }
        catch (const std::exception &e)
        {
            s.error = e.what();
        }
        ImGui::PopID();
        shader_apply_pending(s, w);
        return;
    }
    shader_keys(w, true);
    // Commit the workflow after drawing so every control sees the same catalog action.
    const int nextTab = redesign_header(w);
    const auto &m = ui::met();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float statusH = std::round(m.row_h * .8f), bodyH = std::max(120.f, avail.y - statusH);
    const float split = 6 * m.scale;
    const auto panes = ui::pane_sides(
        ImGui::GetCursorScreenPos(), {avail.x, bodyH},
        {w.library ? "redesign.library" : nullptr, std::min(270 * m.scale, avail.x * .17f), ui::pane_list_least()},
        {w.props ? "redesign.props" : nullptr, std::min(420 * m.scale, avail.x * .27f), ui::pane_props_least()},
        ui::pane_form_least(), split);
    const float libW = panes.first, propsW = panes.second, centreW = panes.rest;
    const ImVec2 start = ImGui::GetCursorPos();
    if (w.library)
    {
        redesign_library(w, {libW, bodyH});
        ImGui::SameLine(0, split);
    }
    redesign_centre(s, w, {centreW, bodyH});
    if (w.props)
    {
        ImGui::SameLine(0, split);
        ui::PropTab tabs[] = {{ui::Icon::Sliders, "Material and parameters"},
                              {ui::Icon::Layers, "Render states"},
                              {ui::Icon::Texture, "Textures"},
                              {ui::Icon::Code, "Advanced and log"}};
        int missing = 0;
        for (auto &t : w.textures)
            if (t.enabled && t.status == "Required" && t.dds.empty() && !t.guid)
                ++missing;
        if (missing)
        {
            tabs[2].badge = missing;
            tabs[2].badge_tone = ui::Tone::Warn;
        }
        const int ptab = ui::properties_column_begin("props", tabs, int(std::size(tabs)), &w.designTab, {propsW, bodyH});
        RSR_TUT_TARGET_WINDOW("redesign.settings");
        try
        {
            if (ptab == 0)
                redesign_material_tab(s, w);
            else if (ptab == 1)
                redesign_state_tab(s, w);
            else if (ptab == 2)
                redesign_textures_tab(s, w);
            else
                redesign_advanced_tab(s, w);
        }
        catch (const std::exception &e)
        {
            s.error = e.what();
        }
        ui::properties_column_end();
    }
    ImGui::SetCursorPos({start.x, start.y + bodyH});
    const ImVec2 statusAt = ImGui::GetCursorScreenPos();
    shader_status_bar(s, w, statusH, true);
    RSR_TUT_TARGET_RECT("redesign.status", statusAt, ImVec2(statusAt.x + avail.x, statusAt.y + statusH));
    if (nextTab != tab)
    {
        w.materialTab = nextTab;
        w.designTab = 0;
    }
    ImGui::PopID();
    if (w.statePopout)
    {
        ImGui::SetNextWindowSize({620, 520}, ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Render states as text (JSON)", &w.statePopout))
        {
            RSR_TUT_TARGET_WINDOW("redesign.popout");
            ui::push_font_mono();
            ImGui::InputTextMultiline("##state-popout", &w.renderState, {-1, -1});
            ui::pop_font();
        }
        ImGui::End();
    }
    shader_apply_pending(s, w);
}

/* ---------------------------------------------------------------- material designer entry points (SPEC P8) */
void material_designer_ui(State &s)
{
    material_creator_ui(s);
}
void material_designer_open_material(State &s, const std::string &material);
void material_designer_open_shader(State &s, const std::string &designBuildJson);
/* Drops on the designer: textures fill the slot under the cursor (or the next free one); material designs and material JSON open for editing; shader design build reports set the
   shader. Anything else is a source asset, which converts in the RePort Materials lane, so it is staged there. */
void material_designer_drop(State &s, const std::vector<std::string> &files)
{
    auto &w = shader_workspace();
    bool first = true;
    for (const auto &file : files)
        try
        {
            if (redesign_texture_file(file))
            {
                w.droppedTextures.push_back(file);
                continue;
            }
            const auto path = path_utf8(file);
            if (lower(path_text(path.extension())) == ".json")
            {
                const auto text = read(path);
                J doc;
                doc.Parse(text.c_str());
                if (!doc.HasParseError() && doc.IsObject())
                {
                    const auto schema = str(doc, "schema");
                    if (schema == "resource-shader-design-build-v1")
                    {
                        material_designer_open_shader(s, text);
                        continue;
                    }
                    if (schema == "resource-material-design-v1" || shader_is_reference(doc))
                    {
                        material_designer_open_material(s, file);
                        continue;
                    }
                }
            }
            open_report_lane(s, ReportMaterialsPage);
            stage_asset(s, file, first);
            first = false;
        }
        catch (const std::exception &e)
        {
            s.error = e.what();
        }
}
/* A shader built in the shader designer: its report gives the shaderset and texture slots. Slot files are kept per
   slot number, the uber buffer is reloaded from the new shader. */
void material_designer_open_shader(State &s, const std::string &designBuildJson)
{
    J doc;
    doc.Parse(designBuildJson.c_str());
    if (doc.HasParseError() || !doc.IsObject())
    {
        s.error = "The result of the shader build could not be read. Compile the shader again in ReShader.";
        return;
    }
    if (doc.HasMember("errors") && doc["errors"].IsArray() && !doc["errors"].Empty())
    {
        std::string errors;
        for (const auto &e : doc["errors"].GetArray())
            errors += (errors.empty() ? "" : "\n") + (e.IsString() ? std::string(e.GetString()) : json(e));
        s.error = errors;
        return;
    }
    switch_module(s, ui::Module::ReDesign);
    if (md_bind_catalog(s) < 0)
    {
        s.error = "Part of RUT is missing. Install RUT again.";
        return;
    }
    auto &w = shader_workspace();
    auto &d = material_designer();
    md_set_flow(w, w.materialTab == 2 ? 2 : 0);
    if (const auto set = str(doc, "shaderset"); !set.empty() && shader_field(s, "shaderset"))
        shader_value(s, "shaderset") = set;
    if (doc.HasMember("textures") && doc["textures"].IsArray())
    {
        std::vector<ShaderWorkspace::Texture> textures;
        for (const auto &e : doc["textures"].GetArray())
        {
            if (!e.IsObject())
                continue;
            ShaderWorkspace::Texture t;
            t.slot = e.HasMember("slot") && e["slot"].IsInt() ? e["slot"].GetInt() : int(textures.size());
            t.role = str(e, "role");
            if (t.role.empty())
                t.role = str(e, "name");
            if (t.role.empty())
                t.role = "texture";
            t.status = str(e, "status");
            for (const auto &old : w.textures)
                if (old.slot == t.slot)
                {
                    t.dds = old.dds;
                    t.enabled = old.enabled;
                }
            textures.push_back(std::move(t));
        }
        w.textures = std::move(textures);
        w.slot = 0;
    }
    d.shaderBuild = designBuildJson;
    if (doc.HasMember("design"))
    {
        const auto &design = doc["design"];
        try
        {
            d.shaderDesign = design.IsString() ? read(path_utf8(design.GetString())) : json(design);
        }
        catch (const std::exception &e)
        {
            s.error = e.what();
        }
    }
    w.fields["shader-kind"] = "design";
    w.cmd = ShaderCmd::LoadUber;
}
/* Opens a material for editing: a material design (resource-material-design-v1) restores the whole design; any
   material JSON with the reference state keys (a game export or a RePort conversion) becomes the reference and the
   edited material. Accepts a file path or the JSON text itself. */
void material_designer_open_material(State &s, const std::string &material)
{
    std::string text = material, name;
    const auto start = material.find_first_not_of(" \t\r\n");
    if (start == std::string::npos || material[start] != '{')
    {
        const auto path = path_utf8(material);
        text = read(path);
        name = path_text(path.filename(), false);
    }
    J doc;
    doc.Parse(text.c_str());
    if (doc.HasParseError() || !doc.IsObject())
    {
        s.error = "This is not a material file. Choose the JSON file of a material.";
        return;
    }
    switch_module(s, ui::Module::ReDesign);
    if (md_bind_catalog(s) < 0)
    {
        s.error = "Part of RUT is missing. Install RUT again.";
        return;
    }
    auto &w = shader_workspace();
    try
    {
        if (!md_confirm_leave(s, w, GetActiveWindow()))
            return;
        if (str(doc, "schema") == "resource-material-design-v1")
        {
            md_load_design(s, w, doc);
            return;
        }
        if (!shader_is_reference(doc))
            throw Error((name.empty() ? std::string("The material") : name) + " is not a full material, so it cannot "
                                                                              "be edited here. Choose the JSON file "
                                                                              "of a material.");
        md_set_flow(w, 0);
        auto family = str(doc, "shaderType");
        material_designer().savedWork.clear();
        if (!family.empty() && shader_field(s, "type"))
            shader_value(s, "type") = family;
        else if (shader_field(s, "type"))
            family = shader_value(s, "type");
        if (name.empty())
            name = str(doc, "name");
        w.refJob.reset();
        shader_apply_reference(w, text, family, name);
        shader_adopt_reference(s, w, text);
        w.fields["native-material-initialized"] = "true";
    }
    catch (const std::exception &e)
    {
        s.error = e.what();
    }
}
/* --ui-capture real content (shared env contract): RUT_CAPTURE_OPEN=<path>[;<path>...] goes through
   material_designer_drop (material JSON, material designs, shader design builds, textures); RUT_CAPTURE_SELECT picks
   the first game library material whose label or family contains the text, case-insensitive, through the library
   row's own LoadLibrary command, so its textures and native preview resolve from the Game folder packages. Returns
   false when neither is set. */
bool material_designer_capture_real()
{
    const auto open = rsr::env_setting_text("RUT_CAPTURE_OPEN");
    const auto select = rsr::env_setting_text("RUT_CAPTURE_SELECT");
    if (open.empty() && select.empty())
        return false;
    auto &s = state();
    auto &w = shader_workspace();
    s.page = MaterialsPage;
    w = ShaderWorkspace{};
    material_designer() = MaterialDesigner{};
    if (md_bind_catalog(s) < 0)
        return true;
    std::vector<std::string> files;
    for (std::size_t at = 0; at <= open.size();)
    {
        auto end = open.find(';', at);
        if (end == std::string::npos)
            end = open.size();
        if (end > at)
            files.push_back(open.substr(at, end - at));
        at = end + 1;
    }
    if (!files.empty())
        material_designer_drop(s, files);
    if (!select.empty())
    {
        (void)wait_material_references();
        redesign_library_index(w);
        for (int i = 0; i < int(w.library_items.size()); ++i)
            if (contains_nocase(w.library_items[i].label.c_str(), select.c_str()) ||
                contains_nocase(w.library_items[i].family.c_str(), select.c_str()))
            {
                w.cmd = ShaderCmd::LoadLibrary;
                w.cmdArg = i;
                break;
            }
    }
    return true;
}
/* --ui-capture: the designer is loading while the library is made, a library material exports from its package or a
   preview or slot texture is still rendering. */
bool material_designer_loading()
{
    const auto &w = shader_workspace();
    return material_references_status().reading || w.defaultReference || w.refJob != nullptr || w.cmd != ShaderCmd::None || w.previewPending;
}
/* --ui-capture fixtures (never outside capture, and only without RUT_CAPTURE_OPEN/RUT_CAPTURE_SELECT): 0 material
   with textures, 1 material with empty slots, 2 particle, 3 opaque. */
void material_designer_capture(int variant)
{
    auto &s = state();
    if (!s.loaded)
        load(s);
    if (material_designer_capture_real())
        return;
    auto &w = shader_workspace();
    s.page = MaterialsPage;
    w = ShaderWorkspace{};
    w.uberDoc.Parse(
        R"({"bytes":32,"fields":[{"name":"c_albedoTint","offset":0,"length":12,"value":"1, 0.86, 0.7",)"
        R"("editable":true},{"name":"c_glossScale","offset":12,"length":4,"value":"0.85","editable":true},)"
        R"({"name":"c_specIntensity","offset":16,"length":4,"value":"0.4","editable":true},{"name":"c_normalStrength",)"
        R"("offset":20,"length":4,"value":"1.2","editable":true},{"name":"c_useDetail","offset":24,"length":4,)"
        R"("value":"true","editable":true}]})");
    w.edits.SetObject();
    ++w.uberRev;
    material_designer() = MaterialDesigner{};
    if (md_bind_catalog(s) < 0)
        return;
    const int flow = variant == 2 ? 1 : variant == 3 ? 2 : 0;
    w.lastTab = flow;
    w.materialTab = flow;
    if (flow == 1)
        return;
    int i = 0;
    for (auto role : {"albedo", "normal", "gloss", "specular", "ao", "cavity", "emissive", "detail"})
    {
        if (flow == 2 && i == 4)
            break;
        ShaderWorkspace::Texture t;
        t.slot = i;
        t.role = role;
        t.status = i < 4 ? "Required" : "Optional";
        if (i < 5 && variant != 1)
            t.dds = std::string("C:/textures/r97_") + role + ".dds";
        w.textures.push_back(t);
        ++i;
    }
    w.fields["native-material-initialized"] = "true";
}

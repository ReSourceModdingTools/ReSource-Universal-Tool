// Included inside map_editor.cpp after selection and panel helpers.
// Placement hologram and list drag (map_editor_placement.inl, included later).
void arm_entity_placement(State &s, Entity e);
void place_drag_source(State &s, const char *label, const std::function<void()> &arm);
namespace s3_editor
{
using Type = S3FieldType;

// Schema text is string_view: an absent value has a null data() that ImStristr must never see.
bool matches(std::string_view text, const char *filter)
{
    return !text.empty() && ImStristr(text.data(), text.data() + text.size(), filter, nullptr);
}

bool busy(const State &s)
{
    return s.terrain_stroke || s.live_paint_transaction || s.authoring_drag || s.drag_axis >= 0 ||
           s.trigger_drag_axis >= 0;
}

void place(State &s, std::string name, bool bind)
{
    ObjectId id{};
    if (rb_is_world_class_s3(name))
    {
        if (s.editor.document().entities.empty())
            return;
        id = s.editor.document().entities.front().id;
    }
    else if (bind)
    {
        auto doc = s.editor.document();
        if (doc.entities.empty() || doc.next_id > max_object_id)
        {
            s.status = "Cannot allocate entity.";
            return;
        }
        Entity entity;
        entity.id = id = doc.next_id++;
        entity.set_property("classname", name);
        auto &world = doc.entities.front().brushes;
        for (const auto &brush : world)
            if (selected(s, brush.id))
                entity.brushes.push_back(brush);
        if (entity.brushes.empty() || entity.brushes.size() != s.editor.selection().size())
        {
            s.status = "Select only individual world brushes to bind them.";
            return;
        }
        std::erase_if(world, [&](const auto &brush) { return selected(s, brush.id); });
        doc.entities.push_back(std::move(entity));
        std::string error;
        if (!s.editor.apply_document(std::move(doc), error))
        {
            s.status = error;
            return;
        }
    }
    else
    {
        // A point entity follows the cursor as a hologram; the click (or the drop) decides where it goes.
        Entity e;
        e.set_property("classname", name);
        arm_entity_placement(s, std::move(e));
        return;
    }
    activate_authoring(s, AuthoringMode::None);
    s.editor.select(id);
    if (!rb_is_world_class_s3(name))
        changed(s);
    selection_changed(s);
    focus_prop_tab(s, PropTab::Object);
    s.status = "Selected " + name;
}

bool palette(State &s, int category, const char *filter)
{
    // Which classes a Place category lists; the others list none.
    const auto listed_here = [category](std::string_view name) {
        return category == 1                       ? true
               : category == scripts_category      ? entity_io::script_class(name)
               : category == script_props_category ? rb_class_is_s3("script_prop", name)
                                                   : rb_class_is_s3("mover", name);
    };
    if (category != 1 && category != scripts_category && category != script_props_category &&
        category != movers_category)
        return false;
    static bool bind = false;
    // Built again only when another game is chosen.
    static const S3EntityClass *listed = nullptr;
    static std::map<int, std::vector<EntityClassGroup>> lists;
    const auto classes = rb_entity_schema_s3();
    if (classes.empty())
    {
        const auto why = rb_entity_schema_error_s3();
        ImGui::PushTextWrapPos(0);
        ImGui::TextUnformatted(why.data(), why.data() + why.size());
        ImGui::PopTextWrapPos();
        return true;
    }
    if (listed != classes.data())
        lists.clear();
    listed = classes.data();
    const auto [list, fresh] = lists.try_emplace(category);
    auto &groups = list->second;
    if (fresh)
    {
        std::vector<std::string_view> names;
        for (const auto &cls : classes)
            if (listed_here(cls.classname))
                names.push_back(cls.classname);
        groups = group_entity_classes(names);
    }
    auto visible = [&](const EntityClassRow &row) {
        return !*filter || matches(entity_class_words(row.classname), filter) || matches(row.classname, filter) ||
               matches(rb_entity_description_s3(row.classname), filter);
    };
    bool any = false;
    for (const auto &group : groups)
        any = any || count_entity_classes(group, visible) > 0;
    if (!any)
        return false;
    ImGui::PushID("s3-palette");
    ImGui::BeginDisabled(busy(s));
    if (category == 1)
        ImGui::SeparatorText("All entities");
    if (!s.editor.selection().empty())
        ImGui::Checkbox("Use selected brushes", &bind),
            ImGui::SetItemTooltip("Turn the selected brushes into the entity you pick instead of placing a point");
    draw_entity_class_groups(groups, *filter != 0, {}, visible, [&](const EntityClassRow &row) {
        if (ImGui::Selectable(row.label.c_str()))
        {
            place(s, std::string(row.classname), bind);
            bind = false;
        }
        RSR_TUT_CONTROL_N("rebuild.create.entity.", std::string(row.classname));
        place_drag_source(s, row.label.c_str(), [&] { place(s, std::string(row.classname), false); });
        if (ImGui::IsItemHovered())
        {
            // string_views are not NUL-terminated: print them with explicit lengths.
            const auto about = rb_entity_description_s3(row.classname);
            if (studio_tip_adds(about, row.label + " " + std::string(row.classname)))
                ImGui::SetTooltip("%.*s", int(about.size()), about.data());
        }
    });
    ImGui::EndDisabled();
    ImGui::PopID();
    return true;
}

const char *label(Type t)
{
    switch (t)
    {
    case Type::Float:
    case Type::Float16Id:
        return "Float";
    case Type::Integer:
        return "Integer";
    case Type::Short:
        return "Short";
    case Type::Byte:
        return "Byte";
    case Type::Boolean:
        return "Boolean";
    case Type::Vector3:
        return "Vector";
    case Type::Color:
        return "Color";
    case Type::String:
    case Type::String19Id:
        return "String";
    case Type::Void:
        return "No parameter";
    case Type::Custom:
        return "Custom";
    default:
        return "Raw";
    }
}

// Editor validation for new values. Never round-trip untouched map strings
// through numeric widgets, including noncanonical spellings.
bool valid(Type type, const std::string &value)
{
    std::istringstream input(value);
    input.imbue(std::locale::classic());
    int n;
    float f;
    switch (type)
    {
    case Type::Boolean:
        return value == "0" || value == "1";
    case Type::Byte:
        if (!(input >> n) || n < 0 || n > 255)
            return false;
        break;
    case Type::Short:
        if (!(input >> n) || n < -32768 || n > 32767)
            return false;
        break;
    case Type::Integer:
        if (!(input >> n))
            return false;
        break;
    case Type::Float:
    case Type::Float16Id:
        if (!(input >> f) || !std::isfinite(f))
            return false;
        break;
    case Type::Vector3:
        for (int i = 0; i < 3; ++i)
            if (!(input >> f) || !std::isfinite(f))
                return false;
        break;
    case Type::Color:
        for (int i = 0; i < 4; ++i)
        {
            if (i == 3 && (input >> std::ws).eof())
                return true;
            if (!(input >> n) || n < 0 || n > 255)
                return false;
        }
        break;
    case Type::Void:
        return value.empty();
    default:
        return true;
    }
    return (input >> std::ws).eof();
}

struct Draft
{
    ObjectId entity{};
    std::uint64_t revision{};
    std::size_t index{};
    std::string key, value;
    Type type{};
    bool output{}, raw{}, flags{}, numeric{};
    std::array<std::string, 5> parts{};
    char separator = ',';
    std::string error;

    void start(State &s, const Entity &e, std::size_t pos, std::string name, Type t, bool event)
    {
        *this = {};
        entity = e.id;
        revision = s.editor.revision();
        index = pos;
        flags = t == Type::Integer && rb_is_bitmask_key_s3(name);
        key = std::move(name);
        type = t;
        output = event;
        if (index < e.properties.size())
        {
            key = e.properties[index].first;
            value = e.properties[index].second;
        }
        numeric = valid(type, value) || (type == Type::Color && value.empty());
        if (!output)
            return;
        // ESC wins over comma.
        if (index == e.properties.size())
        {
            parts[3] = "0";
            parts[4] = "-1";
            return;
        }
        if (value.find('\x1b') != value.npos)
            separator = '\x1b';
        if (std::count(value.begin(), value.end(), separator) != 4)
        {
            raw = true;
            return;
        }
        std::size_t begin = 0;
        for (auto &part : parts)
        {
            auto end = value.find(separator, begin);
            part = value.substr(begin, end - begin);
            begin = end + 1;
        }
    }
};

void text_box(const char *title, std::string &value)
{
    ImGui::TextUnformatted(title);
    ImGui::SetNextItemWidth(-1);
    ImGui::PushID(title);
    ImGui::InputText("##text", &value, ImGuiInputTextFlags_AutoSelectAll);
    ImGui::PopID();
}

// "R G B" or "R G B A" in bytes.
std::optional<std::array<int, 4>> colour_bytes(const std::string &value, bool *alpha = nullptr)
{
    std::array<int, 4> bytes{0, 0, 0, 255};
    std::istringstream in(value);
    in.imbue(std::locale::classic());
    if (!(in >> bytes[0] >> bytes[1] >> bytes[2]))
        return {};
    const bool has_alpha = bool(in >> bytes[3]);
    if (!has_alpha)
        bytes[3] = 255;
    if (alpha)
        *alpha = has_alpha;
    return bytes;
}
std::array<float, 3> colour_unit(const std::array<int, 4> &bytes)
{
    return {float(bytes[0]) / 255, float(bytes[1]) / 255, float(bytes[2]) / 255};
}
// owner and key name the edited property for the colour picker.
void scalar(State &s, ObjectId owner, const std::string &key, Type t, std::string &value, bool flags, bool numeric)
{
    if (t == Type::Boolean)
    {
        if (ImGui::RadioButton("False", value == "0"))
            value = "0";
        ImGui::SameLine();
        if (ImGui::RadioButton("True", value == "1"))
            value = "1";
        return;
    }
    if (t == Type::Vector3 || t == Type::Color)
    {
        ImGui::TextDisabled("%s", t == Type::Vector3 ? "X Y Z" : "R G B or R G B A");
        // An unset color can be picked too; the draft stays empty until one is.
        if (numeric && (valid(t, value) || (t == Type::Color && value.empty())))
        {
            std::istringstream in(value);
            in.imbue(std::locale::classic());
            ImGui::SetNextItemWidth(-1);
            if (t == Type::Vector3)
            {
                float v[3]{};
                in >> v[0] >> v[1] >> v[2];
                if (ImGui::InputFloat3("##vector", v, "%.7g"))
                {
                    std::ostringstream out;
                    out.imbue(std::locale::classic());
                    out.precision(9);
                    out << v[0] << ' ' << v[1] << ' ' << v[2];
                    value = out.str();
                }
            }
            else
            {
                bool alpha = false;
                auto bytes = colour_bytes(value, &alpha).value_or(std::array<int, 4>{255, 255, 255, 255});
                auto rgb = colour_unit(bytes);
                bool edited = blend_paint::colour_field(
                    s, "entity-" + std::to_string(owner) + "-" + key, rgb,
                    [&s, key] {
                        std::vector<MapColour> found;
                        for (const auto &e : s.editor.document().entities)
                            for (const auto &[name, text] : e.properties)
                                if (name == key && valid(Type::Color, text))
                                    if (const auto own = colour_bytes(text))
                                        found.push_back({e.origin(), colour_unit(*own)});
                        return found;
                    },
                    key.c_str());
                if (edited)
                    for (std::size_t i = 0; i < rgb.size(); ++i)
                        bytes[i] = int(std::lround(rgb[i] * 255));
                if (alpha)
                {
                    ImGui::SetNextItemWidth(-1);
                    edited |= ImGui::SliderInt("##alpha", &bytes[3], 0, 255, "Alpha %d", ImGuiSliderFlags_AlwaysClamp);
                }
                if (edited)
                {
                    value.clear();
                    for (int i = 0; i < (alpha ? 4 : 3); ++i)
                        value += (i ? " " : "") + std::to_string(bytes[std::size_t(i)]);
                }
            }
        }
    }
    ImGui::SetNextItemWidth(-1);
    // Keep an empty draft until the author supplies a value, even for zero.
    if ((t == Type::Integer || t == Type::Byte || t == Type::Short) && numeric)
    {
        int n{};
        std::istringstream input(value);
        input.imbue(std::locale::classic());
        input >> n;
        if (ImGui::InputInt("##integer", &n, 0, 0))
            value = std::to_string(n);
    }
    else if ((t == Type::Float || t == Type::Float16Id) && numeric)
    {
        float f{};
        std::istringstream input(value);
        input.imbue(std::locale::classic());
        input >> f;
        if (ImGui::InputFloat("##float", &f, 0, 0, "%.9g"))
        {
            std::ostringstream out;
            out.imbue(std::locale::classic());
            out.precision(9);
            out << f;
            value = out.str();
        }
    }
    else
    {
        ImGuiInputTextFlags mode = 0;
        if (t == Type::Integer || t == Type::Byte || t == Type::Short)
            mode = ImGuiInputTextFlags_CharsDecimal;
        if (t == Type::Float || t == Type::Float16Id)
            mode = ImGuiInputTextFlags_CharsScientific;
        // A key that names an asset or an entity takes its picker.
        const auto *entity = find_entity(s, owner);
        bool picker = false;
        if (entity && !mode)
            inspector_pickers::value_field(s, "s3-" + std::to_string(owner), entity->property("classname"), key, value,
                                           tool_kit::panel_device(), picker);
        if (!picker)
        {
            ImGui::SetNextItemWidth(-1);
            ImGui::InputTextWithHint("##scalar", label(t), &value, mode);
        }
    }
    if (flags && (value.empty() || valid(Type::Integer, value)))
    {
        int mask = 0;
        std::istringstream(value) >> mask;
        unsigned bits = static_cast<unsigned>(mask);
        ImGui::TextWrapped("Bit numbers. Unnamed bits have no recovered meaning.");
        for (unsigned i = 0; i < 32; ++i)
        {
            if (i % 4)
                ImGui::SameLine();
            if (ImGui::CheckboxFlags(std::to_string(i).c_str(), &bits, 1u << i))
                value = std::to_string(std::bit_cast<int>(bits));
        }
    }
}

bool connection(State &s, Draft &draft)
{
    auto &p = draft.parts;
    if (draft.raw)
    {
        text_box("Original connection", draft.value);
        ImGui::TextWrapped("This value has a different field count. Use five fields to edit as a connection.");
        const auto sep = draft.value.find('\x1b') != draft.value.npos ? '\x1b' : ',';
        if (std::count(draft.value.begin(), draft.value.end(), sep) != 4)
            return false;
        draft.separator = sep;
        std::size_t start = 0;
        for (auto &part : p)
        {
            const auto end = draft.value.find(sep, start);
            part = draft.value.substr(start, end - start);
            start = end + 1;
        }
        draft.raw = false;
    }
    // Names come from the map; special targets such as !self are typed.
    text_box("Target", p[0]);
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##target-list", "Entities in this map"))
    {
        std::set<std::string> names;
        for (const auto &entity : s.editor.document().entities)
            if (auto name = entity.property("targetname"); !name.empty())
                names.insert(std::move(name));
        for (const auto &name : names)
            if (ImGui::Selectable(name.c_str(), name == p[0]))
                p[0] = name;
        if (names.empty())
            ImGui::TextDisabled("No entity has a name yet");
        ImGui::EndCombo();
    }
    text_box("Input", p[1]);
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##input-list", "Target inputs"))
    {
        bool found = false;
        for (const auto &target : s.editor.document().entities)
        {
            if (p[0].empty() || target.property("targetname") != p[0])
                continue;
            const auto *cls = rb_find_entity_s3(target.property("classname"));
            if (!cls)
                continue;
            found = true;
            ImGui::PushID(int(target.id));
            ImGui::TextDisabled("%.*s", int(cls->classname.size()), cls->classname.data());
            for (const auto &field : cls->fields)
            {
                if (!field.is_input() || field.name == "CallScriptFunction")
                    continue;
                ImGui::PushID(&field);
                auto item = std::string(field.name) + "   " + label(field.type);
                if (ImGui::Selectable(item.c_str()))
                    p[1] = field.name;
                ImGui::PopID();
            }
            ImGui::PopID();
        }
        if (!found)
            ImGui::TextWrapped("No matching named entity with a registered class. Enter the input manually.");
        ImGui::EndCombo();
    }
    text_box("Parameter", p[2]);
    text_box("Delay", p[3]);
    text_box("Fire count", p[4]);
    if (ImStricmp(p[1].c_str(), "CallScriptFunction") == 0)
    {
        ImGui::TextWrapped("Season 3 rejects CallScriptFunction in outputs.");
        return false;
    }
    if (p[0].empty() || p[1].empty() || (!p[3].empty() && !valid(Type::Float, p[3])) ||
        (!p[4].empty() && !valid(Type::Integer, p[4])))
        return false;
    draft.value.clear();
    for (const auto &part : p)
    {
        if (part.size() > 255 || part.find('\x1b') != part.npos)
            return false;
        if (part.find(',') != part.npos)
            draft.separator = '\x1b';
    }
    for (std::size_t i = 0; i < p.size(); ++i)
    {
        if (i)
            draft.value += draft.separator;
        draft.value += p[i];
    }
    return true;
}

bool edit_popup(State &s, const Entity &e, Draft &d)
{
    if (!ImGui::BeginPopup("edit-s3"))
        return false;
    if (d.entity != e.id || d.revision != s.editor.revision())
    {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return false;
    }
    ImGui::PushItemWidth(studio_px(245));
    ImGui::Dummy({studio_px(245), 0});
    ImGui::TextUnformatted(d.key.c_str());
    if (!d.output)
        ImGui::TextDisabled("%s", label(d.type));
    bool ok;
    if (d.output)
        ok = connection(s, d);
    else
    {
        scalar(s, d.entity, d.key, d.type, d.value, d.flags, d.numeric);
        ok = valid(d.type, d.value);
    }
    if (!ok)
        ImGui::TextDisabled("Incomplete or invalid value");
    ImGui::BeginDisabled(!ok);
    const bool save = ImGui::Button("Apply");
    ImGui::EndDisabled();
    bool remove = false;
    if (d.index < e.properties.size())
    {
        ImGui::SameLine();
        remove = ImGui::Button("Remove");
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel"))
        ImGui::CloseCurrentPopup();
    bool applied = false;
    if (save || remove)
    {
        applied = s.editor.edit_entity_property(d.entity, d.index, d.key, remove ? nullptr : &d.value);
        if (applied)
        {
            changed(s);
            ImGui::CloseCurrentPopup();
        }
        else
            d.error = "Cannot store this value. Check origin, quotes and token length.";
    }
    if (!d.error.empty())
        ImGui::TextWrapped("%s", d.error.c_str());
    ImGui::PopItemWidth();
    ImGui::EndPopup();
    return applied;
}

bool details(State &s, const Entity &e)
{
    const auto *cls = rb_find_entity_s3(e.property("classname"));
    if (!cls)
        return false;
    const bool shown = ImGui::CollapsingHeader("Season 3 schema");
    RSR_TUT_CONTROL("rebuild.create.schema");
    if (!shown)
        return false;
    static Draft draft;
    static std::string filter;
    static int section = 0;
    ImGui::PushID("s3-details");
    ImGui::BeginDisabled(busy(s));
    ImGui::TextUnformatted(cls->classname.data(), cls->classname.data() + cls->classname.size());
    inspector_tip(std::string(cls->native_class).c_str());
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##find", "Filter", &filter);
    inspector_tip("Filters by key, member or class");
    ImGui::SetNextItemWidth(-1);
    ImGui::Combo("##role", &section, "Keys\0Inputs\0Outputs\0");
    inspector_tip(section == 0 ? "Unset keys stay omitted. Constructor values can change before spawn. Missing "
                                 "defaults are unknown."
                  : section == 1 ? "Inputs receive connections. Select a name to copy it."
                                 : "Select an output to add a connection, or a connection to edit it.");
    bool open = false, any = false;
    const auto count = e.properties.size();
    // One row per key: name on the left, value or unset dim on the right; detail lives in the row tooltip.
    std::string tip;
    const float value_x = std::min(ImGui::GetFontSize() * 9.f, ImGui::GetContentRegionAvail().x * .45f);
    auto row_tip = [&] {
        if (!tip.empty())
            inspector_tip(tip.c_str());
    };
    // The name keeps to its column; the tooltip carries it whole when it is cut.
    auto name_row = [&](std::string_view name) {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const bool hit = ImGui::Selectable(("##" + std::string(name)).c_str());
        const float room = value_x - ImGui::GetStyle().ItemSpacing.x;
        ui::text_fit(ImGui::GetWindowDrawList(), at, at.x + room, ImGui::GetColorU32(ImGuiCol_Text), name.data(),
                     name.data() + name.size());
        if (ImGui::CalcTextSize(name.data(), name.data() + name.size()).x > room && !tip.empty())
            inspector_tip((std::string(name) + "\n" + tip).c_str());
        else
            row_tip();
        return hit;
    };
    auto row = [&](std::string_view name, Type type, bool output) {
        bool present = false;
        for (std::size_t i = 0; i < count; ++i)
        {
            const auto &[key, value] = e.properties[i];
            if (key.size() != name.size() || ImStrnicmp(key.c_str(), name.data(), name.size()) != 0)
                continue;
            present = true;
            ImGui::PushID(int(i));
            const auto shown = value.empty() ? std::string("empty") : value;
            const bool hit = output ? ImGui::Selectable((shown + "##connection").c_str()) : name_row(name);
            if (hit)
            {
                draft.start(s, e, i, std::string(name), type, output);
                open = true;
            }
            if (output)
                row_tip();
            if (!output)
            {
                ImGui::SameLine(value_x);
                const ImVec2 at = ImGui::GetCursorScreenPos();
                const float room = std::max(1.f, ImGui::GetContentRegionAvail().x);
                ui::text_fit(ImGui::GetWindowDrawList(), at, at.x + room, ImGui::GetColorU32(ImGuiCol_Text),
                             shown.c_str());
                ImGui::Dummy({room, ImGui::GetTextLineHeight()});
                if (ImGui::CalcTextSize(shown.c_str()).x > room)
                    inspector_tip(shown.c_str());
            }
            ImGui::PopID();
        }
        if (!present && !output)
        {
            if (name_row(name))
            {
                draft.start(s, e, count, std::string(name), type, false);
                open = true;
            }
            ImGui::SameLine(value_x);
            ImGui::TextDisabled("unset");
        }
    };
    for (const auto &field : cls->fields)
    {
        if (section == 0   ? (!field.is_key() || field.is_output())
            : section == 1 ? !field.is_input()
                           : !field.is_output())
            continue;
        if (!filter.empty() && !matches(field.name, filter.c_str()) && !matches(field.member, filter.c_str()) &&
            !matches(field.declared_by, filter.c_str()))
            continue;
        any = true;
        ImGui::PushID(&field);
        // The key parser may convert the text (profile type_overrides).
        const auto t = rb_field_type_s3(field);
        {
            char buffer[512];
            std::snprintf(buffer, sizeof(buffer), "%s\n%.*s::%.*s\nType %u   Flags 0x%X\nDescriptor 0x%llX", label(t),
                          int(field.declared_by.size()), field.declared_by.data(), int(field.member.size()),
                          field.member.data(), unsigned(field.type), unsigned(field.flags),
                          static_cast<unsigned long long>(field.descriptor_va));
            tip = buffer;
            if (field.default_value && section == 0)
            {
                std::snprintf(buffer, sizeof(buffer), "\nConstructor default %.*s  FUN_%llx",
                              int(field.default_value->size()), field.default_value->data(),
                              static_cast<unsigned long long>(field.constructor_va));
                tip += buffer;
            }
            if (section == 1 && rb_map_output_blocked_s3(field.name))
                tip += "\nUnavailable in map outputs";
        }
        if (section == 1)
        {
            if (ImGui::Selectable(field.name.data()))
                ImGui::SetClipboardText(field.name.data());
            row_tip();
            if (rb_map_output_blocked_s3(field.name))
            {
                ImGui::SameLine(value_x);
                ImGui::TextDisabled("not in maps");
            }
        }
        else if (section == 2)
        {
            if (ImGui::Selectable(field.name.data()))
            {
                draft.start(s, e, count, std::string(field.name), field.type, true);
                open = true;
            }
            row_tip();
            ImGui::Indent();
            row(field.name, field.type, true);
            ImGui::Unindent();
        }
        else if (rb_is_identity_key_s3(field.name))
        {
            ImGui::TextUnformatted("classname");
            ImGui::SameLine(value_x);
            ImGui::TextUnformatted(cls->classname.data(), cls->classname.data() + cls->classname.size());
        }
        else
            row(field.name, t, false);
        ImGui::PopID();
    }
    if (section == 0)
    {
        for (const auto &special : rb_entity_semantics_s3().special_keys)
        {
            const auto key = special.name;
            if (!filter.empty() && !matches(key, filter.c_str()))
                continue;
            if (special.world_fixed && rb_is_world_class_s3(cls->classname))
                continue;
            any = true;
            ImGui::PushID(key.data());
            tip = "Special key";
            const Type t = special.type;
            row(key, t, false);
            ImGui::PopID();
        }
    }
    const std::string link_prefix(rb_entity_semantics_s3().link.prefix);
    if (section == 0 && !link_prefix.empty() &&
        (filter.empty() || contains_text(link_prefix, filter) || filter.starts_with(link_prefix)))
    {
        any = true;
        ImGui::Separator();
        tip.clear();
        static std::string suffix;
        ImGui::TextUnformatted(link_prefix.c_str());
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##suffix", "Link suffix", &suffix);
        const auto key = link_prefix + suffix;
        bool existing = false;
        for (const auto &prop : e.properties)
        {
            if (!prop.first.starts_with(link_prefix))
                continue;
            existing |= prop.first == key;
            ImGui::PushID(prop.first.c_str());
            row(prop.first, Type::String, false);
            ImGui::PopID();
        }
        if (!suffix.empty() && !existing && entity_output::token(key))
            row(key, Type::String, false);
    }
    if (!any)
        ImGui::TextDisabled("No matching fields");
    if (open)
        ImGui::OpenPopup("edit-s3");
    const bool applied = edit_popup(s, e, draft);
    ImGui::EndDisabled();
    ImGui::PopID();
    return applied;
}
} // namespace s3_editor

// Properties of the selection, the same parts in the same order for every kind of object: what it is, name, model,
// position, rotation and size, then 1 list with every other property, then the forms, connections, geometry and what
// RUT stores with it. Which rows there are, their order, words and controls come from map_property_sheet.hpp.
// Included by map_editor_right.inl after object_overview.
namespace property_ui
{
namespace sheet = map::property_sheet;
using Picked = std::vector<const Entity *>;

enum class Shown
{
    Set,
    Unset,
    Mixed
};
struct Edit
{
    std::size_t index{sheet::unset}; // of 1 entity; unset: the first property with the key, or a new one
    std::string key;
    std::optional<std::string> value; // nothing removes the property
};

Drawn &drawn()
{
    static Drawn d;
    return d;
}
bool busy(const State &s)
{
    return s.terrain_stroke || s.live_paint_transaction || s.authoring_drag || s.drag_axis >= 0 ||
           s.trigger_drag_axis >= 0;
}
bool link_key(std::string_view key)
{
    const auto prefix = rb_entity_semantics_s3().link.prefix;
    return !prefix.empty() && (key.starts_with(prefix) || key == "link_guid");
}
// 1 undo step for all of the entities. They are stale after true.
bool apply(State &s, const Picked &picked, const Edit &edit)
{
    if (picked.empty())
        return false;
    if (edit.value && !edit.value->empty() && link_key(edit.key) && !fx_fields::valid_guid(*edit.value))
    {
        s.status = "A link is a hexadecimal number, like 3b22c23bbb7c0d14.";
        return false;
    }
    if (picked.size() > 1)
    {
        const auto n = object_overview::replace(s, picked, [&](Entity &e) {
            if (!edit.value)
                return std::erase_if(e.properties, [&](const auto &p) { return p.first == edit.key; }) != 0;
            for (const auto &[key, value] : e.properties)
                if (key == edit.key)
                {
                    if (value == *edit.value)
                        return false;
                    break;
                }
            e.set_property(edit.key, *edit.value);
            return true;
        });
        if (n)
            s.status = (edit.value ? "Updated " : "Removed ") + edit.key + " on " + object_overview::objects(n);
        return n != 0;
    }
    const auto &e = *picked.front();
    std::size_t index = edit.index;
    if (index == sheet::unset)
        for (index = 0; index < e.properties.size() && e.properties[index].first != edit.key;)
            ++index;
    const bool stored = index < e.properties.size();
    if (edit.value ? stored && e.properties[index].second == *edit.value : !stored)
        return false;
    const auto key = edit.key; // edit may view the entity
    if (!s.editor.edit_entity_property(e.id, index, key, edit.value ? &*edit.value : nullptr))
    {
        s.status = "Could not set " + key + ". Quotes, line breaks and very long texts cannot be stored in a map.";
        return false;
    }
    changed(s);
    s.status = (edit.value ? "Updated " : "Removed ") + key;
    return true;
}

bool found(const char *filter, std::string_view text)
{
    return !filter || !*filter || (!text.empty() && ImStristr(text.data(), text.data() + text.size(), filter, nullptr));
}
bool found(const char *filter, const sheet::KeyInfo &info, std::string_view value)
{
    return found(filter, info.label) || found(filter, info.key) || found(filter, value) || found(filter, info.help);
}
// What a property is called in the game, what it does and what the game does without it.
void explain(const sheet::KeyInfo &info, std::string_view value)
{
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.f);
    ImGui::TextUnformatted(info.label.c_str());
    ImGui::TextDisabled("%s", info.key.c_str());
    if (!info.help.empty())
        ImGui::TextUnformatted(info.help.c_str());
    if (info.fallback)
        ImGui::TextDisabled("Default: %s", info.fallback->empty() ? "empty" : info.fallback->c_str());
    if (!info.known)
        ImGui::TextDisabled("The game does not list this property for this class. Scripts can still read it.");
    if (!value.empty() && ImGui::CalcTextSize(value.data(), value.data() + value.size()).x > ImGui::GetFontSize() * 8.f)
        ImGui::TextUnformatted(value.data(), value.data() + value.size());
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}
std::string unit_suffix(const sheet::KeyInfo &info)
{
    if (info.unit.empty())
        return {};
    std::string out = static_cast<unsigned char>(info.unit.front()) >= 0x80 || info.unit == "%" ? "" : " ";
    for (char c : info.unit)
        out += c == '%' ? "%%" : std::string(1, c);
    return out;
}
std::vector<MapColour> colours_in_map(const State &s, const std::string &key)
{
    std::vector<MapColour> out;
    for (const auto &e : s.editor.document().entities)
        for (const auto &[name, value] : e.properties)
            if (name == key)
                if (const auto v = sheet::numbers(value); v.size() >= 3)
                    out.push_back({e.origin(), {float(v[0] / 255), float(v[1] / 255), float(v[2] / 255)}});
    return out;
}

// The control of 1 property in the rest of the line. True when out holds a new value. compact: in the Add property box,
// where the browsers that need the whole panel are left out and out follows every change.
bool control(State &s, const std::string &owner, std::string_view classname, const sheet::KeyInfo &info,
             const std::string &current, Shown shown, bool as_text, bool compact, ID3D11Device *device, std::string &out)
{
    using sheet::Control;
    const std::string none = shown == Shown::Mixed   ? "Mixed"
                             : info.fallback         ? "Default: " + (info.fallback->empty() ? "empty" : *info.fallback)
                                                     : "Not set";
    const std::string base = shown == Shown::Set     ? current
                             : shown == Shown::Unset ? info.fallback.value_or(std::string{})
                                                     : std::string{};
    const bool pickable = info.control == Control::Choice || info.control == Control::Bits;
    if (shown == Shown::Set && !pickable && !sheet::fits(info, current))
        as_text = true;
    if (!as_text && !compact)
    {
        auto value = shown == Shown::Set ? current : std::string{};
        const auto before = value;
        bool picker = false;
        if (inspector_pickers::value_kind(s, classname, info.key, value) != inspector_pickers::ValueKind::Text &&
            shown == Shown::Mixed)
            ImGui::TextDisabled("Mixed");
        const bool picked = inspector_pickers::value_field(s, owner, classname, info.key, value, device, picker);
        if (picker)
        {
            out = value;
            return picked && value != before;
        }
    }
    static constexpr const char *axes[] = {"X", "Y", "Z"}, *one[] = {""}, *bright[] = {"Brightness"};
    const double lowest = -std::numeric_limits<double>::max();
    if (!as_text)
        switch (info.control)
        {
        case Control::Toggle: {
            bool on = !sheet::numbers(base).empty() && sheet::numbers(base).front() != 0;
            ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, shown == Shown::Mixed);
            const bool hit = ImGui::Checkbox("##value", &on);
            ImGui::PopItemFlag();
            if (shown != Shown::Set)
            {
                ImGui::SameLine();
                ImGui::TextDisabled("%s", shown == Shown::Mixed ? "Mixed" : info.fallback ? "Default" : "Not set");
            }
            if (hit)
                out = on ? "1" : "0";
            return hit;
        }
        case Control::Number:
        case Control::Whole: {
            const bool whole = info.control == Control::Whole;
            const auto read = sheet::numbers(base);
            double v[] = {read.empty() ? 0. : read.front()};
            const auto unit = unit_suffix(info);
            std::string idle;
            if (shown == Shown::Mixed)
                idle = "Mixed";
            else if (shown == Shown::Unset)
                idle = read.empty() ? "Not set" : "Default: " + sheet::rounded(v[0]) + unit;
            const float speed = whole ? .25f : float(std::max(.01, std::abs(v[0]) * .005));
            if (inspector_pickers::number_cells(one, v, speed, lowest, whole ? 0 : 2, compact, nullptr, false,
                                                unit.c_str(), idle.empty() ? nullptr : idle.c_str()) < 0)
                return false;
            out = sheet::number_text(whole ? std::round(v[0]) : v[0]);
            return true;
        }
        case Control::Vector: {
            const auto read = sheet::numbers(base);
            double v[3]{};
            for (std::size_t i = 0; i < 3 && i < read.size(); ++i)
                v[i] = read[i];
            const char *idle = shown == Shown::Mixed ? "Mixed" : shown == Shown::Unset && read.empty() ? "Not set"
                                                                                                         : nullptr;
            if (inspector_pickers::number_cells(axes, v, 1, lowest, 2, compact, nullptr, true, "", idle) < 0)
                return false;
            out = sheet::number_text(v[0]) + " " + sheet::number_text(v[1]) + " " + sheet::number_text(v[2]);
            return true;
        }
        case Control::Colour:
        case Control::ColourLight: {
            if (compact)
                break;
            const auto read = sheet::numbers(base);
            std::array<float, 3> rgb{1, 1, 1};
            for (std::size_t i = 0; i < 3 && i < read.size(); ++i)
                rgb[i] = float(read[i] / 255);
            if (shown != Shown::Set)
                ImGui::TextDisabled("%s", none.c_str());
            bool edited = blend_paint::colour_field(
                s, owner + "-" + info.key, rgb, [&s, key = info.key] { return colours_in_map(s, key); },
                info.label.c_str());
            double light[] = {read.size() > 3 ? read[3] : 0};
            if (info.control == Control::ColourLight && read.size() > 3 &&
                inspector_pickers::number_cells(bright, light, float(std::max(.01, std::abs(light[0]) * .005)), lowest, 2,
                                                false, nullptr, false) >= 0)
            {
                // Only the brightness: the colour keeps its own text.
                out = sheet::number_text(read[0]) + " " + sheet::number_text(read[1]) + " " +
                      sheet::number_text(read[2]) + " " + sheet::number_text(light[0]);
                return true;
            }
            if (!edited)
                return false;
            out.clear();
            for (float c : rgb)
                out += (out.empty() ? "" : " ") + sheet::number_text(std::round(double(c) * 255));
            for (std::size_t i = 3; i < read.size(); ++i)
                out += " " + sheet::number_text(read[i]);
            return true;
        }
        case Control::Choice: {
            const auto label = [&](const std::string &value) {
                for (const auto &c : info.choices)
                    if (c.value == value)
                        return c.label;
                return value.empty() ? std::string("Empty") : value;
            };
            const std::string preview = shown == Shown::Set                      ? label(current)
                                        : shown == Shown::Unset && info.fallback ? "Default: " + label(*info.fallback)
                                                                                 : none;
            bool hit = false;
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::BeginCombo("##value", preview.c_str()))
            {
                for (const auto &c : info.choices)
                {
                    ImGui::PushID(c.value.c_str());
                    if (ImGui::Selectable(c.label.c_str(), shown == Shown::Set && c.value == current))
                    {
                        out = c.value;
                        hit = shown != Shown::Set || c.value != current;
                    }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            return hit;
        }
        case Control::Bits: {
            const auto read = sheet::numbers(base);
            if (shown == Shown::Set && !sheet::fits(info, current))
                break;
            auto mask = read.empty() ? 0u : static_cast<unsigned>(static_cast<long long>(read.front()));
            std::string names;
            for (const auto &[bit, name] : info.bits)
                if (mask >> bit & 1u)
                    names += (names.empty() ? "" : ", ") + name;
            if (names.empty())
                names = mask ? std::to_string(mask) : "Nothing on";
            const auto preview = shown == Shown::Set ? names : shown == Shown::Mixed ? none : "Default: " + names;
            bool hit = false;
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::BeginCombo("##value", preview.c_str(), ImGuiComboFlags_HeightLarge))
            {
                for (const auto &[bit, name] : info.bits)
                {
                    ImGui::PushID(int(bit));
                    if (ImGui::CheckboxFlags(name.c_str(), &mask, 1u << bit))
                        hit = true;
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            if (hit)
                out = std::to_string(mask);
            return hit;
        }
        default:
            break;
        }
    auto typed = shown == Shown::Set ? current : std::string{};
    ImGui::SetNextItemWidth(-FLT_MIN);
    const bool typing =
        ui::path_input("##value", shown == Shown::Set ? "Empty" : none.c_str(), &typed);
    if (!(compact ? typing : ImGui::IsItemDeactivatedAfterEdit()) || (shown == Shown::Set && typed == current))
        return false;
    out = typed;
    return true;
}

// Label, control and right-click menu of 1 property.
void row(State &s, const Picked &picked, std::string_view classname, const sheet::KeyInfo &info, std::size_t index,
         Shown shown, const std::string &current, ID3D11Device *device, std::optional<Edit> &edit)
{
    ImGui::PushID(info.key.c_str());
    ImGui::PushID(int(index + 1)); // a key can be stored more than once
    auto *storage = ImGui::GetStateStorage();
    const auto text_id = ImGui::GetID("as-text");
    bool as_text = storage->GetBool(text_id, false);
    const auto &style = ImGui::GetStyle();
    const float column = std::min(ImGui::GetFontSize() * 8.f, ImGui::GetContentRegionAvail().x * .42f);
    // 3 numbers and long names need the whole line.
    const bool own_line = (info.control == sheet::Control::Vector && !as_text &&
                           (shown != Shown::Set || sheet::fits(info, current))) ||
                          ImGui::CalcTextSize(info.label.c_str()).x > column - style.ItemSpacing.x;
    ImGui::PushStyleColor(ImGuiCol_Text, shown == Shown::Unset ? ui::tok().dim : ui::tok().text);
    bool hovered;
    if (own_line)
    {
        ImGui::TextUnformatted(info.label.c_str());
        hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip);
    }
    else
        hovered = inspector_label(info.label.c_str(), true);
    ImGui::PopStyleColor();
    if (hovered)
        explain(info, current);
    if (ImGui::BeginPopupContextItem("property-menu"))
    {
        ImGui::TextDisabled("%s", info.key.c_str());
        if (ImGui::MenuItem("Copy value", nullptr, false, shown == Shown::Set))
            ImGui::SetClipboardText(current.c_str());
        if (ImGui::MenuItem("Copy property name"))
            ImGui::SetClipboardText(info.key.c_str());
        if (ImGui::MenuItem("Edit as text", nullptr, as_text))
            storage->SetBool(text_id, as_text = !as_text);
        if (ImGui::MenuItem("Remove", nullptr, false, shown != Shown::Unset))
            edit = Edit{index, info.key, std::nullopt};
        ImGui::EndPopup();
    }
    ImGui::BeginGroup();
    std::string value;
    if (control(s, std::to_string(picked.front()->id) + "-" + std::to_string(index + 1), classname, info, current, shown,
                as_text, false, device, value))
        edit = Edit{index, info.key, value};
    ImGui::EndGroup();
    RSR_TUT_CONTROL_N("rebuild.property.", info.key.c_str());
    ImGui::PopID();
    ImGui::PopID();
}

struct Adding
{
    std::string search, key, value, error;
    std::vector<std::shared_ptr<const sheet::KeyInfo>> keys;
};
// Keys every picked class takes, and keys other objects of the class have in this map, that are not set yet.
std::vector<std::shared_ptr<const sheet::KeyInfo>> addable(const State &s, const Picked &picked,
                                                           const std::set<std::string> &present)
{
    std::set<std::string> classes;
    for (const auto *e : picked)
        classes.insert(e->property("classname"));
    const auto &first = *classes.begin();
    auto out = sheet::class_keys(first);
    std::set<std::string> known(present);
    for (const auto &k : out)
        known.insert(k->key);
    for (const auto &e : s.editor.document().entities)
        if (e.property("classname") == first)
            for (const auto &p : sheet::rows(e))
                if (p.index != sheet::unset && p.place == sheet::Place::List && known.insert(p.key).second)
                    out.push_back(sheet::key_info(first, p.key));
    std::erase_if(out, [&](const auto &k) {
        return present.contains(k->key) || (classes.size() > 1 && !std::all_of(classes.begin(), classes.end(), [&](const auto &c) {
                   return sheet::key_info(c, k->key)->known;
               }));
    });
    return out;
}
// What a new property starts with: the default of the game, else a value of its kind.
std::string start_value(const sheet::KeyInfo &info)
{
    using sheet::Control;
    if (info.fallback)
        return *info.fallback;
    switch (info.control)
    {
    case Control::Toggle:
    case Control::Number:
    case Control::Whole:
    case Control::Bits:
        return "0";
    case Control::Vector:
        return "0 0 0";
    case Control::Colour:
        return "255 255 255";
    case Control::Choice:
        return info.choices.empty() ? std::string{} : info.choices.front().value;
    default:
        return {};
    }
}
// Why the key cannot be added; empty when it can.
std::string refuse(const Picked &picked, const std::set<std::string> &present, const std::string &key,
                   const std::string &value)
{
    if (key.empty())
        return "Choose a property or type its name.";
    if (rb_is_identity_key_s3(key))
        return "The class is changed at the top of Properties.";
    if (key.front() == '*' || key.starts_with("_resource_"))
        return "RUT uses names that start like this for itself.";
    if (audio_output_key(key) || rb_is_output_s3(picked.front()->property("classname"), key))
        return "This is an output. Add it under Connections.";
    if (present.contains(key))
        return "The object already has this property.";
    if (!entity_io::plain(key) || !entity_io::plain(value))
        return "Quotes and line breaks cannot be stored in a map.";
    return {};
}
void add_property(State &s, const Picked &picked, const std::set<std::string> &present, ID3D11Device *device,
                  std::optional<Edit> &edit)
{
    static Adding a;
    const auto &m = ui::met();
    const float width = ImGui::GetContentRegionAvail().x;
    const bool ask = ui::secondary_button("Add property", ui::Icon::Plus, {width, m.button_h}, !busy(s));
    RSR_TUT_CONTROL("rebuild.property.add");
    drawn().add = true;
    if (ask)
    {
        a = {};
        a.keys = addable(s, picked, present);
        ImGui::OpenPopup("add-property");
    }
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize({std::max(width, em * 24.f), 0});
    if (!ImGui::BeginPopup("add-property"))
        return;
    if (ImGui::IsWindowAppearing())
        ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::InputTextWithHint("##search", "Search, or type any property name", &a.search))
        a.key.clear();
    RSR_TUT_CONTROL("rebuild.property.search");
    const auto classname = picked.front()->property("classname");
    std::vector<const sheet::KeyInfo *> shown;
    bool exact = false;
    for (const auto &k : a.keys)
    {
        exact |= k->key == a.search;
        if (found(a.search.c_str(), *k, {}))
            shown.push_back(k.get());
    }
    const auto &t = ui::tok();
    const float line = ImGui::GetTextLineHeight(), pad = m.space_xs, high = line * 2 + pad * 2;
    const auto entry = [&](const char *id, const std::string &name, const std::string &key, const std::string &about,
                           bool chosen) {
        ImGui::PushID(id);
        const auto at = ImGui::GetCursorScreenPos();
        const float right = at.x + ImGui::GetContentRegionAvail().x - pad;
        const bool hit = ImGui::Selectable("##key", chosen, ImGuiSelectableFlags_NoAutoClosePopups, {0, high});
        auto *draw = ImGui::GetWindowDrawList();
        const float key_width = key.empty() ? 0 : std::min(ImGui::CalcTextSize(key.c_str()).x, (right - at.x) * .5f);
        ui::text_fit(draw, {at.x + pad, at.y + pad}, right - key_width - pad, t.text, name.c_str());
        if (!key.empty())
            ui::text_fit(draw, {right - key_width, at.y + pad}, right + 1, t.dim, key.c_str());
        ui::text_fit(draw, {at.x + pad, at.y + pad + line}, right, t.dim, about.c_str());
        ImGui::PopID();
        return hit;
    };
    const auto choose = [&](const std::string &key) {
        a.key = key;
        a.value = start_value(*sheet::key_info(classname, key));
        a.error.clear();
    };
    const float tall = std::min(ImGui::GetMainViewport()->Size.y * .4f, (high + ImGui::GetStyle().ItemSpacing.y) * 8);
    if (ImGui::BeginChild("keys", {0, tall}, ImGuiChildFlags_Borders))
    {
        if (!a.search.empty() && !exact)
            if (const auto why = refuse(picked, present, a.search, {}); why.empty())
            {
                if (entry("free", "Use this name: " + a.search, {},
                          link_key(a.search) ? "A link to the object with this link_guid" : "For a property your scripts read",
                          a.key == a.search))
                    choose(a.search);
            }
            else if (shown.empty())
                ImGui::TextWrapped("%s", why.c_str());
        const std::string link(rb_entity_semantics_s3().link.prefix);
        if (!link.empty() && !a.search.starts_with(link) && (a.search.empty() || found(a.search.c_str(), link)))
            if (entry("link", "Link to another object", link, "Adds the start of the name. Type the rest to tell links apart",
                      false))
                a.search = link;
        ImGuiListClipper clip;
        clip.Begin(int(shown.size()), high + ImGui::GetStyle().ItemSpacing.y);
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
            {
                const auto &k = *shown[std::size_t(i)];
                std::string about = k.help;
                if (k.fallback)
                    about = "Default: " + (k.fallback->empty() ? std::string("empty") : *k.fallback) +
                            (about.empty() ? "" : ". ") + about;
                if (entry(k.key.c_str(), k.label, k.key, about.empty() ? "No description" : about, a.key == k.key))
                    choose(k.key);
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
                    explain(k, {});
            }
    }
    ImGui::EndChild();
    if (!a.key.empty())
    {
        const auto info = sheet::key_info(classname, a.key);
        ImGui::PushID(a.key.c_str());
        ImGui::TextUnformatted(info->label.c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("%s", info->key.c_str());
        std::string out;
        if (control(s, "add", classname, *info, a.value, a.value.empty() ? Shown::Unset : Shown::Set, false, true, device,
                    out))
            a.value = out;
        ImGui::PopID();
    }
    if (!a.error.empty())
        ImGui::TextWrapped("%s", a.error.c_str());
    const bool enter = !a.key.empty() && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
                       (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false));
    if (ui::primary_button("Add", ui::Icon::None, {ImGui::GetContentRegionAvail().x, m.button_h}, !a.key.empty()) || enter)
    {
        a.error = refuse(picked, present, a.key, a.value);
        if (a.error.empty() && link_key(a.key) && !fx_fields::valid_guid(a.value))
            a.error = "Type the link_guid of the other object, a hexadecimal number.";
        if (a.error.empty())
        {
            edit = Edit{sheet::unset, a.key, a.value};
            ImGui::CloseCurrentPopup();
        }
    }
    ImGui::EndPopup();
}

// Properties of the selection that several objects share; read again only when the map or the selection changed.
struct Shared
{
    std::uint64_t revision = ~0ull, selection = ~0ull;
    const Document *owner{};
    std::vector<std::pair<std::string, std::optional<std::string>>> values;
    std::set<std::string> present; // set on any of them
};
const Shared &shared(const State &s, const Picked &picked)
{
    static Shared c;
    const auto *doc = &s.editor.document();
    if (c.owner == doc && c.revision == s.editor.revision() && c.selection == s.editor.selection_revision())
        return c;
    c = {s.editor.revision(), s.editor.selection_revision(), doc, {}, {}};
    for (auto &key : sheet::shared_keys(picked))
    {
        auto value = sheet::shared_value(picked, key);
        c.values.emplace_back(std::move(key), std::move(value));
    }
    for (const auto *e : picked)
        for (const auto &p : e->properties)
            c.present.insert(p.first);
    return c;
}

// The list with Add property at its head. True when it changed the map.
bool list(State &s, const Picked &picked, const std::vector<sheet::Row> &rows, ID3D11Device *device, const char *filter)
{
    std::optional<Edit> edit;
    ui::push_font_semibold();
    ImGui::TextUnformatted("Properties");
    ImGui::PopFont();
    if (picked.size() > 1)
    {
        ImGui::SameLine();
        ImGui::TextDisabled("shared by %zu objects", picked.size());
    }
    const auto classname = picked.front()->property("classname");
    std::set<std::string> present;
    if (picked.size() == 1)
        for (const auto &p : picked.front()->properties)
            present.insert(p.first);
    ImGui::PushID("property-list");
    add_property(s, picked, picked.size() == 1 ? present : shared(s, picked).present, device, edit);
    int count = 0;
    ImGui::BeginDisabled(busy(s));
    if (picked.size() == 1)
    {
        const auto &e = *picked.front();
        static const std::string empty;
        for (const auto &r : rows)
        {
            if (r.place != sheet::Place::List)
                continue;
            const auto info = sheet::key_info(classname, r.key);
            const bool set = r.index != sheet::unset;
            const auto &value = set ? e.properties[r.index].second : empty;
            if (!found(filter, *info, value))
                continue;
            ++count;
            if (set)
                drawn().rows.push_back(r.index);
            row(s, picked, classname, *info, r.index, set ? Shown::Set : Shown::Unset, value, device, edit);
        }
    }
    else
    {
        const auto &all = shared(s, picked);
        for (const auto &[key, value] : all.values)
        {
            const auto info = sheet::key_info(classname, key);
            if (!found(filter, *info, value.value_or("")))
                continue;
            ++count;
            const bool set = value && all.present.contains(key);
            row(s, picked, classname, *info, sheet::unset,
                set ? Shown::Set : all.present.contains(key) ? Shown::Mixed : Shown::Unset, value.value_or(""), device, edit);
        }
    }
    ImGui::EndDisabled();
    if (!count)
        ImGui::TextWrapped("%s", filter && *filter ? "No property matches the search. Add property looks through all of them."
                                 : picked.size() > 1 ? "These objects have no property in common."
                                                     : "Nothing else is set.");
    ImGui::PopID();
    return edit && apply(s, picked, *edit);
}

// Icon, class in plain words and its real name; the class list opens from it.
bool title(State &s, const Picked &picked, const char *kind, bool fixed)
{
    static object_overview::ClassList classes;
    std::set<std::string> current;
    for (const auto *e : picked)
        current.insert(e->property("classname"));
    const auto chosen = s.editor.selection().size();
    const std::string only = current.size() == 1 ? *current.begin() : std::string{};
    std::string head, below = only;
    ui::Icon icon = ui::Icon::Cube;
    bool slash = false;
    if (chosen > 1)
    {
        head = object_overview::objects(chosen);
        if (current.size() > 1)
            below = std::to_string(current.size()) + " classes";
        else if (!only.empty())
            below = entity_class_words(only) + "  " + only;
        if (!picked.empty() && picked.size() < chosen)
            below += ", " + std::to_string(chosen - picked.size()) + " without a class";
        if (picked.empty())
            below = kind;
    }
    else if (only.empty())
        head = kind;
    else
        head = entity_class_words(only);
    if (!only.empty())
        if (const auto known = rb_entity_icon_s3(only); !known.icon.empty())
        {
            slash = known.slash;
            if (const auto named = ui::icon_named(known.icon); named != ui::Icon::None)
                icon = named;
        }
    const auto &t = ui::tok();
    const auto &m = ui::met();
    const float width = ImGui::GetContentRegionAvail().x, line = ImGui::GetTextLineHeight(),
                high = line * 2 + m.space_xs * 3;
    const bool can = !picked.empty() && !fixed && !busy(s);
    const auto at = ImGui::GetCursorScreenPos();
    ImGui::PushID("object-title");
    const bool hit = ImGui::InvisibleButton("class", {std::max(1.f, width), high}) && can;
    RSR_TUT_CONTROL("rebuild.property.class");
    const bool hovered = ImGui::IsItemHovered() && can;
    auto *draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(at, {at.x + width, at.y + high}, hovered ? t.hover : t.raised, m.radius_m);
    const ImVec2 middle{at.x + high * .5f, at.y + high * .5f};
    ui::draw_icon(draw, icon, middle, high * .55f, t.text);
    if (slash)
        draw->AddLine({middle.x - high * .28f, middle.y + high * .28f}, {middle.x + high * .28f, middle.y - high * .28f},
                      t.warn, 2.f);
    const float x = at.x + high, right = at.x + width - (can ? line + m.space_s : m.space_s);
    ui::push_font_semibold();
    ui::text_fit(draw, {x, at.y + m.space_xs}, right, t.text, head.c_str());
    ImGui::PopFont();
    ui::text_fit(draw, {x, at.y + m.space_xs * 2 + line}, right, t.dim, below.c_str());
    if (can)
        ui::draw_icon(draw, ui::Icon::ChevronDown, {at.x + width - m.space_s - line * .4f, middle.y}, line * .8f, t.dim);
    if (can)
    {
        std::string about = "Click to change the class";
        if (!only.empty())
            if (const auto text = rb_entity_description_s3(only); !text.empty())
                about = std::string(text) + "\n" + about;
        inspector_tip(about.c_str());
    }
    std::string picked_class;
    if (hit)
    {
        object_overview::fill_classes(s, picked, classes);
        ImGui::OpenPopup("class-list");
    }
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize({std::max(width, em * 20.f), 0});
    if (ImGui::BeginPopup("class-list"))
    {
        if (ImGui::IsWindowAppearing())
            ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##class-filter", "Search classes", &classes.filter);
        const auto label = [](std::string_view name) { return object_overview::class_label(name); };
        const auto visible = [&](std::string_view name) {
            return classes.filter.empty() || contains_text(std::string(name), classes.filter) ||
                   contains_text(label(name), classes.filter);
        };
        if (ImGui::BeginChild("classes", {0, ImGui::GetMainViewport()->Size.y * .45f}))
        {
            if (classes.grouped)
                draw_entity_class_groups(
                    classes.groups, !classes.filter.empty(), only,
                    [&](const EntityClassRow &r) { return visible(r.classname); },
                    [&](const EntityClassRow &r) {
                        if (ImGui::Selectable(r.label.c_str(), r.classname == only))
                            picked_class = r.classname;
                        ImGui::SetItemTooltip("%.*s", int(r.classname.size()), r.classname.data());
                    });
            else
                for (const auto &name : classes.names)
                    if (visible(name) && ImGui::Selectable(label(name).c_str(), name == only))
                        picked_class = name;
        }
        ImGui::EndChild();
        if (!picked_class.empty())
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return !picked_class.empty() && object_overview::set_class(s, picked, picked_class);
}

// Position of everything selected as 1 block, then its width, depth and height.
bool box_rows(State &s)
{
    static constexpr const char *axes[] = {"X", "Y", "Z"};
    Vec3 low, high;
    if (!brush_resize::extent(s, low, high))
        return false;
    const Vec3 at{(low.x + high.x) * .5, (low.y + high.y) * .5, low.z};
    double v[] = {at.x, at.y, at.z};
    if (inspector_pickers::number_row("box-position", "Position", axes, v, 1, -std::numeric_limits<double>::max(), "%.2f",
                                      false, "Middle of the underside") >= 0 &&
        redo_box::move(s, {v[0] - at.x, v[1] - at.y, v[2] - at.z}))
    {
        changed(s);
        return true;
    }
    return false;
}
// Name, model, position, rotation, scale and skin of the picked entities.
bool header(State &s, const Picked &picked, const std::vector<sheet::Row> &rows, ID3D11Device *device)
{
    static constexpr const char *axes[] = {"X", "Y", "Z"}, *turns[] = {"P", "Y", "R"};
    std::optional<Edit> edit;
    const bool one = picked.size() == 1;
    const auto &e = *picked.front();
    const bool world = rb_is_world_class_s3(e.property("classname"));
    if (one)
        for (const auto &r : rows)
            if (r.place == sheet::Place::Header)
                drawn().rows.push_back(r.index);
    if (world)
        return false;
    {
        const auto info = sheet::key_info(e.property("classname"), "targetname");
        const auto value = sheet::shared_value(picked, "targetname");
        const bool named = std::any_of(picked.begin(), picked.end(),
                                       [](const Entity *p) { return !p->property("targetname").empty(); });
        auto typed = value.value_or("");
        ImGui::PushID("name");
        if (inspector_label("Name", true))
            explain(*info, typed);
        ImGui::SetNextItemWidth(-FLT_MIN);
        ui::path_input("##value", value || !named ? "No name" : "Mixed", &typed);
        const bool done = ImGui::IsItemDeactivatedAfterEdit();
        RSR_TUT_CONTROL_N("rebuild.property.", "targetname");
        ImGui::PopID();
        if (done && typed != value.value_or(""))
            edit = Edit{sheet::unset, "targetname", typed.empty() ? std::nullopt : std::optional(typed)};
    }
    if (edit)
        return apply(s, picked, *edit);
    const bool models =
        std::all_of(picked.begin(), picked.end(), [](const Entity *p) { return object_overview::model_entity(*p); });
    const bool alone = one && s.editor.selection().size() == 1; // no brush or decal selected with it
    if (one)
        for (const char *key : {"origin", "angles"})
        {
            Vec3 at{};
            const auto text = e.property(key);
            if (text.empty() || placement::read3(text, at))
                continue;
            // Not 3 numbers: shown as written so nothing is lost.
            auto typed = text;
            inspector_label(sheet::key_info(e.property("classname"), key)->label.c_str());
            ImGui::PushID(key);
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputText("##value", &typed);
            const bool done = ImGui::IsItemDeactivatedAfterEdit() && typed != text;
            inspector_tip("Not 3 numbers, so it is shown as it is stored");
            ImGui::PopID();
            if (done)
                return apply(s, picked, {sheet::unset, key, typed});
        }
    if (one && models)
        return model_rows(s, &e, e, false, device);
    if (alone && e.brushes.empty())
    {
        const std::tuple<const char *, const char *, std::span<const char *const>, const char *> lines[] = {
            {"origin", "Position", axes, nullptr}, {"angles", "Rotation", turns, "Pitch, yaw and roll in degrees"}};
        for (const auto &[key, label, letters, about] : lines)
        {
            Vec3 at{};
            if (const auto text = e.property(key); !text.empty() && !placement::read3(text, at))
                continue;
            double v[] = {at.x, at.y, at.z};
            if (inspector_pickers::number_row(key, label, letters, v, 1, -std::numeric_limits<double>::max(), "%.2f",
                                              false, about, letters.data() == axes) >= 0)
                return prop_commit(s, e, key, placement::text3({v[0], v[1], v[2]}));
        }
        const auto revision = s.editor.revision();
        brush_resize::inspector_fields(s);
        return s.editor.revision() != revision;
    }
    if (box_rows(s))
        return true;
    if (models && picked.size() == s.editor.selection().size())
        return object_overview::model_size_rows(s, picked);
    const auto revision = s.editor.revision();
    brush_resize::inspector_fields(s);
    if (s.editor.revision() != revision)
        return true;
    if (alone)
    {
        // The point a brush entity turns or slides around, and its angles, are keys of their own.
        const std::pair<const char *, const char *> lines[] = {{"origin", "Pivot"}, {"angles", "Rotation"}};
        for (const auto &[key, label] : lines)
        {
            Vec3 at{};
            const auto text = e.property(key);
            if (text.empty() || !placement::read3(text, at))
                continue;
            double v[] = {at.x, at.y, at.z};
            const bool pivot = std::string_view(key) == "origin";
            if (inspector_pickers::number_row(key, label, pivot ? std::span<const char *const>(axes) : turns, v, 1,
                                              -std::numeric_limits<double>::max(), "%.2f", false,
                                              pivot ? "The point it moves and turns around (origin)"
                                                    : "Pitch, yaw and roll in degrees",
                                              pivot) >= 0)
                return prop_commit(s, e, key, placement::text3({v[0], v[1], v[2]}));
        }
    }
    return false;
}

// A closed fold that a search opens.
bool section(const char *label, int count, const char *filter)
{
    const bool searching = filter && *filter;
    ImGui::PushID(searching);
    const bool open = ui::section_header(label, count, searching);
    ImGui::PopID();
    return open;
}
// The parts only some classes have. True when the entity changed.
bool forms(State &s, const Entity &e, const std::vector<sheet::Row> &rows, ID3D11Device *device)
{
    static PropLinkIndex links;
    static float travel = 0;
    static ObjectId owner = 0;
    if (std::exchange(owner, e.id) != e.id)
        travel = 0;
    const auto classname = e.property("classname");
    if (environment_details(s, e))
        return true;
    for (const auto *note : rb_class_notes_s3(classname))
        if (rb_class_note_applies_s3(*note, [&](std::string_view key) { return e.property(key); }))
            inspector_note("Class note", std::string(note->note).c_str());
    if (effect_preview(e, device))
        return true;
    if (model_animation(s, e, device))
        return true;
    if (rb_class_is_s3("linear_mover", classname))
        prop_linear_travel(e, travel);
    prop_link_details(s, e, links);
    if (deploy_details(s, e))
        return true;
    if (!rb_is_world_class_s3(classname) && entity_scripts_ui::entity_section(s, e))
        return true;
    for (const auto &r : rows)
        if (r.place == sheet::Place::Form)
            drawn().rows.push_back(r.index);
    return false;
}
// Keys RUT keeps with the object. They say where it came from, so they are shown and not edited by hand.
bool stored(State &s, const Entity &e, const std::vector<sheet::Row> &rows, const char *filter)
{
    const bool all = found(filter, "Map data");
    const auto shows = [&](const sheet::Row &r) {
        return r.place == sheet::Place::Data &&
               (all || found(filter, *sheet::key_info(e.property("classname"), r.key), e.properties[r.index].second));
    };
    if (!all && std::none_of(rows.begin(), rows.end(), shows))
        return false;
    const auto count = std::count_if(rows.begin(), rows.end(), [](const auto &r) { return r.place == sheet::Place::Data; });
    const bool open = section("Map data", int(count), filter);
    if (open && entity_partition(s, e))
        return true;
    for (const auto &r : rows)
    {
        if (!shows(r))
            continue;
        drawn().rows.push_back(r.index);
        if (!open)
            continue;
        const auto &[key, value] = e.properties[r.index];
        ImGui::PushID(int(r.index));
        const auto info = sheet::key_info(e.property("classname"), key);
        if (inspector_label(info->label.c_str(), true))
            explain(*info, value);
        auto text = value;
        ImGui::SetNextItemWidth(-FLT_MIN);
        ui::path_input("##value", "Empty", &text, ImGuiInputTextFlags_ReadOnly);
        ImGui::PopID();
    }
    return false;
}

// What the selection is called when it holds no entity.
const char *kind_of(State &s)
{
    const auto &ids = s.editor.selection();
    if (ids.size() == 1 && decal_edit::selected_decal(s))
        return "Decal";
    const auto &terrain = s.editor.document().terrains;
    const auto meshes = std::count_if(ids.begin(), ids.end(), [&](ObjectId id) {
        return std::any_of(terrain.begin(), terrain.end(), [&](const auto &t) { return t.id == id; });
    });
    if (!meshes)
        return ids.size() == 1 ? "Brush" : "Brushes";
    if (std::size_t(meshes) < ids.size())
        return "Brushes and meshes";
    return ids.size() == 1 ? "Mesh" : "Meshes";
}

// The parts under the list, by the words on them, for the search field.
constexpr const char *geometry_words = "Geometry Move by Translate Snap Delete Clip brushes Rotate and scale Bounds corner";
constexpr const char *connection_words = "Connections Inputs Outputs Incoming";
constexpr const char *material_words = "Surface material Faces";

bool matches(State &s, const char *filter)
{
    if (s.editor.selection().empty())
        return false;
    for (const char *words : {geometry_words, connection_words, material_words})
        if (found(filter, words))
            return true;
    const auto picked = object_overview::selected_entities(s);
    if (picked.empty())
        return false;
    const auto classname = picked.front()->property("classname");
    if (picked.size() > 1)
        return std::any_of(shared(s, picked).values.begin(), shared(s, picked).values.end(), [&](const auto &v) {
            return found(filter, *sheet::key_info(classname, v.first), v.second.value_or(""));
        });
    const auto &e = *picked.front();
    for (const auto &r : sheet::rows(e))
        if (found(filter, *sheet::key_info(classname, r.key),
                  r.index == sheet::unset ? std::string_view{} : std::string_view(e.properties[r.index].second)))
            return true;
    return false;
}

bool panel(State &s, ID3D11Device *device, const char *filter)
{
    drawn() = {ImGui::GetFrameCount(), 0, {}, false};
    color_grade_ui::close_drag(s);
    const auto &ids = s.editor.selection();
    if (ids.empty())
        return false;
    // Another selection starts at its top, not where the last one was scrolled to.
    static std::vector<ObjectId> last;
    static std::uint64_t last_revision = ~0ull;
    if (std::exchange(last_revision, s.editor.selection_revision()) != s.editor.selection_revision() && last != ids)
    {
        last.assign(ids.begin(), ids.end());
        ImGui::SetScrollY(0);
    }
    auto picked = object_overview::selected_entities(s);
    bool world = false;
    if (picked.empty() && ids.size() == 1)
        if (const auto *e = find_entity(s, ids.front()))
        {
            picked.push_back(e); // the world itself
            world = true;
        }
    const bool filtered = filter && *filter;
    if (title(s, picked, kind_of(s), world))
        return true;
    const Entity *one = picked.size() == 1 ? picked.front() : nullptr;
    std::vector<sheet::Row> rows;
    if (one)
    {
        drawn().entity = one->id;
        // A search looks through every property, so those a form edits are in the list then.
        rows = filtered ? sheet::rows(*one) : sheet::rows(*one, sheet::form_keys(s.editor.document(), *one));
    }
    const auto revision = s.editor.revision();
    ImGui::PushID(one ? std::to_string(one->id).c_str() : "several");
    struct Pop
    {
        ~Pop() { ImGui::PopID(); }
    } pop;
    // The title and these rows stay while searching, so it is clear what is being searched.
    ImGui::BeginDisabled(busy(s));
    const bool moved = picked.empty() ? box_rows(s) : header(s, picked, rows, device);
    if (!moved && picked.empty())
        brush_resize::inspector_fields(s);
    ImGui::EndDisabled();
    if (moved || s.editor.revision() != revision)
        return true;
    ImGui::Spacing();
    if (picked.empty())
        decal_edit::details(s);
    if (!world && found(filter, material_words))
        selection_material_section(s);
    if (s.editor.revision() != revision)
        return true;
    if (!picked.empty() && list(s, picked, rows, device, filter))
        return true;
    ImGui::Spacing();
    const bool single = one && ids.size() == 1;
    if (single && !filtered && forms(s, *one, rows, device))
        return true;
    if (single)
    {
        bool wanted = found(filter, connection_words);
        for (const auto &r : rows)
            if (r.place == sheet::Place::Connections)
            {
                drawn().rows.push_back(r.index);
                wanted |= found(filter, r.key) || found(filter, one->properties[r.index].second);
            }
        if (wanted && draw_entity_io(s, *one))
            return true;
    }
    if (!world && found(filter, geometry_words))
        geometry_tools(s);
    if (s.editor.revision() != revision)
        return true;
    if (single && stored(s, *one, rows, filter))
        return true;
    if (!filtered)
        goto_entity_panel(s);
    return false;
}
} // namespace property_ui

// Set by the tutorial request handler in universal_rui_ui.inl. Empty when no tutorial runs.
inline std::string ruiTutorialSection;          // a part of the list to show
inline std::string ruiShownSection;             // the part on screen, so a tutorial can put it back
inline bool ruiShowEveryPart = false;           // the technical parts are in the list as well
inline std::vector<std::string> ruiTutorialRows; // rows to open once
inline bool ruiBindingOpen = false;             // the Native image binding window is open
inline void rui_tutorial_open(std::string_view row)
{
    if (std::erase(ruiTutorialRows, row)) ImGui::SetNextItemOpen(true);
}
V &rui_member(V &parent, const char *key, J::AllocatorType &alloc)
{
    if (!parent.HasMember(key))
        parent.AddMember(V(key, alloc), V(), alloc);
    return parent[key];
}

V &rui_object(V &parent, const char *key, J::AllocatorType &alloc)
{
    auto &value = rui_member(parent, key, alloc);
    if (!value.IsObject())
        value.SetObject();
    return value;
}

bool rui_field_control(const char *label, V &value, J::AllocatorType &alloc)
{
    if (value.IsBool())
    {
        bool v = value.GetBool();
        if (ImGui::Checkbox(label, &v))
        {
            value.SetBool(v);
            return true;
        }
    }
    else if (value.IsInt())
    {
        int v = value.GetInt();
        if (ImGui::InputInt(label, &v, 0))
        {
            value.SetInt(v);
            return true;
        }
    }
    else if (value.IsUint())
    {
        unsigned v = value.GetUint();
        if (ImGui::InputScalar(label, ImGuiDataType_U32, &v))
        {
            value.SetUint(v);
            return true;
        }
    }
    else if (value.IsNumber())
    {
        float v = value.GetFloat();
        if (ImGui::InputFloat(label, &v, 0, 0, "%.6g") && std::isfinite(v))
        {
            value.SetFloat(v);
            return true;
        }
    }
    else if (value.IsString())
    {
        std::string v = value.GetString();
        if (ImGui::InputText(label, &v))
        {
            value.SetString(v.c_str(), static_cast<unsigned>(v.size()), alloc);
            return true;
        }
    }
    else if (value.IsArray() && value.Size() >= 2 && value.Size() <= 4)
    {
        float v[4]{};
        for (unsigned i = 0; i < value.Size(); ++i)
        {
            if (!value[i].IsNumber())
                return false;
            v[i] = value[i].GetFloat();
        }
        bool changed = ImGui::InputScalarN(label, ImGuiDataType_Float, v, static_cast<int>(value.Size()), nullptr,
                                           nullptr, "%.6g");
        if (changed && std::all_of(v, v + value.Size(), [](float c) { return std::isfinite(c); }))
        {
            for (unsigned i = 0; i < value.Size(); ++i)
                value[i].SetFloat(v[i]);
            return true;
        }
    }
    return false;
}

// What a number of a style or job is. A linked one says where in the widget's data the value is read.
struct RuiWord
{
    const char *label = nullptr;
    bool linked = false;
};
// The argument whose value starts at this place in the widget's data; empty when it is another value.
std::string rui_argument_at(const V *arguments, unsigned offset)
{
    if (arguments && arguments->IsArray())
        for (const auto &row : arguments->GetArray())
            if (row.IsObject() && row.HasMember("offset") && row["offset"].IsUint() &&
                row["offset"].GetUint() == offset)
                return str(row, "name");
    return {};
}
bool rui_u16_words(V &row, unsigned first, const std::vector<RuiWord> &labels = {}, const V *arguments = nullptr)
{
    bool changed = false;
    const bool named = std::any_of(labels.begin(), labels.end(), [](const RuiWord &word) { return word.label; });
    bool others = false, othersOpen = false;
    // The named numbers first; the ones without a known meaning stay in a closed group below them.
    for (const bool unnamed : {false, true})
    for (unsigned index = first; index < row.Size(); ++index)
    {
        if (!row[index].IsUint() || row[index].GetUint() > 0xffff)
            continue;
        const RuiWord word = index < labels.size() ? labels[index] : RuiWord{};
        if (named ? !word.label != unnamed : unnamed)
            continue;
        if (named && unnamed && !others)
        {
            others = true;
            othersOpen = ImGui::TreeNode("Other numbers");
        }
        if (others && !othersOpen)
            break;
        auto value = static_cast<std::uint16_t>(row[index].GetUint());
        ImGui::PushID(static_cast<int>(index));
        ImGui::SetNextItemWidth(108);
        const auto label =
            word.label ? std::string(word.label) : "Number " + std::to_string(index);
        if (ImGui::InputScalar(label.c_str(), ImGuiDataType_U16, &value))
        {
            row[index].SetUint(value);
            changed = true;
        }
        if (word.linked)
        {
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Data offset: where in the widget's data this value is read.\n"
                                  "Details in Arguments lists the offset of each argument.");
            if (const auto name = rui_argument_at(arguments, value); !name.empty())
            {
                ImGui::SameLine();
                ImGui::TextDisabled("from %s", name.c_str());
            }
        }
        ImGui::PopID();
    }
    if (othersOpen)
        ImGui::TreePop();
    return changed;
}

V rui_decode_job_words(const V &record, J::AllocatorType &alloc)
{
    V words(rapidjson::kArrayType);
    if (!record.IsString() || record.GetStringLength() % 4)
        return words;
    // Every word of the job is decoded; the render-job table defines the length, not the editor.
    const std::string_view hex{record.GetString(), record.GetStringLength()};
    for (size_t offset = 0; offset < hex.size(); offset += 4)
    {
        unsigned lo = 0, hi = 0;
        const auto start = hex.data() + offset;
        const auto a = std::from_chars(start, start + 2, lo, 16);
        const auto b = std::from_chars(start + 2, start + 4, hi, 16);
        if (a.ec != std::errc{} || a.ptr != start + 2 || b.ec != std::errc{} || b.ptr != start + 4)
        {
            words.Clear();
            return words;
        }
        words.PushBack(lo | (hi << 8), alloc);
    }
    return words;
}

std::string rui_encode_job_words(const V &words)
{
    std::string hex;
    constexpr char digits[] = "0123456789abcdef";
    for (const auto &entry : words.GetArray())
    {
        const unsigned value = entry.GetUint();
        for (const unsigned shift : {0u, 8u})
        {
            hex += digits[(value >> (shift + 4)) & 15];
            hex += digits[(value >> shift) & 15];
        }
    }
    return hex;
}

void rui_transform_authoring(J &project, bool &dirty)
{
    auto &alloc = project.GetAllocator();
    const auto *stock = native_rui_preview::field(project, "transform_groups");
    if (!project.HasMember("transform_program"))
    {
        if (stock && stock->IsArray() && ImGui::Button("Edit transform program structure"))
        {
            J copy;
            copy.CopyFrom(*stock, copy.GetAllocator());
            const auto *edits = native_rui_preview::field(project, "transform_edits");
            if (edits && edits->IsObject())
            {
                for (auto &group : copy.GetArray())
                {
                    const auto *opcode = native_rui_preview::field(group, "opcode");
                    const auto *start = native_rui_preview::field(group, "offset");
                    const auto *operands = native_rui_preview::field(group, "operands");
                    if (!opcode || !opcode->IsUint() || !opcode->GetUint() || !start || !start->IsUint() ||
                        !operands || !operands->IsArray())
                        continue;
                    unsigned offset = start->GetUint() + 2;
                    for (auto &row : group["operands"].GetArray())
                    {
                        const auto key = std::to_string(offset);
                        if (const auto *edit = native_rui_preview::field(*edits, key.c_str()))
                            row.CopyFrom(*edit, copy.GetAllocator());
                        offset += row.Size() * 2;
                    }
                }
            }
            if (copy.Empty())
            {
                V reset(rapidjson::kObjectType);
                reset.AddMember("opcode", 0, copy.GetAllocator());
                reset.AddMember("operands", V(rapidjson::kArrayType), copy.GetAllocator());
                copy.PushBack(reset, copy.GetAllocator());
            }
            project.RemoveMember("transform_edits");
            rui_member(project, "transform_program", alloc).CopyFrom(copy, alloc);
            dirty = true;
        }
        if (stock && stock->IsArray()) RSR_TUT_CONTROL("nativerui.transform.edit");
        return;
    }

    if (ImGui::Button("Restore the original rules"))
    {
        project.RemoveMember("transform_program");
        dirty = true;
        return;
    }
    RSR_TUT_CONTROL("nativerui.transform.restore");
    auto &program = project["transform_program"];
    if (!program.IsArray())
        return;
    const auto *version = native_rui_preview::field(project, "native_version");
    const bool retail = version && version->IsInt() && version->GetInt() == 30;
    const auto semanticOpcode = [retail](unsigned opcode) {
        return retail ? native_rui_preview::retailTransformOrder[opcode] : opcode;
    };
    static int nextOpcode = 1;
    ImGui::SetNextItemWidth(210.f);
    if (ImGui::BeginCombo("New rule", native_rui_preview::transformNames[semanticOpcode(nextOpcode)]))
    {
        for (int i = 0; i < static_cast<int>(native_rui_preview::transformNames.size()); ++i)
            if (ImGui::Selectable(native_rui_preview::transformNames[semanticOpcode(i)], nextOpcode == i))
                nextOpcode = i;
        ImGui::EndCombo();
    }
    RSR_TUT_TARGET("nativerui.transform.opcode");
    ImGui::SameLine();
    if (ImGui::Button("Add rule"))
    {
        V group(rapidjson::kObjectType), operands(rapidjson::kArrayType);
        if (nextOpcode)
        {
            V row(rapidjson::kArrayType);
            for (unsigned i = 0; i < native_rui_preview::transformWords[semanticOpcode(nextOpcode)]; ++i)
                row.PushBack(0u, alloc);
            operands.PushBack(row, alloc);
        }
        group.AddMember("opcode", nextOpcode, alloc);
        group.AddMember("operands", operands, alloc);
        program.PushBack(group, alloc);
        dirty = true;
    }
    RSR_TUT_TARGET("nativerui.transform.add");
    int remove = -1, move = -1, neighbor = -1;
    for (unsigned index = 0; index < program.Size(); ++index)
    {
        auto &group = program[index];
        if (!group.IsObject() || !group.HasMember("opcode") || !group["opcode"].IsUint() ||
            group["opcode"].GetUint() >= native_rui_preview::transformNames.size() || !group.HasMember("operands") ||
            !group["operands"].IsArray())
            continue;
        ImGui::PushID(static_cast<int>(index));
        const auto opcode = group["opcode"].GetUint();
        rui_tutorial_open("group " + std::to_string(index));
        if (ImGui::TreeNode(native_rui_preview::transformNames[semanticOpcode(opcode)]))
        {
            RSR_TUT_CONTROL_N("nativerui.transform.group.", std::to_string(index));
            if (index && ImGui::Button("Move up"))
            {
                move = static_cast<int>(index);
                neighbor = move - 1;
            }
            if (index == 1) RSR_TUT_CONTROL("nativerui.transform.move_up");
            if (index + 1 < program.Size() && ImGui::Button("Move down"))
            {
                move = static_cast<int>(index);
                neighbor = move + 1;
            }
            if (program.Size() > 1 && ImGui::Button("Remove rule"))
                remove = static_cast<int>(index);
            if (index == 1) RSR_TUT_CONTROL("nativerui.transform.group_remove");
            auto &operands = group["operands"];
            int deleteRow = -1;
            for (unsigned row = 0; row < operands.Size(); ++row)
            {
                ImGui::PushID(static_cast<int>(row));
                const auto label = "Operands " + std::to_string(row + 1);
                if (index == 1 && !row) rui_tutorial_open("operands");
                if (ImGui::TreeNode(label.c_str()))
                {
                    if (index == 1 && !row) RSR_TUT_CONTROL("nativerui.transform.operands");
                    if (operands[row].IsArray())
                        dirty |= rui_u16_words(operands[row], 0);
                    if (operands.Size() > 1 && ImGui::Button("Remove operands"))
                        deleteRow = static_cast<int>(row);
                    if (index == 1 && !row && operands.Size() > 1) RSR_TUT_CONTROL("nativerui.transform.operand_remove");
                    ImGui::TreePop();
                }
                else if (index == 1 && !row) RSR_TUT_CONTROL("nativerui.transform.operands");
                ImGui::PopID();
            }
            if (deleteRow >= 0)
            {
                operands.Erase(operands.Begin() + deleteRow);
                dirty = true;
            }
            if (opcode && operands.Size() < 255 && ImGui::Button("Add operands"))
            {
                V words(rapidjson::kArrayType);
                for (unsigned i = 0; i < native_rui_preview::transformWords[semanticOpcode(opcode)]; ++i)
                    words.PushBack(0u, alloc);
                operands.PushBack(words, alloc);
                dirty = true;
            }
            if (index == 1 && opcode && operands.Size() < 255) RSR_TUT_CONTROL("nativerui.transform.operand_add");
            ImGui::TreePop();
        }
        else RSR_TUT_CONTROL_N("nativerui.transform.group.", std::to_string(index));
        ImGui::PopID();
    }
    if (remove >= 0)
    {
        program.Erase(program.Begin() + remove);
        dirty = true;
    }
    else if (move >= 0)
    {
        program[move].Swap(program[neighbor]);
        dirty = true;
    }
}

void rui_curve_plot(const V &keys, bool cubic)
{
    if (keys.Size() < 2)
        return;
    std::vector<std::array<float, 3>> curve;
    for (const auto &row : keys.GetArray())
    {
        if (!row.IsObject() || !row.HasMember("time") || !row["time"].IsNumber() || !row.HasMember("values") ||
            !row["values"].IsArray() || row["values"].Empty() || !row["values"][0].IsNumber())
            return;
        const float time = row["time"].GetFloat(), value = row["values"][0].GetFloat();
        const float tangent = cubic && row.HasMember("tangents") && row["tangents"].IsArray() &&
                                      !row["tangents"].Empty() && row["tangents"][0].IsNumber()
                                  ? row["tangents"][0].GetFloat()
                                  : 0.f;
        if (!std::isfinite(time) || !std::isfinite(value) || !std::isfinite(tangent) ||
            (!curve.empty() && time <= curve.back()[0]))
        {
            ImGui::TextDisabled("Curve times must be finite and strictly ordered.");
            return;
        }
        curve.push_back({time, value, tangent});
    }
    const float lower = curve.front()[0], range = curve.back()[0] - lower;
    std::array<ImVec2, 129> line{};
    float least = INFINITY, most = -INFINITY;
    size_t segment = 0;
    for (unsigned i = 0; i < line.size(); ++i)
    {
        const float x = float(i) / float(line.size() - 1);
        const float time = lower + range * x;
        while (segment + 2 < curve.size() && time > curve[segment + 1][0])
            ++segment;
        const auto &a = curve[segment];
        const auto &b = curve[segment + 1];
        const float dt = b[0] - a[0], t = std::clamp((time - a[0]) / dt, 0.f, 1.f);
        const float q = 1.f - t;
        const float value =
            cubic ? q * q * (1.f + 2.f * t) * a[1] + t * t * (3.f - 2.f * t) * b[1] + dt * t * q * (q * a[2] - t * b[2])
                  : std::lerp(a[1], b[1], t);
        if (!std::isfinite(value))
            return;
        line[i] = {x, value};
        least = std::min(least, value);
        most = std::max(most, value);
    }
    const ImVec2 size{std::clamp(ImGui::GetContentRegionAvail().x, 30.f, 460.f), 145.f};
    const auto origin = ImGui::GetCursorScreenPos();
    auto *painter = ImGui::GetWindowDrawList();
    painter->AddRectFilled(origin, {origin.x + size.x, origin.y + size.y}, ImGui::GetColorU32(ImGuiCol_FrameBg));
    for (auto &point : line)
        point = {origin.x + 8 + point.x * (size.x - 16),
                 origin.y + 8 + (size.y - 16) * (most == least ? .5f : 1.f - (point.y - least) / (most - least))};
    painter->AddPolyline(line.data(), static_cast<int>(line.size()), ImGui::GetColorU32(ImGuiCol_PlotLines), 0, 2.f);
    ImGui::Dummy(size);
    ImGui::TextDisabled("Channel 1   %.5g to %.5g", lower, curve.back()[0]);
}

bool rui_curve_keys(V &keys, bool cubic, J::AllocatorType &alloc)
{
    if (!keys.IsArray() || keys.Empty())
        return false;
    rui_curve_plot(keys, cubic);
    bool changed = false;
    int remove = -1;
    for (unsigned i = 0; i < keys.Size(); ++i)
    {
        auto &row = keys[i];
        if (!row.IsObject() || !row.HasMember("time"))
            continue;
        ImGui::PushID(static_cast<int>(i));
        const auto title = "Key " + std::to_string(i + 1);
        if (!i) rui_tutorial_open("key");
        if (ImGui::TreeNode(title.c_str()))
        {
            if (!i) RSR_TUT_TARGET("nativerui.curve.key");
            ImGui::SetNextItemWidth(160.f);
            changed |= rui_field_control("Time", row["time"], alloc);
            for (const auto *key : {"values", "tangents"})
            {
                if (!row.HasMember(key) || !row[key].IsArray())
                    continue;
                for (unsigned channel = 0; channel < row[key].Size(); ++channel)
                {
                    const auto label = std::string(std::string_view(key) == "values" ? "Value " : "Tangent ") +
                                       std::to_string(channel + 1);
                    ImGui::SetNextItemWidth(160.f);
                    changed |= rui_field_control(label.c_str(), row[key][channel], alloc);
                }
            }
            if (keys.Size() > 2 && ImGui::Button("Remove key"))
                remove = static_cast<int>(i);
            if (!i && keys.Size() > 2) RSR_TUT_CONTROL("nativerui.curve.remove_key");
            ImGui::TreePop();
        }
        else if (!i) RSR_TUT_TARGET("nativerui.curve.key");
        ImGui::PopID();
    }
    if (remove >= 0)
    {
        keys.Erase(keys.Begin() + remove);
        changed = true;
    }
    if (keys.Size() < 65535 && keys[keys.Size() - 1].IsObject() && keys[keys.Size() - 1].HasMember("time") &&
        keys[keys.Size() - 1]["time"].IsNumber() && ImGui::Button("Append key"))
    {
        V key(keys[keys.Size() - 1], alloc);
        key["time"].SetFloat(key["time"].GetFloat() + 1.f);
        keys.PushBack(key, alloc);
        changed = true;
    }
    if (keys.Size() < 65535) RSR_TUT_CONTROL("nativerui.curve.append");
    return changed;
}

struct RuiPlacementPreview
{
    std::string mode;
    std::string textBefore, textAfter;
    std::array<float, 3> right{0.f, 24.f, 0.f}, down{0.f, 0.f, -12.f};
    std::array<float, 3> origin{};
    float horizontal = 90.f, vertical = 60.f, radius = 32.f, depthCut = 0.f;
    bool planeClip = false, depthPreview = false;
};

RuiPlacementPreview rui_placement_controls(J &project, bool &dirty)
{
    auto &alloc = project.GetAllocator();
    const auto *saved = native_rui_preview::field(project, "script_placement");
    J draft;
    draft.Parse(R"({"mode":"screen","draw_group":"RUI_DRAW_HUD","sort_key":0,"origin":[0.0,0.0,0.0],)"
                R"("right":[0.0,24.0,0.0],"down":[0.0,0.0,-12.0],"clip":false,"preview_depth":false,)"
                R"("preview_depth_cut":0.0,"attachment":"","radius":32.0,"horizontal_arc":90.0,)"
                R"("vertical_arc":60.0,"arc_step":8.0,"text_before":"Press","text_after":"to interact"})");
    auto &a = draft.GetAllocator();
    if (saved && saved->IsObject())
    {
        for (auto item = saved->MemberBegin(); item != saved->MemberEnd(); ++item)
            rui_member(draft, item->name.GetString(), a).CopyFrom(item->value, a);
    }
    if (!draft.HasMember("macro_or_slot"))
    {
        const auto widget = str(project, "name");
        rui_member(draft, "macro_or_slot", a).SetString(widget.c_str(), a);
    }
    bool changed = false;
    const auto combo = [&](const char *label, const char *key,
                           std::initializer_list<std::pair<const char *, const char *>> options) {
        std::string value = str(draft, key);
        const char *selected = value.c_str();
        for (const auto &[id, title] : options)
            if (value == id)
                selected = title;
        if (ImGui::BeginCombo(label, selected))
        {
            for (const auto &[id, title] : options)
            {
                if (ImGui::Selectable(title, value == id))
                {
                    draft[key].SetString(id, a);
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }
        RSR_TUT_TARGET_N("nativerui.placement.", label);
    };
    combo("Placement", "mode",
          {{"screen", "Screen / viewmodel"},
           {"plane", "World plane"},
           {"sphere", "World sphere"},
           {"nested", "Nested widget"},
           {"embedded", "Embedded text"},
           {"static_prop", "Static prop"},
           {"tooltip", "Cursor tooltip"}});
    const auto mode = str(draft, "mode");
    const auto field = [&](const char *label, const char *key) {
        ImGui::SetNextItemWidth(260);
        changed |= rui_field_control(label, draft[key], a);
        RSR_TUT_TARGET_N("nativerui.place.", key);
    };
    if (mode == "screen")
    {
        combo("Draw group", "draw_group",
              {{"RUI_DRAW_HUD", "HUD"},
               {"RUI_DRAW_COCKPIT", "Cockpit"},
               {"RUI_DRAW_VIEW_MODEL", "Viewmodel"},
               {"RUI_DRAW_POSTEFFECTS", "Post effects"}});
    }
    if (mode == "screen" || mode == "plane" || mode == "sphere")
        field("Draw order", "sort_key");
    if (mode == "plane" || mode == "sphere")
    {
        field("Position", "origin");
        field("Right", "right");
        field("Down", "down");
        field("Attach to", "attachment");
        if (mode == "plane")
            field("Cut at the edges", "clip");
        else
        {
            field("Radius", "radius");
            field("Horizontal arc (degrees)", "horizontal_arc");
            field("Vertical arc (degrees)", "vertical_arc");
            field("Detail (degrees per step)", "arc_step");
        }
        field("Preview depth cut", "preview_depth");
        if (draft["preview_depth"].IsBool() && draft["preview_depth"].GetBool())
            field("Depth from surface origin", "preview_depth_cut");
    }
    if (mode == "nested" || mode == "embedded")
        field(mode == "nested" ? "Parent argument name" : "Text substitution name", "macro_or_slot");
    if (mode == "embedded")
    {
        field("Preview text before", "text_before");
        field("Preview text after", "text_after");
    }
    if (mode == "static_prop")
        ImGui::TextDisabled("The prop's RUI record chooses the asset.");
    if (changed)
    {
        rui_member(project, "script_placement", alloc).CopyFrom(draft, alloc);
        dirty = true;
    }
    auto placement = RuiPlacementPreview{};
    placement.mode = mode;
    placement.textBefore = str(draft, "text_before");
    placement.textAfter = str(draft, "text_after");
    for (const auto &[key, output] : {std::pair{"right", &placement.right}, std::pair{"down", &placement.down},
                                      std::pair{"origin", &placement.origin}})
    {
        const auto &vec = draft[key];
        if (vec.IsArray() && vec.Size() == 3)
            for (unsigned i = 0; i < 3; ++i)
                if (vec[i].IsNumber())
                    (*output)[i] = vec[i].GetFloat();
    }
    if (draft["horizontal_arc"].IsNumber())
        placement.horizontal = draft["horizontal_arc"].GetFloat();
    if (draft["vertical_arc"].IsNumber())
        placement.vertical = draft["vertical_arc"].GetFloat();
    if (draft["radius"].IsNumber())
        placement.radius = std::max(.01f, draft["radius"].GetFloat());
    if (draft["preview_depth_cut"].IsNumber())
        placement.depthCut = draft["preview_depth_cut"].GetFloat();
    placement.planeClip = mode == "plane" && draft["clip"].IsBool() && draft["clip"].GetBool();
    placement.depthPreview = draft["preview_depth"].IsBool() && draft["preview_depth"].GetBool();
    return placement;
}

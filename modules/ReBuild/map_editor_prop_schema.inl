// Keep native key roles separate from input-only descriptors and from
// observed map strings. A field may be both a key and an output.
const S3EntityField *prop_native_key(std::string_view classname, std::string_view key)
{
    if (auto schema = rb_find_entity_s3(classname))
        for (const auto &f : schema->fields)
            if (f.is_key() && f.name == key)
                return &f;
    return nullptr;
}

bool prop_class_supported(std::string_view name)
{
    return rb_class_is_s3("prop_editor", name);
}

const char *prop_field_kind(S3FieldType kind)
{
    switch (kind)
    {
    case S3FieldType::Void:
        return "No argument";
    case S3FieldType::Float:
    case S3FieldType::Float16Id:
        return "Float";
    case S3FieldType::String:
    case S3FieldType::String19Id:
        return "String";
    case S3FieldType::Vector3:
        return "Vector";
    case S3FieldType::Integer:
        return "Integer";
    case S3FieldType::Boolean:
        return "Boolean";
    case S3FieldType::Short:
        return "Short";
    case S3FieldType::Byte:
        return "Byte";
    case S3FieldType::Color:
        return "Color";
    case S3FieldType::Custom:
        return "Custom";
    default:
        return "Unknown";
    }
}

void prop_key_help(std::string_view classname, const std::string &key)
{
    if (auto f = prop_native_key(classname, key))
    {
        ImGui::TextWrapped("%s  %s  %s%s", prop_field_kind(f->type), std::string(f->declared_by).c_str(),
                           std::string(f->member).c_str(), f->is_output() ? "  Output" : "");
    }
    // Key hints of this class from the entity schema (class_keys rows with a hint).
    bool hinted = false;
    for (const auto *row : rb_class_key_rows_s3(classname, key))
        if (!row->hint.empty())
        {
            hinted = true;
            ImGui::TextWrapped("%s", std::string(row->hint).c_str());
        }
    if (prop_native_key(classname, key) || hinted)
        return;
    const auto special = rb_entity_special_keys_s3();
    const auto link = rb_entity_semantics_s3().link.prefix;
    if ((!link.empty() && key.starts_with(link)) || std::find(special.begin(), special.end(), key) != special.end())
        ImGui::TextDisabled("Native entity handler");
    else
        ImGui::TextDisabled("Map key without a verified native type");
}

// Additional fields in the installed ResourceTF2MenuLighting script and env
// partitions, plus custom parsers outside the generated descriptor list.
void prop_schema_choices(std::set<std::string> &keys, const std::string &classname)
{
    // Suggested keys of this class from the entity schema (class_keys rows, with their evidence there).
    for (const auto *row : rb_class_keys_s3(classname))
        if (row->suggest)
            keys.emplace(row->name);
    const auto schema = rb_find_entity_s3(classname);
    if (!schema)
        return;
    for (const auto &field : schema->fields)
        if (field.is_key())
            keys.emplace(field.name);
    for (auto key : rb_entity_special_keys_s3())
        keys.emplace(key);
    if (const auto link = rb_entity_semantics_s3().link.prefix; !link.empty())
        keys.emplace(std::string(link) + "0");
}

void prop_inputs(std::string_view classname)
{
    const auto schema = rb_find_entity_s3(classname);
    if (!schema || !ImGui::TreeNode("Native inputs and outputs"))
        return;
    for (const auto &f : schema->fields)
        if (f.is_input() || f.is_output())
            ImGui::TextWrapped("%s  %s  %s", f.is_output() ? "Output" : "Input", std::string(f.name).c_str(),
                               prop_field_kind(f.type));
    ImGui::TreePop();
}

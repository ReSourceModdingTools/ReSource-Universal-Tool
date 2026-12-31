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

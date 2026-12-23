// Indexed patch keeps repeated outputs independent and avoids a full map copy.
bool Editor::edit_entity_property(ObjectId id, std::size_t index, std::string key, const std::string *value)
{
    if (key.empty() || rb_is_identity_key_s3(key) || !valid_property_text(key))
        return false;
    if (value && (!entity_text_ok(*value) || !entity_output::token(*value)))
        return false;
    if (value && rb_is_position_key_s3(key) && !origin_ok(*value))
        return false;
    for (std::size_t i = 0; i < document_.entities.size(); ++i)
    {
        const auto &source = document_.entities[i];
        if (source.id != id)
            continue;
        const auto &props = source.properties;
        if (index > props.size())
            return false;
        Entity next = source;
        if (index == props.size())
        {
            if (!value)
                return false;
            for (const auto &pair : props)
            {
                if (pair.first != key)
                    continue;
                if (!rb_is_output_s3(source.property(rb_entity_semantics_s3().identity_key), key))
                    return false;
                break;
            }
            next.properties.emplace_back(std::move(key), *value);
        }
        else
        {
            if (props[index].first != key)
                return false;
            if (value)
                next.properties[index].second = *value;
            else
                next.properties.erase(next.properties.begin() + index);
        }
        if (next.properties != props)
        {
            Step change;
            change.entities.modify.emplace_back(i, std::move(next));
            commit(std::move(change));
        }
        return true;
    }
    return false;
}

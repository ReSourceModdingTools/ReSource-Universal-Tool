// Included in rsr::map beside Editor::set_entity_property.
bool Editor::edit_output(ObjectId id, std::size_t index, std::string key, std::string value)
{
    if (!key.empty() && (!audio_output_key(key) || value.size() > 4096 || !entity_io::exportable(value)))
        return false;
    for (std::size_t i = 0; i < document_.entities.size(); ++i)
    {
        const auto &source = document_.entities[i];
        if (source.id != id)
            continue;
        const bool append = index == std::string::npos;
        if (append)
        {
            if (key.empty() || source.properties.size() >= 65536)
                return false;
        }
        else
        {
            if (index >= source.properties.size())
                return false;
            const auto &current = source.properties[index];
            if (!audio_output_key(current.first) || (current.first == key && current.second == value))
                return false;
        }
        if (i == 0 && !key.empty())
        {
            for (std::size_t j = 0; j < source.properties.size(); ++j)
                if (index != j && source.properties[j].first == key)
                    return false;
        }
        Entity next = source;
        if (append)
            next.properties.emplace_back(std::move(key), std::move(value));
        else if (key.empty())
            next.properties.erase(next.properties.begin() + index);
        else
            next.properties[index] = {std::move(key), std::move(value)};
        Step change;
        change.entities.modify.emplace_back(i, std::move(next));
        commit(std::move(change));
        return true;
    }
    return false;
}

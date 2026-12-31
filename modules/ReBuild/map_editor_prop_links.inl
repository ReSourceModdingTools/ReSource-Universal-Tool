// Match authored hex identifiers without assuming a decimal suffix order or
// synthesizing links. The game accepts the link_to_guid_ prefix.
struct PropLinkIndex
{
    const Document *owner{};
    const Entity *storage{};
    std::uint64_t revision{};
    std::unordered_map<std::string, std::vector<std::size_t>> targets;
    std::optional<rsr::map::path::PathGraph> paths; // built when a track node asks for it

    static std::string canonical(std::string key)
    {
        for (char &c : key)
            if (c >= 'A' && c <= 'F')
                c = char(c + 32);
        return key;
    }
    void refresh(const Document &doc, std::uint64_t current)
    {
        if (owner == &doc && storage == doc.entities.data() && revision == current)
            return;
        owner = &doc;
        storage = doc.entities.data();
        revision = current;
        targets.clear();
        paths.reset();
        for (std::size_t i = 0; i < doc.entities.size(); ++i)
        {
            const auto &guid = entity_value(doc.entities[i], "link_guid");
            if (!guid.empty())
                targets[canonical(guid)].push_back(i);
        }
    }
};

void prop_link_details(State &s, const Entity &e, PropLinkIndex &index)
{
    const auto &name = entity_value(e, "classname");
    // Classes with link behavior notes in the entity schema (class_notes section "links").
    const auto notes = rb_class_notes_s3(name, "links");
    const bool node = rb_class_is_s3("train_node", name);
    if (notes.empty())
        return;
    if (!rsr::ui::section_header("Behavior and links", -1, false))
        return;
    const auto &doc = s.editor.document();
    index.refresh(doc, s.editor.revision());
    for (const auto *note : notes)
        if (rb_class_note_applies_s3(*note, [&](std::string_view key) { return entity_value(e, std::string(key)); }))
            ImGui::TextWrapped("%s", std::string(note->note).c_str());
    const auto &own = entity_value(e, "link_guid");
    if (!own.empty() && index.targets.at(index.canonical(own)).size() > 1)
        ImGui::TextWrapped("Several entities share this link_guid.");
    int links = 0;
    const auto link_prefix = rb_entity_semantics_s3().link.prefix;
    for (const auto &[key, value] : e.properties)
        if (!link_prefix.empty() && key.starts_with(link_prefix) && !value.empty())
        {
            ++links;
            ImGui::TextWrapped("%s  %s", key.c_str(), value.c_str());
            auto found = index.targets.find(index.canonical(value));
            if (found == index.targets.end())
            {
                ImGui::TextDisabled("Unresolved in this document");
                continue;
            }
            if (found->second.size() != 1)
            {
                ImGui::TextDisabled("Ambiguous identifier");
                continue;
            }
            const auto &target = doc.entities.at(found->second.front());
            ImGui::TextWrapped("%s  %s  %s", entity_value(target, "classname").c_str(),
                               entity_value(target, "targetname").c_str(), entity_value(target, "script_name").c_str());
            if (target.id == e.id)
                ImGui::TextDisabled("Self link");
            if (node && rb_class_is_s3("train_node", entity_value(target, "classname")))
            {
                // sh_conveyor.nut GetPathTime. Its speed comes from script state.
                const auto &teleport = entity_value(target, "teleport_to_node");
                if (!teleport.empty() && teleport != "0")
                    ImGui::TextDisabled("Teleport destination");
                else
                {
                    namespace path = rsr::map::path;
                    if (!index.paths)
                        index.paths = path::build_path_graph(doc);
                    const int from = index.paths->node(e.id), to = index.paths->node(target.id);
                    if (from >= 0 && to >= 0)
                    {
                        const auto &next = index.paths->nodes[std::size_t(from)].next;
                        if (next.empty() || next.front() != to)
                            ImGui::TextDisabled("Not used, trains follow the first link");
                        else
                        {
                            const auto curve = path::train_curve(*index.paths, from);
                            using Shape = path::TrainCurve::Shape;
                            if (curve.shape != Shape::None)
                                ImGui::TextDisabled("%s, %.0f units",
                                                    curve.shape == Shape::Arc       ? "Round turn"
                                                    : curve.shape == Shape::Hermite ? "Curve"
                                                                                    : "Straight",
                                                    curve.length);
                        }
                    }
                }
            }
        }
    if (!links)
        ImGui::TextDisabled("No outgoing links");
    if (links > 1)
        for (const auto *note : rb_class_notes_s3(name, "multiple_links"))
            ImGui::TextWrapped("%s", std::string(note->note).c_str());
}

// The game computes closed/open from a direction converted by
// AngleVectors, emits endpoint outputs, and
// interpolates without clamping the input. This is a local coordinate preview.
void prop_linear_travel(const Entity &e, float &fraction)
{
    if (!rsr::ui::section_header("Linear travel", -1, false))
        return;
    auto read = [&](const char *key, auto &...components) {
        std::istringstream input(entity_value(e, key));
        if (!(input >> ... >> components))
            return false;
        input >> std::ws;
        return input.eof() && (std::isfinite(components) && ...);
    };
    float speed = 0;
    if (read("speed", speed))
        ImGui::Text("Spawn speed %.3f", speed <= 0 ? 100.f : speed);
    float distance = 0, start = 0, pitch = 0, yaw = 0, roll = 0;
    Vec3 origin{};
    if (!read("MoveDistance", distance) || distance <= 0)
    {
        (void)0;
        return;
    }
    if (!read("StartPosition", start) || !read("movedir", pitch, yaw, roll) ||
        !read("origin", origin.x, origin.y, origin.z))
    {
        (void)0;
        return;
    }
    pitch *= 0.017453292f;
    yaw *= 0.017453292f;
    const Vec3 delta{distance * std::cos(pitch) * std::cos(yaw), distance * std::cos(pitch) * std::sin(yaw),
                     -distance * std::sin(pitch)};
    const auto closed = origin - delta * start;
    const auto opened = closed + delta;
    auto show = [](const char *label, Vec3 v) {
        ImGui::TextWrapped("%s  %.2f  %.2f  %.2f", label, v.x, v.y, v.z);
    };
    show("OnFullyClosed", closed);
    show("OnFullyOpen", opened);
    ImGui::SetNextItemWidth(-1);
    ImGui::SliderFloat("##linear-position", &fraction, 0, 1, "SetPosition %.3f");
    show("Local destination", closed + (opened - closed) * fraction);
}

void place_environment(State &s, const char *name, std::initializer_list<std::pair<const char *, const char *>> preset)
{
    if (const auto id = s.editor.add_point_entity(name, s.camera.eye + s.camera.forward() * 128))
    {
        for (auto [key, value] : preset)
            s.editor.set_entity_property(id, key, value);
        changed(s);
    }
}

// What the preview does with an environment entity, and the forms of its class. Its keys are in the list of Properties.
bool environment_details(State &s, const Entity &e)
{
    color_grade_ui::close_drag(s);
    const auto name = e.property("classname");
    const bool local = name == "light" || name == "light_spot";
    const bool fog = name == "env_fog_controller" || name == "sky_camera";
    const bool probe =
        name == "light_probe_volume" || name == "info_lightprobe" || name.starts_with("info_lightprobe_");
    if (!local && !fog && !probe && name != "light_environment" && name != "env_sun" && name != "color_correction" &&
        name != "env_cubemap")
        return false;
    ImGui::PushID(std::to_string(e.id).c_str());
    if (local)
    {
        ViewportLight light;
        if (!environment_lights::read(e, name == "light_spot", light))
            inspector_note("This light has wrong values", "Check its position, color, brightness, distance and cone angles.");
        else
            inspector_note("The game can look different",
                           "The 3D view shows this light roughly. Compile with Baked lighting to see it as in game.");
    }
    else if (name == "env_cubemap")
    {
        if (ImGui::Button("Capture the cubemap here", {-1, 0}))
        {
            s.cubemap_options.position = e.origin();
            s.reflection_capture_guide = true;
        }
    }
    else if (name == "info_lightprobe")
        inspector_note("Light sample point", "A build with Baked lighting measures the light here for the models nearest to "
                                             "it. Build again after moving it.");
    else if (name == "light_probe_volume")
        inspector_note("Rides on a func_brush", "Models inside keep the light of the place where the func_brush named by "
                                                "parentname stood when the map was built.");
    else if (probe)
        inspector_note("Build again after moving it",
                       "The light measured here is stored when the map is built.");
    else if (name == "color_correction")
    {
        inspector_note("What the 3D view shows", "Up to 3 color corrections for the whole map, at maxweight. Set both "
                                         "falloffs to -1 for the whole map. Fades by scripts are not shown. An "
                                         "exclusive correction weakens the others by its weight, the game's own "
                                         "included.");
        const auto &corrections = s.geometry().corrections;
        if (!corrections.warning.empty())
            inspector_note("Warning", corrections.warning.c_str());
        if (s.canvas && s.canvas->correction_failed())
            inspector_note("Color file not loaded", "The LUT of this color correction could not be read from the game folder.");
        ImGui::PushID("color-grade");
        const bool graded = color_grade_ui::draw(s, e);
        ImGui::PopID();
        if (graded)
        {
            ImGui::PopID();
            return true; // The commit can replace e.
        }
    }
    else if (name == "env_sun")
        inspector_note("Does nothing in Season 3", "The sun of the map is light_environment. You can delete this one.");
    else if (name == "light_environment")
        inspector_note("Sun of the map", "Turn it to move the sun. Where it stands does not matter. The 3D view uses "
                                         "the first one.");
    else
    {
        inspector_note("What the 3D view shows", "The sky uses the fog of the world when useworldfog or forceontosky is on. "
                                                 "Fog volumes and light beams in fog are not shown.");
        if (name == "sky_camera" && !e.property("scale").empty() && !e.property("skyscale").empty() &&
            e.property("scale") != e.property("skyscale"))
            inspector_note("2 different scales", "scale and skyscale differ. The 3D view uses skyscale. Give both the same "
                                                 "value.");
        const auto packed = native_fog_from_entity(e);
        if (packed.valid && packed.k[4][0] == packed.k[4][1])
            inspector_note("Fog has no height", "The top and bottom of the fog are at the same height.");
    }

    ImGui::PopID();
    return false;
}

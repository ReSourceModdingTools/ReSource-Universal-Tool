void place_environment(State &s, const char *name, std::initializer_list<std::pair<const char *, const char *>> preset)
{
    if (const auto id = s.editor.add_point_entity(name, s.camera.eye + s.camera.forward() * 128))
    {
        for (auto [key, value] : preset)
            s.editor.set_entity_property(id, key, value);
        changed(s);
    }
}

// Keys observed in ResourceTF2MenuLighting/maps/*_env.ent. Only user-entered
// values are committed. Unlisted properties remain editable, in original order.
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
    if (!panel_ui::group("Properties"))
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
        inspector_note("Not shown in the 3D view", "The sun shown there comes from light_environment.");
    else if (name == "light_environment")
        inspector_note("Sun of the map", "The 3D view takes the sun and sky light from the first one.");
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

    bool edited = false;
    auto field = [&](const std::string &key, std::string value) {
        if (edited)
            return;
        ImGui::PushID(key.c_str());
        inspector_label(key.c_str());
        ImGui::SetNextItemWidth(-1);
        if (ImGui::InputText("##environment-value", &value, ImGuiInputTextFlags_EnterReturnsTrue))
        {
            edited = s.editor.set_entity_property(e.id, key, value);
            if (edited)
                changed(s);
        }
        ImGui::PopID();
    };
    for (const auto &[key, value] : e.properties)
    {
        if (key == "classname" || key == "origin" || key == "angles" || key == "model" || key == "skin" ||
            key == "solid" || key == "fadedist" || key.starts_with("_resource_"))
            continue;
        field(key, value);
        if (edited)
            break; // The commit can replace e.
    }
    if (!edited && ImGui::TreeNode("Add keyvalue"))
    {
        auto missing = [&](std::initializer_list<const char *> keys) {
            for (const auto *key : keys)
            {
                if (edited)
                    break;
                if (std::none_of(e.properties.begin(), e.properties.end(),
                                 [&](const auto &pair) { return pair.first == key; }))
                    field(key, {});
            }
        };
        missing({"targetname"});
        if (local || name == "light_environment")
            missing({"_light", "_lightHDR"});
        if (local)
            missing({"_distance", "_zero_percent_distance", "_fifty_percent_distance", "_pbr_falloff",
                     "_emitter_radius", "_half_bright_fraction"});
        if (name == "light_spot")
            missing({"_inner_cone", "_cone", "_exponent", "pitch"});
        if (name == "light_environment")
            missing({"_ambient", "_ambientHDR", "pitch"});
        if (name == "sky_camera")
            missing({"scale", "skyscale", "useworldfog"});
        if (fog)
            missing({"fogenable", "fogdensity", "fogcolor", "fogcolorstrength", "fogdircolor", "fogdircolorstrength",
                     "fogdirhalfangle", "fogangles", "use_angles", "fogdistoffset", "foghalfdistbottom",
                     "foghalfdisttop", "fogzbottom", "fogztop", "HDRColorScale"});
        if (name == "env_fog_controller")
            missing({"forceontosky", "minfadetime", "vl_color", "vl_distFalloff", "vl_intensity", "vl_scatter",
                     "vl_in_shadow_scatter"});
        if (name == "color_correction")
            missing({"filename", "minfalloff", "maxfalloff", "maxweight", "StartDisabled", "enabled", "exclusive",
                     "fadeInDuration", "fadeOutDuration"});
        if (!edited)
        {
            // Keep unknown engine and script keys verbatim. Split only once so
            // paths, values containing '=' and leading spaces survive unchanged.
            std::string entry;
            ImGui::SetNextItemWidth(-1);
            if (ImGui::InputTextWithHint("##extra-environment-key", "key=value", &entry,
                                         ImGuiInputTextFlags_EnterReturnsTrue))
            {
                const auto at = entry.find('=');
                const auto key = entry.substr(0, at);
                if (at == std::string::npos || !at || at + 1 == entry.size() || key.starts_with("_resource_"))
                    s.status = "Enter a nonempty entity key and value.";
                else if (std::any_of(e.properties.begin(), e.properties.end(),
                                     [&](const auto &pair) { return pair.first == key; }))
                    s.status = "This key already exists. Edit its value above.";
                else
                {
                    edited = s.editor.set_entity_property(e.id, key, entry.substr(at + 1));
                    if (edited)
                        changed(s);
                    else
                        s.status = "The editor rejected this key or value.";
                }
            }
        }
        ImGui::TreePop();
    }
    ImGui::PopID();
    return edited;
}

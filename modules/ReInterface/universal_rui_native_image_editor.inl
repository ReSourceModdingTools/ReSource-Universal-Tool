// Native image authoring uses normalized canvas bounds. Export applies the
// same bounds and alpha to the atlas while the donor render jobs stay intact.
struct NativeRuiImageEditor
{
    struct Pose
    {
        std::array<float, 4> rect{.35f, .4f, .3f, .2f};
        float opacity = .8f;
        float rotation = 0.f;
    };
    struct Keyframe
    {
        float time;
        Pose pose;
        int easing;
    };
    struct Layer : Pose
    {
        fs::path source;
        bool live = false;
        bool loop = false;
        std::vector<Keyframe> keys;
        std::string bindings; // "property = expression" lines, evaluated in game with time and Squirrel arguments
    };

    std::vector<Layer> layers;
    std::map<fs::path, RuiImageLayer> textures;
    int selected = -1;
    int drag = -1;
    bool resizing = false;
    bool selectTab = false;
    bool dirty = false;
    bool playing = false;
    bool preview = false;
    bool wrapPreview = false;
    float time = 0.f;
    int easing = 0;
    std::string arguments; // "name = default" lines shared by every layer and exposed to Squirrel
    std::map<std::string, double> argumentOverrides; // Squirrel controls preview values, not saved
    static constexpr const char *easingNames[] = {"Linear", "Smooth", "Hold"};
    static constexpr const char *easingValues[] = {"linear", "smooth", "hold"};
    ImVec2 dragStart{};
    std::array<float, 4> dragRect{};
    std::string error;

    void load(const V &project, const fs::path &directory)
    {
        *this = {};
        if (project.HasMember("image_arguments") && project["image_arguments"].IsObject())
            for (auto it = project["image_arguments"].MemberBegin(); it != project["image_arguments"].MemberEnd(); ++it)
            {
                if (!arguments.empty())
                    arguments += "\n";
                arguments += std::string(it->name.GetString()) + " = " +
                             (it->value.IsBool() ? (it->value.GetBool() ? "true" : "false") : json(it->value));
            }
        if (!project.HasMember("image_layers"))
            return;
        try
        {
            const auto &list = project["image_layers"];
            if (!list.IsArray())
                throw Error("The added pictures of this project are damaged: the list cannot be read.");
            for (const auto &item : list.GetArray())
            {
                Layer layer;
                static_cast<Pose &>(layer) = readPose(item);
                layer.source = directory / path_utf8(str(item, "path"));
                if (lower(path_text(layer.source.extension())) != ".png")
                    throw Error("Only PNG pictures can be added. Convert the picture to PNG first.");
                layer.live = item.HasMember("live") && item["live"].IsBool() && item["live"].GetBool();
                layer.loop = item.HasMember("loop") && item["loop"].IsBool() && item["loop"].GetBool();
                if (item.HasMember("bindings") && item["bindings"].IsString())
                    layer.bindings = item["bindings"].GetString();
                else if (item.HasMember("bindings") && item["bindings"].IsObject())
                    for (auto it = item["bindings"].MemberBegin(); it != item["bindings"].MemberEnd(); ++it)
                    {
                        if (!layer.bindings.empty())
                            layer.bindings += "\n";
                        layer.bindings += std::string(it->name.GetString()) + " = " +
                                          (it->value.IsString() ? it->value.GetString() : "");
                    }
                if (item.HasMember("keyframes"))
                {
                    if (!item["keyframes"].IsArray())
                        throw Error("The added pictures of this project are damaged: the keyframes cannot be read.");
                    for (const auto &entry : item["keyframes"].GetArray())
                    {
                        const auto pose = readPose(entry);
                        if (!entry.HasMember("time") || !entry["time"].IsNumber())
                            throw Error("The added pictures of this project are damaged: a keyframe has no time.");
                        auto seconds = entry["time"].GetFloat();
                        if (!std::isfinite(seconds) || seconds < 0.f ||
                            (!layer.keys.empty() && seconds <= layer.keys.back().time))
                            throw Error("The added pictures of this project are damaged: the keyframes are not in time order.");
                        const auto mode = str(entry, "easing");
                        if (!mode.empty() && mode != "linear" && mode != "smooth" && mode != "hold")
                            throw Error("The added pictures of this project are damaged: a keyframe has an unknown easing.");
                        layer.keys.push_back({seconds, pose, mode == "hold" ? 2 : mode == "smooth" ? 1 : 0});
                    }
                }
                layers.push_back(std::move(layer));
            }
        }
        catch (const std::exception &cause)
        {
            layers.clear();
            error = cause.what();
        }
        if (!layers.empty())
            selected = 0;
    }

    J serialize(const fs::path &saveDirectory = {}) const
    {
        J list(rapidjson::kArrayType);
        auto &alloc = list.GetAllocator();
        for (std::size_t i = 0; i < layers.size(); ++i)
        {
            const auto &layer = layers[i];
            auto source = fs::absolute(layer.source);
            if (!saveDirectory.empty())
            {
                auto relative = fs::path("images") / ("layer-" + std::to_string(i + 1) + ".png");
                fs::create_directories((saveDirectory / relative).parent_path());
                fs::copy_file(source, saveDirectory / relative);
                source = relative;
            }
            const auto filename = path_text(source, false);
            V row(rapidjson::kObjectType);
            row.AddMember("path", V(filename.c_str(), alloc), alloc);
            writePose(row, layer, alloc);
            if (layer.live)
                row.AddMember("live", true, alloc);
            if (layer.loop)
                row.AddMember("loop", true, alloc);
            if (layer.bindings.find_first_not_of(" \t\r\n") != std::string::npos)
                row.AddMember("bindings", V(layer.bindings.c_str(), alloc), alloc);
            if (!layer.keys.empty())
            {
                V keys(rapidjson::kArrayType);
                for (const auto &key : layer.keys)
                {
                    V entry(rapidjson::kObjectType);
                    entry.AddMember("time", key.time, alloc);
                    entry.AddMember("easing", V(easingValues[key.easing], alloc), alloc);
                    writePose(entry, key.pose, alloc);
                    keys.PushBack(entry, alloc);
                }
                row.AddMember("keyframes", keys, alloc);
            }
            list.PushBack(row, alloc);
        }
        return list;
    }

    // Parses "name = default" lines; values are numbers or true/false.
    J argumentObject() const
    {
        J result(rapidjson::kObjectType);
        auto &alloc = result.GetAllocator();
        std::istringstream lines(arguments);
        for (std::string line; std::getline(lines, line);)
        {
            const auto trim = [](std::string text) {
                const auto first = text.find_first_not_of(" \t\r"), last = text.find_last_not_of(" \t\r");
                return first == std::string::npos ? std::string() : text.substr(first, last - first + 1);
            };
            if (trim(line).empty())
                continue;
            const auto split = line.find('=');
            if (split == std::string::npos)
                throw Error("Argument lines must look like 'name = default'.");
            const auto name = trim(line.substr(0, split)), text = trim(line.substr(split + 1));
            if (name.empty() || !(std::isalpha((unsigned char)name[0]) || name[0] == '_') ||
                name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_") !=
                    std::string::npos)
                throw Error("Argument names use letters, digits and _ only, such as ammo_count.");
            if (result.HasMember(name.c_str()))
                throw Error("Argument " + name + " is declared twice.");
            V value;
            if (text == "true" || text == "false")
                value.SetBool(text == "true");
            else
            {
                char *end = nullptr;
                const double number = std::strtod(text.c_str(), &end);
                if (text.empty() || *end || !std::isfinite(number))
                    throw Error("Argument " + name + " needs a number or true/false default.");
                value.SetDouble(number);
            }
            result.AddMember(V(name.c_str(), alloc), value, alloc);
        }
        return result;
    }

    // The bundle draft: the layer list plus the Squirrel-facing arguments.
    J draft() const
    {
        J result(rapidjson::kObjectType);
        auto &alloc = result.GetAllocator();
        auto list = serialize();
        auto args = argumentObject();
        result.AddMember("layers", V(list, alloc), alloc);
        result.AddMember("arguments", V(args, alloc), alloc);
        return result;
    }

    void add(const std::string &path, ID3D11Device *device, float canvasAspect)
    {
        auto source = fs::absolute(path_utf8(path));
        if (lower(path_text(source.extension())) != ".png")
        {
            error = "Choose a PNG for the new layer.";
            return;
        }
        auto &image = texture(source, device);
        if (!image.error.empty())
        {
            error = image.error;
            return;
        }
        Layer layer;
        layer.source = std::move(source);
        if (image.texture.width && image.texture.height)
        {
            const float ratio = float(image.texture.width) / image.texture.height / canvasAspect;
            layer.rect[2] = .3f * std::min(ratio, 1.f);
            layer.rect[3] = .3f / std::max(ratio, 1.f);
        }
        layer.rect[0] = .5f * (1.f - layer.rect[2]);
        layer.rect[1] = .5f * (1.f - layer.rect[3]);
        layers.push_back(std::move(layer));
        selected = static_cast<int>(layers.size()) - 1;
        dirty = true;
        selectTab = true;
        error.clear();
    }

    void controls(float width, float height, ID3D11Device *device)
    {
        if (!error.empty())
            ImGui::TextWrapped("%s", error.c_str());
        if (layers.empty())
        {
            ImGui::TextDisabled("Add a PNG to begin");
            return;
        }
        if (ImGui::BeginListBox("##native-image-layers", {std::min(550.f, ImGui::GetContentRegionAvail().x),
                                                          ImGui::GetTextLineHeightWithSpacing() * 4.f}))
        {
            for (std::size_t i = 0; i < layers.size(); ++i)
            {
                ImGui::PushID(static_cast<int>(i));
                const auto name = path_text(layers[i].source.filename());
                if (ImGui::Selectable(name.c_str(), selected == static_cast<int>(i)))
                    selected = static_cast<int>(i);
                ImGui::PopID();
            }
            ImGui::EndListBox();
            RSR_TUT_TARGET("nativerui.image.list");
        }
        if (selected < 0)
            return;
        ImGui::BeginDisabled(selected == 0);
        const bool backwards = rui_button("Move back");
        RSR_TUT_TARGET("nativerui.image.back");
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(selected + 1 == static_cast<int>(layers.size()));
        const bool forwards = rui_button("Move forward");
        RSR_TUT_TARGET("nativerui.image.forward");
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (rui_button("Remove image"))
        {
            layers.erase(layers.begin() + selected);
            selected = std::min(selected, static_cast<int>(layers.size()) - 1);
            drag = -1;
            dirty = true;
            return;
        }
        RSR_TUT_TARGET("nativerui.image.remove");
        if (backwards || forwards)
        {
            const auto other = selected + (backwards ? -1 : 1);
            std::swap(layers[selected], layers[other]);
            selected = other;
            dirty = true;
        }
        auto &layer = layers[selected];
        auto &resource = texture(layer.source, device);
        if (!resource.error.empty())
            ImGui::TextWrapped("%s", resource.error.c_str());
        timeline(layer);
        ImGui::BeginDisabled(preview);
        auto bounds = layer.rect;
        std::array<float, 4> pixels{bounds[0] * width, bounds[1] * height, bounds[2] * width, bounds[3] * height};
        ImGui::SetNextItemWidth(std::min(480.f, ImGui::GetContentRegionAvail().x));
        if (ImGui::DragFloat4("X / Y / width / height", pixels.data(), 1.f, 0.f, std::max(width, height), "%.0f px"))
        {
            const std::array<float, 4> scaled{pixels[0] / width, pixels[1] / height, pixels[2] / width,
                                              pixels[3] / height};
            if (std::all_of(scaled.begin(), scaled.end(), [](float v) { return std::isfinite(v); }))
            {
                bounds[0] = std::clamp(scaled[0], 0.f, 1.f - 1.f / width);
                bounds[1] = std::clamp(scaled[1], 0.f, 1.f - 1.f / height);
                bounds[2] = std::clamp(scaled[2], 1.f / width, 1.f - bounds[0]);
                bounds[3] = std::clamp(scaled[3], 1.f / height, 1.f - bounds[1]);
                layer.rect = bounds;
                dirty = true;
            }
        }
        RSR_TUT_TARGET("nativerui.image.rect");
        float opacity = layer.opacity * 100.f;
        ImGui::SetNextItemWidth(200.f);
        if (ImGui::SliderFloat("Opacity", &opacity, 0.f, 100.f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp))
        {
            layer.opacity = opacity / 100.f;
            dirty = true;
        }
        RSR_TUT_TARGET("nativerui.image.opacity");
        ImGui::SetNextItemWidth(200.f);
        if (ImGui::DragFloat("Rotation", &layer.rotation, 1.f, 0.f, 0.f, "%.1f deg") && std::isfinite(layer.rotation))
        {
            layer.live = true;
            dirty = true;
        }
        RSR_TUT_TARGET("nativerui.image.rotation");
        ImGui::EndDisabled();
    }

    void paint(ImDrawList &painter, ImVec2 origin, ImVec2 end, bool hovered, ID3D11Device *device)
    {
        const ImVec2 extent{end.x - origin.x, end.y - origin.y};
        if (extent.x <= 0.f || extent.y <= 0.f)
            return;
        const auto corner = [&](const Pose &layer, bool bottom) {
            return ImVec2{origin.x + extent.x * (layer.rect[0] + (bottom ? layer.rect[2] : 0.f)),
                          origin.y + extent.y * (layer.rect[1] + (bottom ? layer.rect[3] : 0.f))};
        };
        const auto mouse = ImGui::GetMousePos();
        const auto hotHandle = [&](int index) {
            if (index < 0)
                return false;
            const auto at = corner(layers[index], true);
            return std::abs(mouse.x - at.x) <= 7.f && std::abs(mouse.y - at.y) <= 7.f;
        };
        if (!preview && hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            resizing = hotHandle(selected);
            if (!resizing)
            {
                selected = -1;
                for (int i = static_cast<int>(layers.size()) - 1; i >= 0; --i)
                {
                    const auto a = corner(layers[i], false), b = corner(layers[i], true);
                    if (mouse.x >= a.x && mouse.y >= a.y && mouse.x <= b.x && mouse.y <= b.y)
                    {
                        selected = i;
                        break;
                    }
                }
            }
            drag = selected;
            if (drag >= 0)
            {
                dragStart = mouse;
                dragRect = layers[drag].rect;
            }
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
            drag = -1;
        if (drag >= 0 && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
        {
            const float dx = (mouse.x - dragStart.x) / extent.x, dy = (mouse.y - dragStart.y) / extent.y;
            auto next = dragRect;
            if (resizing)
            {
                next[2] = std::clamp(next[2] + dx, std::min(.01f, 1.f - next[0]), 1.f - next[0]);
                next[3] = std::clamp(next[3] + dy, std::min(.01f, 1.f - next[1]), 1.f - next[1]);
            }
            else
            {
                next[0] = std::clamp(next[0] + dx, 0.f, 1.f - next[2]);
                next[1] = std::clamp(next[1] + dy, 0.f, 1.f - next[3]);
            }
            layers[drag].rect = next;
            dirty = true;
        }
        if ((!preview && hovered && hotHandle(selected)) || (drag >= 0 && resizing))
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNWSE);

        bindingError.clear();
        std::map<std::string, double> values;
        std::string valuesError;
        if (preview)
        {
            try
            {
                values = argumentValues();
            }
            catch (const std::exception &problem)
            {
                valuesError = problem.what();
            }
        }
        for (const auto &layer : layers)
        {
            auto &image = texture(layer.source, device);
            const auto pose =
                preview ? previewPose(layer, time, wrapPreview, values, valuesError) : static_cast<const Pose &>(layer);
            const auto a = corner(pose, false), b = corner(pose, true);
            std::array<ImVec2, 4> quad{a, ImVec2{b.x, a.y}, b, ImVec2{a.x, b.y}};
            const float radians = pose.rotation * .017453292519943295f;
            const float c = std::cos(radians), s = std::sin(radians);
            const ImVec2 center{(a.x + b.x) * .5f, (a.y + b.y) * .5f};
            for (auto &point : quad)
            {
                const float x = point.x - center.x, y = point.y - center.y;
                point = {center.x + c * x - s * y, center.y + s * x + c * y};
            }
            if (image.texture.view)
                painter.AddImageQuad(reinterpret_cast<ImTextureID>(image.texture.view.Get()), quad[0], quad[1], quad[2],
                                     quad[3], {0, 0}, {1, 0}, {1, 1}, {0, 1},
                                     ImGui::GetColorU32(ImVec4{1, 1, 1, pose.opacity}));
            else
                painter.AddPolyline(quad.data(), 4, ImGui::GetColorU32(ImGuiCol_TextDisabled), ImDrawFlags_Closed, 1.f);
        }
        if (!preview && selected >= 0)
        {
            const auto a = corner(layers[selected], false), b = corner(layers[selected], true);
            const auto accent = ImGui::GetColorU32(ImGuiCol_SliderGrabActive);
            painter.AddRect(a, b, accent, 0.f, ImDrawFlags_None, 2.f);
            painter.AddRectFilled({b.x - 6.f, b.y - 6.f}, b, accent);
        }
    }

  private:
    static Pose readPose(const V &item)
    {
        if (!item.IsObject() || !item.HasMember("rect") || !item["rect"].IsArray() || item["rect"].Size() != 4 ||
            !item.HasMember("opacity") || !item["opacity"].IsNumber())
            throw Error("The added pictures of this project are damaged: a picture has no position.");
        Pose pose;
        for (unsigned i = 0; i < pose.rect.size(); ++i)
        {
            const auto &value = item["rect"][i];
            if (!value.IsNumber() || !std::isfinite(value.GetFloat()))
                throw Error("The added pictures of this project are damaged: a position is not a number.");
            pose.rect[i] = value.GetFloat();
        }
        pose.opacity = item["opacity"].GetFloat();
        if (item.HasMember("rotation"))
        {
            if (!item["rotation"].IsNumber())
                throw Error("The added pictures of this project are damaged: a rotation is not a number.");
            pose.rotation = item["rotation"].GetFloat();
        }
        const auto &b = pose.rect;
        if (!std::isfinite(pose.rotation) || !std::isfinite(pose.opacity) || pose.opacity < 0.f || pose.opacity > 1.f ||
            b[0] < 0.f || b[1] < 0.f || b[2] <= 0.f || b[3] <= 0.f || double(b[0]) + b[2] > 1.0000001 ||
            double(b[1]) + b[3] > 1.0000001)
            throw Error("The added pictures of this project are damaged: a picture lies outside the RUI or its opacity is not between 0 and 1.");
        return pose;
    }

    static void writePose(V &row, const Pose &pose, J::AllocatorType &alloc)
    {
        V bounds(rapidjson::kArrayType);
        for (const auto coordinate : pose.rect)
            bounds.PushBack(coordinate, alloc);
        row.AddMember("rect", bounds, alloc);
        row.AddMember("opacity", pose.opacity, alloc);
        if (pose.rotation != 0.f)
            row.AddMember("rotation", pose.rotation, alloc);
    }

    // Editor preview of in-game bindings: keyframes first, then bindings with argument defaults.
    mutable std::string bindingError;
    // Argument defaults with Squirrel overrides; parsed once per painted frame.
    std::map<std::string, double> argumentValues() const
    {
        std::map<std::string, double> values;
        const auto args = argumentObject();
        for (auto it = args.MemberBegin(); it != args.MemberEnd(); ++it)
            values[it->name.GetString()] = it->value.IsBool() ? double(it->value.GetBool()) : it->value.GetDouble();
        for (const auto &[name, value] : argumentOverrides)
            if (const auto found = values.find(name); found != values.end())
                found->second = value;
        return values;
    }

    Pose previewPose(const Layer &layer, float seconds, bool wrap, const std::map<std::string, double> &values,
                     const std::string &valuesError) const
    {
        auto pose = sample(layer, seconds, wrap);
        if (layer.bindings.find_first_not_of(" \t\r\n") == std::string::npos)
            return pose;
        if (!valuesError.empty())
        {
            bindingError = valuesError;
            return pose;
        }
        try
        {
            float *fields[] = {&pose.rect[0], &pose.rect[1],  &pose.rect[2],
                               &pose.rect[3], &pose.rotation, &pose.opacity};
            static constexpr const char *names[] = {"x", "y", "width", "height", "rotation", "opacity"};
            for (const auto &[key, source] : rui_motion::parseBindings(layer.bindings))
            {
                const auto found = std::find(std::begin(names), std::end(names), key);
                if (found == std::end(names))
                    throw Error(key + " cannot use an expression. Use x, y, width, height, rotation or opacity.");
                J program;
                rui_motion::compile(source, values, program);
                // The game runtime passes unwrapped elapsed seconds to bindings.
                *fields[found - std::begin(names)] = float(rui_motion::evaluate(program, seconds));
            }
            pose.rect[2] = std::max(pose.rect[2], .0001f);
            pose.rect[3] = std::max(pose.rect[3], .0001f);
            pose.opacity = std::clamp(pose.opacity, 0.f, 1.f);
        }
        catch (const std::exception &problem)
        {
            bindingError = problem.what();
        }
        return pose;
    }

    static Pose sample(const Layer &layer, float seconds, bool wrap)
    {
        if (layer.keys.empty())
            return layer;
        const float duration = layer.keys.back().time;
        if (wrap && layer.loop && duration > 0.f)
            seconds = std::fmod(seconds, duration);
        const auto right = std::upper_bound(layer.keys.begin(), layer.keys.end(), seconds,
                                            [](float t, const Keyframe &key) { return t < key.time; });
        if (right == layer.keys.begin())
            return right->pose;
        const auto &left = *(right - 1);
        if (right == layer.keys.end() || left.easing == 2)
            return left.pose;
        float u = (seconds - left.time) / (right->time - left.time);
        if (left.easing == 1)
            u = u * u * (3.f - 2.f * u);
        const auto mix = [u](float a, float b) {
            return a + (b - a) * u;
        };
        Pose result;
        for (std::size_t i = 0; i < result.rect.size(); ++i)
            result.rect[i] = mix(left.pose.rect[i], right->pose.rect[i]);
        result.opacity = mix(left.pose.opacity, right->pose.opacity);
        result.rotation = mix(left.pose.rotation, right->pose.rotation);
        return result;
    }

    void timeline(Layer &layer)
    {
        if (!ImGui::CollapsingHeader("Animation", ImGuiTreeNodeFlags_DefaultOpen))
            return;
        float duration = 0.f;
        bool looping = false;
        for (const auto &image : layers)
        {
            if (image.keys.empty())
                continue;
            duration = std::max(duration, image.keys.back().time);
            looping |= image.loop && image.keys.back().time > 0.f;
        }
        if (playing)
        {
            time += ImGui::GetIO().DeltaTime;
            if (!looping && time >= duration)
            {
                time = duration;
                playing = false;
            }
        }
        ImGui::BeginDisabled(layer.rotation != 0.f);
        if (ImGui::Checkbox("Controlled by scripts", &layer.live))
            dirty = true;
        RSR_TUT_TARGET("nativerui.image.live");
        tip("Scripts can move, resize, turn and fade this picture while the game runs. A turned picture always "
            "has this on.");
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Checkbox("Loop", &layer.loop))
            dirty = true;
        RSR_TUT_TARGET("nativerui.image.loop");
        ImGui::BeginDisabled(duration <= 0.f && !playing);
        if (rui_button(playing ? "Pause" : "Play"))
        {
            if (!playing && !looping && time >= duration)
                time = 0.f;
            playing = !playing;
            if (playing)
                wrapPreview = true;
            preview = true;
        }
        RSR_TUT_CONTROL("nativerui.image.play");
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::SetNextItemWidth(260.f);
        float cursor = wrapPreview && looping && duration > 0.f ? std::fmod(time, duration) : time;
        if (ImGui::SliderFloat("##animation-scrub", &cursor, 0.f, std::max({1.f, duration, cursor}), "%.2f s",
                               ImGuiSliderFlags_AlwaysClamp))
        {
            time = cursor;
            playing = false;
            wrapPreview = false;
            preview = true;
        }
        RSR_TUT_TARGET("nativerui.image.scrub");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(110.f);
        if (ImGui::DragFloat("Time", &cursor, .01f, 0.f, std::numeric_limits<float>::max(), "%.2f s",
                             ImGuiSliderFlags_AlwaysClamp))
        {
            time = cursor;
            playing = false;
            wrapPreview = false;
        }
        RSR_TUT_TARGET("nativerui.image.time");
        if (preview)
        {
            if (rui_button("Edit pose at time"))
            {
                static_cast<Pose &>(layer) = sample(layer, time, wrapPreview);
                time = cursor;
                playing = false;
                preview = false;
            }
            RSR_TUT_CONTROL("nativerui.image.edit_pose");
            ImGui::SameLine();
        }
        ImGui::SetNextItemWidth(110.f);
        ImGui::Combo("Easing to next key", &easing, easingNames, IM_ARRAYSIZE(easingNames));
        RSR_TUT_TARGET("nativerui.image.easing");
        // Snap to centiseconds while the product stays representable as a float.
        const float centiseconds = std::round(std::max(cursor, 0.f) * 100.f);
        const float keyTime = std::isfinite(centiseconds) ? centiseconds / 100.f : std::max(cursor, 0.f);
        auto at = std::lower_bound(layer.keys.begin(), layer.keys.end(), keyTime - .0001f,
                                   [](const Keyframe &key, float t) { return key.time < t; });
        const bool exists = at != layer.keys.end() && std::abs(at->time - keyTime) < .0001f;
        const bool saveKey = rui_button(exists ? "Update keyframe" : "Add keyframe");
        RSR_TUT_CONTROL("nativerui.image.add_key");
        if (saveKey)
        {
            const auto pose = preview ? sample(layer, time, wrapPreview) : static_cast<const Pose &>(layer);
            if (exists)
                *at = {keyTime, pose, easing};
            else
                layer.keys.insert(at, {keyTime, pose, easing});
            time = keyTime;
            playing = false;
            wrapPreview = false;
            preview = true;
            dirty = true;
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(!exists || saveKey);
        if (rui_button("Delete keyframe"))
        {
            layer.keys.erase(at);
            dirty = true;
        }
        RSR_TUT_TARGET("nativerui.image.delete_key");
        ImGui::EndDisabled();
        ImGui::SeparatorText("Arguments and expressions");
        if (ImGui::InputTextMultiline("Widget arguments", &arguments, {-1, 70}))
            dirty = true;
        RSR_TUT_TARGET("nativerui.image.arguments");
        tip("One name = default per line, shared by all layers. Example: ammo = 12");
        if (ImGui::InputTextMultiline("Expressions", &layer.bindings, {-1, 70}))
            dirty = true;
        RSR_TUT_TARGET("nativerui.image.bindings");
        tip("One property = expression per line. "
            "Properties: x, y, width, height (0 to 1), rotation (degrees), opacity (0 to 1). "
            "Operators: + - * / % ^, comparisons, && || !. "
            "Functions: sin cos tan asin acos atan atan2 sqrt abs min max clamp lerp smoothstep step pulse tri saw "
            "floor ceil round frac sign deg rad pow mod exp log select. "
            "Expressions override keyframes. Example: opacity = show_bar * pulse(time)");
        try
        {
            (void)argumentObject();
        }
        catch (const std::exception &problem)
        {
            ImGui::TextColored({1.f, .45f, .45f, 1.f}, "%s", problem.what());
        }
        if (!bindingError.empty())
            ImGui::TextColored({1.f, .45f, .45f, 1.f}, "Expression error: %s", bindingError.c_str());
        if (ImGui::TreeNode("animation-keys", "Keyframes (%zu)", layer.keys.size()))
        {
            RSR_TUT_CONTROL("nativerui.image.keys");
            for (const auto &key : layer.keys)
            {
                ImGui::PushID(&key);
                char label[80];
                std::snprintf(label, sizeof(label), "%.2f s   %s", key.time, easingNames[key.easing]);
                if (ImGui::Selectable(label, std::abs(key.time - cursor) < .0001f))
                {
                    time = key.time;
                    easing = key.easing;
                    playing = false;
                    wrapPreview = false;
                    preview = true;
                }
                ImGui::PopID();
            }
            ImGui::TreePop();
        }
        else RSR_TUT_CONTROL("nativerui.image.keys");
    }

    RuiImageLayer &texture(const fs::path &path, ID3D11Device *device)
    {
        auto [it, added] = textures.try_emplace(path);
        if (added)
            it->second = load_rui_image(device, path);
        return it->second;
    }
};

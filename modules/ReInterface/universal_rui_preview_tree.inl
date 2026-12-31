namespace native_rui_preview
{

unsigned running_local_capture()
{
    const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return 0;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    unsigned pid = 0;
    if (Process32FirstW(snapshot, &entry))
    {
        do
        {
            // The capture plugin announces itself with its per-process request event; any host process qualifies.
            const auto channel = resource::rui_scene::name(entry.th32ProcessID, resource::rui_scene::world_channel);
            const auto request = OpenEventW(EVENT_MODIFY_STATE, FALSE, (channel + L".Request").c_str());
            if (!request)
                continue;
            CloseHandle(request);
            pid = entry.th32ProcessID;
            break;
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return pid;
}

bool matching_live_state(const V &captured, const V &project)
{
    return str(captured, "schema") == "resource-rui-live-preview-v1" && !str(project, "guid").empty() &&
           str(captured, "guid") == str(project, "guid") && str(captured, "callback_sha256").size() == 64;
}

std::string capture_live_state(const std::string &path, const std::string &python, const V &project,
                               PreviewInputs &inputs)
{
    std::string report;
    const auto code = process({"rui", "preview-live", path}, python, &report, nullptr);
    J captured;
    captured.Parse(report.c_str());
    if (code != 0 || !matching_live_state(captured, project))
    {
        auto error = str(captured, "error");
        return error.empty() ? "ReEngineer could not capture a visible instance from the running game." : error;
    }
    inputs.liveState = std::move(report);
    inputs.liveStateFile.clear();
    inputs.ignoreDeclaredState = true;
    return "Using captured game arguments.";
}

// What a failed job said last, without the line that names its log.
std::string last_line(const std::string &report)
{
    std::string out;
    std::istringstream lines(report);
    for (std::string line; std::getline(lines, line);)
    {
        while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back())))
            line.pop_back();
        if (!line.empty() && !line.starts_with("Log: "))
            out = std::move(line);
    }
    return out;
}

void infer_bindings(J &project, const fs::path &path, const std::string &python, const PreviewInputs &inputs,
                    const V *captured)
{
    const auto *existing = field(project, "preview_bindings");
    // The resident game reader resolves the bindings together with the state it captured.
    if (const auto *resolved = captured ? field(*captured, "preview_bindings") : nullptr;
        resolved && current_preview_bindings(*resolved))
    {
        V copy(*resolved, project.GetAllocator());
        if (existing)
            project["preview_bindings"] = std::move(copy);
        else
            project.AddMember("preview_bindings", std::move(copy), project.GetAllocator());
        return;
    }
    const auto *layout = field(project, "layout");
    const bool normalized = layout && dimension(*layout, "width") == 1.f && dimension(*layout, "height") == 1.f;
    if (existing && current_preview_bindings(*existing) && inputs.dummyNumbers && inputs.arguments.empty() &&
        inputs.sampleNumbers.empty() && inputs.counterSamples.empty() && !project.HasMember("preview_arguments") &&
        !project.HasMember("default_edits") && !project.HasMember("image_defaults") && !captured &&
        (!normalized || field(*existing, "menu_viewport")))
        return;
    std::vector<std::string> args{"rui", "preview-bindings", path_text(path, false)};
    if (!inputs.dummyNumbers)
        args.emplace_back("--no-numeric-samples");
    if (inputs.dummyNumbers && !captured && !inputs.sampleNumbers.empty())
    {
        J samples(rapidjson::kObjectType);
        auto &alloc = samples.GetAllocator();
        for (const auto &[offset, number] : inputs.sampleNumbers)
        {
            V value;
            if (const auto *integer = std::get_if<int>(&number))
                value.SetInt(*integer);
            else if (const auto *scalar = std::get_if<float>(&number))
                value.SetFloat(*scalar);
            else
            {
                value.SetArray();
                for (const auto channel : std::get<std::vector<float>>(number))
                    value.PushBack(channel, alloc);
            }
            samples.AddMember(V(std::to_string(offset).c_str(), alloc), std::move(value), alloc);
        }
        args.insert(args.end(), {"--sample-numbers-json", json(samples)});
    }

    if (inputs.dummyNumbers && inputs.linkCounters && !captured && !inputs.counterSamples.empty())
    {
        J counters(rapidjson::kObjectType);
        auto &alloc = counters.GetAllocator();
        for (const auto &[role, count] : inputs.counterSamples)
            counters.AddMember(V(role.c_str(), alloc), V(count), alloc);
        args.insert(args.end(), {"--counter-samples-json", json(counters)});
    }
    if (project.HasMember("default_edits") || project.HasMember("image_defaults"))
    {
        J defaults(rapidjson::kObjectType);
        auto &alloc = defaults.GetAllocator();
        for (const auto *key : {"default_edits", "image_defaults"})
        {
            if (const auto *edits = field(project, key); edits && edits->IsObject())
                for (auto item = edits->MemberBegin(); item != edits->MemberEnd(); ++item)
                {
                    if (defaults.HasMember(item->name))
                        defaults[item->name].CopyFrom(item->value, alloc);
                    else
                        defaults.AddMember(V(item->name, alloc), V(item->value, alloc), alloc);
                }
        }
        const auto encoded = json(defaults);
        if (wide(encoded).size() > 9000)
            throw Error("Too many changed values for 1 preview.");
        args.insert(args.end(), {"--draft-defaults-json", encoded});
    }
    if (!inputs.arguments.empty() || captured)
    {
        J values(rapidjson::kObjectType);
        auto &alloc = values.GetAllocator();
        if (captured)
            if (const auto *arguments = field(*captured, "arguments"); arguments && arguments->IsObject())
                values.CopyFrom(*arguments, alloc);
        if (const auto *declared = field(project, "preview_arguments"); declared && declared->IsObject())
        {
            for (auto item = declared->MemberBegin(); item != declared->MemberEnd(); ++item)
                values.RemoveMember(item->name);
        }
        for (const auto &[offset, value] : inputs.arguments)
        {
            V entry;
            if (const auto *number = std::get_if<int>(&value))
                entry.SetInt(*number);
            else
                entry.SetString(std::get<std::string>(value).c_str(), alloc);
            const auto key = std::to_string(offset);
            if (values.HasMember(key.c_str()))
                values[key.c_str()] = std::move(entry);
            else
                values.AddMember(V(key.c_str(), alloc), std::move(entry), alloc);
        }
        const auto encoded = json(values);
        if (wide(encoded).size() > 20000)
            throw Error("Too many values from the game for 1 preview.");
        args.push_back("--arguments-json");
        args.push_back(encoded);
    }
    std::string report;
    if (process(args, python, &report, nullptr) != 0)
    {
        if (captured)
            throw Error("The values from the game could not be used in the preview.");
        throw Error("The values and images of the RUI could not be read: " + last_line(report));
    }
    J bindings;
    bindings.Parse(report.c_str());
    if (bindings.HasParseError() || !current_preview_bindings(bindings))
        throw Error("The values and images of the RUI came back in a form this version does not read: " +
                    (bindings.IsObject() ? str(bindings, "schema") : last_line(report)));
    if (existing && !str(*existing, "callback_sha256").empty() && str(bindings, "callback_sha256").empty() && !captured)
        return;
    if (captured && str(bindings, "callback_sha256") != str(*captured, "callback_sha256"))
        throw Error("The values from the game belong to another version of this RUI.");
    V copy;
    copy.CopyFrom(bindings, project.GetAllocator());
    if (existing)
        project["preview_bindings"] = std::move(copy);
    else
        project.AddMember("preview_bindings", std::move(copy), project.GetAllocator());
}

void place_child(Layer &child, const Frame &parent, float textScale)
{
    const auto place = [&](const Frame &frame) {
        const auto origin = parent.at(frame.origin.x, frame.origin.y);
        const auto x = parent.at(frame.origin.x + frame.x.x, frame.origin.y + frame.x.y);
        const auto y = parent.at(frame.origin.x + frame.y.x, frame.origin.y + frame.y.y);
        return Frame{origin, minus(x, origin), minus(y, origin)};
    };
    child.frame = place(child.frame);
    if (child.clipFrame)
        child.clipFrame = place(*child.clipFrame);
    child.textHeight *= textScale;
    for (auto &layer : child.children)
        place_child(layer, parent, textScale);
}

class PreviewTree
{
    std::unique_ptr<RuiLiveEval> ownEvaluator;
    SpriteCatalog catalog;
    std::string python;
    struct StillFrame
    {
        J report, frame;
        std::string error;  // why there is no frame
        bool shows = false; // evaluated, and the RUI does not hide itself
    };
    std::map<std::string, StillFrame> stills; // by project state
    std::set<fs::path> active;
    unsigned jobBudget = 16384;

    // The RUI's callback run for the instant that shows the most, with preview values for the inputs only a script
    // sets. Live plays the same instance, so both show the same picture.
    const StillFrame &still_frame(const V &manifest, const fs::path &path, const PreviewInputs &inputs)
    {
        J values(rapidjson::kObjectType);
        auto &alloc = values.GetAllocator();
        const auto set = [&](const std::string &key, V value) {
            values.RemoveMember(key.c_str());
            values.AddMember(V(key.c_str(), alloc), std::move(value), alloc);
        };
        for (const auto *key : {"preview_arguments", "default_edits", "image_defaults"})
            if (const auto *edits = field(manifest, key); edits && edits->IsObject())
                for (auto item = edits->MemberBegin(); item != edits->MemberEnd(); ++item)
                    set(item->name.GetString(), V(item->value, alloc));
        const auto number = [&](const SampleNumber &sample) {
            return std::visit(
                [&](const auto &typed) {
                    if constexpr (std::is_same_v<std::decay_t<decltype(typed)>, std::vector<float>>)
                    {
                        V list(rapidjson::kArrayType);
                        for (const auto channel : typed)
                            list.PushBack(channel, alloc);
                        return list;
                    }
                    else
                        return V(typed);
                },
                sample);
        };
        for (const auto &[offset, sample] : inputs.sampleNumbers)
            set(std::to_string(offset), number(sample));
        const auto *bindings = field(manifest, "preview_bindings");
        if (const auto *samples = bindings ? field(*bindings, "numeric_samples") : nullptr;
            samples && samples->IsObject() && inputs.linkCounters)
            for (auto item = samples->MemberBegin(); item != samples->MemberEnd(); ++item)
                if (const auto count = inputs.counterSamples.find(str(item->value, "role"));
                    count != inputs.counterSamples.end())
                    set(item->name.GetString(), V(count->second));
        for (const auto &[offset, value] : inputs.arguments)
            set(std::to_string(offset), std::holds_alternative<int>(value)
                                            ? V(std::get<int>(value))
                                            : V(std::get<std::string>(value).c_str(), alloc));
        const double created = 10.; // any positive game time; times before it stay valid
        set("@created", V(created));
        set("@still", V(true));
        const auto arguments = json(values);
        const auto key = path_text(path, false) + '\n' +
                         std::to_string(fs::last_write_time(path).time_since_epoch().count()) + '\n' + arguments;
        const auto [entry, added] = stills.try_emplace(key);
        auto &still = entry->second;
        if (!added)
            return still;
        const Playback line; // the timeline Live opens with
        std::vector<double> times;
        for (long long frame = 0; frame <= std::llround(line.length * line.rate); ++frame)
            times.push_back(created + double(frame) / line.rate);
        auto &evaluator = ownEvaluator ? *ownEvaluator : rui_live_eval();
        // One slot per tree: a newer request for a slot drops the one still running.
        const auto slot = "still-" + std::to_string(reinterpret_cast<std::uintptr_t>(this));
        const int request =
            evaluator.request(python, slot, path_text(path, false), arguments, times, 0, 1. / line.rate);
        for (RuiLiveReply reply; evaluator.take(request, reply, true); reply = {})
        {
            if (reply.hasReport)
                still.report.CopyFrom(reply.report, still.report.GetAllocator());
            for (const auto &frame : reply.frames)
                still.frame.CopyFrom(frame.second, still.frame.GetAllocator());
            if (!reply.error.empty())
                still.error = reply.error;
            if (reply.done || !reply.error.empty())
                break;
        }
        evaluator.forget(request);
        still.shows = still.frame.IsObject() && still.report.IsObject() && flag(still.frame, "evaluated") &&
                      !flag(still.frame, "hidden");
        return still;
    }

  public:
    // `evaluator`: 1 for this tree alone, for RUIs that are read side by side. The shared one answers 1 at a time.
    PreviewTree(PackageSnapshot packages, ID3D11Device *gpu, const std::string &interpreter,
                std::unique_ptr<RuiLiveEval> evaluator = {})
        : ownEvaluator(std::move(evaluator)), catalog(std::move(packages), gpu), python(interpreter)
    {
    }

    void begin_preview()
    {
        jobBudget = 16384;
        catalog.begin_preview();
    }

    Preview make(J &manifest, const fs::path &path, const std::vector<const Package *> &inherited,
                 const PreviewInputs &inputs)
    {
        const auto key = path_utf8(lower(path_text(fs::canonical(path), false)));
        if (active.size() >= 16 || !active.insert(key).second)
            throw Error("The widgets inside this RUI are nested too deep or contain each other.");
        struct ActivePath
        {
            std::set<fs::path> &paths;
            const fs::path &key;
            ~ActivePath() { paths.erase(key); }
        } guard{active, key};
        if (!is_native_rui_project(manifest))
            throw Error("This is not a decompiled RUI. Choose the control.json of its project folder.");
        auto layout = load(manifest, path_text(path, false));
        J live;
        auto stateFile = inputs.liveStateFile;
        auto state = inputs.liveState;
        std::string error;
        try
        {
            if (state.empty())
            {
                if (stateFile.empty() && !inputs.ignoreDeclaredState)
                {
                    const auto declared = str(manifest, "preview_state");
                    if (!declared.empty())
                        stateFile = relative_resource(path, declared);
                }
                if (!stateFile.empty())
                {
                    state = read(stateFile);
                }
            }
            if (!state.empty())
            {
                live.Parse(state.c_str());
                if (!matching_live_state(live, manifest))
                    throw Error("The values from the game belong to another RUI.");
            }
        }
        catch (const std::exception &cause)
        {
            error = cause.what();
            state.clear();
            stateFile.clear();
        }
        const V *captured = state.empty() ? nullptr : &live;
        if (captured)
            add_preview_scalars(layout, field(*captured, "scalars"));
        if (const auto *targets = captured ? field(*captured, "render_targets") : nullptr;
            targets && targets->IsObject())
            for (auto item = targets->MemberBegin(); item != targets->MemberEnd(); ++item)
            {
                unsigned offset = 0;
                const auto *key = item->name.GetString();
                const auto *end = key + item->name.GetStringLength();
                const auto parsed = std::from_chars(key, end, offset);
                if (parsed.ec == std::errc{} && parsed.ptr == end && offset < layout.instanceSize &&
                    item->value.IsUint())
                    layout.runtimeTargets.emplace(offset, item->value.GetUint());
            }
        if (layout.jobs.size() > jobBudget)
            throw Error("Nested RUI preview job limit exceeded");
        jobBudget -= static_cast<unsigned>(layout.jobs.size());
        try
        {
            infer_bindings(manifest, path, python, inputs, captured);
        }
        catch (const std::exception &cause)
        {
            if (captured)
                throw;
            if (error.empty())
                error = cause.what();
        }
        const StillFrame *still = nullptr;
        if (!captured && !inputs.simulated && !python.empty())
        {
            try
            {
                still = &still_frame(manifest, path, inputs);
            }
            catch (const std::exception &cause)
            {
                if (error.empty())
                    error = cause.what();
            }
        }
        const bool evaluated = still && still->shows && inputs.dummyNumbers;
        if (evaluated)
        {
            rui_live_merge_frame(manifest, still->report);
            rui_live_merge_frame(manifest, still->frame);
        }
        else if (still && still->report.IsObject())
            rui_live_note_scene(manifest, still->report); // where the game draws it holds whatever its values are
        std::map<unsigned, std::string> stillText;
        if (still && still->frame.IsObject())
            stillText = indexed_strings(field(still->frame, "text"), layout.instanceSize);
        const auto *previewBindings = field(manifest, "preview_bindings");
        if (layout.width == 1.f && layout.height == 1.f)
        {
            const auto *viewport = previewBindings ? field(*previewBindings, "menu_viewport") : nullptr;
            if (viewport && viewport->IsArray() && viewport->Size() == 2 && (*viewport)[0u].IsNumber() &&
                (*viewport)[1u].IsNumber())
            {
                const auto width = (*viewport)[0u].GetFloat();
                const auto height = (*viewport)[1u].GetFloat();
                constexpr auto maxTarget = static_cast<float>(D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION);
                if (width > 1.f && height > 1.f && width <= maxTarget && height <= maxTarget)
                {
                    layout.width = width;
                    layout.height = height;
                }
            }
        }
        auto bindings = resources(manifest, layout.instanceSize);
        if (previewBindings)
        {
            add_preview_scalars(layout, field(*previewBindings, "scalars"));
            add_preview_words(layout, field(*previewBindings, "words"));
        }

        const auto packages = catalog.scope(manifest, path, inherited, inputs, error);
        auto targets = indexed_strings(field(manifest, "preview_targets"), layout.instanceSize);
        for (const auto &[offset, target] : inputs.targets)
            targets.insert_or_assign(offset, target);
        auto filePaths = inputs.sceneFiles;
        for (const auto &[offset, pathText] :
             indexed_strings(field(manifest, "preview_scene_files"), layout.instanceSize))
            filePaths.try_emplace(offset, relative_resource(path, pathText));
        std::map<unsigned, Sprite> sceneFiles;
        for (const auto &[offset, imagePath] : filePaths)
        {
            try
            {
                if (auto sprite = catalog.scene_file(imagePath))
                    sceneFiles.emplace(offset, std::move(*sprite));
            }
            catch (const std::exception &cause)
            {
                if (error.empty())
                    error = cause.what();
            }
        }
        std::optional<Sprite> capturedScene;
        unsigned gamePid = 0;
        bool sharedScene = false;
        if (captured)
        {
            if (const auto *pid = field(*captured, "pid"); pid && pid->IsUint())
            {
                gamePid = pid->GetUint();
                capturedScene = catalog.shared_scene(gamePid);
                sharedScene = capturedScene.has_value();
            }
            const auto image = str(*captured, "scene_file");
            if (!image.empty() && !capturedScene)
            {
                try
                {
                    capturedScene = catalog.scene_file(relative_resource(stateFile.empty() ? path : stateFile, image));
                }
                catch (const std::exception &cause)
                {
                    if (error.empty())
                        error = cause.what();
                }
            }
        }
        std::set<unsigned> faceIds;
        // Every font a text job can reach through its 4 style slots, not only slot 0.
        for (const auto &job : layout.jobs)
            faceIds.merge(job_font_indices(layout, job));
        const auto fonts = resolve_typefaces(manifest, captured, catalog, packages, faceIds);
        std::map<unsigned, Sprite> renderTargets;
        if (capturedScene)
            for (const auto slot : inputs.renderTargetCapture)
                renderTargets.emplace(slot, *capturedScene);
        for (const auto &[slot, imagePath] : inputs.renderTargetFiles)
        {
            try
            {
                if (auto sprite = catalog.scene_file(imagePath))
                    renderTargets.insert_or_assign(slot, std::move(*sprite));
            }
            catch (const std::exception &cause)
            {
                if (error.empty())
                    error = cause.what();
            }
        }
        if (!gamePid && (!inputs.nativeTargetCapture.empty() || inputs.requestWorldFrame))
            gamePid = running_local_capture();
        if (!gamePid && (!inputs.nativeTargetCapture.empty() || inputs.requestWorldFrame) && error.empty())
            error = "Live GPU capture requires the optional RUI capture plugin in your game. "
                    "You can load a local image instead.";
        std::map<unsigned, Sprite> nativePlanes;
        for (const auto &[slot, plane] : inputs.nativeTargetCapture)
        {
            if (auto sprite = catalog.shared_scene(gamePid, resource::rui_scene::target_channel(slot, plane)))
            {
                if (plane == 0)
                    renderTargets.insert_or_assign(slot, *sprite);
                nativePlanes.emplace(slot, std::move(*sprite));
            }
        }
        auto previewText = inputs.sampleText;
        const auto capturedText = captured ? indexed_strings(field(*captured, "render_text"), layout.instanceSize)
                                           : std::map<unsigned, std::string>{};
        for (const auto &[offset, text] : capturedText)
            previewText.try_emplace(offset, text);
        bool callbackTextSample = false;
        if (!captured && previewBindings)
        {
            for (auto &[offset, sample] : indexed_strings(field(*previewBindings, "sample_text"), layout.instanceSize))
                if (!evaluated || !stillText.contains(offset))
                    callbackTextSample |= previewText.try_emplace(offset, std::move(sample)).second;
        }
        // Text given here shows even at 0 opacity. An evaluated frame has its text and opacity in the bindings.
        if (!evaluated)
            for (const auto &[offset, text] : stillText)
                if (!text.empty())
                    previewText.try_emplace(offset, text);
        std::set<unsigned> dummyOffsets;
        if (inputs.dummyText && !captured)
        {
            for (const auto &job : layout.jobs)
            {
                if (job.type != 0 || !job_text(layout, bindings, job).empty())
                    continue;
                const auto offset = View{layout.renderJobs}.u16(job.offset + (layout.retail ? 8 : 10));
                if (evaluated && stillText.contains(offset))
                    continue; // the callback leaves it empty
                if (previewText.try_emplace(offset, "Sample Text").second)
                    dummyOffsets.insert(offset);
            }
        }
        auto preview = compose(manifest, layout, bindings, catalog, packages, targets, sceneFiles, capturedScene, fonts,
                               previewText, renderTargets, captured && inputs.sampleText.empty());
        preview.callbackTextSample = callbackTextSample;
        for (auto &layer : preview.layers)
        {
            if (layer.type == 0 && layer.input && dummyOffsets.contains(*layer.input))
            {
                layer.dummyText = true;
                layer.unresolvedInput = std::string("text that the game writes");
                ++preview.runtimeLayers;
            }
        }
        preview.dummyText = inputs.dummyText;
        preview.textOverrides = inputs.sampleText;
        if (const auto *additive = field(manifest, "preview_additive"); additive && additive->IsBool())
            preview.additiveBlend = additive->GetBool();
        preview.dummyNumbers = inputs.dummyNumbers;
        preview.samplePalette = !captured && previewBindings && flag(*previewBindings, "sample_palette");
        preview.linkCounters = inputs.linkCounters;
        const auto *samples = !captured && previewBindings ? field(*previewBindings, "numeric_samples") : nullptr;
        if (samples && samples->IsObject())
        {
            for (auto item = samples->MemberBegin(); item != samples->MemberEnd(); ++item)
            {
                const auto *value = field(item->value, "value");
                // Show what the picture was made with.
                if (const auto *used = evaluated ? field(still->report, "preview_values") : nullptr;
                    used && !inputs.sampleNumbers.contains(unsigned(std::strtoul(item->name.GetString(), nullptr, 10))))
                    if (const auto *row = field(*used, item->name.GetString()))
                        value = field(*row, "value");
                if (!value)
                    continue;
                const std::string_view key{item->name.GetString(), item->name.GetStringLength()};
                unsigned offset = 0;
                const auto parsed = std::from_chars(key.data(), key.data() + key.size(), offset);
                if (parsed.ec != std::errc{} || parsed.ptr != key.data() + key.size() || offset >= layout.instanceSize)
                    continue;
                SampleNumber sample;
                if (value->IsBool())
                    sample = int(value->GetBool());
                else if (value->IsInt())
                    sample = value->GetInt();
                else if (value->IsNumber())
                    sample = value->GetFloat();
                else if (value->IsArray() && (value->Size() == 3 || value->Size() == 4))
                {
                    std::vector<float> channels;
                    for (const auto &channel : value->GetArray())
                    {
                        if (channel.IsNumber() && std::isfinite(channel.GetFloat()))
                            channels.push_back(channel.GetFloat());
                    }
                    if (channels.size() != value->Size())
                        continue;
                    sample = std::move(channels);
                }
                else
                    continue;
                preview.numericSamples.emplace(
                    offset, NumericSample{str(item->value, "kind"), str(item->value, "role"), std::move(sample),
                                          still && still->report.IsObject() && field(still->report, "argument_names")
                                              ? str(*field(still->report, "argument_names"), item->name.GetString())
                                              : std::string()});
            }
        }
        if (evaluated)
            if (const auto *names = field(still->report, "argument_names"),
                *rows = field(manifest, "argument_descriptors");
                names && rows && rows->IsArray())
            {
                const auto *used = field(still->report, "preview_values");
                const auto *declared = field(manifest, "preview_arguments"), *live = field(still->frame, "scalars");
                for (const auto &row : rows->GetArray())
                {
                    const auto type = str(row, "type");
                    const auto *offset = field(row, "offset");
                    if (!offset || !offset->IsUint() || (type != "Float" && type != "Int" && type != "Bool"))
                        continue;
                    const auto key = std::to_string(offset->GetUint());
                    const auto name = str(*names, key.c_str());
                    const auto *value = field(row, "default");
                    if (const auto *set = used ? field(*used, key.c_str()) : nullptr)
                    {
                        if (str(*set, "source").empty())
                            continue; // tried by the evaluator, not stated by the game
                        value = field(*set, "value");
                    }
                    const auto prefer = [&](const V *values, const std::string &by) {
                        if (const auto *set = values ? field(*values, by.c_str()) : nullptr)
                            value = set;
                    };
                    prefer(declared, key);
                    prefer(declared, name);
                    prefer(live, key); // the callback works on its own arguments
                    if (name.empty() || !value)
                        continue;
                    if (value->IsBool())
                        preview.namedNumbers.emplace_back(name, int(value->GetBool()));
                    else if (type != "Float" && value->IsInt())
                        preview.namedNumbers.emplace_back(name, value->GetInt());
                    else if (value->IsNumber())
                        preview.namedNumbers.emplace_back(name, value->GetFloat());
                }
            }
        preview.nativePlanes = std::move(nativePlanes);
        preview.requestedTargets = inputs.nativeTargetCapture;
        preview.requestedWorldFrame = inputs.requestWorldFrame;
        if (inputs.requestWorldFrame)
        {
            preview.nativeWorldFrame = catalog.shared_scene(gamePid, resource::rui_scene::world_channel);
            if (preview.nativeWorldFrame)
                preview.nativeWorldState = catalog.shared_world_state(gamePid);
        }
        if (!captured && inputs.arguments.empty() && !manifest.HasMember("preview_arguments"))
        {
            if (!bindings.images.empty() && !preview.imageCount && !preview.textCount)
            {
                const auto job = std::find_if(preview.layers.begin(), preview.layers.end(), [](const Layer &layer) {
                    return layer.type == 1 && !layer.ready && !layer.sceneTexture;
                });
                if (job != preview.layers.end())
                {
                    if (auto artwork = catalog.item_artwork(packages, str(manifest, "name")))
                    {
                        job->sprite = std::move(artwork);
                        // ItemFlavor supplies the complete badge image. The
                        // standalone background's tint is for its own texture.
                        job->color.reset();
                        job->ready = true;
                        ++preview.imageCount;
                        --preview.runtimeLayers;
                    }
                }
            }
            if (!evaluated)
                reveal_unbound_opacity(preview, layout);
        }
        if (captured)
        {
            preview.liveState = std::move(state);
            preview.liveStateFile = std::move(stateFile);
            preview.liveNotice = sharedScene ? "Using captured game arguments and the shared GPU scene."
                                             : "Using captured game arguments.";
        }
        preview.resourceError = std::move(error);
        if (still)
            preview.evaluationError = still->error;
        std::map<unsigned, fs::path> children;
        for (const auto &[offset, child] : indexed_strings(field(manifest, "preview_children"), layout.instanceSize))
            children.emplace(offset, relative_resource(path, child));
        for (const auto &[offset, child] : inputs.children)
            children.insert_or_assign(offset, child);
        const auto capturedChildren = captured
                                          ? indexed_strings(field(*captured, "nested_widgets"), layout.instanceSize)
                                          : std::map<unsigned, std::string>{};
        for (auto &layer : preview.layers)
        {
            if (layer.type != 5 || !layer.input)
                continue;
            if (const auto name = capturedChildren.find(*layer.input); name != capturedChildren.end())
            {
                layer.unresolvedInput += " (" + name->second + ")";
                if (!children.contains(*layer.input) && !python.empty())
                {
                    // Loaded packages first, then the installed ones (empty while their index loads; the
                    // preview reloads through pendingDirectories).
                    for (const auto [package, asset] = catalog.find_widget(packages, name->second); package && asset;)
                    {
                        const auto folder = rui_decompile_folder();
                        std::string report;
                        const auto code =
                            process({"rui", "decompile", path_text(package->path, false), "--asset", hex64(asset->guid),
                                     "--output", path_text(folder, false), "--stage-cache", "off"},
                                    python, &report, nullptr);
                        if (code == 0 && fs::is_regular_file(folder / "control.json"))
                            children.emplace(*layer.input, folder / "control.json");
                        break;
                    }
                }
            }
            const auto child = children.find(*layer.input);
            if (child == children.end())
                continue;
            try
            {
                std::error_code fileError;
                if (!fs::is_regular_file(child->second, fileError) || fileError)
                    throw Error("The widget inside this one could not be decompiled.");
                J childManifest;
                childManifest.Parse(read(child->second).c_str());
                PreviewInputs nestedInputs;
                nestedInputs.dummyText = inputs.dummyText;
                auto nested = make(childManifest, child->second, packages, nestedInputs);
                // A zero-height nested layout has no text space to rescale; keep authored text heights.
                const float textScale =
                    nested.height > 0.f ? length(layer.frame.y) * preview.height / nested.height : 1.f;
                for (auto &content : nested.layers)
                    place_child(content, layer.frame, textScale);
                // What callbacks read about this child: its authored size, and the extent of its
                // job frames on this canvas.
                preview.measuredNested[layout.jobs[layer.index].offset] = {nested.width, nested.height, nested.width,
                                                                           nested.height};
                ImVec2 low{FLT_MAX, FLT_MAX}, high{-FLT_MAX, -FLT_MAX};
                bool placed = false;
                for (const auto &content : nested.layers)
                {
                    if (content.missingGeometry)
                        continue;
                    placed = true;
                    const auto &box = content.frame;
                    low.x = std::min(low.x, box.origin.x + std::min(box.x.x, 0.f) + std::min(box.y.x, 0.f));
                    low.y = std::min(low.y, box.origin.y + std::min(box.x.y, 0.f) + std::min(box.y.y, 0.f));
                    high.x = std::max(high.x, box.origin.x + std::max(box.x.x, 0.f) + std::max(box.y.x, 0.f));
                    high.y = std::max(high.y, box.origin.y + std::max(box.x.y, 0.f) + std::max(box.y.y, 0.f));
                }
                if (placed && preview.width > 0.f && preview.height > 0.f)
                {
                    const float across = (high.x - low.x) * (1920.f / preview.width);
                    const float down = (high.y - low.y) * (1080.f / preview.height);
                    preview.renderedNested[*layer.input] = {across, down, across, down};
                }
                layer.children = std::move(nested.layers);
                layer.ready = true;
                --preview.runtimeLayers;
                preview.runtimeLayers += nested.runtimeLayers;
                preview.jobCount += nested.jobCount;
                preview.missingGeometry += nested.missingGeometry;
                preview.imageCount += nested.imageCount;
                preview.textCount += nested.textCount;
                preview.nativeFontJobs += nested.nativeFontJobs;
                preview.maskCount += nested.maskCount;
                preview.targetCount += nested.targetCount;
                preview.nestedCount += nested.nestedCount + 1;
                if (preview.resourceError.empty())
                    preview.resourceError = std::move(nested.resourceError);
            }
            catch (const std::exception &cause)
            {
                if (preview.resourceError.empty())
                    preview.resourceError = "Nested input " + std::to_string(*layer.input) + ": " + cause.what();
            }
        }
        preview.pendingDirectories = catalog.pending_directories();
        return preview;
    }

    // Images the engine draws as its "missing" image, named for the preview status.
    std::vector<std::string> missing_resources() const { return catalog.missing_resources(); }
};

} // namespace native_rui_preview

NativeRuiPreview load_native_rui_preview(J &project, const std::string &path, ID3D11Device *device,
                                         native_rui_preview::PackageSnapshot packages, const RuiPreviewInputs &inputs,
                                         const std::string &python,
                                         std::shared_ptr<native_rui_preview::PreviewTree> tree = {},
                                         std::shared_ptr<native_rui_preview::CompositePipeline> pipeline = {})
{
    try
    {
        if (!tree)
            tree = std::make_shared<native_rui_preview::PreviewTree>(std::move(packages), device, python);
        tree->begin_preview();
        auto preview = tree->make(project, path_utf8(path), {}, inputs);
        // A callback that called the hide service this frame draws nothing (PLAN.md 4.2).
        if (const auto *live = native_rui_preview::field(project, "preview_bindings"))
            if (const auto *hidden = native_rui_preview::field(*live, "hidden");
                hidden && hidden->IsBool() && hidden->GetBool())
                preview.layers.clear();
        for (const auto &missing : tree->missing_resources())
        {
            if (!preview.resourceError.empty())
                preview.resourceError += "\n";
            preview.resourceError += missing;
        }
        const auto needsPipeline = [](const auto &self, const auto &layers) -> bool {
            return std::any_of(layers.begin(), layers.end(), [&](const auto &layer) {
                return layer.typeface || layer.sprite || self(self, layer.children);
            });
        };
        if (needsPipeline(needsPipeline, preview.layers))
        {
            try
            {
                preview.pipeline =
                    pipeline ? std::move(pipeline) : std::make_shared<native_rui_preview::CompositePipeline>(device);
            }
            catch (const std::exception &cause)
            {
                preview.resourceError = cause.what();
            }
        }
        return preview;
    }
    catch (const std::exception &error)
    {
        NativeRuiPreview preview;
        preview.error = error.what();
        return preview;
    }
}

/* Loads the preview of one evaluated frame. The frame holds the values a script gave the RUI, so the preview values
   that a RUI without a frame gets must not be evaluated over them. */
NativeRuiPreview load_played_rui_preview(J &project, const V &frame, const std::string &path, ID3D11Device *device,
                                         native_rui_preview::PackageSnapshot packages, RuiPreviewInputs inputs,
                                         const std::string &python,
                                         std::shared_ptr<native_rui_preview::PreviewTree> tree = {},
                                         std::shared_ptr<native_rui_preview::CompositePipeline> pipeline = {})
{
    rui_live_merge_frame(project, frame);
    inputs.simulated = true;
    inputs.dummyText = false; // text the game leaves empty stays empty
    return load_native_rui_preview(project, path, device, std::move(packages), inputs, python, std::move(tree),
                                   std::move(pipeline));
}

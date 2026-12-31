String savedName;
static String serializeChain(const std::vector<Path> &paths)
{
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> w(buffer);
    w.StartArray();
    for (auto &row : paths)
    {
        w.StartArray();
        w.String(row.name.c_str());
        w.Double(row.gain);
        for (auto &fx : row.fx)
        {
            w.StartArray();
            w.String(fx.name.c_str());
            w.Bool(fx.bypass);
            w.Bool(fx.side);
            w.Bool(fx.negative);
            w.String(fx.impulse.c_str());
            for (auto &p : fx.params)
                w.Double(p.value);
            for (auto &b : fx.curve().bands)
            {
                w.StartArray();
                w.Int(b.type);
                w.Double(b.hz);
                w.Double(b.gain);
                w.Double(b.q);
                w.Double(b.width);
                w.EndArray();
            }
            w.EndArray();
        }
        w.EndArray();
    }
    w.EndArray();
    return buffer.GetString();
}
void copyChain()
{
    ImGui::SetClipboardText(serializeChain(channel().paths).c_str());
    message = "Effect chain copied";
}
std::vector<Path> parseChain(const char *text) const
{
    J doc;
    doc.Parse(text);
    if (!doc.IsArray() || doc.Empty() || doc.Size() > 8)
        return {};
    std::vector<Path> paths;
    auto number = [](auto &v, float lo, float hi) {
        if (!v.IsNumber() || v.GetDouble() < lo || v.GetDouble() > hi)
            throw Error("Invalid preset value");
        return v.GetFloat();
    };
    try
    {
        for (auto &row : doc.GetArray())
        {
            if (!row.IsArray() || row.Size() < 2 || row.Size() > 10 || !row[0].IsString())
                return {};
            Path item{row[0].GetString(), number(row[1], gainFloorDb, gainCeilDb)};
            for (unsigned j = 2; j < row.Size(); j++)
            {
                auto &v = row[j];
                if (!v.IsArray() || v.Size() < 6 || !v[0].IsString() || !v[1].IsBool() || !v[2].IsBool() ||
                    !v[3].IsBool() || !v[4].IsString())
                    return {};
                auto match =
                    std::find_if(library.begin(), library.end(), [&](auto &fx) { return fx.name == v[0].GetString(); });
                if (match == library.end())
                    return {};
                Effect fx = *match;
                fx.bypass = v[1].GetBool();
                fx.side = v[2].GetBool();
                fx.negative = v[3].GetBool();
                fx.impulse = v[4].GetString();
                unsigned k = 5;
                if (v.Size() <= k + fx.params.size() || v.Size() > k + fx.params.size() + 12)
                    return {};
                for (auto &p : fx.params)
                    p.value = number(v[k++], p.lo, p.hi);
                fx.a.bands.clear();
                for (; k < v.Size(); k++)
                {
                    auto &b = v[k];
                    if (!b.IsArray() || b.Size() != 5)
                        return {};
                    fx.a.bands.push_back({number(b[1], 20, 24000), number(b[2], gainFloorDb, gainCeilDb),
                                          number(b[3], .01f, 1), number(b[4], 1, 24000), int(number(b[0], 0, 3))});
                }
                fx.b = fx.a;
                item.fx.push_back(std::move(fx));
            }
            paths.push_back(std::move(item));
        }
    }
    catch (const Error &)
    {
        return {};
    }
    return paths;
}
void pasteChain()
{
    auto text = ImGui::GetClipboardText();
    if (!text)
        return;
    auto paths = parseChain(text);
    if (paths.empty())
    {
        message = "The clipboard holds no effect chain. Copy one with Export JSON first.";
        return;
    }
    auto &c = channel();
    c.paths = std::move(paths);
    c.slot = c.lane = 0;
    message = "Effect chain pasted";
}

// Interactive tutorials (app/tutorials/tut_reaudition_mix.cpp): reports real mixing state and shows views or makes
// in-memory example edits on request. Nothing here writes a file, and edits need the tutorial example to be open.
void tutorialMix()
{
    namespace tut = rsr::ui::tutorial;
    if (!tut::g_live)
        return;
    const bool example =
        !projectFile.empty() && !clips.empty() && !buses.empty() && tut::in_workspace(fs::u8path(projectFile));
    auto findFx = [&](int id) -> Effect * {
        auto &c = channel();
        for (int k = 0; k < int(c.paths.size()); ++k)
            for (int i = 0; i < int(c.paths[k].fx.size()); ++i)
                if (c.paths[k].fx[i].name == library[id].name)
                {
                    c.lane = k;
                    c.slot = i;
                    return &c.paths[k].fx[i];
                }
        return nullptr;
    };
    if (const char *arg = RSR_TUT_REQUEST("reaudition.mix.show"))
    {
        const std::string_view view = arg;
        tut::on_exit([this, mix = mix, tab = tab, left = left, lanes = lanes, sheet = sheet, sheetTools = sheetTools,
                      curves = curves, presetTools = presetTools, studioConsole = studioConsole,
                      eventEditor = eventEditor, matrix = matrix, shelf = shelf, consoleOnly = consoleOnly,
                      mixTree = mixTree, studioDetails = studioDetails, inspector = inspector, measured = measured,
                      cascade = cascade, post = post, transitions = transitions, search = search] {
            this->mix = mix;
            this->tab = tab;
            this->left = left;
            this->lanes = lanes;
            this->sheet = sheet;
            this->sheetTools = sheetTools;
            this->curves = curves;
            this->presetTools = presetTools;
            this->studioConsole = studioConsole;
            this->eventEditor = eventEditor;
            this->matrix = matrix;
            this->shelf = shelf;
            this->consoleOnly = consoleOnly;
            this->mixTree = mixTree;
            this->studioDetails = studioDetails;
            this->inspector = inspector;
            this->measured = measured;
            this->cascade = cascade;
            this->post = post;
            this->transitions = transitions;
            this->search = search;
        });
        commands = sheet = sheetTools = curves = presetTools = lanes = false;
        drawer = Drawer::Closed;
        mix = view == "mixer";
        if (mix)
            shelf = consoleOnly = false;
        else if (view.starts_with("studio"))
        {
            tab = 1;
            studioConsole = view == "studio_mixer";
        }
        else if (view == "flow" || view == "matrix")
        {
            tab = 2;
            studioConsole = studioDetails = true;
            transitions = false;
            matrix = view == "matrix";
        }
        else
        {
            tab = 3;
            sheet = view.starts_with("library");
            sheetTools = view == "library_search";
            if (view == "library")
                search.clear();
            lanes = view == "lanes";
            curves = view == "curves";
            if (example && view.starts_with("eq"))
            {
                findFx(fxEq);
                if (view == "eq_inspector")
                    studioDetails = true;
            }
            if (example && view == "rack_full" && channel().current().fx.empty())
                for (int k = 0; k < int(channel().paths.size()); ++k)
                    if (!channel().paths[k].fx.empty())
                    {
                        channel().lane = k;
                        channel().slot = 0;
                        break;
                    }
            // The wide EQ page has no RTPC button; the preset row brings the standard rack tools back.
            presetTools = view == "presets" || (example && view == "rack_tools" && eqSelected());
        }
    }
    if (const char *arg = RSR_TUT_REQUEST("reaudition.mix.apply"); arg && example)
    {
        const std::string_view change = arg;
        tut::on_exit([this, file = projectFile, buses = buses, channels = channels, mappings = mappings,
                      presets = presets, favourites = favourites, presetName = presetName, savedName = savedName,
                      actions = actions, actionIndex = actionIndex, parameter = parameter, target = target,
                      live = live] {
            if (projectFile != file)
                return;
            this->buses = buses;
            this->channels = channels;
            this->mappings = mappings;
            this->presets = presets;
            this->favourites = favourites;
            this->presetName = presetName;
            this->savedName = savedName;
            this->actions = actions;
            this->actionIndex = actionIndex;
            this->parameter = parameter;
            this->target = target;
            this->live = live;
        });
        auto &c = channel();
        auto curve = [&]() -> Mapping & {
            if (parameter.empty())
                parameter = "Distance";
            return mappings[levels()[busIndex].first + "/" + parameter + "/" + target];
        };
        auto editBand = [&](auto edit) {
            if (auto fx = findFx(fxEq))
            {
                auto &bands = fx->curve().bands;
                band = std::clamp(band, 0, int(bands.size()) - 1);
                edit(bands);
            }
        };
        const std::pair<const char *, int> adds[] = {
            {"add_compress", fxCompress}, {"add_delay", fxDelay}, {"add_eq", fxEq}};
        for (auto [name, id] : adds)
            if (change == name)
            {
                if (findFx(id))
                    mixOpen();
                else
                    addEffect(id);
            }
        if (change == "play" && (!running || paused))
            running ? pausePlayback() : play();
        else if (change == "mute" || change == "unmute")
        {
            c.mute = change == "mute";
            sendMix();
        }
        else if (change == "lower_threshold")
        {
            if (auto fx = findFx(fxCompress))
                fx->params[0].value = std::max(fx->params[0].lo, library[fxCompress].params[0].value - 10);
        }
        else if (change == "bypass_delay")
        {
            if (auto fx = findFx(fxDelay))
                fx->bypass = true;
        }
        else if (change == "compress_last")
        {
            if (findFx(fxCompress))
            {
                auto &row = c.current().fx;
                std::rotate(row.begin() + c.slot, row.begin() + c.slot + 1, row.end());
                c.slot = int(row.size()) - 1;
            }
        }
        else if (change == "add_path" && c.paths.size() < 8)
        {
            c.lane = int(c.paths.size());
            c.paths.push_back({"Path " + std::to_string(c.lane + 1)});
            c.slot = 0;
        }
        else if (change == "move_band")
            editBand([&](auto &bands) {
                bands[band].hz = std::min(bands[band].hz * 2, 24000.f);
                bands[band].gain = 6;
            });
        else if (change == "change_q")
            editBand([&](auto &bands) { bands[band].q = Band{}.q / 2; });
        else if (change == "set_highpass")
            editBand([&](auto &bands) {
                bands[band].type = 1;
                bands[band].hz = library[fxHighpass].params[0].value;
            });
        else if (change == "add_band")
            editBand([&](auto &bands) {
                if (bands.size() < 12)
                    bands.push_back({});
                band = int(bands.size()) - 1;
            });
        else if (change == "measure")
            measured = post = true;
        else if (change == "clear_filter")
            search.clear();
        else if (change == "store_preset")
        {
            if (presetName.empty())
                presetName = "Tutorial tone";
            presets[savedName = presetName] = c.paths;
        }
        else if (change == "reset_chain")
        {
            c.paths = {{}};
            c.slot = c.lane = 0;
        }
        else if (change == "restore_preset")
        {
            if (auto it = presets.find(presetName); it != presets.end())
            {
                savedName = it->first;
                c.paths = it->second;
                c.slot = c.lane = 0;
            }
        }
        else if (change == "select_sound")
            selectFlow(FlowPart::Target, 0, clips[clip].name);
        else if (change == "add_action")
        {
            auto &list = eventActions();
            selectFlow(FlowPart::Action);
            actionIndex = int(list.size());
            list.push_back({"Play", clips[clip].name});
        }
        else if (change == "bend_curve")
            curve().points[4] = .2f;
        else if (change == "smooth_curve")
            curve().shape = 1;
        else if (change == "move_live")
            live = .5f;
    }
    auto anyBand = [&](auto test) {
        if (example)
            for (auto &path : channel().paths)
                for (auto &fx : path.fx)
                    if (fx.name == library[fxEq].name)
                        for (auto &b : fx.curve().bands)
                            if (test(b))
                                return true;
        return false;
    };
    auto anyFx = [&](int id, auto test) {
        if (example)
            for (auto &path : channel().paths)
                for (auto &fx : path.fx)
                    if ((id < 0 || fx.name == library[id].name) && test(fx))
                        return true;
        return false;
    };
    auto anyCurve = [&](auto test) {
        return std::any_of(mappings.begin(), mappings.end(), [&](auto &row) { return test(row.second); });
    };
    auto anyMuted = [&] {
        return std::any_of(channels.begin(), channels.end(), [](auto &row) { return row.second.mute; });
    };
    auto compressAfterDelay = [&] {
        for (auto &path : channel().paths)
        {
            bool delay = false;
            for (auto &fx : path.fx)
            {
                if (delay && fx.name == library[fxCompress].name)
                    return true;
                delay = delay || fx.name == library[fxDelay].name;
            }
        }
        return false;
    };
    auto always = [](auto &) { return true; };
    RSR_TUT_STATE("reaudition.mix.example_open", example);
    RSR_TUT_STATE("reaudition.mix.mixer_open", mix);
    RSR_TUT_STATE("reaudition.mix.playing", running && !paused);
    RSR_TUT_STATE("reaudition.mix.master_lower", std::any_of(buses.begin(), buses.end(), [](auto &row) {
                      return row.first.empty() && row.second <= -1;
                  }));
    RSR_TUT_STATE("reaudition.mix.muted", anyMuted());
    RSR_TUT_STATE("reaudition.mix.unmuted", !anyMuted());
    RSR_TUT_STATE("reaudition.mix.dsp_open", !mix && tab == 3);
    RSR_TUT_STATE("reaudition.mix.library_open", !mix && tab == 3 && sheet);
    RSR_TUT_STATE("reaudition.mix.library_closed", !sheet);
    RSR_TUT_STATE("reaudition.mix.lanes_open", !mix && tab == 3 && lanes);
    RSR_TUT_STATE("reaudition.mix.curves_open", !mix && tab == 3 && curves);
    RSR_TUT_STATE("reaudition.mix.mixer_view", !mix && studioConsole);
    RSR_TUT_STATE("reaudition.mix.flow_open", studioConsole && flowPage());
    RSR_TUT_STATE("reaudition.mix.matrix_open", flowPage() && matrix);
    RSR_TUT_STATE("reaudition.mix.has_effect", anyFx(-1, always));
    RSR_TUT_STATE("reaudition.mix.chain_empty", example && !anyFx(-1, always));
    RSR_TUT_STATE("reaudition.mix.has_compress", anyFx(fxCompress, always));
    RSR_TUT_STATE("reaudition.mix.has_delay", anyFx(fxDelay, always));
    RSR_TUT_STATE("reaudition.mix.has_eq", anyFx(fxEq, always));
    RSR_TUT_STATE("reaudition.mix.threshold_lower", anyFx(fxCompress, [&](auto &fx) {
                      return fx.params[0].value < library[fxCompress].params[0].value;
                  }));
    RSR_TUT_STATE("reaudition.mix.delay_bypassed", anyFx(fxDelay, [](auto &fx) { return fx.bypass; }));
    RSR_TUT_STATE("reaudition.mix.compress_last", example && compressAfterDelay());
    RSR_TUT_STATE("reaudition.mix.two_paths", example && channel().paths.size() > 1);
    RSR_TUT_STATE("reaudition.mix.band_moved",
                  anyBand([](auto &b) { return b.hz != Band{}.hz || b.gain != Band{}.gain; }));
    RSR_TUT_STATE("reaudition.mix.q_changed", anyBand([](auto &b) { return b.q != Band{}.q; }));
    RSR_TUT_STATE("reaudition.mix.band_type_changed", anyBand([](auto &b) { return b.type != Band{}.type; }));
    RSR_TUT_STATE("reaudition.mix.two_bands",
                  anyFx(fxEq, [](auto &fx) { return fx.curve().bands.size() > 1; }));
    RSR_TUT_STATE("reaudition.mix.measured", measured);
    RSR_TUT_STATE("reaudition.mix.filter_used", !search.empty() && matches(library[fxDelay].name, search));
    RSR_TUT_STATE("reaudition.mix.filter_empty", search.empty());
    RSR_TUT_STATE("reaudition.mix.preset_named", !presetName.empty());
    RSR_TUT_STATE("reaudition.mix.preset_stored", !presetName.empty() && presets.contains(presetName));
    RSR_TUT_STATE("reaudition.mix.sound_node_selected",
                  flowSelection.event == selected && flowSelection.part == FlowPart::Target);
    RSR_TUT_STATE("reaudition.mix.two_actions", example && eventActions().size() > 1);
    RSR_TUT_STATE("reaudition.mix.parameter_named", !parameter.empty());
    RSR_TUT_STATE("reaudition.mix.curve_changed",
                  anyCurve([plain = Mapping{}](auto &m) { return !std::ranges::equal(m.points, plain.points); }));
    RSR_TUT_STATE("reaudition.mix.curve_smooth", anyCurve([](auto &m) { return m.shape == 1; }));
    RSR_TUT_STATE("reaudition.mix.live_changed", live != 0);
}

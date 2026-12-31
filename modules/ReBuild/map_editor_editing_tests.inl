    std::cerr << "[map-editor-self-test] canvas: typed transforms and multi-select" << std::endl;
    // Real key, text and mouse events through the production viewport. Included by the canvas test in map_editor.cpp.
    map::test_map_multi_select();
    {
        const auto need = [&](bool ok, const char *what) {
            if (!ok)
                throw std::runtime_error(std::string("Editing test failed: ") + what + " [" + state->status + "]");
        };
        const auto press = [&](ImGuiKey key, ImVec2 mouse) {
            io.AddKeyEvent(key, true);
            frame(false, mouse);
            frame(false, mouse);
            io.AddKeyEvent(key, false);
            frame(false, mouse);
        };
        // The map menu handles the document shortcuts; like in the app it is drawn in the main menu bar.
        const auto select_all_key = [&](ImVec2 mouse) {
            frame(false, mouse);
            io.AddKeyEvent(ImGuiMod_Ctrl, true);
            io.AddKeyEvent(ImGuiKey_LeftCtrl, true);
            io.AddKeyEvent(ImGuiKey_A, true);
            for (int f = 0; f < 3; ++f)
            {
                ImGui::NewFrame();
                if (ImGui::BeginMainMenuBar())
                {
                    draw_map_editor_menu();
                    ImGui::EndMainMenuBar();
                }
                ImGui::SetNextWindowPos({0, 0});
                ImGui::SetNextWindowSize(io.DisplaySize);
                ImGui::Begin("Production viewport input fixture", nullptr,
                             ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDecoration |
                                 ImGuiWindowFlags_NoMove);
                draw_map_editor(device.Get());
                ImGui::End();
                ImGui::Render();
            }
            io.AddKeyEvent(ImGuiKey_A, false);
            io.AddKeyEvent(ImGuiKey_LeftCtrl, false);
            io.AddKeyEvent(ImGuiMod_Ctrl, false);
            frame(false, mouse);
        };
        const auto type = [&](const char *text, ImVec2 mouse) {
            for (; *text; ++text)
            {
                // Like Windows: the key and its character arrive together, so a tool on the number row could react.
                const auto key = *text >= '0' && *text <= '9' ? ImGuiKey(ImGuiKey_0 + (*text - '0'))
                                 : *text == '-'               ? ImGuiKey_Minus
                                                              : ImGuiKey_Period;
                io.AddKeyEvent(key, true);
                io.AddInputCharacter(unsigned(*text));
                frame(false, mouse);
                io.AddKeyEvent(key, false);
                frame(false, mouse);
            }
        };
        const auto click = [&](ImVec2 mouse, ImGuiKey modifier = ImGuiKey_None) {
            frame(false, mouse);
            if (modifier != ImGuiKey_None)
                io.AddKeyEvent(modifier, true);
            frame(false, mouse);
            frame(true, mouse);
            frame(false, mouse);
            if (modifier != ImGuiKey_None)
                io.AddKeyEvent(modifier, false);
            frame(false, mouse);
        };
        const auto bounds = [&](ObjectId id) {
            for (const auto &o : state->geometry().object_bounds)
                if (o.id == id)
                    return o;
            throw std::runtime_error("Editing test failed: object has no bounds");
        };
        const auto near_to = [](Vec3 a, Vec3 b) { return length(a - b) < 1e-3; };
        const auto on_screen = [&](Vec3 p) {
            ImVec2 out{};
            if (!project(state->camera, p, state->viewport_origin, state->viewport_size, out))
                throw std::runtime_error("Editing test failed: point not in view");
            return out;
        };
        const auto undo = [&] {
            state->editor.undo();
            // Undo clears the selection.
            state->editor.select(cube, false);
            selection_changed(*state);
            changed(*state);
            frame(false, moved_center);
        };
        const ImVec2 at = moved_center;
        const auto was = bounds(cube);
        const Vec3 center = (was.minimum + was.maximum) * .5, half = (was.maximum - was.minimum) * .5;
        const auto start = state->editor.revision();
        const auto unchanged = [&](const char *what) {
            const auto now = bounds(cube);
            need(near_to(now.minimum, was.minimum) && near_to(now.maximum, was.maximum), what);
        };
        // Move: G, X, -12.5, Enter. Exact, although the grid is coarser. 1 undo step.
        press(ImGuiKey_G, at);
        need(state->edit_ops.modal == ModalOp::Move, "G did not start a move");
        press(ImGuiKey_X, at);
        type("-12.57", at);
        press(ImGuiKey_Backspace, at);
        need(state->edit_ops.typed == "-12.5", "typed text or Backspace");
        need(state->gizmo_mode == MapGizmoMode::Select && !state->face_mode, "a digit reached the tool keys");
        press(ImGuiKey_Enter, at);
        need(state->edit_ops.modal == ModalOp::None && state->editor.revision() == start + 1, "typed move not 1 edit");
        need(near_to(bounds(cube).minimum, was.minimum + Vec3{-12.5, 0, 0}), "typed move result");
        undo();
        unchanged("typed move undo");
        // Rotate: R, Z, 90, Enter. A cube turned by 90 degrees keeps its bounds, so the corners' own turn is checked
        // through its faces, and 30 degrees through the bounds.
        const auto first_point = [&] {
            for (const auto &b : state->editor.document().entities.front().brushes)
                if (b.id == cube)
                    return b.faces.front().points[0];
            throw std::runtime_error("Editing test failed: the cube is gone");
        };
        const Vec3 corner = first_point();
        press(ImGuiKey_R, at);
        press(ImGuiKey_Z, at);
        type("90", at);
        press(ImGuiKey_Enter, at);
        {
            const auto now = bounds(cube);
            const Vec3 arm = corner - center;
            need(near_to(first_point(), center + Vec3{-arm.y, arm.x, arm.z}), "typed 90 degree rotation of a corner");
            need(state->edit_ops.modal == ModalOp::None &&
                     near_to((now.maximum - now.minimum) * .5, {half.y, half.x, half.z}) &&
                     near_to((now.minimum + now.maximum) * .5, center),
                 "typed rotation result");
        }
        undo();
        unchanged("typed rotation undo");
        press(ImGuiKey_R, at);
        press(ImGuiKey_Z, at);
        type("30", at);
        press(ImGuiKey_Enter, at);
        {
            const auto now = bounds(cube);
            const double c = std::sqrt(3.) / 2, turned = half.x * c + half.y * .5;
            need(std::abs((now.maximum.x - now.minimum.x) * .5 - turned) < 1e-3, "typed 30 degree rotation result");
        }
        undo();
        unchanged("typed 30 degree rotation undo");
        // Esc leaves everything as it was, an unfinished number keeps the operation open.
        auto revision_before = state->editor.revision();
        press(ImGuiKey_R, at);
        press(ImGuiKey_X, at);
        type("-", at);
        press(ImGuiKey_Enter, at);
        need(state->edit_ops.modal == ModalOp::Rotate, "an unfinished number was accepted");
        type("45", at);
        press(ImGuiKey_Escape, at);
        need(state->edit_ops.modal == ModalOp::None && state->editor.revision() == revision_before &&
                 selected(*state, cube),
             "Esc did not cancel the typed rotation");
        unchanged("cancelled rotation");
        // A handle that was clicked waits for its value: scale on Y.
        press(ImGuiKey_S, at);
        need(state->gizmo_mode == MapGizmoMode::Scale, "scale tool");
        arm_handle(*state, ModalOp::Scale, 1);
        frame(false, at);
        need(state->edit_ops.armed.op == ModalOp::Scale, "a clicked handle does not wait");
        type("2.5", at);
        need(state->edit_ops.modal == ModalOp::Scale, "typing did not take over the handle");
        press(ImGuiKey_Enter, at);
        {
            const auto now = bounds(cube);
            need(near_to((now.maximum - now.minimum) * .5, {half.x, half.y * 2.5, half.z}), "typed scale result");
        }
        undo();
        unchanged("typed scale undo");
        // Uniform, and a value out of range is refused.
        frame(false, at);
        arm_handle(*state, ModalOp::Scale, -1);
        type("0", at);
        press(ImGuiKey_Enter, at);
        need(state->edit_ops.modal == ModalOp::Scale, "a scale of 0 was accepted");
        press(ImGuiKey_Backspace, at);
        type(".5", at);
        press(ImGuiKey_Enter, at);
        {
            const auto now = bounds(cube);
            need(near_to((now.maximum - now.minimum) * .5, half * .5), "typed uniform scale result");
        }
        undo();
        unchanged("typed uniform scale undo");
        press(ImGuiKey_W, at);
        need(state->gizmo_mode == MapGizmoMode::Select, "select tool");

        // 2 more boxes in a row behind the first, 1 aside, and 2 notes.
        const auto original = state->editor.document();
        const auto camera = state->camera;
        const Vec3 step{0, half.y * 2 + 40, 0};
        const auto box = [&](Vec3 offset) {
            return state->editor.add_box(was.minimum + offset, was.maximum + offset, "common/caulk");
        };
        const auto middle = box(step), last = box(step * 2), aside = box({-half.x * 2 - 120, 0, 0});
        std::vector<Annotation> notes(2);
        std::string error;
        for (std::size_t i = 0; i < notes.size(); ++i)
        {
            notes[i].id = i + 1;
            notes[i].text = "Note " + std::to_string(i + 1);
            notes[i].position = center + Vec3{0, 0, 300. + 60 * double(i)};
        }
        need(state->editor.set_annotations(notes, error), error.c_str());
        changed(*state);
        // Look down on all of it.
        const Vec3 aim = center + step;
        state->camera.custom = false;
        state->camera.pitch = -1.2;
        state->camera.eye = aim - state->camera.forward() * 900;
        const auto select_first = [&] {
            state->editor.select(cube, false);
            selection_changed(*state);
            for (int f = 0; f < 3; ++f)
                frame(false, on_screen(center + step * 2));
        };
        select_first();
        const auto is_selection = [&](std::vector<ObjectId> wanted) {
            auto have = std::vector<ObjectId>(state->editor.selection().begin(), state->editor.selection().end());
            std::sort(have.begin(), have.end());
            std::sort(wanted.begin(), wanted.end());
            return have == wanted;
        };
        // 3D view: Shift + click takes the box in between, not the one aside. Ctrl + click still adds 1.
        click(on_screen(center + step * 2), ImGuiMod_Shift);
        need(is_selection({cube, middle, last}), "Shift + click did not select the line");
        select_first();
        click(on_screen(center + step * 2), ImGuiMod_Ctrl);
        need(is_selection({cube, last}), "Ctrl + click did not add 1 object");
        // Lists: the range follows the order shown, from the last plain pick.
        select_first();
        const std::vector<ObjectId> shown{aside, cube, last, middle};
        need(select_list_range(*state, shown, last, false) && is_selection({cube, last}), "list range");
        need(select_list_range(*state, shown, aside, false) && is_selection({aside, cube}),
             "the next list range did not start at the same row");
        need(select_list_range(*state, shown, middle, true) && is_selection({aside, cube, last, middle}),
             "adding a list range");
        // Ctrl+A: every object and both notes. They move and are deleted together, each as 1 undo step.
        const ImVec2 empty = on_screen(aim);
        select_all_key(empty);
        need(state->editor.selection().size() >= 4 && selected(*state, aside) && selected(*state, middle) &&
                 selected_notes(*state).size() == 2,
             "Ctrl+A did not select the objects and the notes");
        auto revision_all = state->editor.revision();
        press(ImGuiKey_G, empty);
        press(ImGuiKey_Z, empty);
        type("16", empty);
        press(ImGuiKey_Enter, empty);
        need(state->editor.revision() > revision_all &&
                 near_to(state->editor.document().annotations[1].position, notes[1].position + Vec3{0, 0, 16}) &&
                 near_to(bounds(aside).minimum, was.minimum + Vec3{-half.x * 2 - 120, 0, 16}),
             "the notes did not move with the objects");
        undo();
        need(state->editor.document().annotations == notes, "moving objects and notes was not 1 undo step");
        unchanged("moving everything undo");
        select_all_key(empty);
        need(selected_notes(*state).size() == 2, "Ctrl+A after undo");
        delete_selection(*state);
        need(state->editor.document().annotations.empty() &&
                 state->editor.document().entities.size() == 1 && state->editor.document().entities.front().brushes.empty() &&
                 state->editor.selection().empty(),
             "delete left notes or a selection");
        undo();
        need(state->editor.document().annotations == notes, "deleting objects and notes was not 1 undo step");
        // Notes only: Ctrl+A on a map without objects.
        {
            State only;
            need(only.editor.set_annotations(notes, error), error.c_str());
            select_everything(only);
            need(only.editor.selection().empty() && selected_notes(only).size() == 2, "select all with notes only");
        }
        // Back to the map the following tests expect.
        const auto same = [&] {
            const auto &d = state->editor.document();
            return d.entities == original.entities && d.annotations == original.annotations;
        };
        while (!same() && state->editor.undo())
            ;
        need(same(), "the test map was not restored");
        state->camera = camera;
        state->note_selection = {};
        state->editor.select(cube, false);
        selection_changed(*state);
        changed(*state);
        for (int f = 0; f < 2; ++f)
            frame(false, at);
    }
    std::cerr << "[map-editor-self-test] canvas: camera per project" << std::endl;
    {
        const auto need = [](bool ok, const char *what) {
            if (!ok)
                throw std::runtime_error(std::string("Camera memory test failed: ") + what);
        };
        const auto folder = std::filesystem::temp_directory_path() /
                            ("rut_view_" + std::to_string(GetCurrentProcessId()) + "_" + std::to_string(GetTickCount64()));
        struct Folder
        {
            std::filesystem::path path;
            ~Folder()
            {
                std::error_code ec;
                std::filesystem::remove_all(path, ec);
            }
        } cleanup{folder};
        std::filesystem::create_directories(folder);
        const auto first = folder / "first.rmap", second = folder / "second.rmap";
        for (const auto &file : {first, second})
        {
            std::ofstream out(file, std::ios::binary);
            std::string text, why;
            need(map::serialize_project(state->editor.document(), text, why), why.c_str());
            out << text;
        }
        auto kept = std::move(state);
        struct Keep
        {
            std::unique_ptr<State> &kept;
            ~Keep() { state = std::move(kept); }
        } keep{kept};
        state = std::make_unique<State>();
        std::string error;
        need(map_editor_load_path(first, error), error.c_str());
        state->view_pending = false; // this context never reads an INI file
        const Vec3 eye{1234.5, -77.25, 903.125};
        state->camera.eye = eye;
        state->camera.yaw = .7;
        state->camera.pitch = -.31;
        need(map_editor_load_path(second, error), error.c_str());
        need(!map::saved_map_view(second), "a project never closed has a view");
        const auto view = map::saved_map_view(first);
        need(view && length(view->eye - eye) == 0 && view->yaw == .7 && view->pitch == -.31, "view not kept");
        need(map::decode_map_view("1 2 3") == std::nullopt && map::decode_map_view("1 2 x 4 5") == std::nullopt,
             "a damaged view was accepted");
        // Through the INI text of a new session, and applied on the first frame when the project opened earlier.
        const auto text = map::encode_map_view(*view);
        const auto again = map::decode_map_view(text);
        need(again && length(again->eye - eye) == 0 && again->yaw == .7, "view text round trip");
        auto *context = ImGui::GetCurrentContext();
        const bool loaded = std::exchange(context->SettingsLoaded, false);
        need(map_editor_load_path(first, error) && state->view_pending, "a project opened early does not wait");
        context->SettingsLoaded = true;
        frame(false, moved_center);
        need(!state->view_pending && length(state->camera.eye - eye) == 0 && state->camera.yaw == .7 &&
                 state->camera.pitch == -.31,
             "view not restored");
        need(!state->editor.dirty() && !state->unsaved_import, "restoring the view changed the map");
        map::initialize_map_view_memory(remember_open_view);
        const std::string saved = ImGui::SaveIniSettingsToMemory();
        need(saved.find("[ReSourceMapView][") != saved.npos && saved.find("View=" + text) != saved.npos,
             "view not written to the INI");
        context->SettingsLoaded = loaded;
    }
    std::cerr << "[map-editor-self-test] canvas: every property is in Properties once" << std::endl;
    // Every class of the game with keys it takes, a key nobody knows, a brush and several at once.
    {
        const auto need = [&](bool ok, const std::string &what) {
            if (!ok)
                throw std::runtime_error("Properties test failed: " + what + " [" + state->status + "]");
        };
        auto kept = std::move(state);
        struct Keep
        {
            std::unique_ptr<State> &kept;
            ~Keep() { state = std::move(kept); }
        } keep{kept};
        state = std::make_unique<State>();
        namespace sheet = map::property_sheet;
        Document doc;
        doc.entities.push_back(kept->editor.document().entities.front());
        for (const auto &cls : rb_entity_schema_s3())
        {
            if (rb_is_world_class_s3(cls.classname))
                continue;
            Entity e;
            e.id = 0;
            e.set_property("classname", std::string(cls.classname));
            e.set_property("origin", "1 2 3");
            // Defaults, or a text: a value of the wrong kind has to show as well.
            for (const auto &info : sheet::class_keys(cls.classname))
                if (e.property(info->key).empty() && !rb_is_identity_key_s3(info->key))
                    e.set_property(info->key, info->fallback.value_or("x y"));
            e.set_property("made_up_key", "made up");
            doc.entities.push_back(std::move(e));
        }
        // Free numbers for the new entities.
        ObjectId top = 0;
        for (const auto &e : doc.entities)
        {
            top = std::max(top, e.id);
            for (const auto &b : e.brushes)
                top = std::max(top, b.id);
        }
        for (auto &e : doc.entities)
            if (!e.id)
                e.id = ++top;
        doc.next_id = top + 1;
        std::string error;
        need(state->editor.load_document(std::move(doc), error), error);
        const auto show = [&](float width) {
            io.AddMousePosEvent(-1, -1);
            ImGui::NewFrame();
            ImGui::SetNextWindowPos({0, 0});
            ImGui::SetNextWindowSize({width, io.DisplaySize.y});
            ImGui::Begin("Properties fixture", nullptr, ImGuiWindowFlags_NoSavedSettings);
            const bool edited = property_ui::panel(*state, device.Get(), "");
            ImGui::End();
            ImGui::Render();
            need(!edited, "showing an object changed it");
        };
        const auto revision = state->editor.revision();
        std::vector<ObjectId> ids;
        for (const auto &e : state->editor.document().entities)
            if (!rb_is_world_class_s3(e.property("classname")))
                ids.push_back(e.id);
        need(!ids.empty(), "the entity schema has no classes");
        for (const auto id : ids)
        {
            state->editor.select(id);
            show(400);
            const auto *e = find_entity(*state, id);
            auto rows = property_ui::drawn().rows;
            std::ranges::sort(rows);
            const auto name = e->property("classname");
            for (std::size_t i = 0; i < e->properties.size(); ++i)
            {
                // The class is the title of the panel.
                const auto times = std::ranges::count(rows, i);
                const bool title = rb_is_identity_key_s3(e->properties[i].first);
                need(times == 1 || (title && times <= 1),
                     e->properties[i].first + " of " + name + " is shown " + std::to_string(times) + " times");
            }
            need(property_ui::drawn().entity == id && property_ui::drawn().add,
                 name + " has no Add property outside the folds");
        }
        need(state->editor.revision() == revision, "showing the objects changed the map");
        state->editor.select(ids.front());
        for (std::size_t i = 1; i < std::min<std::size_t>(ids.size(), 3); ++i)
            state->editor.select(ids[i], true);
        show(900);
        need(property_ui::drawn().add, "several objects have no Add property");
        if (const auto &brushes = state->editor.document().entities.front().brushes; !brushes.empty())
        {
            state->editor.select(brushes.front().id);
            show(400);
        }
        need(property_ui::matches(*state, "Clip brushes"), "the search does not find a part of the panel");
    }

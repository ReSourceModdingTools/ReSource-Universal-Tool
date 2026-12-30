// Shared ReMDL source documents and typed worker results. Included after the
// basic Studio controls; no file discovery or compiler work runs per frame.
struct StudioQcToken
{
    size_t start, end;
    int color;
};
struct StudioQcDocument
{
    std::string path, text, saved, error;
    fs::file_time_type stamp{};
    // failed: the last read threw; retried only on an explicit reload, never per frame.
    bool loaded = false, failed = false, dirty = false, reloadEditor = false;
    unsigned revision = 1, highlightRevision = 0;
    std::vector<std::vector<StudioQcToken>> lines;
};
struct StudioGeneratedArtifact
{
    std::string path, kind;
};
struct StudioWorkflow
{
    std::vector<std::string> appended;
    std::vector<StudioGeneratedArtifact> generated;
    std::vector<std::string> runOutputs;
    std::map<std::string, StudioQcDocument> documents;
    std::string openDocument, rootDocument, error;
    bool migrated = false;
};
StudioWorkflow &studio_workflow()
{
    static StudioWorkflow value;
    return value;
}
std::string studio_source_path(State &s, const std::string &path)
{
    auto source = path_utf8(path);
    if (source.is_relative())
    {
        auto working = studio_ui_local(s, "shared", "working");
        source = (working.empty() ? root() : path_utf8(working)) / source;
    }
    return path_text(fs::absolute(source).lexically_normal(), false);
}
void studio_add_source(State &s, const std::string &source)
{
    auto &workflow = studio_workflow();
    auto path = studio_source_path(s, source);
    const auto extension = lower(path_text(path_utf8(path).extension()));
    if (extension != ".qc" && extension != ".qci" && extension != ".smd" && extension != ".dmx" &&
        extension != ".mdl" && extension != ".rmdl" && extension != ".rrig")
    {
        workflow.error = "Append QC, QCI, SMD, DMX, MDL, RMDL or RRIG sources.";
        return;
    }
    if (std::none_of(workflow.appended.begin(), workflow.appended.end(),
                     [&](const auto &item) { return !_stricmp(item.c_str(), path.c_str()); }))
        workflow.appended.push_back(path);
}
// Files a finished command reported: every one is an output, those of a known kind can go on to a compile.
void studio_collect_artifacts(const std::vector<std::string> &events)
{
    auto &workflow = studio_workflow();
    for (const auto &text : events)
    {
        J event;
        event.Parse(text.c_str());
        if (event.HasParseError() || !event.HasMember("artifacts") || !event["artifacts"].IsArray())
            continue;
        for (const auto &item : event["artifacts"].GetArray())
        {
            auto path = str(item, "path"), kind = str(item, "kind");
            if (path.empty())
                continue;
            workflow.runOutputs.push_back(path);
            if (kind == "output")
                continue;
            auto existing = std::find_if(workflow.generated.begin(), workflow.generated.end(), [&](const auto &value) {
                return !_stricmp(value.path.c_str(), path.c_str());
            });
            if (existing == workflow.generated.end())
                workflow.generated.push_back({path, kind});
            else
                existing->kind = kind;
        }
    }
}
// Sources of the former Append task, moved to Compile once.
void studio_move_append_sources(State &s)
{
    auto &workflow = studio_workflow();
    if (!workflow.migrated)
    {
        workflow.migrated = true;
        for (const auto &source : split(studio_ui_local(s, "append", "tail")))
            studio_add_source(s, source);
    }
}
void studio_activate_compile(State &s)
{
    auto previous = s.values.find("studio/compile/input");
    std::string input = previous == s.values.end() ? "" : previous->second;
    s.tool = StudioPage;
    s.page = StudioPage;
    auto &actions = s.catalog["tools"][StudioPage]["actions"];
    for (unsigned i = 0; i < actions.Size(); i++)
        if (str(actions[i], "id") == "compile")
        {
            select_action(s, i);
            if (auto *field = studio_ui_field(actions[i], "input"))
                value(s, *field) = input;
            break;
        }
}
void studio_send_qc(State &s, const std::string &path)
{
    studio_activate_compile(s);
    auto &action = s.catalog["tools"][StudioPage]["actions"][s.action];
    if (auto *field = studio_ui_field(action, "input"))
        value(s, *field) = path;
    studio_workflow().openDocument = studio_source_path(s, path);
}
void studio_send_collision(State &s, const std::string &path)
{
    studio_activate_compile(s);
    auto &action = s.catalog["tools"][StudioPage]["actions"][s.action];
    for (auto name : {"collision-file", "collision-proxy", "collision-padding"})
        if (auto *field = studio_ui_field(action, name))
            value(s, *field) = std::string_view(name) == "collision-file" ? path : "";
}
StudioQcDocument &studio_qc_document(const std::string &path)
{
    auto &document = studio_workflow().documents[lower(path)];
    if (!document.loaded && !document.failed)
    {
        document.path = path;
        try
        {
            document.text = read(path_utf8(path));
            document.saved = document.text;
            document.stamp = fs::last_write_time(path_utf8(path));
            document.loaded = true;
            document.failed = false;
            document.reloadEditor = true;
            document.error.clear();
            ++document.revision;
        }
        catch (const std::exception &error)
        {
            document.error = error.what();
            document.failed = true;
        }
    }
    return document;
}
void studio_save_qc(StudioQcDocument &document, const std::string &destination = {})
{
    auto target = path_utf8(destination.empty() ? document.path : destination);
    std::error_code ec;
    if (destination.empty() && fs::last_write_time(target, ec) != document.stamp && !ec)
        throw Error("QC changed on disk. Reload it or use Save As before compiling.");
    const auto attributes = GetFileAttributesW(target.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
        throw Error("Cannot replace a linked QC. Use Save As.");
    auto temporary = target;
    temporary +=
        L".remdl-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()) + L".tmp";
    write(temporary, document.text);
    if (!MoveFileExW(temporary.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        fs::remove(temporary, ec);
        throw Error("Could not save QC. Check write access or use Save As.");
    }
    document.saved = document.text;
    document.dirty = false;
    document.error.clear();
    document.stamp = fs::last_write_time(target);
}
void studio_save_compile_documents(State &s, const V &action)
{
    auto *input = studio_ui_field(action, "input");
    if (!input)
        return;
    auto paths = studio_workflow().appended;
    paths.push_back(value(s, *input));
    for (const auto &text : paths)
    {
        if (text.empty())
            continue;
        auto path = studio_source_path(s, text);
        auto at = studio_workflow().documents.find(lower(path));
        if (at != studio_workflow().documents.end())
        {
            if (at->second.dirty)
                studio_save_qc(at->second);
            else
            {
                std::error_code ec;
                auto stamp = fs::last_write_time(path_utf8(path), ec);
                if (!ec && stamp != at->second.stamp)
                {
                    at->second.loaded = false;
                    at->second.failed = false;
                    studio_qc_document(path);
                }
            }
        }
    }
}
bool studio_confirm_close_qcs(HWND owner)
{
    auto &workflow = studio_workflow();
    if (std::none_of(workflow.documents.begin(), workflow.documents.end(),
                     [](const auto &item) { return item.second.dirty; }))
        return true;
    const int choice = MessageBoxW(owner, L"Save edited QC files before closing?", L"ReMDL unsaved QC files",
                                   MB_YESNOCANCEL | MB_ICONWARNING);
    if (choice == IDCANCEL)
        return false;
    try
    {
        for (auto &[key, document] : workflow.documents)
            if (document.dirty)
            {
                if (choice == IDYES)
                    studio_save_qc(document);
                else
                {
                    document.text = document.saved;
                    document.dirty = false;
                    ++document.revision;
                }
            }
    }
    catch (const std::exception &error)
    {
        MessageBoxW(owner, wide(error.what()).c_str(), L"ReMDL could not save the QC", MB_OK | MB_ICONERROR);
        return false;
    }
    return true;
}
void studio_highlight_qc(StudioQcDocument &document)
{
    if (document.highlightRevision == document.revision)
        return;
    document.lines.clear();
    bool block = false;
    size_t start = 0;
    static const std::set<std::string_view> keywords = {
        "fps",        "loop",       "delta",     "predelta",   "subtract",  "presubtract",      "blend",
        "blendwidth", "blendkeys",  "blendloop", "weightlist", "activity",  "activitymodifier", "activitymodifier_not",
        "event",      "eventcycle", "iklock",    "rootmotion", "fadein",    "fadeout",          "snap",
        "autoplay",   "hidden",     "realtime",  "cyclepose",  "keyvalues", "native",           "addlayer",
        "autolayer",  "studio",     "blank",     "mass"};
    while (start <= document.text.size())
    {
        size_t end = document.text.find('\n', start);
        if (end == std::string::npos)
            end = document.text.size();
        std::vector<StudioQcToken> tokens;
        size_t at = start;
        while (at < end)
        {
            size_t first = at;
            int color = 0;
            unsigned char c = document.text[at];
            if (block)
            {
                color = 4;
                while (at < end)
                {
                    if (at + 1 < end && document.text[at] == '*' && document.text[at + 1] == '/')
                    {
                        at += 2;
                        block = false;
                        break;
                    }
                    ++at;
                }
            }
            else if (at + 1 < end && document.text[at] == '/' && document.text[at + 1] == '/')
            {
                color = 4;
                at = end;
            }
            else if (at + 1 < end && document.text[at] == '/' && document.text[at + 1] == '*')
            {
                block = true;
                color = 4;
                at += 2;
                while (at < end)
                {
                    if (at + 1 < end && document.text[at] == '*' && document.text[at + 1] == '/')
                    {
                        at += 2;
                        block = false;
                        break;
                    }
                    ++at;
                }
            }
            else if (c == '"')
            {
                color = 2;
                ++at;
                while (at < end)
                {
                    if (document.text[at] == '\\' && at + 1 < end)
                    {
                        at += 2;
                        continue;
                    }
                    if (document.text[at++] == '"')
                        break;
                }
            }
            else if (c == '$')
            {
                color = 1;
                ++at;
                while (at < end && (std::isalnum(static_cast<unsigned char>(document.text[at])) ||
                                    document.text[at] == '_' || document.text[at] == '-'))
                    ++at;
            }
            else if (std::isdigit(c) ||
                     (c == '-' && at + 1 < end && std::isdigit(static_cast<unsigned char>(document.text[at + 1]))))
            {
                color = 3;
                ++at;
                while (at < end && (std::isalnum(static_cast<unsigned char>(document.text[at])) ||
                                    document.text[at] == '.' || document.text[at] == '+' || document.text[at] == '-'))
                    ++at;
            }
            else if (std::isalpha(c) || c == '_')
            {
                ++at;
                while (at < end &&
                       (std::isalnum(static_cast<unsigned char>(document.text[at])) || document.text[at] == '_'))
                    ++at;
                if (keywords.contains(std::string_view(document.text).substr(first, at - first)))
                    color = 1;
            }
            else
            {
                color = (c == '{' || c == '}') ? 1 : 0;
                ++at;
            }
            tokens.push_back({first, at, color});
        }
        document.lines.push_back(std::move(tokens));
        if (end == document.text.size())
            break;
        start = end + 1;
    }
    document.highlightRevision = document.revision;
}
void studio_qc_text_editor(StudioQcDocument &document, ImVec2 size)
{
    const char *label = "##qc-source";
    auto *parent = ImGui::GetCurrentWindow();
    auto id = parent->GetID(label);
    if (document.reloadEditor)
    {
        if (auto *active = ImGui::GetInputTextState(id))
            active->ReloadUserBufAndKeepSelection();
        document.reloadEditor = false;
    }
    auto color = ImGui::GetStyleColorVec4(ImGuiCol_Text);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImGui::GetStyleColorVec4(ImGuiCol_ChildBg));
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(color.x, color.y, color.z, 0));
    const bool changed = ImGui::InputTextMultiline(label, &document.text, size, ImGuiInputTextFlags_AllowTabInput);
    ImGui::PopStyleColor(2);
    if (changed)
    {
        document.dirty = document.text != document.saved;
        ++document.revision;
    }
    studio_highlight_qc(document);
    ImGuiWindow *child = nullptr;
    for (auto *candidate : parent->DC.ChildWindows)
        if (candidate->ChildId == id)
        {
            child = candidate;
            break;
        }
    if (!child)
        return;
    auto *state = ImGui::GetInputTextState(id);
    const float scrollX = state && ImGui::GetActiveID() == id ? state->Scroll.x : 0;
    const auto padding = ImGui::GetStyle().FramePadding;
    const float height = ImGui::GetTextLineHeight();
    const ImVec2 origin(child->Pos.x + padding.x - scrollX, child->Pos.y + padding.y - child->Scroll.y);
    const ImU32 colors[] = {RsxTextSyntax::ScriptTokenColor(RsxTextSyntax::ScriptToken::Text),
                            RsxTextSyntax::ScriptTokenColor(RsxTextSyntax::ScriptToken::Flow),
                            RsxTextSyntax::ScriptTokenColor(RsxTextSyntax::ScriptToken::String),
                            RsxTextSyntax::ScriptTokenColor(RsxTextSyntax::ScriptToken::Number),
                            RsxTextSyntax::ScriptTokenColor(RsxTextSyntax::ScriptToken::Comment)};
    child->DrawList->PushClipRect(child->InnerClipRect.Min, child->InnerClipRect.Max, true);
    const int first = std::max(0, int(child->Scroll.y / height));
    const int last = std::min(int(document.lines.size()), first + int(child->Size.y / height) + 2);
    for (int line = first; line < last; line++)
    {
        float x = origin.x;
        for (const auto &token : document.lines[line])
        {
            auto *begin = document.text.data() + token.start;
            auto *end = document.text.data() + token.end;
            child->DrawList->AddText({x, origin.y + line * height}, colors[token.color], begin, end);
            x += ImGui::CalcTextSize(begin, end).x;
        }
    }
    child->DrawList->PopClipRect();
}
void studio_compile_source_controls(State &s, const V &action)
{
    auto &workflow = studio_workflow();
    const ImVec2 sourcesStart = ImGui::GetCursorScreenPos();
    ImGui::SeparatorText("Appended sources");
    if (!workflow.error.empty())
    {
        ImGui::TextWrapped("%s", workflow.error.c_str());
        if (ImGui::SmallButton("Dismiss source error"))
            workflow.error.clear();
        RSR_TUT_CONTROL("remdl.sources.dismiss");
    }
    if (ImGui::SmallButton("Add sources..."))
    {
        for (const auto &path : porting_pick_files())
            studio_add_source(s, path);
    }
    RSR_TUT_TARGET("remdl.sources.add");
    if (!workflow.appended.empty())
    {
        ImGui::SameLine();
        if (ImGui::SmallButton("Clear sources"))
            workflow.appended.clear();
    }
    if (workflow.appended.empty())
        ImGui::TextDisabled("No additional sources.");
    else
    {
        ImGui::BeginChild("appended-source-list",
                          {0, std::min(130.f, workflow.appended.size() * ImGui::GetFrameHeightWithSpacing() + 4)},
                          true);
        int remove = -1;
        for (int i = 0; i < int(workflow.appended.size()); i++)
        {
            ImGui::PushID(i);
            if (ImGui::SmallButton("Remove"))
                remove = i;
            ImGui::SameLine();
            const auto &path = workflow.appended[i];
            auto extension = lower(path_text(path_utf8(path).extension()));
            if ((extension == ".qc" || extension == ".qci") && ImGui::SmallButton("Edit QC"))
                workflow.openDocument = path;
            if (extension == ".qc" || extension == ".qci")
                ImGui::SameLine();
            ImGui::TextUnformatted(path_text(path_utf8(path).filename()).c_str());
            tip(path.c_str());
            ImGui::PopID();
        }
        if (remove >= 0)
            workflow.appended.erase(workflow.appended.begin() + remove);
        ImGui::EndChild();
    }
    if (auto *field = studio_ui_field(action, "collision-file"); field && !value(s, *field).empty())
    {
        ImGui::TextWrapped("Collision source: %s", value(s, *field).c_str());
        if (ImGui::SmallButton("Detach collision"))
            value(s, *field).clear();
        RSR_TUT_CONTROL("remdl.sources.detach");
    }
    RSR_TUT_TARGET_RECT("remdl.sources", sourcesStart,
                        ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x,
                               ImGui::GetCursorScreenPos().y));
}
void studio_generated_controls(State &s)
{
    auto &workflow = studio_workflow();
    if (workflow.generated.empty())
        return;
    const ImVec2 generatedStart = ImGui::GetCursorScreenPos();
    ImGui::SeparatorText("Generated assets");
    ImGui::BeginChild("generated-studio-assets", {0, 110}, true);
    for (int i = int(workflow.generated.size()) - 1; i >= 0; i--)
    {
        const auto &item = workflow.generated[i];
        ImGui::PushID(i);
        if (item.kind == "qc")
        {
            if (ImGui::SmallButton("Send to Compile"))
                studio_send_qc(s, item.path);
            RSR_TUT_CONTROL("remdl.generated.send");
        }
        else if (item.kind == "collision")
        {
            if (ImGui::SmallButton("Append as collision"))
                studio_send_collision(s, item.path);
        }
        else if (ImGui::SmallButton(item.kind == "fragment" ? "Append fragment" : "Append source"))
            studio_add_source(s, item.path);
        if (item.kind != "qc" && item.kind != "collision")
            RSR_TUT_CONTROL("remdl.generated.append");
        ImGui::SameLine();
        ImGui::TextUnformatted(path_text(path_utf8(item.path).filename()).c_str());
        tip(item.path.c_str());
        ImGui::PopID();
    }
    ImGui::EndChild();
    RSR_TUT_TARGET_RECT("remdl.generated", generatedStart,
                        ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x,
                               ImGui::GetCursorScreenPos().y));
}
void studio_qc_pane(State &s, const V &action, ImVec2 size)
{
    auto &workflow = studio_workflow();
    ImGui::BeginChild("qc-editor-pane", size, true);
    ImGui::SeparatorText("QC source");
    auto *input = studio_ui_field(action, "input");
    std::string rootPath = input ? value(s, *input) : "";
    if (rootPath.empty())
    {
        ImGui::TextWrapped("Choose a QC file");
        RSR_TUT_TARGET_WINDOW("remdl.qc");
        ImGui::EndChild();
        return;
    }
    rootPath = studio_source_path(s, rootPath);
    if (workflow.rootDocument != rootPath)
    {
        workflow.rootDocument = rootPath;
        workflow.openDocument = rootPath;
    }
    std::vector<std::string> paths = {rootPath};
    for (const auto &source : workflow.appended)
    {
        auto extension = lower(path_text(path_utf8(source).extension()));
        if ((extension == ".qc" || extension == ".qci") && source != rootPath)
            paths.push_back(source);
    }
    if (ImGui::BeginTabBar("qc-documents"))
    {
        for (const auto &path : paths)
        {
            auto &document = studio_qc_document(path);
            ImGui::PushID(path.c_str());
            auto label = path_text(path_utf8(path).filename()) + (document.dirty ? " *" : "");
            if (ImGui::BeginTabItem(label.c_str(), nullptr,
                                    workflow.openDocument == path ? ImGuiTabItemFlags_SetSelected : 0))
            {
                RSR_TUT_TARGET("remdl.qc.tab");
                if (workflow.openDocument == path)
                    workflow.openDocument.clear();
                bool authored =
                    std::any_of(workflow.generated.begin(), workflow.generated.end(), [&](const auto &item) {
                        return item.kind == "qc" && !_stricmp(item.path.c_str(), path.c_str());
                    });
                {
                    const auto name = path_text(path_utf8(path).filename());
                    ImGui::TextUnformatted(name.c_str());
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("%s", path.c_str());
                }
                ImGui::SameLine(0, 12);
                ImGui::TextDisabled("%s", authored ? "Authored QC" : "Imported QC");
                if (document.dirty)
                {
                    ImGui::SameLine(0, 12);
                    ImGui::TextDisabled("Unsaved edits");
                }
                ImGui::BeginDisabled(!document.loaded);
                if (ImGui::SmallButton("Save"))
                {
                    try
                    {
                        studio_save_qc(document);
                    }
                    catch (const std::exception &error)
                    {
                        document.error = error.what();
                    }
                }
                RSR_TUT_TARGET("remdl.qc.save");
                ImGui::SameLine();
                if (ImGui::SmallButton("Save As..."))
                {
                    auto destination = pick(false, true);
                    if (!destination.empty())
                        try
                        {
                            auto saved = document;
                            studio_save_qc(saved, destination);
                            saved.path = destination;
                            workflow.documents[lower(destination)] = std::move(saved);
                            if (path == rootPath)
                                studio_send_qc(s, destination);
                            else
                            {
                                auto at = std::find(workflow.appended.begin(), workflow.appended.end(), path);
                                if (at != workflow.appended.end())
                                    *at = destination;
                                workflow.openDocument = destination;
                            }
                        }
                        catch (const std::exception &error)
                        {
                            document.error = error.what();
                        }
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                if (ImGui::SmallButton("Reload"))
                {
                    if (document.dirty)
                        ImGui::OpenPopup("Discard QC edits?");
                    else
                        document.loaded = document.failed = false;
                }
                RSR_TUT_TARGET("remdl.qc.reload");
                if (ImGui::BeginPopup("Discard QC edits?"))
                {
                    ImGui::TextUnformatted("Discard unsaved edits and reload this QC?");
                    if (ImGui::Button("Reload from disk"))
                    {
                        document.loaded = document.failed = false;
                        document.dirty = false;
                        ImGui::CloseCurrentPopup();
                    }
                    RSR_TUT_TARGET("remdl.qc.reload_disk");
                    ImGui::EndPopup();
                }
                if (!document.error.empty())
                    ImGui::TextWrapped("%s", document.error.c_str());
                if (document.loaded)
                    studio_qc_text_editor(document, {std::max(100.f, ImGui::GetContentRegionAvail().x),
                                                     std::max(100.f, ImGui::GetContentRegionAvail().y - 4)});
                if (document.loaded)
                    RSR_TUT_TARGET("remdl.qc.editor");
                ImGui::EndTabItem();
            }
            ImGui::PopID();
        }
        ImGui::EndTabBar();
    }
    RSR_TUT_TARGET_WINDOW("remdl.qc");
    ImGui::EndChild();
}

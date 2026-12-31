/* New plugin and Build: a plugin project from the feature templates of modules/ReDeploy/plugins/scaffold, and its DLL
   (plugin_scaffold.py). Takes the side panel's place while open. It writes only the project folder; the DLL enters the
   game through the same install as every other one. */
struct Feature
{
    std::string id, label, about;
    bool chosen = false;
};
struct Scaffold
{
    bool open = false, asked = false;
    std::vector<Feature> features;
    std::string name, out, project, dll, text, error, sdk; // project: the created or chosen folder
    bool needsSdk = false;
    enum class Step
    {
        Features,
        Create,
        Build
    } step = Step::Features;
    std::future<Run> job;
};
Scaffold &scaffold()
{
    static Scaffold f;
    return f;
}
void scaffold_start(Scaffold &f, const Ui &u, const State &s, Scaffold::Step step, std::vector<std::string> a)
{
    a.insert(a.begin(), "plugin-scaffold");
    if (const auto game = folder_in_use(u, s); step != Scaffold::Step::Features && !game.empty())
        a.insert(a.end(), {"--game", game});
    f.step = step;
    f.error.clear();
    f.text.clear();
    f.job = std::async(std::launch::async, [python = s.python, a = std::move(a)] { return run(python, a); });
}
void scaffold_build(Scaffold &f, const Ui &u, const State &s)
{
    f.needsSdk = false;
    f.dll.clear();
    std::vector<std::string> a{"build", f.project};
    if (!f.sdk.empty())
        a.insert(a.end(), {"--sdk", f.sdk});
    scaffold_start(f, u, s, Scaffold::Step::Build, std::move(a));
}
void scaffold_open(Scaffold &f, const Ui &u, State &s)
{
    f.open = true;
    if (f.asked)
        return;
    f.asked = true;
    f.out = s.values["replug/projects"];
    f.sdk = s.values["replug/sdk"];
    scaffold_start(f, u, s, Scaffold::Step::Features, {"features"});
}
void scaffold_poll(Scaffold &f)
{
    if (!ready(f.job))
        return;
    J d;
    Notice n;
    const Run r = f.job.get();
    if (!result(r, d, n))
    {
        f.error = n.text;
        if (const V *e = d.IsObject() ? member(d, "errors") : nullptr; e && e->IsArray() && e->Size())
        {
            f.error = field((*e)[0], "message");
            f.needsSdk = field((*e)[0], "needs") == "sdk"; // answered with a folder choice
        }
        if (f.step == Scaffold::Step::Features)
            f.asked = false; // asked again when the panel opens
        return;
    }
    if (f.step == Scaffold::Step::Features)
    {
        f.features.clear();
        if (const V *rows = member(d, "features"); rows && rows->IsArray())
            for (const auto &row : rows->GetArray())
                f.features.push_back({field(row, "id"), field(row, "label"), field(row, "about")});
    }
    else if (f.step == Scaffold::Step::Create)
    {
        f.project = field(d, "folder");
        f.dll.clear();
        f.text = "Created";
    }
    else
    {
        f.dll = field(d, "dll");
        f.text = "Built";
    }
}
void scaffold_pane(Scaffold &f, Ui &u, State &s_, ImVec2 size)
{
    const float s = sc();
    const auto &t = ui::tok();
    const bool working = f.job.valid();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {24 * s, 24 * s});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {12 * s, 10 * s});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.raised);
    ImGui::BeginChild("##replug-scaffold", size, ImGuiChildFlags_AlwaysUseWindowPadding);
    ui::section_title("New plugin");
    ui::prop_label("Name");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputText("##scaffold-name", &f.name);
    ui::prop_label("Folder");
    ImGui::TextWrapped("%s", f.out.empty() ? "Not chosen" : f.out.c_str());
    if (ui::link_button("Choose folder##scaffold-out"))
        if (const auto folder = pick(true); !folder.empty())
            s_.values["replug/projects"] = f.out = folder;
    ui::prop_label("Starts with");
    bool any = false;
    for (auto &feature : f.features)
    {
        ImGui::Checkbox((feature.label + "##" + feature.id).c_str(), &feature.chosen);
        ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
        ImGui::TextWrapped("%s", feature.about.c_str());
        ImGui::PopStyleColor();
        any = any || feature.chosen;
    }
    if (ui::primary_button("Create##scaffold", ui::Icon::None, {0, 0}, !working && any && !f.name.empty() && !f.out.empty()))
    {
        std::vector<std::string> a{"new", "--name", f.name, "--out", f.out, "--features"};
        for (const auto &feature : f.features)
            if (feature.chosen)
                a.push_back(feature.id);
        scaffold_start(f, u, s_, Scaffold::Step::Create, std::move(a));
    }
    if (!working && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        if (const char *missing = f.name.empty() ? "Enter a name first." : f.out.empty() ? "Choose a folder first." : !any ? "Tick at least 1 part to start with." : nullptr)
            ImGui::SetTooltip("%s", missing);
    ImGui::Dummy({1, 14 * s});
    ui::section_title("Build");
    ImGui::TextWrapped("%s", f.project.empty() ? "Create a plugin or choose the folder of one" : f.project.c_str());
    if (ui::link_button("Choose plugin folder##scaffold-project"))
        if (const auto folder = pick(true); !folder.empty())
        {
            f.project = folder;
            f.dll.clear();
            f.text.clear();
            f.error.clear();
        }
    if (f.needsSdk && ui::link_button("Choose SDK folder##scaffold-sdk"))
        if (const auto folder = pick(true); !folder.empty())
        {
            s_.values["replug/sdk"] = f.sdk = folder;
            f.needsSdk = false;
            f.error.clear();
        }
    if (ui::primary_button("Build##scaffold", ui::Icon::None, {0, 0}, !working && !f.project.empty()))
        scaffold_build(f, u, s_);
    if (!f.dll.empty())
    {
        ImGui::SameLine();
        if (ui::secondary_button("Install##scaffold", ui::Icon::None, {0, 0}, u.hasList && !locked(u)))
        {
            change(u, s_, {"install", f.dll}, "Installing " + path_text(fs::u8path(f.dll).filename(), false));
            f.open = false; // the rack and its notice show the outcome
        }
    }
    if (working)
        ImGui::TextUnformatted(f.step == Scaffold::Step::Build    ? "Building"
                               : f.step == Scaffold::Step::Create ? "Creating"
                                                                  : "Reading the templates");
    else if (!f.error.empty())
    {
        ImGui::PushStyleColor(ImGuiCol_Text, t.err);
        ImGui::TextWrapped("%s", f.error.c_str());
        ImGui::PopStyleColor();
    }
    else if (!f.text.empty())
        ImGui::TextWrapped("%s", f.text.c_str());
    ImGui::Dummy({1, 14 * s});
    if (ui::secondary_button("Close##scaffold"))
        f.open = false;
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

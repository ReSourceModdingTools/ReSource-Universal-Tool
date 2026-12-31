// Inside porting_ui's existing properties panel. Keep map jobs independent
// of the asset inspection queue and its report parser.
if (ImGui::CollapsingHeader("TF|2 to S3 map delivery"))
{
    ImGui::PushID("tf2-s3-delivery");
    static std::string profileFile, bankFolder, destination, installedMod, statusText;
    static bool audioOnly = false, install = false;
    static std::uint64_t pendingJob = 0;
    if (pendingJob && s.completed.load() >= pendingJob)
    {
        std::scoped_lock lock(s.mutex);
        statusText = s.completed.load() != pendingJob ? "The log says how it ended."
                     : s.reportCodes[0]               ? "The delivery stopped. The log says why."
                                                      : "Done. The mod is in the new folder. references.json there lists what the map uses.";
        pendingJob = 0;
    }
    ImGui::BeginDisabled(active || pendingJob != 0);
    auto field = [&](const char *label, std::string &value, bool folder, const char *hint) {
        ImGui::PushID(label);
        ui::prop_label(label);
        ImGui::SetNextItemWidth(-m.icon_button - m.space_s);
        ImGui::InputTextWithHint("##path", hint, &value);
        ImGui::SameLine(0, m.space_s);
        if (rsr::browse_icon(folder))
        {
            auto chosen = pick(folder);
            if (!chosen.empty())
                value = chosen;
        }
        ImGui::PopID();
    };
    field("Map profile", profileFile, false, "Profile of the converted map (.json)");
    field("Audio folder", bankFolder, true, "Optional: the audio\\ship folder of the game");
    field("Save in", destination, true, "Folder for the finished mod");
    static std::string runName = "s3-delivery";
    ui::prop_label("New folder");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputText("##new-folder", &runName);
    ImGui::Checkbox("Only prepare the audio", &audioOnly);
    if (!audioOnly)
    {
        ImGui::Checkbox("Update an installed mod", &install);
        if (install)
        {
            field("Installed mod", installedMod, true, "The mod folder to replace");
            ImGui::TextWrapped("Close the game first. The installed mod is replaced and no backup is kept.");
        }
    }
    const bool update = !audioOnly && install;
    const bool validName =
        !runName.empty() && runName != "." && runName != ".." && runName.find_first_of("/\\:") == std::string::npos;
    ImGui::BeginDisabled(!validName || profileFile.empty() || destination.empty() || (update && installedMod.empty()));
    if (ImGui::Button(audioOnly ? "Prepare audio" : update ? "Build and replace the installed mod" : "Build the Season 3 mod"))
    {
        std::vector<std::string> jobArgs{"maps",      "tf2-s3-delivery",
                                         "--profile", profileFile,
                                         "--out",     path_text(path_utf8(destination) / path_utf8(runName), false)};
        if (!bankFolder.empty())
            jobArgs.insert(jobArgs.end(), {"--banks", bankFolder});
        if (audioOnly)
            jobArgs.push_back("--audio-only");
        if (update)
            jobArgs.insert(jobArgs.end(), {"--install-dir", installedMod});
        pendingJob = s.completed.load() + 1;
        enqueue(s, std::move(jobArgs));
        statusText = "Preparing map delivery...";
    }
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    if (!statusText.empty())
        ImGui::TextWrapped("%s", statusText.c_str());
    ImGui::PopID();
}

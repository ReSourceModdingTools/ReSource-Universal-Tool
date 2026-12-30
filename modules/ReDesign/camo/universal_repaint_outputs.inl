namespace repaint
{
std::vector<std::string> outputs(const std::string &out, bool material)
{
    if (!material)
        return {out, out + ".json"};
    return {out, path_text(path_utf8(out).replace_extension(".uber"), false), out + ".report.json"};
}
std::string skinMap, mappedOutput;
void verify(State &s)
{
    if (s.result != 0 || !s.activeSystem->id.starts_with("source-customization/"))
        return;
    auto &run = *s.activeSystem;
    for (auto &file : outputs(run.fields["output"], run.id == "source-customization/material"))
    {
        std::error_code ec;
        if (!fs::is_regular_file(root() / path_utf8(file), ec))
        {
            s.result = 1;
            s.reportCodes[RePaintPage] = 1;
            if (!s.history.empty())
                s.history.back() = "source-customization: missing output";
            s.append_system_output("\nMissing output: " + file + "\n");
        }
    }
    if (run.id == "source-customization/model")
    {
        skinMap.clear();
        mappedOutput = run.fields["output"];
        if (s.result == 0)
            try
            {
                J data;
                data.Parse(read(root() / path_utf8(mappedOutput + ".json")).c_str());
                if (data.IsObject() && data.HasMember("sourceIndexToSkin"))
                {
                    auto &map = data["sourceIndexToSkin"];
                    if (map.IsObject())
                        for (auto it = map.MemberBegin(); it != map.MemberEnd(); ++it)
                            skinMap +=
                                std::string("Layer ") + it->name.GetString() + "    Skin " + json(it->value) + "\n";
                }
                if (data.IsObject() && data.HasMember("paletteMaterials"))
                {
                    auto &slots = data["paletteMaterials"];
                    if ((slots.IsArray() && slots.Empty()) || (slots.IsObject() && slots.ObjectEmpty()))
                        s.append_system_output("\nNo camo materials were mapped. Check family 1 and glueFlags.\n");
                }
            }
            catch (const std::exception &e)
            {
                s.append_system_output(e.what());
            }
    }
}
}

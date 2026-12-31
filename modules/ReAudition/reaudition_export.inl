std::map<String, String> sourceRoutes;
struct BakeFiles
{
    fs::path folder;
    std::vector<fs::path> files;
    bool created = false;
    ~BakeFiles()
    {
        if (!created)
            return;
        std::error_code ec;
        for (auto &file : files)
            fs::remove(file, ec);
        fs::remove(folder, ec);
    }
};
static void writePreview(const fs::path &file, const Audio &signal, float pan)
{
    std::ofstream out(file, std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    auto word = [&](uint32_t value, int n = 4) {
        out.write(reinterpret_cast<const char *>(&value), n);
    };
    auto bytes = uint32_t(signal.pcm.size() * 4);
    out.write("RIFF", 4);
    word(bytes + 36);
    out.write("WAVEfmt ", 8);
    word(16);
    word(1, 2);
    word(2, 2);
    word(signal.rate);
    word(signal.rate * 4);
    word(4, 2);
    word(16, 2);
    out.write("data", 4);
    word(bytes);
    for (float v : signal.pcm)
    {
        word(short(v * 32767 * std::min(1.f, 1 - pan)), 2);
        word(short(v * 32767 * std::min(1.f, 1 + pan)), 2);
    }
    out.close();
}
void prepareBank(const char *cmd)
{
    auto staged = std::make_shared<BakeFiles>();
    String folder = "rv-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64());
    staged->folder = fs::u8path(projectFile).parent_path() / folder;
    std::map<String, float> gains(buses.begin(), buses.end());
    rapidjson::StringBuffer buf;
    rapidjson::Writer<rapidjson::StringBuffer> out(buf);
    out.StartObject();
    std::vector<Clip> edits;
    std::set<String> seen;
    for (auto &item : clips)
    {
        if (!seen.insert(item.file).second)
        {
            notice = "A split sound uses 1 project entry twice. Give each part its own entry in the project before you compile.";
            busy.clear();
            return;
        }
        auto &route = sourceRoutes[item.file];
        auto changed = [&](const String &key) {
            auto &c = channels[key];
            return c.mute || c.route || c.pan || gains[key] || c.paths.size() != 1 || c.paths.front().gain ||
                   !c.paths.front().fx.empty();
        };
        if (!normalize && !changed(route) && !changed("") && !item.start &&
            (!item.end || (item.asset == decodedId && item.end == audio.length)) && !item.delay && !item.gain &&
            !item.pitch && !item.reverse && !item.highpass && !item.fadeIn && !item.fadeOut && !item.slip &&
            item.stretch == 1 && item.loops == 1)
            continue;
        String file = std::to_string(item.asset) + ".wav";
        out.Key(item.file.c_str());
        out.String((folder + "/" + file).c_str());
        staged->files.push_back(staged->folder / file);
        edits.push_back(item);
    }
    out.EndObject();
    auto bake = [staged, edits = std::move(edits), decode = native.decode, layout = channels, routes = sourceRoutes,
                 gains, norm = normalize]() mutable {
        if (edits.empty())
            return;
        staged->created = fs::create_directory(staged->folder);
        if (!staged->created)
            throw Error("Cannot write the edited sounds beside the project. Check that its folder is not read only.");
        for (size_t i = 0; i < edits.size(); ++i)
        {
            auto item = edits[i];
            auto signal = decode(item.asset);
            if (!item.end)
                item.end = signal.length;
            auto &key = routes[item.file];
            auto route = plan(key, layout, gains);
            signal = route.apply(signal, item, norm);
            writePreview(staged->files[i], signal, route.pan());
        }
    };
    service().send(cmd, {{"path", destination}, {"baked", buf.GetString()}}, {}, 0, std::move(bake));
}

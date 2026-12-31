String projectFile;
// settled leaves out what is not an edit: the open view, and action lists that are empty or come from a bank.
String studioState(bool settled = false)
{
    rapidjson::StringBuffer buf;
    rapidjson::Writer<rapidjson::StringBuffer> out(buf);
    out.StartObject();
    if (!settled)
    {
        out.Key("view");
        out.StartArray();
        out.Int(left);
        out.Int(tab);
        out.Bool(mix);
        out.Bool(lanes);
        out.Bool(sheet);
        out.EndArray();
    }
    out.Key("profile");
    out.String(profile.c_str());
    out.Key("preset");
    out.String(presetName.c_str());
    out.Key("normalize");
    out.Bool(normalize);
    out.Key("buses");
    out.StartObject();
    for (auto &[key, gain] : buses)
    {
        auto &c = channels[key];
        out.Key(key.c_str());
        out.StartArray();
        out.Double(gain);
        out.Double(c.route);
        out.Double(c.pan);
        out.Double(c.send);
        out.Bool(c.mute);
        out.Bool(c.solo);
        out.String(c.target.c_str());
        out.String(serializeChain(c.paths).c_str());
        out.EndArray();
    }
    out.EndObject();
    out.Key("presets");
    out.StartObject();
    for (auto &[key, paths] : presets)
    {
        out.Key(key.c_str());
        out.String(serializeChain(paths).c_str());
    }
    out.EndObject();
    out.Key("favourites");
    out.StartArray();
    for (auto &key : favourites)
        out.String(key.c_str());
    out.EndArray();
    out.Key("output");
    out.String(output.c_str());
    out.Key("voice");
    out.String(voice.c_str());
    out.Key("infinite");
    out.Bool(infinite);
    out.Key("actions");
    out.StartArray();
    for (auto &[index, list] : actions)
    {
        if (index < 0 || index >= int(events.size()))
            continue;
        if (settled && std::all_of(list.begin(), list.end(), [](const Action &a) { return a.fromBank; }))
            continue;
        out.StartArray();
        out.String(events[index].c_str());
        for (auto &a : list)
        {
            out.StartArray();
            out.String(a.kind.c_str());
            out.String(a.target.c_str());
            out.Double(a.delay);
            out.Double(a.value);
            out.Double(a.x);
            out.Double(a.y);
            out.EndArray();
        }
        out.EndArray();
    }
    out.EndArray();
    out.Key("clips");
    out.StartArray();
    for (auto &it : clips)
    {
        out.StartArray();
        out.String(it.name.c_str());
        for (auto value : {it.start, it.end, it.fadeIn, it.fadeOut, it.gain, it.pitch, it.random, it.delay, it.overlap,
                           it.weight, it.slip, it.stretch, it.highpass})
            out.Double(value);
        out.Int(it.loops);
        out.Int(it.shape);
        out.Bool(it.reverse);
        out.Bool(it.chosen);
        if (native.decode)
            out.Uint64(it.asset);
        out.EndArray();
    }
    out.EndArray();
    out.EndObject();
    return buf.GetString();
}
String baseline; // settled state after the last load or save
// False when nothing was written; notice says why.
bool saveStudio()
{
    if (projectFile.empty())
    {
        notice = "Open a Miles project, bank or WAV first. The preview settings are saved next to it.";
        return false;
    }
    auto file = fs::u8path(projectFile + ".reverberate.json");
    auto temp = file;
    temp += L".tmp";
    try
    {
        std::ofstream out(temp, std::ios::binary);
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out << studioState();
        out.close();
        if (!MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            throw Error("Cannot save the preview settings. The file beside the open file is locked or the folder is read only.");
        message = "Preview settings saved";
        baseline = studioState(true);
        return true;
    }
    catch (const std::exception &e)
    {
        notice = e.what();
    }
    return false;
}
void readStudio()
{
    struct Settle
    {
        Page &page;
        ~Settle()
        {
            page.baseline = page.studioState(true);
        }
    } settle{*this};
    std::ifstream in(fs::u8path(projectFile + ".reverberate.json"), std::ios::binary);
    if (!in)
        return;
    String json((std::istreambuf_iterator<char>(in)), {});
    J doc;
    doc.Parse(json.c_str());
    if (!doc.IsObject())
    {
        notice = "The saved preview settings of this file cannot be read, so the default ones are used. Save preview settings replaces them.";
        return;
    }
    if (doc.HasMember("view") && doc["view"].IsArray())
    {
        auto &v = doc["view"];
        if (v.Size() == 5 && v[0].IsUint() && v[0].GetUint() < 4 && v[1].IsUint() && v[1].GetUint() < 5 &&
            v[2].IsBool() && v[3].IsBool() && v[4].IsBool())
        {
            left = v[0].GetInt();
            tab = v[1].GetInt();
            mix = v[2].GetBool();
            lanes = v[3].GetBool();
            sheet = v[4].GetBool();
        }
    }
    if (doc.HasMember("profile") && doc["profile"].IsString())
    {
        profile = str(doc, "profile");
        profile = canonicalProfile(profile);
    }
    if (doc.HasMember("preset") && doc["preset"].IsString())
        presetName = str(doc, "preset");
    if (doc.HasMember("normalize") && doc["normalize"].IsBool())
        normalize = doc["normalize"].GetBool();
    if (doc.HasMember("presets") && doc["presets"].IsObject())
        for (auto entry = doc["presets"].MemberBegin(); entry != doc["presets"].MemberEnd(); ++entry)
            if (entry->value.IsString())
            {
                auto paths = parseChain(entry->value.GetString());
                if (!paths.empty())
                    presets[entry->name.GetString()] = std::move(paths);
            }
    if (doc.HasMember("favourites") && doc["favourites"].IsArray())
        for (auto &v : doc["favourites"].GetArray())
            if (v.IsString())
                favourites.insert(v.GetString());
    if (doc.HasMember("buses") && doc["buses"].IsObject())
        for (auto &[key, gain] : buses)
        {
            auto &rows = doc["buses"];
            if (!rows.HasMember(key.c_str()))
                continue;
            auto &v = rows[key.c_str()];
            if (!v.IsArray() || v.Size() != 8 || !v[0].IsNumber() || !v[1].IsNumber() || !v[2].IsNumber() ||
                !v[3].IsNumber() || !v[4].IsBool() || !v[5].IsBool() || !v[6].IsString() || !v[7].IsString())
                continue;
            auto paths = parseChain(v[7].GetString());
            if (paths.empty())
                continue;
            auto &c = channels[key];
            c.paths = std::move(paths);
            c.lane = c.slot = 0;
            gain = std::clamp(v[0].GetFloat(), gainFloorDb, key.empty() ? 0.f : gainCeilDb);
            c.route = std::clamp(v[1].GetFloat(), gainFloorDb, gainCeilDb);
            c.pan = std::clamp(v[2].GetFloat(), -1.f, 1.f);
            c.send = std::clamp(v[3].GetFloat(), gainFloorDb, gainCeilDb);
            c.mute = v[4].GetBool();
            c.solo = v[5].GetBool();
            c.target = v[6].GetString();
        }
    if (doc.HasMember("output") && doc["output"].IsString())
        output = str(doc, "output");
    if (doc.HasMember("voice") && doc["voice"].IsString())
        voice = str(doc, "voice");
    if (doc.HasMember("infinite") && doc["infinite"].IsBool())
        infinite = doc["infinite"].GetBool();
    if (doc.HasMember("actions") && doc["actions"].IsArray())
    {
        std::map<String, int> indices;
        for (int i = 0; i < int(events.size()); ++i)
            indices.emplace(events[i], i);
        for (auto &row : doc["actions"].GetArray())
        {
            if (!row.IsArray() || row.Empty() || !row[0].IsString())
                continue;
            auto pos = indices.find(row[0].GetString());
            if (pos == indices.end())
                continue;
            std::vector<Action> list;
            for (unsigned j = 1; j < row.Size(); ++j)
            {
                auto &a = row[j];
                if (!a.IsArray() || a.Size() != 6 || !a[0].IsString() || !a[1].IsString() || !a[2].IsFloat() ||
                    !a[3].IsFloat() || !a[4].IsFloat() || !a[5].IsFloat())
                    return;
                list.push_back({a[0].GetString(), a[1].GetString(), a[2].GetFloat(), a[3].GetFloat(), a[4].GetFloat(),
                                a[5].GetFloat()});
            }
            actions[pos->second] = std::move(list);
        }
    }
    std::set<size_t> assets;
    if (native.decode)
        for (auto &item : clips)
            assets.insert(item.asset);
    if (!doc.HasMember("clips") || !doc["clips"].IsArray())
        return;
    std::vector<Clip> loaded;
    for (auto &v : doc["clips"].GetArray())
    {
        if (!v.IsArray() || v.Size() != (native.decode ? 19u : 18u) || !v[0].IsString() || !v[14].IsInt() ||
            !v[15].IsInt() || !v[16].IsBool() || !v[17].IsBool())
            return;
        Clip it{v[0].GetString()};
        if (native.decode)
        {
            if (!v[18].IsUint64() || !assets.contains(v[18].GetUint64()))
                return;
            it.asset = v[18].GetUint64();
            if (!stock && it.asset < clips.size())
                it.file = clips[it.asset].file;
        }
        else
            it.file = projectFile;
        unsigned i = 1;
        for (auto field : {&it.start, &it.end, &it.fadeIn, &it.fadeOut, &it.gain, &it.pitch, &it.random, &it.delay,
                           &it.overlap, &it.weight, &it.slip, &it.stretch, &it.highpass})
        {
            if (!v[i].IsNumber() || std::abs(v[i].GetDouble()) > 24000)
                return;
            *field = v[i++].GetFloat();
        }
        if (it.start < 0 || (it.end <= it.start && (it.start != 0 || it.end != 0)) || it.end > 60 || it.stretch < .1f ||
            it.delay < 0 || it.delay > 60 || it.overlap < 0 || it.overlap > 1 || std::abs(it.pitch) > 24 ||
            std::abs(it.gain) > 96)
            return;
        it.loops = v[14].GetInt();
        it.shape = v[15].GetInt();
        it.reverse = v[16].GetBool();
        it.chosen = v[17].GetBool();
        loaded.push_back(std::move(it));
    }
    if (!loaded.empty())
        clips = std::move(loaded);
}

// Included in map_editor.cpp after the workflows it registers (editor anonymous namespace).
// Quick preset kinds other than entity: each applies through its own workflow.
namespace quick_presets_ui
{
// Sky presets: skybox.json ones plus one per installed map (map_sky_presets.hpp), all applied through the Skybox
// workflow (sky_camera, light_environment, sky props).
std::string first_sky_model(const std::string &raw)
{
    rapidjson::Document d;
    d.Parse(raw.c_str(), raw.size());
    if (d.HasParseError() || !d.IsObject() || !d.HasMember("sky_props") || !d["sky_props"].IsArray())
        return {};
    for (const auto &q : d["sky_props"].GetArray())
        if (q.IsObject() && q.HasMember("model") && q["model"].IsString())
            return q["model"].GetString();
    return {};
}
std::string sky_preset_json(const SkyPreset &p)
{
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> out(buffer);
    auto pairs = [&](const char *key, const std::vector<std::pair<std::string, std::string>> &list) {
        out.Key(key);
        out.StartObject();
        for (const auto &[k, v] : list)
        {
            out.Key(k.c_str());
            out.String(v.c_str());
        }
        out.EndObject();
    };
    out.StartObject();
    out.Key("name");
    out.String(p.name.c_str());
    out.Key("source");
    out.String(p.source.c_str());
    out.Key("description");
    out.String(p.description.c_str());
    out.Key("sky_props");
    out.StartArray();
    for (const auto &q : p.sky_props)
    {
        out.StartObject();
        out.Key("model");
        out.String(q.model.c_str());
        out.Key("offset");
        out.String(q.offset.c_str());
        out.Key("angles");
        out.String(q.angles.c_str());
        out.Key("modelscale");
        out.String(q.modelscale.c_str());
        out.EndObject();
    }
    out.EndArray();
    pairs("sky_camera", p.sky_camera);
    pairs("light_environment", p.light_environment);
    out.EndObject();
    return buffer.GetString();
}
const bool skybox_kind = register_kind(
    "skybox",
    {"Sky", "Sky",
     [](State &s, const qp::Preset &p) {
         auto &w = s.skybox_wf;
         w.presets_loaded = false;
         skybox_wf::load_presets(w);
         // Installed-map skies match by name; saved ones by the occurrence matching this preset's position among
         // equal names in its file.
         std::size_t nth = 0;
         if (!p.provided)
             for (auto &q : rt().lib.presets)
                 if (q.file == p.file && q.name == p.name && q.index < p.index)
                     ++nth;
         for (std::size_t i = 0; i < w.presets.size(); ++i)
             if (w.presets[i].generated == p.provided && w.presets[i].name == p.name && nth-- == 0)
             {
                 w.preset = int(i);
                 skybox_wf::apply(s, w.presets[i]);
                 s.status = w.status;
                 return;
             }
         s.status = "Skybox preset " + p.name + " is not in the Skybox list";
     },
     [](std::vector<qp::Preset> &list) {
         std::vector<std::string> sources;
         std::string category = "Skybox";
         bool first = true;
         for (auto &p : list)
             if (p.kind == "skybox")
             {
                 if (first)
                     category = p.category;
                 first = false;
                 sources.push_back(p.source);
                 if (p.thumbnail.empty())
                     p.thumbnail = first_sky_model(p.raw);
             }
         std::size_t index = 0;
         for (auto &sky : rsr::map::map_sky_presets(sources))
         {
             qp::Preset p;
             p.name = sky.name;
             p.category = category;
             p.kind = "skybox";
             p.source = sky.source;
             p.description = sky.description + ", " + std::to_string(sky.sky_props.size()) + " sky models";
             p.thumbnail = sky.sky_props.empty() ? std::string() : sky.sky_props.front().model;
             p.raw = sky_preset_json(sky);
             p.file = rsr::map::map_sky_presets_file();
             p.index = index++;
             p.provided = true;
             list.push_back(std::move(p));
         }
     },
     [] {
         rsr::map::map_sky_presets_request();
         return rsr::map::map_sky_presets_revision();
     },
     [] {
         std::size_t done = 0, total = 0;
         if (!rsr::map::map_sky_presets_progress(done, total))
             return std::string();
         return total ? "Reading the skies of installed maps, " + std::to_string(done) + " of " + std::to_string(total)
                      : std::string("Finding installed maps");
     }});
}

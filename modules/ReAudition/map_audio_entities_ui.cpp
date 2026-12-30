#include "formats/map_audio_entities.hpp"
#include "formats/map_audio_point.hpp"
#include "map_audio_sources.hpp"
#include "imgui.h"
#include "modules/ReBuild/map_number_fields.hpp"
#include "engine/ui_kit.hpp"
#include "foundation/map_vpk_source.hpp"
#include "formats/map_trigger_designer.hpp"
#include "misc/cpp/imgui_stdlib.h"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <map>
#include <set>
#include <tuple>
#include <unordered_map>
namespace rsr::map
{
namespace
{
using namespace std::chrono_literals;
// Entity lists rebuilt once per document state instead of every frame.
struct AudioCache
{
    const Editor *editor{};
    std::uint64_t revision{~std::uint64_t{0}};
    std::vector<std::pair<ObjectId, std::string>> audio, volumes, targets;
    std::vector<audio_zones::Definition> soundscapes; // defined in this map
    std::unordered_map<std::uint64_t, int> used;      // entities that play each event, by sound id
};
const AudioCache &audio_cache(const Editor &editor)
{
    static AudioCache c;
    if (c.editor == &editor && c.revision == editor.revision())
        return c;
    c.editor = &editor;
    c.revision = editor.revision();
    c.audio.clear();
    c.volumes.clear();
    c.targets.clear();
    c.used.clear();
    try
    {
        c.soundscapes = audio_zones::definitions(editor.document());
    }
    catch (const std::exception &)
    {
        // The soundscape definitions section reads them again and shows what is wrong.
        c.soundscapes.clear();
    }
    for (const auto &e : editor.document().entities)
    {
        auto cls = e.property("classname");
        auto target = e.property("targetname");
        if (!target.empty())
            c.targets.emplace_back(e.id, target);
        if (const auto *spec = find_audio_entity(cls))
        {
            std::set<std::uint64_t> heard;
            for (const auto &key : spec->event_keys)
                if (const auto event = e.property(key); !event.empty())
                    heard.insert(point_audio::sound_id(key == audio_client_event_key(cls)
                                                           ? point_audio::client_name(event)
                                                           : std::string_view(event)));
            for (const auto id : heard)
                ++c.used[id];
            auto label = e.property("targetname");
            if (label.empty())
                label = cls;
            c.audio.emplace_back(e.id, std::move(label));
        }
        if (audio_role_is(cls, AudioRole::Volume))
        {
            auto name = e.property("targetname");
            if (name.empty())
                name = "Volume " + std::to_string(e.id);
            c.volumes.emplace_back(e.id, std::move(name));
        }
    }
    return c;
}
bool xyz(const char *label, Vec3 &v)
{
    double a[] = {v.x, v.y, v.z};
    ImGui::TextUnformatted(label);
    ImGui::SetNextItemWidth(-1);
    if (!ImGui::InputScalarN((std::string("##") + label).c_str(), ImGuiDataType_Double, a, 3, nullptr, nullptr, "%.3f"))
        return false;
    v = {a[0], a[1], a[2]};
    return true;
}
std::string &value(AudioEntityDraft &d, std::string_view key)
{
    for (auto &kv : d.properties)
        if (kv.first == key)
            return kv.second;
    d.properties.emplace_back(key, "");
    return d.properties.back().second;
}
std::string value_or_empty(const AudioEntityDraft &d, std::string_view key)
{
    for (const auto &kv : d.properties)
        if (kv.first == key)
            return kv.second;
    return {};
}
void preview(MapAudioPanelState &s, std::size_t index)
{
    s.discard_preview = false;
    s.pending_preview_name = s.bank->assets.at(index).name;
    s.preview_job = std::async(std::launch::async, [bank = s.bank, index, seed = s.variant_seed] {
        return decode_miles_event(*bank, bank->assets.at(index), seed);
    });
}

// Another game folder in the settings makes every list of the installed game be read again.
void follow_game_folder(MapAudioPanelState &s)
{
    auto folder = watched_game_folder();
    // Replacing a running std::async future would block on it, so a running read finishes first.
    if (s.game_folder == folder || s.catalog_job.valid() || s.playback_job.valid() || s.library_job.valid() ||
        s.wave_job.valid())
        return;
    s.game_folder = std::move(folder);
    s.wave_reader.reset();
    s.waves.clear();
    s.catalog_started = s.playback_started = false;
    if (s.zones.folder.empty())
        s.library_started = false;
}
void poll_catalog(MapAudioPanelState &s)
{
    if (!s.catalog_started)
    {
        s.catalog_started = true;
        s.catalog_job = std::async(std::launch::async, index_game_audio_events);
    }
    if (s.catalog_job.valid() && s.catalog_job.wait_for(0s) == std::future_status::ready)
    {
        ++s.reads;
        try
        {
            s.catalog = s.catalog_job.get();
        }
        catch (const std::exception &e)
        {
            s.status = e.what();
        }
    }
}
#include "map_audio_pickers.inl"
// The key a pick in the sound list fills; empty when the class plays no event of its own.
std::string event_target(const MapAudioPanelState &s)
{
    std::string first;
    if (const auto *spec = find_audio_entity(s.draft.classname))
        for (const auto &f : spec->fields)
            if (f.kind == AudioFieldKind::Event)
            {
                std::string key(audio_field_key(s.draft, f));
                if (key == s.browse_key)
                    return key;
                if (first.empty())
                    first = std::move(key);
            }
    return first;
}
// A missing key stays absent until edited, including legacy event aliases.
void edit_field(MapAudioPanelState &s, const AudioField &f, const Editor *editor = nullptr,
                std::span<const std::string_view> choices = {})
{
    auto key = audio_field_key(s.draft, f);
    auto &props = s.draft.properties;
    auto it = std::find_if(props.begin(), props.end(), [&](const auto &kv) { return kv.first == key; });
    std::string v = it == props.end() ? std::string(f.initial) : it->second;
    ImGui::PushID(f.key.data());
    ImGui::TextUnformatted(f.label.data());
    ImGui::SetNextItemWidth(-1);
    bool changed = false;
    if (!choices.empty())
    {
        if (ImGui::BeginCombo("##choice", v.empty() ? "Engine default" : v.c_str()))
        {
            for (auto option : choices)
                if (ImGui::Selectable(option.data(), v == option))
                {
                    v = option;
                    changed = true;
                }
            ImGui::EndCombo();
        }
    }
    else if (f.kind == AudioFieldKind::Boolean)
    {
        bool b = point_audio::enabled(v);
        if (ImGui::Checkbox("##value", &b))
        {
            if (key == "enabled" && (lower(v) == "true" || lower(v) == "false"))
                v = b ? "true" : "false";
            else
                v = b ? "1" : "0";
            changed = true;
        }
    }
    else
        changed = ImGui::InputText("##value", &v);
    if (editor && f.kind == AudioFieldKind::Target && ImGui::BeginCombo("##targets", "Choose named entity"))
    {
        for (const auto &[id, name] : audio_cache(*editor).targets)
        {
            if (ImGui::Selectable((name + "##" + std::to_string(id)).c_str(), v == name))
            {
                v = name;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    if (changed)
    {
        value(s.draft, key) = v;
        s.dirty = true;
    }
    note(f.note);
    if (editor && !f.source.empty())
    {
        const bool browsing = s.browse_key == key;
        const bool rooms = f.source == "environment";
        if (rsr::ui::secondary_button(rooms ? "Choose environment" : "Choose soundscape", rsr::ui::Icon::Search,
                                      {-FLT_MIN, 0}))
        {
            s.browse_key = browsing ? std::string() : std::string(key);
            s.browse_filter.clear();
        }
        const auto &project = audio_cache(*editor).soundscapes;
        if (std::string chosen; s.browse_key == key && source_browser(s, f.source, v, project, chosen))
        {
            v = value(s.draft, key) = chosen;
            s.dirty = true;
            s.browse_key.clear();
        }
        source_facts(s, f.source, v, project);
    }
    if (f.kind == AudioFieldKind::Event)
    {
        play_button(s, v, key == audio_client_event_key(s.draft.classname));
        // The sound list at the bottom of the panel fills 1 key: the first, or the one chosen here.
        if (const auto *spec = find_audio_entity(s.draft.classname);
            spec && std::count_if(spec->fields.begin(), spec->fields.end(),
                                  [](const auto &x) { return x.kind == AudioFieldKind::Event; }) > 1)
        {
            ImGui::SameLine();
            if (rsr::ui::icon_button("##browse", rsr::ui::Icon::Search, "Fill this one from the sound list below",
                                     event_target(s) == key))
                s.browse_key = key;
        }
        if (key == audio_client_event_key(s.draft.classname) && v.size() > 63)
        {
            ImGui::SameLine();
            rsr::ui::status_dot(rsr::ui::Tone::Warn);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("The game reads only the first 63 characters of this name.");
        }
        event_facts(s, key == audio_client_event_key(s.draft.classname) ? point_audio::client_name(v)
                                                                        : std::string_view(v));
    }
    ImGui::PopID();
}
#include "map_audio_point_ui.inl"
void inspect(Editor &editor, MapAudioPanelState &s)
{
    if (editor.selection().size() != 1)
    {
        s.status = "Select one audio entity to inspect.";
        return;
    }
    AudioEntityDraft d;
    std::string e;
    auto id = editor.selection().front();
    if (inspect_audio_entity(editor.document(), id, d, e))
    {
        s.profile = nullptr;
        s.draft = std::move(d);
        s.inspected = id;
        s.revision = editor.revision();
        s.dirty = false;
        s.status = "Loaded audio entity.";
    }
    else
        s.status = e;
}
}
const MilesEventPlayback *audio_event_playback(const MapAudioPanelState &s, std::string_view event)
{
    const auto at = s.playback.find(point_audio::sound_id(event));
    return at == s.playback.end() ? nullptr : &at->second;
}
void read_audio_library(MapAudioPanelState &s)
{
    if (s.library_job.valid())
        return;
    s.library_started = true;
    s.library_job =
        std::async(std::launch::async, [folder = path_utf8(s.zones.folder)] { return audio_zones::read_library(folder); });
}
AudioEventCatalog index_game_audio_events()
{
    AudioEventCatalog out;
    const auto root = environment_game_folder();
    if (root.empty())
        return out;
    std::error_code error;
    const auto ship = root / "audio" / "ship";
    if (!fs::is_directory(ship, error))
        return out;
    for (const auto &entry : fs::directory_iterator(ship, error))
    {
        if (lower(path_text(entry.path().extension())) != ".mbnk")
            continue;
        try
        {
            sound_script::index_bank_names(entry.path(), out.index, out.names);
        }
        catch (const std::exception &e)
        {
            out.index.errors.push_back(path_text(entry.path().filename()) + "  " + e.what());
        }
    }
    std::sort(out.names.begin(), out.names.end());
    return out;
}
AudioEventProbe::Bank &AudioEventProbe::bank(std::size_t at)
{
    auto bank = banks_.find(at);
    if (bank == banks_.end())
    {
        const auto &file = catalog_.index.banks.at(at);
        Bank opened{open_audio_package(fs::path(std::u8string(file.begin(), file.end()))), {}};
        for (std::size_t i = 0; i < opened.package.assets.size(); ++i)
            if (const auto &a = opened.package.assets[i]; a.type == "miles_event")
                opened.events.emplace(point_audio::sound_id(std::string_view(a.name).substr(a.name.rfind('/') + 1)), i);
        bank = banks_.emplace(at, std::move(opened)).first;
    }
    return bank->second;
}
AudioClip AudioEventProbe::clip(std::string_view event)
{
    const auto id = point_audio::sound_id(event);
    if (const auto match = catalog_.index.matches.find(id); match != catalog_.index.matches.end())
        for (const auto at : match->second)
        {
            const auto &from = bank(at);
            if (const auto asset = from.events.find(id); asset != from.events.end())
                return decode_miles_event(from.package, from.package.assets.at(asset->second));
        }
    throw std::runtime_error("Sound event " + std::string(event) + " is not in an installed audio bank");
}
EventSound AudioEventProbe::sound(std::string_view event, std::string *why)
{
    const auto id = point_audio::sound_id(event);
    auto known = known_.find(id);
    if (known == known_.end())
    {
        std::pair<EventSound, std::string> result{EventSound::Missing, "event is not in an installed audio bank"};
        if (const auto match = catalog_.index.matches.find(id); match != catalog_.index.matches.end())
            for (const auto at : match->second)
            {
                try
                {
                    const auto &from = bank(at);
                    const auto &package = from.package;
                    const auto asset = from.events.find(id);
                    if (asset == from.events.end())
                        continue;
                    const auto level = miles_event_level(package, package.assets.at(asset->second));
                    level_[id] = std::max(level_[id], level);
                    result = {level > 0 ? EventSound::Audible : EventSound::Silent, {}};
                }
                catch (const std::exception &e)
                {
                    result = {EventSound::Unknown, e.what()};
                }
                if (result.first == EventSound::Audible)
                    break;
            }
        known = known_.emplace(id, std::move(result)).first;
    }
    if (why)
        *why = known->second.second;
    return known->second.first;
}
double AudioEventProbe::level(std::string_view event)
{
    sound(event);
    const auto found = level_.find(point_audio::sound_id(event));
    return found == level_.end() ? 0.0 : found->second;
}
std::vector<std::pair<ObjectId, std::string>> silent_audio_event_warnings(const Document &doc)
{
    std::vector<std::pair<ObjectId, std::string>> used, out;
    for (const auto &e : doc.entities)
        if (const auto *spec = find_audio_entity(e.property("classname")))
            for (const auto &key : spec->event_keys)
                if (auto event = e.property(key); !event.empty())
                    used.emplace_back(e.id, std::move(event));
    if (used.empty())
        return out;
    const auto catalog = index_game_audio_events();
    AudioEventProbe probe(catalog);
    std::set<std::pair<ObjectId, std::string>> reported;
    for (const auto &[id, event] : used)
        if (probe.sound(event) == EventSound::Silent && reported.emplace(id, event).second)
            out.emplace_back(id, "Audio entity " + std::to_string(id) + ": event " + event +
                                     " plays only silence and may mute other game sound; choose an audible event");
    return out;
}
MapAudioAction draw_map_audio_panel(Editor &editor, MapAudioPanelState &s, Vec3 camera, bool can_edit)
{
    namespace kit = rsr::ui;
    ImGui::PushID("map-audio-authoring");
    MapAudioAction action = MapAudioAction::None;
    poll_audio_sources(s);
    follow_game_folder(s);
    poll_catalog(s);
    poll_library(s);
    if (s.preview_job.valid() && s.preview_job.wait_for(0s) == std::future_status::ready)
    {
        try
        {
            auto clip = s.preview_job.get();
            if (!s.discard_preview)
            {
                if (!s.player)
                    s.player = std::make_unique<AudioPlayer>();
                s.player->play(clip);
                s.preview_name = s.pending_preview_name;
                s.status = "Previewing " + s.preview_name;
                for (const auto &w : clip.warnings)
                    s.status += " " + w;
            }
        }
        catch (const std::exception &e)
        {
            s.status = e.what();
        }
    }
    point_transport(s);
    // Follow the selection: a selected audio entity opens here for editing.
    if (editor.selection().size() == 1 && editor.selection().front() != s.inspected && !s.dirty)
    {
        AudioEntityDraft probe;
        std::string error;
        if (inspect_audio_entity(editor.document(), editor.selection().front(), probe, error))
        {
            inspect(editor, s);
            s.placing = false;
        }
    }
    if (s.inspected &&
        std::find(editor.selection().begin(), editor.selection().end(), s.inspected) == editor.selection().end() &&
        !s.dirty)
        s.inspected = 0;
    const auto *spec = find_audio_entity(s.draft.classname);
    // The panel follows the selection, so an audio entity that stays selected would take the armed box tool's place.
    const auto arm = [&] {
        s.inspected = 0;
        s.placing = true;
        if (const auto *armed = find_audio_entity(s.draft.classname);
            armed && armed->volume && !editor.selection().empty())
        {
            editor.clear_selection();
            action = MapAudioAction::Selected;
        }
    };
    // Type tiles: picking a type arms placement at once. Point classes follow the cursor as the editor's shared
    // hologram (the host takes the armed draft); volume classes are drawn as a box in the viewport. Picking the
    // type of the entity being edited places another one with its settings.
    ImGui::BeginDisabled(!can_edit);
    // As many columns as show every type's whole name.
    float widest = 1;
    for (const auto &item : audio_entity_catalog())
        widest = std::max(widest, ImGui::CalcTextSize(item.label.data(), item.label.data() + item.label.size()).x +
                                      (ImGui::GetStyle().FramePadding.x + ImGui::GetStyle().CellPadding.x) * 2);
    const int columns = std::max(1, int(ImGui::GetContentRegionAvail().x / widest));
    if (ImGui::BeginTable("audio-types", columns, ImGuiTableFlags_SizingStretchSame))
    {
        for (const auto &item : audio_entity_catalog())
        {
            ImGui::TableNextColumn();
            const bool active = s.draft.classname == item.classname;
            if (active)
                ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            if (ImGui::Button(item.label.data(), {-FLT_MIN, 0}))
            {
                if (!active)
                {
                    s.draft = default_audio_entity(item.classname, camera);
                    s.profile = nullptr;
                    s.dirty = false;
                }
                value(s.draft, "targetname") = "audio_" + std::to_string(editor.document().next_id);
                arm();
            }
            if (active)
                ImGui::PopStyleColor();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                ImGui::SetTooltip("%s", item.description.data());
        }
        ImGui::EndTable();
    }
    ImGui::EndDisabled();
    spec = find_audio_entity(s.draft.classname);
    ImGui::TextDisabled("%s", s.inspected            ? "Editing the selected entity. Drag its handles in the viewport."
                              : s.placing            ? "Drag a box in the viewport. Esc cancels."
                              : spec && spec->volume ? "Pick a type or a sound, then drag a box in the viewport."
                                                     : "Pick a type or a sound, then click in the viewport.");
    if (spec && !spec->note.empty())
    {
        kit::hint_box(std::string(spec->note).c_str(), kit::Tone::Warn, kit::Icon::Info);
        // The sound a soundscape stands for is its loop event, which a volume plays.
        std::string loop;
        for (const auto &f : spec->fields)
            if (f.source == "soundscape")
            {
                std::string name;
                for (const auto &[key, text] : s.draft.properties)
                    if (key == f.key)
                        name = lower(text);
                for (const auto &d : audio_cache(editor).soundscapes)
                    if (lower(d.name) == name)
                        loop = d.loop;
                if (const auto *d = s.library.soundscape(name); d && loop.empty())
                    loop = d->loop;
            }
        const auto *zone = audio_role_class(AudioRole::Volume);
        if (kit::secondary_button("Draw a volume with this sound", kit::Icon::Plus, {-FLT_MIN, 0},
                                  can_edit && zone && !loop.empty() && !zone->event_keys.empty()))
        {
            const auto origin = s.draft.origin;
            s.draft = default_audio_entity(zone->classname, origin);
            value(s.draft, "targetname") = "audio_" + std::to_string(editor.document().next_id);
            value(s.draft, zone->event_keys.front()) = loop;
            s.profile = nullptr;
            s.dirty = false;
            arm();
            spec = zone;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && loop.empty())
            ImGui::SetTooltip("Choose a soundscape that has a loop event first");
    }
    edit_field(s, {"targetname", "Name", "", AudioFieldKind::Text});
    if (audio_role_is(s.draft.classname, AudioRole::Floor))
    {
        ImGui::TextUnformatted("Linked soundscape volume");
        std::string caption = "Choose a volume...";
        const auto &cache = audio_cache(editor);
        if (s.draft.linked_volume)
        {
            caption = "Volume " + std::to_string(s.draft.linked_volume);
            for (const auto &[id, name] : cache.volumes)
                if (id == s.draft.linked_volume)
                {
                    caption = name;
                    break;
                }
        }
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##floor-volume", caption.c_str()))
        {
            if (ImGui::Selectable("Unlinked", !s.draft.linked_volume))
            {
                s.draft.linked_volume = 0;
                value(s.draft, "link_to_guid_0").clear();
                s.dirty = true;
            }
            for (const auto &[id, name] : cache.volumes)
            {
                if (ImGui::Selectable((name + "##" + std::to_string(id)).c_str(), s.draft.linked_volume == id))
                {
                    s.draft.linked_volume = id;
                    s.dirty = true;
                }
            }
            ImGui::EndCombo();
        }
    }
    auto engine_field = [](const AudioField &f) {
        return f.key.find("guid") != std::string_view::npos;
    };
    if (spec && spec->volume)
    {
        kit::prop_label("Show");
        if (ImGui::BeginCombo("##audio-profile", s.profile ? s.profile->label.data() : "All properties"))
        {
            if (ImGui::Selectable("All properties", !s.profile))
                s.profile = nullptr;
            for (const auto &p : audio_profiles())
                if (p.classname == spec->classname && ImGui::Selectable(p.label.data(), s.profile == &p))
                    s.profile = &p;
            ImGui::EndCombo();
        }
        if (s.profile && ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", s.profile->help.data());
    }
    if (spec)
        for (const auto &f : spec->fields)
        {
            if (s.profile &&
                std::find(s.profile->focus.begin(), s.profile->focus.end(), f.key) == s.profile->focus.end())
                continue;
            if (engine_field(f) || (s.draft.linked_volume && f.key == "link_to_guid_0"))
                continue;
            edit_field(s, f, &editor);
        }
    if (audio_role_is(s.draft.classname, AudioRole::Emitter))
        point_properties(s, &editor);
    if (kit::section_header(spec && spec->volume ? "Size and flags" : "Position and flags", -1, false))
    {
        if (spec && spec->volume)
        {
            s.dirty |= xyz("Minimum bounds", s.draft.minimum);
            s.dirty |= xyz("Maximum bounds", s.draft.maximum);
        }
        else
        {
            s.dirty |= xyz("Position", s.draft.origin);
            if (ImGui::Button("Use camera position", {-1, 0}))
            {
                s.draft.origin = camera;
                s.dirty = true;
            }
            edit_field(s, {"angles", "Angles (pitch yaw roll)", "0 0 0", AudioFieldKind::Text});
        }
        edit_field(s, {"spawnflags", "Spawn flags", "0", AudioFieldKind::Integer});
    }
    std::string why;
    const bool valid = validate_audio_entity_draft(s.draft, why);
    const bool stale = s.inspected && s.revision != editor.revision();
    if (s.inspected && s.dirty)
    {
        if (!valid)
            ImGui::TextColored({1, .72f, .3f, 1}, "%s", why.c_str());
        ImGui::BeginDisabled(!can_edit || !valid || stale);
        if (kit::primary_button("Apply changes", kit::Icon::Check, {-FLT_MIN, 0}))
        {
            if (edit_audio_entity(editor, s.inspected, s.draft, s.revision, why))
            {
                inspect_audio_entity(editor.document(), s.inspected, s.draft, why);
                s.revision = editor.revision();
                s.dirty = false;
                s.status = "Audio entity updated.";
                action = MapAudioAction::Changed;
            }
            else
                s.status = why;
        }
        ImGui::EndDisabled();
        if (stale && ImGui::Button("Reload from map", {-FLT_MIN, 0}))
        {
            s.dirty = false;
            inspect(editor, s);
        }
    }
    if (draw_audio_zones(editor, s, can_edit))
        action = MapAudioAction::Changed;
    const auto entries = audio_cache(editor).audio;
    if (kit::section_header("Audio entities in this map", int(entries.size()), false))
    {
        for (const auto &[id, name] : entries)
        {
            auto label = name + "##audio-" + std::to_string(id);
            if (ImGui::Selectable(label.c_str(), s.inspected == id))
            {
                editor.select(id);
                action = MapAudioAction::Selected;
                inspect(editor, s);
            }
        }
    }
    ImGui::PushID("audio-advanced");
    const bool advanced = kit::section_header("Advanced", -1, false);
    ImGui::PopID();
    if (advanced)
    {
        if (spec)
            for (const auto &f : spec->fields)
                if (engine_field(f) && !(s.draft.linked_volume && f.key == "link_to_guid_0"))
                    edit_field(s, f, &editor);
        if (spec && spec->volume && ImGui::TreeNode("Trigger filters and script flags"))
        {
            if (auto trigger = find_trigger_class(spec->classname))
                for (const auto &field : trigger->fields)
                {
                    if (field.key == "targetname" || field.key == "spawnflags")
                        continue;
                    if (std::any_of(spec->fields.begin(), spec->fields.end(),
                                    [&](const auto &f) { return f.key == field.key; }))
                        continue;
                    auto kind =
                        field.kind == TriggerFieldKind::Boolean ? AudioFieldKind::Boolean : AudioFieldKind::Text;
                    edit_field(s, {field.key, field.label, "", kind}, nullptr, field.choices);
                }
            ImGui::TreePop();
        }
        if (ImGui::TreeNode("All properties and outputs"))
        {
            int remove = -1;
            for (std::size_t i = 0; i < s.draft.properties.size(); ++i)
            {
                ImGui::PushID(int(i));
                ImGui::SetNextItemWidth(-28);
                s.dirty |= ImGui::InputText("##key", &s.draft.properties[i].first);
                ImGui::SameLine();
                if (ImGui::SmallButton("X"))
                    remove = int(i);
                ImGui::SetNextItemWidth(-1);
                s.dirty |= ImGui::InputText("##rawvalue", &s.draft.properties[i].second);
                ImGui::PopID();
            }
            if (remove >= 0)
            {
                s.draft.properties.erase(s.draft.properties.begin() + remove);
                s.dirty = true;
            }
            if (ImGui::Button("Add property / output"))
            {
                s.draft.properties.emplace_back("OnUser1", "");
                s.dirty = true;
            }
            ImGui::TreePop();
        }
        point_references(editor, s);
        if (ImGui::TreeNode("Sound bank file"))
        {
            ImGui::SetNextItemWidth(-1);
            ImGui::InputTextWithHint("##audio-bank", "Path to a .mbnk file", &s.bank_path);
            ImGui::BeginDisabled(s.bank_job.valid() || s.preview_job.valid());
            if (ImGui::Button("Load bank", {-1, 0}))
            {
                auto path = path_utf8(s.bank_path);
                s.bank_job = std::async(std::launch::async,
                                        [path] { return std::make_shared<Package>(open_audio_package(path)); });
            }
            ImGui::EndDisabled();
            ImGui::SetNextItemWidth(-1);
            ImGui::InputTextWithHint("##filter-events", "Filter events", &s.event_filter);
            if (s.bank && ImGui::BeginListBox("##audio-events", {-1, ImGui::GetFrameHeightWithSpacing() * 6}))
            {
                ImGuiListClipper clip;
                std::vector<std::size_t> rows;
                for (auto i : s.event_indices)
                    if (s.event_filter.empty() ||
                        lower(s.bank->assets[i].name).find(lower(s.event_filter)) != std::string::npos)
                        rows.push_back(i);
                clip.Begin(int(rows.size()));
                while (clip.Step())
                    for (int r = clip.DisplayStart; r < clip.DisplayEnd; ++r)
                    {
                        auto i = rows[std::size_t(r)];
                        if (ImGui::Selectable((s.bank->assets[i].name + "##" + std::to_string(i)).c_str(),
                                              s.event_index == i))
                            s.event_index = i;
                    }
                ImGui::EndListBox();
            }
            bool selected = s.bank && s.event_index < s.bank->assets.size();
            kit::prop_label("Variant seed");
            ImGui::InputScalar("##variant-seed", ImGuiDataType_U32, &s.variant_seed);
            ImGui::BeginDisabled(!selected || s.preview_job.valid() || s.bank_job.valid());
            if (ImGui::Button("Play selected"))
                preview(s, s.event_index);
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Stop"))
            {
                s.discard_preview = s.preview_job.valid();
                if (s.player)
                    s.player->stop();
                s.pending_reference.clear();
            }
            if (spec)
                for (const auto &field : spec->fields)
                    if (field.kind == AudioFieldKind::Event)
                    {
                        auto key = audio_field_key(s.draft, field);
                        ImGui::BeginDisabled(!selected);
                        if (ImGui::Button((std::string("Use as ") + field.label.data()).c_str(), {-1, 0}))
                        {
                            value(s.draft, key) = s.bank->assets[s.event_index].name;
                            s.dirty = true;
                        }
                        ImGui::EndDisabled();
                    }
            ImGui::TreePop();
        }
        // New entities are placed by picking their type above (cursor hologram or box draw), not at typed positions.
    }
    if (!s.status.empty())
        note(s.status);
    // Everything there is to pick from comes last, in the pane's own scrolling region.
    if (const auto key = event_target(s); !key.empty())
    {
        ImGui::Separator();
        std::string chosen;
        if (event_browser(s, audio_cache(editor).used, value_or_empty(s.draft, key), chosen) && can_edit)
        {
            value(s.draft, key) = chosen;
            if (s.inspected)
                s.dirty = true; // Apply changes writes it to the selected entity
            else
            {
                if (value_or_empty(s.draft, "targetname").empty())
                    value(s.draft, "targetname") = "audio_" + std::to_string(editor.document().next_id);
                arm();
            }
        }
    }
    ImGui::PopID();
    return action;
}
}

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
    std::vector<std::pair<ObjectId, std::string>> volumes, targets;
    struct Row
    {
        ObjectId id;
        std::string name, sound; // sound: the event it plays, when it has one
    };
    std::vector<Row> audio;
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
            std::string sound;
            for (const auto &key : spec->event_keys)
                if (const auto event = e.property(key); !event.empty())
                {
                    const auto name = key == audio_client_event_key(cls) ? point_audio::client_name(event)
                                                                         : std::string_view(event);
                    heard.insert(point_audio::sound_id(name));
                    if (sound.empty())
                        sound = name;
                }
            for (const auto id : heard)
                ++c.used[id];
            auto label = e.property("targetname");
            if (label.empty())
                label = cls;
            c.audio.push_back({e.id, std::move(label), std::move(sound)});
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
    rsr::ui::prop_label(label);
    if (!ImGui::InputScalarN((std::string("##") + label).c_str(), ImGuiDataType_Double, a, 3, nullptr, nullptr, "%.6g"))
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
// The field the open list of sounds, environments or soundscapes fills; null when no list is open.
const AudioField *browsed_field(const MapAudioPanelState &s)
{
    if (const auto *spec = find_audio_entity(s.draft.classname); spec && !s.browse_key.empty())
        for (const auto &f : spec->fields)
            if (audio_field_key(s.draft, f) == s.browse_key)
                return &f;
    return nullptr;
}
// The class has a field of this name; keys kept from other games have none, and no list.
bool browse_opens(const MapAudioPanelState &s, std::string_view key)
{
    const auto *spec = find_audio_entity(s.draft.classname);
    return spec && std::any_of(spec->fields.begin(), spec->fields.end(),
                               [&](const auto &f) { return audio_field_key(s.draft, f) == key; });
}
bool browsable(const AudioField &f)
{
    return f.kind == AudioFieldKind::Event || !f.source.empty();
}
// The sound a soundscape of this map or of the game stands for: its loop event.
std::string soundscape_loop(const MapAudioPanelState &s, const Editor &editor, std::string_view name)
{
    for (const auto &d : audio_cache(editor).soundscapes)
        if (lower(d.name) == lower(std::string(name)) && !d.loop.empty())
            return d.loop;
    const auto *d = s.library.soundscape(name);
    return d ? d->loop : std::string();
}
void browse(MapAudioPanelState &s, std::string_view key)
{
    s.browse_key = key;
    s.browse_filter.clear();
    s.browse_top = true;
}
// A missing key stays absent until edited, including legacy event aliases.
void edit_field(MapAudioPanelState &s, const AudioField &f, const Editor *editor = nullptr,
                std::span<const std::string_view> choices = {})
{
    namespace kit = rsr::ui;
    const std::string key(audio_field_key(s.draft, f));
    auto &props = s.draft.properties;
    auto it = std::find_if(props.begin(), props.end(), [&](const auto &kv) { return kv.first == key; });
    std::string v = it == props.end() ? std::string(f.initial) : it->second;
    ImGui::PushID(f.key.data(), f.key.data() + f.key.size());
    kit::prop_label(std::string(f.label).c_str());
    bool changed = false;
    const float side = kit::met().icon_button + ImGui::GetStyle().ItemSpacing.x;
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
    else if (editor && f.kind == AudioFieldKind::Target)
    {
        // Typed, or picked from the names in the map with the arrow of the same row.
        ImGui::SetNextItemWidth(-(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x));
        changed = ImGui::InputText("##value", &v);
        ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
        if (ImGui::BeginCombo("##targets", "", ImGuiComboFlags_NoPreview | ImGuiComboFlags_PopupAlignLeft))
        {
            const auto &targets = audio_cache(*editor).targets;
            if (targets.empty())
                ImGui::TextDisabled("Nothing in this map has a name yet");
            for (const auto &[id, name] : targets)
                if (ImGui::Selectable((name + "##" + std::to_string(id)).c_str(), v == name))
                {
                    v = name;
                    changed = true;
                }
            ImGui::EndCombo();
        }
    }
    else if (editor && browsable(f) && browse_opens(s, key))
    {
        const bool event = f.kind == AudioFieldKind::Event, sound = event || f.source == "soundscape";
        ImGui::SetNextItemWidth(-side * (sound ? 2 : 1));
        changed = ImGui::InputText("##value", &v);
        ImGui::SameLine();
        if (kit::icon_button("##browse", kit::Icon::Search, "Choose from the game's list"))
            browse(s, key);
        if (sound)
        {
            ImGui::SameLine();
            if (event)
                play_button(s, v, key == audio_client_event_key(s.draft.classname));
            else
                play_button(s, soundscape_loop(s, *editor, v));
        }
    }
    else
        changed = ImGui::InputText("##value", &v);
    if (changed)
    {
        value(s.draft, key) = v;
        s.dirty = true;
    }
    note(f.note);
    // The client copies these names of an emitter and of a volume into 64 bytes.
    const bool copied = key == audio_client_event_key(s.draft.classname) ||
                        (audio_role_is(s.draft.classname, AudioRole::Volume) &&
                         (browsable(f) || f.kind == AudioFieldKind::Target || key == "targetname"));
    if (copied && v.size() > 63)
        note("The game reads only the first 63 characters of this name.");
    ImGui::PopID();
}
// The chosen sound as in the list: play button, waveform, whether it loops. A click opens the list.
void chosen_sound(MapAudioPanelState &s, const AudioField &f, const Editor &editor)
{
    namespace kit = rsr::ui;
    const std::string key(audio_field_key(s.draft, f)), v = value_or_empty(s.draft, key);
    ImGui::PushID(f.key.data(), f.key.data() + f.key.size());
    kit::section_title("Sound");
    if (!v.empty())
    {
        const std::string event(key == audio_client_event_key(s.draft.classname) ? point_audio::client_name(v)
                                                                                 : std::string_view(v));
        const auto &used = audio_cache(editor).used;
        const auto at = used.find(point_audio::sound_id(event));
        if (sound_card(s, v, event, at == used.end() ? 0 : at->second, true, ImGui::GetContentRegionAvail().x,
                       sound_card_height()))
            browse(s, key);
        point_transport(s);
        if (!audio_event_playback(s, event) && !s.catalog.names.empty() && !s.catalog_job.valid() &&
            !s.catalog.index.matches.contains(point_audio::sound_id(event)))
            note("This event is not in the installed sound banks.");
    }
    if (kit::secondary_button(v.empty() ? "Choose a sound" : "Choose another sound", kit::Icon::Search, {-FLT_MIN, 0}))
        browse(s, key);
    note(f.note);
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
        s.browse_key.clear();
        s.browse_top = true;
        s.draft = std::move(d);
        s.inspected = id;
        s.revision = editor.revision();
        s.dirty = false;
        s.status.clear();
    }
    else
        s.status = e;
}
// Key of the sound the kind cannot do without and does not have yet; empty when nothing is missing.
std::string missing_choice(const MapAudioPanelState &s)
{
    const auto *spec = find_audio_entity(s.draft.classname);
    if (!spec || spec->require_any.empty() ||
        std::any_of(spec->require_any.begin(), spec->require_any.end(),
                    [&](auto key) { return !value_or_empty(s.draft, key).empty(); }))
        return {};
    return std::string(spec->require_any.front());
}
// The list of what a field can hold, with a play button beside everything that can be heard.
bool choose_list(const Editor &editor, MapAudioPanelState &s, const AudioField &f, std::string &chosen)
{
    namespace kit = rsr::ui;
    const bool sound = f.kind == AudioFieldKind::Event, rooms = f.source == "environment";
    const auto current = value_or_empty(s.draft, s.browse_key);
    kit::section_title(sound ? "Choose a sound" : rooms ? "Choose an environment" : "Choose a soundscape");
    const bool back = kit::secondary_button("Back to the settings", kit::Icon::ChevronLeft, {-FLT_MIN, 0});
    if (!rooms)
        point_transport(s);
    note(s.status);
    const bool picked = sound ? event_browser(s, audio_cache(editor).used, current, chosen)
                              : source_browser(s, f.source, current, audio_cache(editor).soundscapes, chosen);
    if (back)
    {
        s.browse_key.clear();
        s.browse_top = true;
        return false;
    }
    return picked;
}
void bank_file(MapAudioPanelState &s)
{
    namespace kit = rsr::ui;
    const auto *spec = find_audio_entity(s.draft.classname);
    note("Opens 1 Miles bank, plays its events and gives one to the sound being set up.");
    {
            ImGui::SetNextItemWidth(-1);
            ImGui::InputTextWithHint("##audio-bank", "Path to a .mbnk file", &s.bank_path);
            ImGui::BeginDisabled(s.bank_job.valid() || s.preview_job.valid());
            if (kit::secondary_button("Load bank", kit::Icon::Folder, {-FLT_MIN, 0}))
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
            if (kit::secondary_button("Play the selected event", kit::Icon::Play, {-FLT_MIN, 0}))
                preview(s, s.event_index);
            ImGui::EndDisabled();
            if (spec)
                for (const auto &field : spec->fields)
                    if (field.kind == AudioFieldKind::Event)
                    {
                        auto key = audio_field_key(s.draft, field);
                        ImGui::BeginDisabled(!selected);
                        if (kit::secondary_button("Use for the sound being set up", kit::Icon::Check, {-FLT_MIN, 0}))
                        {
                            s.whole_map = false;
                            s.browse_top = true;
                            value(s.draft, key) = s.bank->assets[s.event_index].name;
                            s.dirty = true;
                        }
                        ImGui::EndDisabled();
                    }
    }
}
// What belongs to the map and not to 1 sound.
void whole_map(Editor &editor, MapAudioPanelState &s, bool can_edit, MapAudioAction &action)
{
    namespace kit = rsr::ui;
    point_transport(s);
    note(s.status);
    // A copy: a pick below can change the map.
    const auto rows = audio_cache(editor).audio;
    if (kit::section_header("Sounds in this map", int(rows.size()), true))
    {
        if (rows.empty())
            note("None yet");
        const int row = pick_rows(
            s, rows.size(), true,
            [&](std::size_t i) {
                return std::tuple(rows[i].name, rows[i].sound,
                                  std::string(repeat_text(audio_event_playback(s, rows[i].sound))),
                                  s.inspected == rows[i].id);
            },
            [&](std::size_t i) {
                if (!rows[i].sound.empty())
                    note(rows[i].sound);
            });
        if (row >= 0)
        {
            s.dirty = false;
            editor.select(rows[std::size_t(row)].id);
            action = MapAudioAction::Selected;
            inspect(editor, s);
            s.placing = s.whole_map = false;
        }
    }
    if (draw_audio_zones(editor, s, can_edit))
        action = MapAudioAction::Changed;
    point_references(editor, s);
    if (kit::section_header("Sound bank file", -1, false))
        bank_file(s);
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
    poll_waves(s);
    // Follow the selection: a selected audio entity opens here for editing.
    if (editor.selection().size() == 1 && editor.selection().front() != s.inspected && !s.dirty)
    {
        AudioEntityDraft probe;
        std::string error;
        if (inspect_audio_entity(editor.document(), editor.selection().front(), probe, error))
        {
            inspect(editor, s);
            s.placing = s.whole_map = false;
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
    if (std::exchange(s.browse_top, false))
        ImGui::SetScrollY(0);
    if (!browsed_field(s))
    {
        const char *const tabs[] = {"Sound", "Whole map"};
        int tab = s.whole_map;
        if (kit::segmented("##audio-tab", &tab, tabs, 2, nullptr, nullptr, ImGui::GetContentRegionAvail().x))
            s.whole_map = tab == 1;
    }
    if (s.whole_map)
    {
        whole_map(editor, s, can_edit, action);
        ImGui::PopID();
        return action;
    }
    if (const auto *field = browsed_field(s))
    {
        // The list takes the whole panel, so it is never below the settings.
        std::string chosen;
        if (choose_list(editor, s, *field, chosen) && can_edit)
        {
            value(s.draft, s.browse_key) = chosen;
            s.browse_key.clear();
            s.browse_top = true;
            if (s.inspected)
                s.dirty = true; // Apply changes writes it to the selected entity
            else if (field->kind == AudioFieldKind::Event || missing_choice(s).empty())
            {
                if (value_or_empty(s.draft, "targetname").empty())
                    value(s.draft, "targetname") = "audio_" + std::to_string(editor.document().next_id);
                arm();
            }
        }
        ImGui::PopID();
        return action;
    }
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
    // A kind that needs a sound starts with the choice of the sound; there is nothing to place before that.
    if (s.placing && !s.inspected)
        if (const auto key = missing_choice(s); !key.empty())
        {
            s.placing = false;
            s.browse_key = key;
            if (browsed_field(s))
                browse(s, key);
            else
                s.browse_key.clear();
        }
    if (spec)
    {
        kit::section_title(std::string(spec->label).c_str());
        note(s.inspected ? "Editing the selected entity. Drag its handles in the viewport." : spec->description);
    }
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
                        name = text;
                loop = soundscape_loop(s, editor, name);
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
    const auto fields = spec ? spec->fields : std::span<const AudioField>{};
    // The settings that matter for this kind, or for the use picked below; the others are in the last fold.
    const auto main_field = [&](const AudioField &f) {
        return s.profile
                   ? std::find(s.profile->focus.begin(), s.profile->focus.end(), f.key) != s.profile->focus.end()
                   : !f.more;
    };
    const auto linked = [&](const AudioField &f) {
        return s.draft.linked_volume && f.key == audio_keys().floor_link;
    };
    if (spec && spec->volume)
    {
        kit::prop_label("Used for");
        if (ImGui::BeginCombo("##audio-profile", s.profile ? s.profile->label.data() : "Any use"))
        {
            if (ImGui::Selectable("Any use", !s.profile))
                s.profile = nullptr;
            for (const auto &p : audio_profiles())
                if (p.classname == spec->classname && ImGui::Selectable(p.label.data(), s.profile == &p))
                    s.profile = &p;
            ImGui::EndCombo();
        }
        if (s.profile)
            note(s.profile->help);
    }
    // 1. What is heard.
    for (const auto &f : fields)
        if (f.kind == AudioFieldKind::Event && main_field(f))
            chosen_sound(s, f, editor);
    if (audio_role_is(s.draft.classname, AudioRole::Emitter))
        client_sound(s);
    // 2. The few settings of the kind.
    kit::section_title("Settings");
    if (audio_role_is(s.draft.classname, AudioRole::Floor))
    {
        kit::prop_label("Volume");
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
        if (ImGui::BeginCombo("##floor-volume", caption.c_str()))
        {
            if (ImGui::Selectable("Unlinked", !s.draft.linked_volume))
            {
                s.draft.linked_volume = 0;
                value(s.draft, audio_keys().floor_link).clear();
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
        note("The soundscape volume this floor belongs to.");
    }
    bool any = audio_role_is(s.draft.classname, AudioRole::Floor);
    for (const auto &f : fields)
        if (f.kind != AudioFieldKind::Event && main_field(f) && !linked(f))
        {
            any = true;
            edit_field(s, f, &editor);
        }
    if (!any)
        note(fields.empty() ? "This kind has no settings of its own." : "This use has no settings besides the sound.");
    const bool path = audio_role_is(s.draft.classname, AudioRole::Emitter) && has_sound_path(s);
    if (path)
        sound_path(s);
    // 3. Into the map.
    const auto finish = [&](const char *id) {
        ImGui::PushID(id);
        std::string why;
        const bool valid = validate_audio_entity_draft(s.draft, why);
        const bool stale = s.inspected && s.revision != editor.revision();
        if (!valid)
        {
            ImGui::PushStyleColor(ImGuiCol_Text, kit::tone_color(kit::Tone::Warn));
            ImGui::TextWrapped("%s", why.c_str());
            ImGui::PopStyleColor();
        }
        if (s.inspected && s.dirty)
        {
            if (kit::primary_button("Apply changes", kit::Icon::Check, {-FLT_MIN, 0}, can_edit && valid && !stale))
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
            if (stale)
                note("The map changed since this entity was opened here.");
            if (kit::secondary_button("Reload from map", kit::Icon::Refresh, {-FLT_MIN, 0}))
            {
                s.dirty = false;
                inspect(editor, s);
            }
        }
        else if (!s.inspected)
        {
            if (kit::primary_button("Place in the map", kit::Icon::Plus, {-FLT_MIN, 0}, can_edit && valid))
            {
                value(s.draft, "targetname") = "audio_" + std::to_string(editor.document().next_id);
                arm();
            }
            note(s.placing              ? "Drag a box in the viewport. Esc cancels."
                 : spec && spec->volume ? "Then drag a box in the viewport. Esc cancels."
                                        : "Then click in the viewport. Esc cancels.");
        }
        ImGui::PopID();
    };
    finish("finish");
    note(s.status);
    // 4. Everything rare, in 1 fold.
    if (kit::section_header("More settings", -1, false))
    {
        edit_field(s, {"targetname", "Name", "", AudioFieldKind::Text});
        for (const auto &f : fields)
            if (f.kind == AudioFieldKind::Event || (!main_field(f) && !linked(f)))
            {
                // Its picture and list are above; here its name can be typed.
                auto row = f;
                if (f.kind == AudioFieldKind::Event)
                    row.label = "Event name";
                edit_field(s, row, &editor);
            }
        for (const auto &f : fields)
        {
            const auto text = value_or_empty(s.draft, audio_field_key(s.draft, f));
            if (text.empty() || !browsable(f))
                continue;
            ImGui::PushID(f.key.data(), f.key.data() + f.key.size());
            if (f.kind == AudioFieldKind::Event)
            {
                kit::section_title("How this sound plays");
                event_facts(s, audio_field_key(s.draft, f) == audio_client_event_key(s.draft.classname)
                                   ? point_audio::client_name(text)
                                   : std::string_view(text));
                note("Set by the sound event. A map entity cannot change these values.");
            }
            else
            {
                kit::section_title(f.source == "environment" ? "What this environment does"
                                                             : "What this soundscape does");
                source_facts(s, f.source, text, audio_cache(editor).soundscapes);
            }
            ImGui::PopID();
        }
        if (!path && audio_role_is(s.draft.classname, AudioRole::Emitter))
            sound_path(s);
        kit::section_title(spec && spec->volume ? "Size" : "Position");
        if (spec && spec->volume)
        {
            s.dirty |= xyz("From", s.draft.minimum);
            s.dirty |= xyz("To", s.draft.maximum);
        }
        else
        {
            s.dirty |= xyz("Position", s.draft.origin);
            if (kit::secondary_button("Use camera position", kit::Icon::Camera, {-FLT_MIN, 0}))
            {
                s.draft.origin = camera;
                s.dirty = true;
            }
            edit_field(s, {"angles", "Angles", "0 0 0", AudioFieldKind::Text, {}, "Pitch, yaw and roll in degrees."});
        }
        edit_field(s, {"spawnflags", "Spawn flags", "0", AudioFieldKind::Integer});
        if (audio_role_is(s.draft.classname, AudioRole::Emitter))
            other_emitter_keys(s, &editor);
        if (spec && spec->volume)
        {
            kit::section_title("Trigger filters and script flags");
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
        }
        kit::section_title("All properties and outputs");
        {
            int remove = -1;
            for (std::size_t i = 0; i < s.draft.properties.size(); ++i)
            {
                ImGui::PushID(int(i));
                // Key and value on 1 row.
                const float gap = ImGui::GetStyle().ItemSpacing.x,
                            room = ImGui::GetContentRegionAvail().x - kit::met().icon_button - gap * 2;
                ImGui::SetNextItemWidth(std::max(1.f, room * .45f));
                s.dirty |= ImGui::InputText("##key", &s.draft.properties[i].first);
                ImGui::SameLine();
                ImGui::SetNextItemWidth(std::max(1.f, room * .55f));
                s.dirty |= ImGui::InputText("##rawvalue", &s.draft.properties[i].second);
                ImGui::SameLine();
                if (kit::icon_button("##remove", kit::Icon::Trash, "Remove this property"))
                    remove = int(i);
                ImGui::PopID();
            }
            if (remove >= 0)
            {
                s.draft.properties.erase(s.draft.properties.begin() + remove);
                s.dirty = true;
            }
            if (kit::secondary_button("Add a property or output", kit::Icon::Plus, {-FLT_MIN, 0}))
            {
                s.draft.properties.emplace_back("OnUser1", "");
                s.dirty = true;
            }
        }
        if (s.inspected && s.dirty)
            finish("finish-more");
    }
    ImGui::PopID();
    return action;
}
}

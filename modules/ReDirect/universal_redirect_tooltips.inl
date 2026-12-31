/* ReDirect: the one path for hover help.
   Every control in the module calls tips::show (or tips::zone / tips::at for hand-drawn regions) right after
   it is submitted. Text is plain language; the shortcut is read from the key bindings (rsr::keys), never typed
   into the text, so a rebound key shows its new chord; a disabled control adds the reason it is off.
   Data-driven controls (clip types, clip settings, entity types, entity modes, animations) take their text
   from the data through tips::data. tips::frame_begin / frame_end wrap skit::draw: any control hovered this
   frame without help (or with empty help in its data) is reported once per control, so a new control cannot
   silently lack a tooltip. Requires ui::tooltip to accept disabled items (see hooks). Included inside namespace skit. */
namespace tips
{
// ---------------------------------------------------------------- text table
enum class Id : int
{
    // Header menus
    MenuFile,
    FileNew,
    FileNewMap,
    FileOpen,
    FileClose,
    FileSave,
    FileSaveAs,
    FileExport,
    MenuEdit,
    EditUndo,
    EditRedo,
    EditCopy,
    EditPaste,
    EditDuplicate,
    EditDelete,
    EditSettings,
    MenuAdd,
    AddActor,
    AddProp,
    AddPoint,
    AddTrigger,
    AddMarker,
    AddSceneTrack,
    AddClip,
    FileChip,
    FileChipDirty,
    StatusChip,
    NoticeDismiss,
    RegistryRetry,
    // Timeline
    TlStart,
    TlEnd,
    TlPlay,
    TlPause,
    TlPrevFrame,
    TlNextFrame,
    TlTime,
    TlSnap,
    TlFit,
    TlAddTrack,
    TlAddActorTrack,
    TlRuler,
    TlMarker,
    TlTrackHead,
    TlDeleteTrack,
    TlMute,
    TlUnmute,
    TlLane,
    TlClip,
    TlClipStart,
    TlClipEnd,
    TlClipGroup,
    Splitter,
    // Inspector and fields
    InsDelete,
    InsAddTrack,
    InsAddClip,
    InsClipType,
    InsSettings,
    InsAdvanced,
    InsMoreSettings,
    InsRemoveItem,
    InsUnset,
    InsReset,
    InsUseActorPosition,
    IdField,
    KvName,
    KvValue,
    KvRemove,
    KvAdd,
    EntityType,
    CharacterSettings,
    Model,
    PickModel,
    ModelSearch,
    Parent,
    ParentNone,
    Attachment,
    AttachmentOrigin,
    ProblemMarker,
    // Viewport
    VpCanvas,
    VpFrameAll,
    VpMove,
    VpTurn,
    VpHeld,
    // Side panel
    TabProperties,
    TabProblems,
    TabExport,
    ProblemRow,
    GameFilesSection,
    CheckGameFiles,
    EntityModeLabel,
    ExportRun,
    ExportPickFolder,
    ExportOpenFolder,
    ExportDone,
    ExportDoneProblems,
    // Gizmo (universal_redirect_gizmo.inl)
    GzSelect,
    GzMove,
    GzTurn,
    GzArrow,
    GzPlane,
    GzRing,
    GzThing,
    // Add animation (universal_redirect_animpicker.inl)
    AnimActor,
    AnimPlaysAs,
    AnimSearch,
    AnimRow,
    AnimAdd,
    AnimUse,
    // Editing (universal_redirect_edit.inl)
    DeleteConfirm,
    // Add picker (universal_redirect_catalog.inl)
    CatalogEntry,
    CatalogNoModel,
    CatalogGroup,
    CatalogSearch,
    CatalogAdvanced,
    CatalogMore,
    // Reference picker (id_combo)
    RefPick,
    RefNone,
    // Added by the integration
    FileInstall,
    ExportInstall,
    // Timeline buttons and the clip panel
    TlZoomIn,
    TlZoomOut,
    PanelAdd,
    PanelActor,
    PanelStart,
    PanelDuration,
    PanelMore,
    PanelLess,
    PanelBack,
    PanelPlace,
    PanelMenu,
    Count
};
/* Reasons a control is off. Passed by the caller when the reason depends on state; otherwise the table's own. */
enum class Why : int
{
    None,
    ListsLoading,
    SceneEmpty,
    ExportBusy,
    NothingToUndo,
    NothingToRedo,
    SelectSomething,
    SelectClip,
    SelectTrackOrClip,
    CopyFirst,
    CheckBusy,
    PickAnimation,
    PickThing,
    NoGameFolder,
    Count
};
struct Entry
{
    const char *text;
    const char *action = nullptr; // rsr::keys action id; its current chords are shown
    Why off = Why::None;           // shown only while the control is disabled
};
inline const char *why_text(Why w)
{
    static const char *const text[] = {
        "",
        "Waiting for the game's actor and clip lists to load",
        "The open scene is already empty",
        "A save or install is already running",
        "Nothing to undo",
        "Nothing to redo",
        "Select something first",
        "Select a clip first",
        "Select a track or a clip first",
        "Copy something first",
        "The game files are already being checked",
        "Pick an animation first",
        "Pick something in the list above first",
        "Set the game folder in Settings first",
    };
    static_assert(sizeof(text) / sizeof(*text) == std::size_t(Why::Count), "every reason needs text");
    return text[int(w)];
}
inline const Entry &entry(Id id)
{
    static const Entry table[] = {
        {"Create, open and save scenes"},
        {"Start a new, empty scene", nullptr, Why::ListsLoading},
        {"Pick a map file and start a scene whose actors stand on its real ground", nullptr, Why::ListsLoading},
        {"Open a saved scene", "redirect.open"},
        {"Close the scene and go back to an empty one", nullptr, Why::SceneEmpty},
        {"Save the scene", "redirect.save", Why::ListsLoading},
        {"Save the scene to a new file", nullptr, Why::ListsLoading},
        {"Save this scene as a mod in a folder you pick", nullptr, Why::ListsLoading},
        {"Undo, redo, copy, paste, duplicate and delete"},
        {"Undo the last change", "redirect.undo", Why::NothingToUndo},
        {"Redo the last change you undid", "redirect.redo", Why::NothingToRedo},
        {"Copy the selection", "redirect.copy", Why::SelectSomething},
        {"Paste what you copied", "redirect.paste", Why::CopyFirst},
        {"Copy the selected clip and place the copy right after it", "redirect.duplicate", Why::SelectClip},
        {"Delete the selection", "redirect.delete", Why::SelectSomething},
        {"Show the settings of the whole scene", nullptr, Why::ListsLoading},
        {"Add actors, props, nodes, trigger volumes, markers, tracks and clips"},
        {"Add an actor that takes part in the scene: pilots, soldiers, creatures, robots, weapons"},
        {"Add a model to the scene"},
        {"Add a node: a spot in the map that actors can move to or act at"},
        {"Add a trigger volume that starts the scene or an action when a player enters it"},
        {"Add a named mark on the timeline at the playhead"},
        {"Add a track for clips that are not tied to an actor: camera, effects and script"},
        {"Add a clip to the selected track at the playhead", nullptr, Why::SelectTrackOrClip},
        {"The scene file that is open"},
        {"This scene has unsaved changes", "redirect.save"},
        {"Show the problems found in this scene"},
        {"Hide this message"},
        {"Load the game's actor and clip lists again"},
        {"Go to the start", "redirect.to_start"},
        {"Go to the end", "redirect.to_end"},
        {"Play the scene", "redirect.play_pause"},
        {"Pause", "redirect.play_pause"},
        {"Go back 1 frame", "redirect.prev_frame"},
        {"Go forward 1 frame", "redirect.next_frame"},
        {"Time at the playhead"},
        {"Snap: dragged clips, markers and the playhead line up with the start, the end, the playhead, markers "
         "and clip edges, otherwise with whole frames. Hold Alt while dragging to place freely",
         "redirect.snap"},
        {"Fit the whole scene in the timeline. Ctrl+wheel zooms, Shift+wheel scrolls"},
        {"Add a timeline track for an actor, or a scene track"},
        {"Add a track for this actor so you can give it clips"},
        {"Click to move the playhead. Drag a marker to move it"},
        {"Marker: drag to move it, click to select it"},
        {"Click to select this track. Right-click for more"},
        {"Delete this track and its clips", "redirect.delete"},
        {"Leave this track out of the saved mod and dim it in the preview"},
        {"Put this track back into the saved mod"},
        {"Click to move the playhead here. Right-click to add a clip"},
        {"Drag to move this clip. Right-click for more"},
        {"Drag to change when this clip starts"},
        {"Drag to change when this clip ends"},
        {"Pick a clip to add"},
        {"Drag to resize the panels"},
        {"Delete", "redirect.delete"},
        {"Add a track for this actor so you can give it clips"},
        {"Add a clip to this actor's track at the playhead"},
        {"Change what this clip does"},
        {"Show or hide this clip's settings"},
        {"Settings that are rarely needed"},
        {"Add a setting that is not shown yet"},
        {"Remove this item"},
        {"Remove this setting"},
        {"Go back to the default value"},
        {"Use the actor's position at the playhead"},
        {"The name other parts of the scene use to refer to this. Starts with a lowercase letter; lowercase "
         "letters, digits and underscores only"},
        {"Name of this value"},
        {"Value"},
        {"Remove this value"},
        {"Add a name and value pair"},
        {"What kind of thing this is in the game"},
        {"The game preset this actor uses, including its model"},
        {"The model shown unless a clip changes it"},
        {"Browse the game's models"},
        {"Search models, or type a path and press Enter"},
        {"Attach this to another object so it moves with it"},
        {"Not attached to anything"},
        {"The point on the other object's model this is attached to"},
        {"The center of the object it is attached to"},
        {"Click to see the problem"},
        {"Click an object to select it. Drag to look around"},
        {"Show everything", "redirect.frame_all"},
        {"Drag to move it"},
        {"Drag to turn it"},
        {"Moves with what it is attached to or holding"},
        {"Settings of the selected item"},
        {"Problems found in this scene"},
        {"Save the scene as a mod, or install it to the game"},
        {"Click to select the item with this problem"},
        {"Show or hide the game file check"},
        {"Look up every model, sound and effect the scene uses in the game files", nullptr, Why::CheckBusy},
        {"The scene creates its actors and props while it plays. Some can only be added to the map "
         "itself; pick when that happens"},
        {"Save this scene as a mod in a folder you pick", nullptr, Why::ListsLoading},
        {"Choose a different folder to save the mod in"},
        {"Open the folder"},
        {"The last save or install finished"},
        {"The last save or install found problems. See Problems"},
        {"Select: click things to select them, drag 1 to move it on the ground"},
        {"Move: drag an arrow or a square to move the selection", "redirect.tool.move"},
        {"Rotate: drag a ring to turn the selection", "redirect.tool.turn"},
        {"Drag to move along this axis. Esc while dragging cancels"},
        {"Drag to move in this plane. Esc while dragging cancels"},
        {"Drag to turn around this axis. Esc while dragging cancels"},
        {"Click to select it. Shift+click or Ctrl+click adds or removes it. Drag to move it on the ground"},
        {"The actor whose animations are listed"},
        {"How the animation plays on the actor"},
        {"Search this actor's animations by name"},
        {"Click to preview it on the actor, double-click to add it, or drag it onto the timeline"},
        {"Add the chosen animation to the actor's track at the playhead", nullptr, Why::PickAnimation},
        {"Click to use it in this clip, drag it onto the timeline, or right-click to add it as a new clip", nullptr, Why::PickAnimation},
        {"Delete the selected items. Enter also confirms", "redirect.delete"},
        {"Click to add it to the scene"},
        {"Pick its model in the panel after adding it"},
        {"Show only this group"},
        {"Type to search by name"},
        {"Kinds the game makes by itself or that are invisible in a scene; most scenes never need them"},
        {"Show the advanced types too"},
        {"Pick the item this refers to"},
        {"Refer to nothing"},
        {"Save, then put this scene into the game's mods folder so it plays in game", nullptr, Why::NoGameFolder},
        {"Save, then put this scene into the game's mods folder so it plays in game", nullptr, Why::NoGameFolder},
        {"Zoom in around the playhead. Ctrl+wheel zooms around the mouse"},
        {"Zoom out around the playhead. Ctrl+wheel zooms around the mouse"},
        {"Add actors, props, camera shots, sounds, effects, nodes, triggers and events", nullptr, Why::ListsLoading},
        {"Who does this. Picking another actor moves the clip to that actor's track"},
        {"When the clip starts. It can move as far as the clips beside it"},
        {"How long the clip lasts. It can grow up to the next clip"},
        {"Show every setting of this clip"},
        {"Show only the main settings"},
        {"Back to the selection"},
        {"Pick a spot in the 3D view to place it"},
        {"Go to start, fit, snap, tracks and markers"},
    };
    static_assert(sizeof(table) / sizeof(*table) == std::size_t(Id::Count), "every control needs text");
    return table[int(id)];
}

// ---------------------------------------------------------------- audit
struct Audit
{
    int frame = -1;
    bool covered = false, blank = false, beforeDisabled = false;
    ImGuiID before = 0;
    float still = 0;
    ImVec2 mouse{-1, -1};
    std::set<ImGuiID> reported;
    std::vector<std::string> missing; // one line per control found without help, oldest first
};
inline Audit &audit()
{
    static Audit a;
    return a;
}
/* Controls found without help this session ("window, control id"); for diagnostics and tests. */
inline const std::vector<std::string> &missing()
{
    return audit().missing;
}

// ---------------------------------------------------------------- text
/* Help text from data: "help", then "description", then "about" (the registry's own words). */
inline std::string data(const V *spec)
{
    if (!spec || !spec->IsObject())
        return {};
    for (const char *k : {"help", "description", "about"})
        if (auto it = spec->FindMember(k); it != spec->MemberEnd() && it->value.IsString() &&
                                           it->value.GetStringLength())
            return it->value.GetString();
    return {};
}
/* The chords bound to a keys action, joined; empty when unbound or unknown. */
inline std::string chords(std::string_view action)
{
    if (action.empty() || ::rsr::keys::find(action) < 0 || ::rsr::keys::bindings(action).empty())
        return {};
    return ::rsr::keys::labels(action);
}
inline std::string compose(std::string_view text, std::string_view action, std::string_view off, bool disabled)
{
    std::string s(text);
    if (const auto k = chords(action); !k.empty())
        s.append("\n").append(k);
    if (disabled && !off.empty())
        s.append("\n").append(off);
    return s;
}
inline bool last_disabled()
{
    return (GImGui->LastItemData.ItemFlags & ImGuiItemFlags_Disabled) != 0;
}
/* A tooltip looks the same whatever paint and type the control under it sits in. */
inline void draw_tip(const std::string &text)
{
    ImGui::PushStyleColor(ImGuiCol_Text, ui::tok().text);
    ImGui::PushFont(ImGui::GetDefaultFont(), ImGui::GetStyle().FontSizeBase);
    ImGui::SetTooltip("%s", text.c_str());
    ImGui::PopFont();
    ImGui::PopStyleColor();
}

// ---------------------------------------------------------------- show
/* Help for the control submitted last. `off` is shown only while it is disabled. Empty text counts as missing. */
inline void show(std::string_view text, std::string_view action = {}, std::string_view off = {})
{
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        return;
    auto &a = audit();
    a.covered = true;
    if (text.empty())
    {
        a.blank = true;
        return;
    }
    draw_tip(compose(text, action, off, last_disabled()));
}
inline void show(Id id, Why off = Why::None)
{
    const auto &e = entry(id);
    show(e.text, e.action ? e.action : "", why_text(off != Why::None ? off : e.off));
}
/* Help for a part of the last control (a clip inside a lane, a marker on the ruler). */
inline void zone(bool inside, std::string_view text, std::string_view action = {})
{
    if (inside)
        show(text, action);
}
inline void zone(bool inside, Id id)
{
    if (inside)
        show(id);
}
/* Help for a hand-drawn region that is not the last control (handles and tags drawn over a canvas). The caller
   decides the mouse is over it; the tooltip waits for the mouse to rest like every other tooltip. */
inline void at(std::string_view text, std::string_view action = {})
{
    auto &a = audit();
    a.covered = true;
    if (text.empty())
    {
        a.blank = true;
        return;
    }
    const ImGuiContext &g = *GImGui;
    if (g.ActiveId != 0 || ImGui::IsAnyMouseDown() || a.still < g.Style.HoverDelayNormal)
        return;
    draw_tip(compose(text, action, {}, false));
}
inline void at(Id id)
{
    const auto &e = entry(id);
    at(e.text, e.action ? e.action : "");
}
/* Text of a table entry with a name in front, for rows that name their item ("Drag to move guard_1"). */
inline std::string named(Id id, std::string_view name)
{
    std::string s(entry(id).text);
    if (!name.empty())
        s.append("\n").append(name);
    return s;
}
/* Camera controls of the viewport, from the key bindings. */
inline std::string camera_text()
{
    std::string s(entry(Id::VpCanvas).text);
    std::string fly;
    for (const char *k : {"camera.forward", "camera.left", "camera.backward", "camera.right", "camera.up",
                          "camera.down"})
        if (const auto c = chords(k); !c.empty())
            fly.append(fly.empty() ? "" : " ").append(c);
    if (!fly.empty())
        s.append("\nFly with ").append(fly);
    if (const auto b = chords("camera.boost"); !b.empty())
        s.append(", hold ").append(b).append(" to go faster");
    return s;
}

/* The gizmo part under the mouse: `hot` as the shared map gizmo reports it (arrows 0-2, plane squares 3-5,
   rings by axis). */
inline Id gizmo_part(bool turning, int hot)
{
    return turning ? Id::GzRing : hot < 3 ? Id::GzArrow : Id::GzPlane;
}

// ---------------------------------------------------------------- data-driven
/* A clip type: its help from the registry, then whether it works in game and why not. */
inline std::string clip_text(const ClipType &t)
{
    std::string s = t.help;
    if (!t.status.empty() && t.status != "supported")
    {
        s.append(s.empty() ? "" : "\n").append(support_text(t.status));
        for (auto &r : t.reasons)
            s.append("\n").append(r);
    }
    return s;
}
inline void clip(const ClipType &t, std::string_view off = {})
{
    // No help in the registry counts as missing even when the support reasons have text.
    show(t.help.empty() ? std::string() : clip_text(t), {}, off);
}
/* An Add picker row: what clicking does, then the catalog's own detail and reason. */
inline std::string catalog_text(std::string_view detail, std::string_view reason, bool noModel)
{
    std::string s(entry(Id::CatalogEntry).text);
    for (std::string_view x : {detail, reason})
        if (!x.empty())
            s.append("\n").append(x);
    if (noModel)
        s.append("\n").append(entry(Id::CatalogNoModel).text);
    return s;
}
/* A setting described by a schema or registry spec. */
inline void setting(const V &spec)
{
    show(data(&spec));
}

// ---------------------------------------------------------------- frame
inline void frame_begin()
{
    auto &a = audit();
    const ImGuiContext &g = *GImGui;
    a.covered = a.blank = false;
    a.before = g.HoveredId;
    a.beforeDisabled = g.HoveredIdIsDisabled;
    const ImVec2 m = ImGui::GetIO().MousePos;
    a.still = (m.x == a.mouse.x && m.y == a.mouse.y) ? a.still + ImGui::GetIO().DeltaTime : 0.f;
    a.mouse = m;
}
inline void frame_end()
{
    auto &a = audit();
    const ImGuiContext &g = *GImGui;
    const bool ours = (g.HoveredId != 0 && g.HoveredId != a.before) || (g.HoveredIdIsDisabled && !a.beforeDisabled);
    if (!ours || g.ActiveId != 0 || (a.covered && !a.blank))
        return;
    const ImGuiID key = g.HoveredId ? g.HoveredId : ImHashStr(g.HoveredWindow ? g.HoveredWindow->Name : "");
    if (!a.reported.insert(key).second)
        return;
    char line[320];
    std::snprintf(line, sizeof line, "ReDirect: control without %s (window %s, id %08X)",
                  a.blank ? "help text in its data" : "a tooltip", g.HoveredWindow ? g.HoveredWindow->Name : "?",
                  unsigned(key));
    a.missing.emplace_back(line);
#ifdef _WIN32
    OutputDebugStringA((a.missing.back() + "\n").c_str());
#endif
}
} // namespace tips

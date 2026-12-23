#pragma once
#include "blender_bridge.hpp"
#include <functional>
#include <map>
#include <optional>
namespace rsr
{
// panel: right panel with the send list (default). side: right panel only.
// dock: bottom dock under the preview, send list in the right panel.
enum class BlenderLayout
{
    panel,
    side,
    dock
};
struct BlenderAnimationEntry
{
    std::string key, name, blocker;
    bool delta = false; // known before loading; loaded clips are checked again
    std::function<std::shared_ptr<const AnimationClip>()>
        load; // called on the transfer thread; captures only immutable data
};
struct BlenderPanelContext
{
    std::string name; // asset shown in the panel header
    std::shared_ptr<const ModelPreview> model;
    std::shared_ptr<const std::vector<BlenderAnimationEntry>> animations;
    std::shared_ptr<const AnimationClip> animation, base_animation; // as previewed
    std::string animation_key;
    unsigned lod = 0, skin = 0;
    std::map<unsigned, unsigned> bodies;
    bool viewmodel = false; // the model previews with a first-person arms companion
};
class ImGuiBlenderPanel
{
    struct Impl;
    std::unique_ptr<Impl> impl_;

  public:
    ImGuiBlenderPanel();
    ~ImGuiBlenderPanel();
    void configure(const fs::path &settings_directory);
    void set_context(BlenderPanelContext);
    const BlenderPanelContext &context() const;
    // Reveal the panel (Blender tab, or the bottom dock) and refresh the Blender connection.
    void show();
    // Connection, transfer and export options in their own window: needs no model and no particular module.
    void show_settings();
    void draw_settings(); // once per frame from the host, in every module
    BlenderLayout layout() const;
    void set_layout(BlenderLayout, bool persist = true);
    bool tab() const;
    void set_tab(bool blender, bool persist = true); // right panel: Blender or Inspector
    bool dock_open() const;
    void set_dock_open(bool);
    bool visible() const; // controls are on screen in the current layout
    bool busy() const;
    const std::string &executable() const;
    bool checked(const std::string &key) const;
    void set_checked(const std::string &key, bool);
    std::size_t checked_count() const;
    void check_all(bool);
    void draw_side();                          // right panel content: whole panel, or the send list in the dock layout
    std::optional<std::string> take_preview(); // sequence name clicked in the dock
    void draw_dock();                          // bottom dock controls
    // Completed status/error text for the host activity log.
    std::optional<std::string> update();
};
}

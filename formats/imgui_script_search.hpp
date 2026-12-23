#pragma once
#include "foundation/core.hpp"
#include <optional>
namespace rsr
{
struct ScriptSearchNavigation
{
    std::shared_ptr<const void> owner;
    std::size_t package = 0, asset = 0, line = 0, column = 0, matchBytes = 0;
};
class ImGuiScriptSearchPanel
{
    struct Impl;
    std::unique_ptr<Impl> impl_;

  public:
    ImGuiScriptSearchPanel();
    ~ImGuiScriptSearchPanel();
    ImGuiScriptSearchPanel(const ImGuiScriptSearchPanel &) = delete;
    ImGuiScriptSearchPanel &operator=(const ImGuiScriptSearchPanel &) = delete;
    void open();
    bool is_open() const;
    void cancel();
    // owner must keep the immutable package span alive. Navigation includes its
    // original owner so a caller can reject stale results after a session changes.
    std::optional<ScriptSearchNavigation> draw(std::shared_ptr<const void> owner, std::span<const Package> packages);
};
}

#pragma once
#include "foundation/core.hpp"
#include <array>
#include <variant>
namespace rsr
{
struct UiQuad
{
    std::string name;
    std::uint64_t texture_guid = 0;
    std::array<float, 2> position{}, size{}, uv0{}, uv1{1, 1};
    std::array<float, 4> color{1, 1, 1, 1};
    // Left, top, right and bottom UV insets, followed by per-axis scale
    // and minimum extent for the stretchable border.
    std::array<float, 8> slices{};
    std::uint32_t hash = 0;
    std::string blocker;
};
using UiArgumentValue = std::variant<std::monostate, bool, std::int32_t, float, std::array<float, 4>, std::string,
                                     std::uint64_t, std::int64_t>;
struct UiArgument
{
    std::string name, type_name;
    unsigned type = 0, value_offset = 0;
    std::uint16_t name_hash = 0;
    UiArgumentValue value;
    std::string blocker;
};
struct UiPreview
{
    std::string name, type;
    float width = 0, height = 0;
    std::vector<UiQuad> images;
    std::vector<UiArgument> arguments;
    // Atlas entries are actual independent sprites; they are not a compiled RUI layout.
    bool image_gallery = false, compiled_layout = false;
    std::string blocker;
};
UiPreview preview_ui(const Package &, const Asset &);
// Exact-name lookup among decoded UIMG tables; never guesses a layout or hash.
std::vector<UiQuad> find_ui_image(std::span<const Package>, std::string_view name);
ExportResult export_ui(const Package &, const Asset &);
void test_ui_preview();
}

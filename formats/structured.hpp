#pragma once
#include "foundation/core.hpp"
namespace rsr
{
struct StructuredPreview
{
    std::string name, format = "json", text;
    std::size_t fields = 0;
    std::vector<std::string> warnings;
};
bool structured_type(std::string_view type);
StructuredPreview preview_structured(const Package &, const Asset &);
StructuredPreview preview_structured(std::span<const Package>, const Package &, const Asset &);
ExportResult export_structured(const Package &, const Asset &);
ExportResult export_structured(std::span<const Package>, const Package &, const Asset &);
std::string structured_blocker(const Package &, const Asset &);
std::string structured_blocker(std::span<const Package>, const Package &, const Asset &);
void test_structured();
}

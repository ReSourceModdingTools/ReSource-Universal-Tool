#pragma once
#include "foundation/core.hpp"
#include <functional>
#include <unordered_map>
#include <utility>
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
// Finds the layout of settings by its GUID. Whoever reads many settings gives one that looks it up in an index
// (LayoutIndex); without one every asset of the packages is gone through for each.
using FindLayout = std::function<std::pair<const Package *, const Asset *>(std::uint64_t)>;
StructuredPreview preview_structured(std::span<const Package>, const Package &, const Asset &,
                                     const FindLayout &find = {});
// The first asset of every GUID in the packages, in their order; the packages stay as they are while it is used.
class LayoutIndex
{
    std::unordered_map<std::uint64_t, std::pair<const Package *, const Asset *>> first_;

  public:
    LayoutIndex() = default;
    explicit LayoutIndex(std::span<const Package> packages)
    {
        for (const auto &package : packages)
            for (const auto &asset : package.assets)
                first_.try_emplace(asset.guid, &package, &asset);
    }
    std::pair<const Package *, const Asset *> operator()(std::uint64_t guid) const
    {
        const auto at = first_.find(guid);
        return at == first_.end() ? std::pair<const Package *, const Asset *>{} : at->second;
    }
};
ExportResult export_structured(const Package &, const Asset &);
ExportResult export_structured(std::span<const Package>, const Package &, const Asset &);
std::string structured_blocker(const Package &, const Asset &);
std::string structured_blocker(std::span<const Package>, const Package &, const Asset &);
void test_structured();
}

#pragma once
#include "foundation/core.hpp"
namespace rsr
{
struct PortingSelection
{
    std::size_t package = 0, asset = 0;
};
// Writes an exclusive, bounded selection manifest. No extraction or port starts here.
fs::path write_porting_request(const fs::path &destination, std::span<const Package> packages,
                               std::span<const PortingSelection> selection, const fs::path &reader_executable);
void launch_porting_tool(const fs::path &executable, const fs::path &request);
}

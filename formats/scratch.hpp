#pragma once
#include "foundation/core.hpp"

namespace rsr
{
// Scratch files and folders RUT creates and removes itself. They are written down while they exist, so what a
// cancelled, crashed or killed run leaves behind is removed by a later run. Only paths a RUT process recorded are
// ever removed, and only while they still are the very file or folder it created; sweep_scratch also takes the temp
// folders of older versions that carry RUT's name and the id of a process that has ended.
// Never record the only copy of something, e.g. an old version kept to be put back on failure.
void own_scratch(const fs::path &created) noexcept;
// Creates an empty scratch folder in the temp folder that no other run uses, and records it. Two runs at the same time
// never share one, so neither can remove or replace the files of the other.
fs::path new_scratch_folder(std::string_view name);
// Removes the scratch of processes that no longer run. Runs by itself at the first own_scratch of a process.
void sweep_scratch() noexcept;
void test_scratch();
}

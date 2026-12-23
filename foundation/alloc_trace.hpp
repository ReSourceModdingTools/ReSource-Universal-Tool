#pragma once
// Optional allocation attribution (RUT_ALLOC_TRACE=<file prefix>, development builds only). Every C++ heap allocation
// and every D3D11 buffer/texture is tagged with its call stack while alive; alloc_trace_report writes the live bytes per
// call stack plus the process address-space split (heaps versus other private memory) to <prefix>.<n>.<label>.txt.
// Comparing two reports (for example after a map switch and after a fresh load) shows which code holds the difference.
#include <string_view>

namespace rsr
{
bool alloc_trace_enabled();
// Hooks D3D11 resource creation; call once before the first device of interest creates resources.
void alloc_trace_start();
void alloc_trace_report(std::string_view label);
} // namespace rsr

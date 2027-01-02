#pragma once
// ReIgnite (EFCT editor) page entry points, defined in universal_efct_editor_ui.inl
// (compiled by universal_efct_editor_ui.cpp) and called by universal.cpp.
#include "universal_internal.hpp"
namespace rsr
{
namespace universal_internal
{
namespace EfctEditorWorkspace
{
bool busy();
void request_edit(const std::string &package, const std::string &guid, std::uint32_t part = 0);
void finish_saves();
bool confirm_close(HWND owner);
void shutdown();
void collect(const State &st);
void capture_sample();
bool loading();
void draw(const State &st, ID3D11Device *device);
} // namespace EfctEditorWorkspace
} // namespace universal_internal
} // namespace rsr

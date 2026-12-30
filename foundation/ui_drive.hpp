#pragma once
// The GUI driver: `resource_universal.exe ui-drive <script.json>` runs the normal shell on a desktop of its own and
// works it with real window messages. tests/ui_drive/README.md describes the scripts.
// A program that was not started by ui-drive does nothing here: active() is false and every hook returns at once.
#include <functional>
#include <filesystem>
#include <string>
#include <vector>

struct HWND__;
struct IDropTarget;
namespace rsr::ui_drive
{
// The driver's own process: reads the script, starts and restarts RUT, writes the report. 0 passed, 1 failed, 2 not run.
int command(const std::vector<std::string> &args);
int self_test();

// ---- hooks of the driven shell (UI thread)
bool active() noexcept;
// First thing a GUI process does. Reads the environment ui-drive gave it; dialogs and pointer calls are answered by the
// script from here on.
void begin();
// The window exists and takes input. picture() writes the frame that was just drawn.
void attach(HWND__ *window, IDropTarget *drop, std::function<void(const std::filesystem::path &)> picture);
void frame_begin(); // before ImGui::NewFrame
void frame_end();   // the frame is drawn, before Present
void hint(const char *text); // tooltip of the last item
} // namespace rsr::ui_drive

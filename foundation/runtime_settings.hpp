#pragma once
// Lightweight declarations of the runtime settings store (implemented in settings.cpp); no core.hpp dependency.
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rsr
{
// Held from reading universal-settings.json to replacing it, so 2 savers never drop each other's keys.
inline std::mutex user_settings_mutex;
// Runtime settings store: universal-settings.json (path overridable by RUT_SETTINGS) layered over
// the shipped defaults/schema foundation/profiles/universal-settings-defaults.json. Read once per process,
// the same layering universal_worker.settings() applies for the Python side.
// Absent or null keys return std::nullopt; a present key of the wrong type throws.
std::optional<double> runtime_setting_number(std::string_view key);
// Number setting with the caller's documented fallback when neither file defines it.
double runtime_setting(std::string_view key, double fallback);
// Writes 1 number into the user's settings file and keeps everything else in it. runtime_setting() has the value from
// the next start on. False when the file could not be written.
bool save_runtime_setting(std::string_view key, double value);
// Switch setting; the fallback also for a value that is not true or false, as the workers read it.
bool runtime_setting_flag(std::string_view key, bool fallback);
// Diagnostic switches (RSR_*): the environment variable overrides, else the store's
// "environment" object. Same contract as std::getenv (nullptr when unset; stable pointer).
const char *env_setting(const char *name);
// Same contract as GetEnvironmentVariableW (length copied, required size incl. terminator, 0 if unset).
unsigned long env_setting_w(const wchar_t *name, wchar_t *buffer, unsigned long size);
// Owned text form for call sites that used _dupenv_s.
std::string env_setting_text(const char *name);
// Install layout shared with foundation/scripts/rut_paths.py: <root>/build/<exe>, Python scripts in <root>/scripts.
// Every native lookup of a shipped root script resolves through script_path.
std::filesystem::path install_root();
// The Python the workers run with: the chosen program when it works, else the one RUT ships, else one installed on this
// PC. Empty when none works; python_missing_text() then says what to do.
std::filesystem::path python_program(const std::filesystem::path &chosen);
bool python_works(const std::filesystem::path &program); // starts it once and checks its version and modules
std::string python_missing_text();
std::filesystem::path workspace_root(); // settings, projects, caches and logs, outside the source folders
// <workspace>/cache/<name>, made and tagged on first use: the cleanup keeps such a folder within its size, oldest
// files first. Only for folders whose every file can be made again.
std::filesystem::path cache_folder(const std::filesystem::path &name);
// The same for what does not depend on a workspace: 1 folder for all of them on this PC (rut_paths.SHARED_CACHE).
// RUT_SHARED_CACHE names another one.
std::filesystem::path shared_cache_folder(const std::filesystem::path &name);
std::vector<std::filesystem::path> tool_folders();
std::filesystem::path tool_folder(std::wstring_view name);
std::filesystem::path script_path(std::wstring_view name);
std::filesystem::path profile_path(const std::filesystem::path &relative); // empty when no level has it
}

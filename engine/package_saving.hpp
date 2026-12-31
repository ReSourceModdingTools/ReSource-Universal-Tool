#pragma once
// Saving a changed package from a window or the command line: whole, over the opened file, or as its next patch file.
// ReSearch and RePackage show the same choices and ask the same questions.
#include "formats/package_edit.hpp"
#include <optional>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace rsr
{
enum class PackageSave
{
    copy,
    next_patch,
    overwrite
};
// RePackage.exe as the settings name it.
fs::path pack_tool();
// The 3 menu entries. copy_keys: the keys shown beside the first one.
std::optional<PackageSave> package_save_items(bool enabled, const char *copy_keys = nullptr);
struct PackageSavePlace
{
    PackageSave how;
    fs::path folder; // empty when the opened file is replaced
};
// Asks where to save. A package the game loads before it reads the patch lists of mods is offered as a whole copy
// instead of a next patch file. chosen: the folder, when it is known already. Nothing when the user leaves a question.
std::optional<PackageSavePlace> ask_package_save(HWND owner, PackageSave how, const fs::path &package,
                                                 const fs::path &remember = {}, const fs::path &chosen = {});
struct SavedPackage
{
    fs::path file;
    std::string text; // what was written, for the message
};
SavedPackage save_edited_package(const EditedPackage &edited, const PackageSavePlace &place, const fs::path &packer = {});
// The game uses 1 patch list. When the patch lies in an installed mod, ReDeploy joins the lists of all mods. Returns
// what the user has to know, or nothing.
std::string join_patch_lists(const fs::path &patch);
}

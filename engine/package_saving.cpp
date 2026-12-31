#include "engine/package_saving.hpp"
#include "app/universal_internal.hpp"
#include "engine/imgui_gui_shared.hpp"
#include <imgui.h>
#include <rapidjson/document.h>

namespace rsr
{
fs::path pack_tool()
{
    return path_utf8(universal_internal::effective_pack_tool(universal_internal::state()));
}
std::optional<PackageSave> package_save_items(bool enabled, const char *copy_keys)
{
    std::optional<PackageSave> chosen;
    const auto about = [](const char *text) {
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", text);
    };
    if (ImGui::MenuItem("Save patched copy...", copy_keys, false, enabled))
        chosen = PackageSave::copy;
    about("The safe choice. Writes the whole package with your changes into a folder you choose.\n"
          "The original stays as it is.");
    if (ImGui::MenuItem("Save next patch file...", nullptr, false, enabled))
        chosen = PackageSave::next_patch;
    about("The small choice for a mod. Writes only what changed, as the next numbered file of the package,\n"
          "for example common(05).rpak. Choose the package folder of your mod. The game loads it on top of the original.");
    if (ImGui::MenuItem("Overwrite original (with backup)...", nullptr, false, enabled))
        chosen = PackageSave::overwrite;
    about("Changes the file itself. A backup is saved beside it first.\n"
          "Packages of the game are never overwritten, RUT offers a copy instead.");
    return chosen;
}
std::optional<PackageSavePlace> ask_package_save(HWND owner, PackageSave how, const fs::path &package,
                                                 const fs::path &remember, const fs::path &chosen)
{
    const auto name = package.filename().wstring();
    if (how == PackageSave::overwrite)
    {
        if (game_package_folder(package.parent_path()))
        {
            if (dialogs::message(owner, (name + L" belongs to the game and is not overwritten.\n\nSave a patched copy?").c_str(),
                                 L"Overwrite original RPak", MB_OKCANCEL | MB_ICONINFORMATION) != IDOK)
                return {};
            how = PackageSave::copy;
        }
        else if (dialogs::message(owner,
                                  (L"Overwrite this package?\n    " + package.wstring() +
                                   L"\n\nA backup is written beside it first. Its name ends in .bak and a number.")
                                      .c_str(),
                                  L"Overwrite original RPak", MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2) != IDOK)
            return {};
        else
            return PackageSavePlace{how, {}};
    }
    const auto folder = !chosen.empty() ? chosen : igui::pick_folder(owner,
                                    how == PackageSave::copy ? L"Save patched package copy"
                                                             : L"Save next patch file: package folder of a mod",
                                    remember);
    if (folder.empty())
        return {};
    if (how == PackageSave::next_patch && !loads_after_mods(package, folder))
    {
        const auto text = L"The game loads " + name +
                          L" before it reads the patch files of mods. It would not use the next patch file.\n\n"
                          L"Save the whole package instead?";
        if (dialogs::message(owner, text.c_str(), L"Save next patch file", MB_OKCANCEL | MB_ICONINFORMATION) != IDOK)
            return {};
        how = PackageSave::copy;
    }
    return PackageSavePlace{how, folder};
}
SavedPackage save_edited_package(const EditedPackage &edited, const PackageSavePlace &place, const fs::path &packer)
{
    if (place.how == PackageSave::overwrite)
    {
        const auto backup = overwrite_package(edited);
        return {edited.base.selected_path, "original RPak updated. Backup: " + path_text(backup)};
    }
    if (place.how == PackageSave::copy)
    {
        const auto file = save_package_copy(edited, place.folder);
        return {file, "patched copy saved: " + path_text(file)};
    }
    const auto saved = save_next_patch(edited, place.folder, packer);
    auto text = "next patch file saved: " + path_text(saved.file) + ". Listed in " + path_text(saved.catalogue.filename());
    if (const auto said = join_patch_lists(saved.file); !said.empty())
        text += ". " + said;
    return {saved.file, text};
}
std::string join_patch_lists(const fs::path &patch)
{
    const auto game = game_of_mod(patch.parent_path());
    if (game.empty())
        return {};
    std::string output, reason;
    try
    {
        universal_internal::process({"redeploy", "merge", "--game", path_text(game, false)}, {}, &output, nullptr);
        rapidjson::Document said;
        const auto begin = output.find('{');
        said.Parse(output.c_str() + (begin == output.npos ? output.size() : begin));
        if (!said.HasParseError() && said.IsObject() && said.HasMember("ok") && said["ok"].IsTrue())
            return {};
        if (!said.HasParseError() && said.IsObject() && said.HasMember("errors") && said["errors"].IsArray() &&
            !said["errors"].Empty() && said["errors"][0].HasMember("message"))
            reason = said["errors"][0]["message"].GetString();
    }
    catch (const std::exception &e)
    {
        reason = e.what();
    }
    return "The patch is saved, but the game does not know it yet, because the patch lists of your mods could not be joined" + (reason.empty() ? "" : ": " + reason) +
           ". Open ReDeploy and rebuild the shared files before you play";
}
}

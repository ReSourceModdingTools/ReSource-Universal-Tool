// VGUI Text Effects: gives the fonts of a mod's VGUI screens a glow, an outline or a shadow. The game draws every VGUI text with
// a UI widget that it asks for by name, and that widget knows no effects. A "vguiTextEffects" row in resource_requirements.json of
// an enabled mod says which widget draws the texts of 1 place in the font table: a copy of the game's own with the effect. Widgets
// take their values by name, so the copy gets the same ones. Text in all other fonts is drawn as before.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <detours.h>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include "foundation/guid.hpp"
#include "foundation/mod_packages.hpp"
#include "foundation/plugin_mods.hpp"
#include "foundation/plugin_output.hpp"

namespace
{
namespace fs = std::filesystem;
constexpr unsigned contract = 1;
constexpr const char *file = "ResourceVguiTextEffects.dll", *list = "vguiTextEffects";
constexpr std::size_t faceAt = 0x66; // place in the font table, in what the engine gives with a text

struct Effect
{
    std::string widget, stock; // the widget with the effect, and the one of the game that it is a copy of
    std::uint64_t guid = 0;
    std::atomic<std::uint64_t> drawn{0}, notLoaded{0}, otherWidget{0};
};
std::map<unsigned, std::unique_ptr<Effect>> effects; // by place in the font table, written at start only

using DrawText = void(const char *text, const char *widget, const unsigned char *values);
using FindAsset = const void *(std::uint64_t guid);
DrawText *drawText = nullptr;
FindAsset *findAsset = nullptr;

void drawWithEffect(const char *text, const char *widget, const unsigned char *values)
{
    std::uint16_t face;
    std::memcpy(&face, values + faceAt, sizeof(face));
    if (const auto found = effects.find(face); found != effects.end())
    {
        auto &effect = *found->second;
        if (effect.stock != widget)
        {
            if (!effect.otherWidget++)
                plugin_output::line("other_widget", {{"face", face}, {"widget", widget}, {"expected", effect.stock}},
                                    "this text keeps the game's widget and has no effect");
        }
        else if (!findAsset(effect.guid))
        {
            if (!effect.notLoaded++)
                plugin_output::line("widget_not_loaded", {{"face", face}, {"widget", effect.widget}},
                                    "the package of the mod is not loaded, so this text has no effect");
        }
        else
        {
            if (!effect.drawn++)
                plugin_output::line("first_text", {{"face", face}, {"widget", effect.widget}, {"text", text}});
            widget = effect.widget.c_str();
        }
    }
    drawText(text, widget, values);
}

LONG changeHook(LONG(WINAPI *change)(void **, void *))
{
    LONG error = DetourTransactionBegin();
    if (error != NO_ERROR)
        return error;
    error = DetourUpdateThread(GetCurrentThread());
    if (error == NO_ERROR)
        error = change(reinterpret_cast<void **>(&drawText), reinterpret_cast<void *>(drawWithEffect));
    if (error == NO_ERROR)
        return DetourTransactionCommit();
    DetourTransactionAbort();
    return error;
}
bool hooked = false;

void readEffects(const fs::path &game)
{
    const mod_packages::Log log = [](const std::string &text) { plugin_output::report(text); };
    std::vector<fs::path> mods;
    for (const auto &root : modfiles::findRoots(game, {}, log))
        if (root.mod)
            mods.push_back(root.path);
    mod_packages::readRows(mods, file, contract, list, log, [&](const mod_packages::Row &row) {
        const auto text = [&](const char *name) {
            const auto found = row.json.FindMember(name);
            return found != row.json.MemberEnd() && found->value.IsString() ? std::string(found->value.GetString()) : std::string();
        };
        const auto face = row.json.FindMember("face");
        auto effect = std::make_unique<Effect>();
        effect->widget = text("widget");
        effect->stock = text("stock");
        if (face == row.json.MemberEnd() || !face->value.IsUint() || face->value.GetUint() > 0xffff || effect->widget.empty() || effect->stock.empty())
            return plugin_output::warn("A row of %s in %s has no face, widget or stock and is left out", list, modfiles::text(row.file).c_str());
        effect->guid = rsr::string_to_guid("ui/" + effect->widget + ".rpak");
        const auto place = face->value.GetUint();
        plugin_output::line("effect", {{"face", place}, {"widget", effect->widget}, {"stock", effect->stock}, {"from", modfiles::text(row.file)}});
        const auto [at, added] = effects.try_emplace(place, std::move(effect));
        if (!added)
            return plugin_output::warn("2 mods use place %u of the font table. %s keeps it", place, at->second->widget.c_str());
        plugin_output::value("face_" + std::to_string(place), [found = at->second.get()] {
            return found->widget + " drawn " + std::to_string(found->drawn) + ", not loaded " + std::to_string(found->notLoaded) + ", other widget " +
                   std::to_string(found->otherWidget);
        });
    });
    plugin_output::value("effects", std::to_string(effects.size()));
}

void hook(const fs::path &executable)
{
    const modfiles::Code code(executable); // looked up in the game's file: the SDK changes the function starts in memory
    const auto image = reinterpret_cast<std::uint64_t>(GetModuleHandleW(nullptr));
    const auto find = [&](const char *name, const char *bytes) -> std::uint64_t {
        const auto found = code.find(bytes);
        if (!found)
            plugin_output::hook_failed(name, nullptr, "its byte pattern is not in this game exactly once");
        return found ? image + *found : 0;
    };
    const auto draw = find("draw text with a widget", "48 89 5C 24 08 55 56 57 41 54 41 55 41 56 41 57 48 81 EC 50 01 00 00 0F B6 35 ?? ?? ?? ?? 4C 8D 35");
    const auto asset = find("find a loaded asset", "8B D1 4C 8D 0D ?? ?? ?? ?? 81 E2 FF FF 03 00 8B C2 48 C1 E0 05 4E 8B 84 08 00 10 00 00 4C 3B C1 74");
    if (!draw || !asset)
        return;
    drawText = reinterpret_cast<DrawText *>(draw);
    findAsset = reinterpret_cast<FindAsset *>(asset);
    const auto error = changeHook(DetourAttach);
    hooked = error == NO_ERROR;
    if (hooked)
        plugin_output::hook_set("draw text with a widget", reinterpret_cast<const void *>(draw));
    else
        plugin_output::hook_failed("draw text with a widget", reinterpret_cast<const void *>(draw), "Detours error " + std::to_string(error));
}
}

extern "C" __declspec(dllexport) bool PluginInstance_OnLoad(const char *, const char *)
{
    try
    {
        plugin_output::start("ResourceVguiTextEffects");
        wchar_t path[32768]{};
        const auto length = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
        if (!length || length == std::size(path))
            throw std::runtime_error("Windows does not tell the path of the game");
        const fs::path executable(path);
        if (_wcsicmp(executable.filename().c_str(), L"r5apex.exe") != 0)
        {
            plugin_output::log("Nothing to do: this program draws no text");
            return true;
        }
        readEffects(executable.parent_path());
        if (effects.empty())
            plugin_output::log("Nothing to do: no enabled mod has fonts with effects");
        else
            hook(executable);
        return true;
    }
    catch (const std::exception &error)
    {
        plugin_output::warn("Not started: %s", error.what());
        return false;
    }
}

extern "C" __declspec(dllexport) bool PluginInstance_OnUnload()
{
    if (hooked)
        changeHook(DetourDetach);
    hooked = false;
    plugin_output::stop();
    return true;
}

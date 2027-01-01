#pragma once
#include <Windows.h>
#include <atomic>
#include <string>

// What the plugin has to say goes to the game's console and log. Until the SDK is connected only a debugger gets it.
namespace resource::materials
{
inline std::atomic<void (*)(bool warning, const char *text)> reportSink{};
inline void Say(bool warning, std::string text)
{
    while (!text.empty() && text.back() == '\n')
        text.pop_back();
    if (const auto sink = reportSink.load())
        sink(warning, text.c_str());
    else
        OutputDebugStringA(("[ResourceMaterial] " + text + "\n").c_str());
}
} // namespace resource::materials

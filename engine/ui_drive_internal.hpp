#pragma once
// Shared by the parts of the GUI driver: ui_drive.cpp (inside the driven shell), ui_drive_seam.cpp (dialogs, pointer and
// keyboard of the driven shell) and ui_drive_run.cpp (the process that runs the script).
#include "foundation/ui_drive.hpp"
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#undef GetObject // rapidjson has a member of this name
#include <rapidjson/document.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>
#include <chrono>
#include <memory>
#include <stdexcept>
#include <string_view>

namespace rsr::ui_drive
{
using Value = rapidjson::Value;
using Json = rapidjson::Document;
using Clock = std::chrono::steady_clock;

// A step that did not do what it says, with the reason a person would give.
struct Fail : std::runtime_error
{
    using std::runtime_error::runtime_error;
};
inline constexpr const wchar_t *kPipeVariable = L"RUT_UI_DRIVE";
inline std::wstring pipe_name(const std::wstring &base, bool editor)
{
    return L"\\\\.\\pipe\\" + base + (editor ? L"-editor" : L"-shell");
}
std::wstring wide(std::string_view text);
std::string narrow(std::wstring_view text);
std::filesystem::path full_path(const std::filesystem::path &path); // written as Windows hands paths out

// ---- reading and making JSON
inline const Value *member(const Value &v, const char *key)
{
    if (!v.IsObject())
        return nullptr;
    const auto it = v.FindMember(key);
    return it == v.MemberEnd() ? nullptr : &it->value;
}
inline std::string text_of(const Value &v)
{
    return v.IsString() ? std::string(v.GetString(), v.GetStringLength()) : std::string();
}
inline std::string text_at(const Value &v, const char *key, std::string_view missing = {})
{
    const auto *m = member(v, key);
    return m && m->IsString() ? text_of(*m) : std::string(missing);
}
inline double number_at(const Value &v, const char *key, double missing)
{
    const auto *m = member(v, key);
    return m && m->IsNumber() ? m->GetDouble() : missing;
}
inline bool bool_at(const Value &v, const char *key, bool missing)
{
    const auto *m = member(v, key);
    return m && m->IsBool() ? m->GetBool() : missing;
}
inline Value json_text(std::string_view s, Json &d)
{
    return Value(s.data(), rapidjson::SizeType(s.size()), d.GetAllocator());
}
inline void put(Value &o, const char *key, std::string_view s, Json &d)
{
    o.AddMember(rapidjson::StringRef(key), json_text(s, d), d.GetAllocator());
}
inline void put(Value &o, const char *key, Value v, Json &d)
{
    o.AddMember(rapidjson::StringRef(key), v, d.GetAllocator());
}
inline std::string json_line(const Value &v)
{
    rapidjson::StringBuffer b;
    rapidjson::Writer<rapidjson::StringBuffer> w(b);
    v.Accept(w);
    return {b.GetString(), b.GetSize()};
}

// ---- the seam: what the shell asks Windows for
namespace seam
{
void install(); // answers the calls of this program; other programs are never touched
void window(HWND window);
struct Pending
{
    unsigned long long number = 0;
    bool ui_thread = false;
    std::string text; // "file dialog 'Open a model'"
};
bool pending(Pending *out = nullptr);
// Answers the oldest open dialog. Throws Fail when the real dialog would not take the answer.
void answer(const Value &spec, Json &result);
void describe(Value &out, Json &d);              // the open dialogs
void opened(Value &out, Json &d);                // what the shell gave to Windows to open
void pointer(POINT screen);                      // where this program sees the pointer
POINT pointer();
void key(int vk, bool down);
bool key(int vk);
void apply_keyboard();                           // UI thread: the keyboard state Windows translates characters with
void mute();                                     // previews play, the PC's speakers stay silent
} // namespace seam
} // namespace rsr::ui_drive

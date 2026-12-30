#pragma once
// What a finished conversion was made from: the options it ran with and the files it read. A finished row counts as
// finished only while its output exists and none of that changed.
#include "foundation/core.hpp"
#include "rapidjson/document.h"
#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <string>
#include <vector>

namespace rsr::prepared_record
{
struct Input
{
    std::wstring path;
    std::uint64_t size = 0;
    std::int64_t time = 0;
    bool operator==(const Input &) const = default;
};
struct Record
{
    std::string options;
    std::vector<Input> inputs;
};
inline bool stat(const fs::path &path, Input &out)
{
    std::error_code ec;
    out.path = path.wstring();
    out.size = fs::file_size(path, ec);
    if (ec)
        return false;
    out.time = fs::last_write_time(path, ec).time_since_epoch().count();
    return !ec;
}
inline std::wstring lowered(std::wstring text)
{
    std::transform(text.begin(), text.end(), text.begin(), [](wchar_t c) { return wchar_t(std::towlower(c)); });
    return text;
}
// The source, the files beside it that belong to it (they share its name up to their first dot), and other files the
// options name.
inline Record make(const fs::path &source, std::string options, const std::vector<fs::path> &others = {})
{
    Record r{std::move(options), {}};
    auto add = [&](const fs::path &path) {
        Input input;
        if (stat(path, input) && std::find(r.inputs.begin(), r.inputs.end(), input) == r.inputs.end())
            r.inputs.push_back(std::move(input));
    };
    add(source);
    const auto stem = lowered(source.stem().wstring()) + L".";
    std::vector<fs::path> beside;
    std::error_code ec, entry;
    for (fs::directory_iterator it(source.parent_path(), ec), end; it != end && !ec; it.increment(ec))
        if (it->is_regular_file(entry) && lowered(it->path().filename().wstring()).starts_with(stem))
            beside.push_back(it->path());
    std::sort(beside.begin(), beside.end());
    for (const auto &path : beside)
        add(path);
    for (const auto &path : others)
        add(path);
    return r;
}
inline bool unchanged(const Record &r, const std::string &options)
{
    return !r.inputs.empty() && r.options == options && std::all_of(r.inputs.begin(), r.inputs.end(), [](const Input &was) {
        Input now;
        return stat(was.path, now) && now == was;
    });
}
inline bool holds(const Record &r, const std::string &options, const fs::path &output)
{
    std::error_code ec;
    return !output.empty() && fs::exists(output, ec) && unchanged(r, options);
}
template <class Text> // Text: path -> UTF-8
void save(const Record &r, rapidjson::Value &item, rapidjson::Document::AllocatorType &a, Text text)
{
    using V = rapidjson::Value;
    V inputs(rapidjson::kArrayType);
    for (const auto &input : r.inputs)
    {
        V one(rapidjson::kObjectType);
        one.AddMember("path", V(text(fs::path(input.path)).c_str(), a), a);
        one.AddMember("size", input.size, a);
        one.AddMember("time", input.time, a);
        inputs.PushBack(one, a);
    }
    item.AddMember("options", V(r.options.c_str(), a), a);
    item.AddMember("inputs", inputs, a);
}
template <class Path> // Path: UTF-8 -> path
Record load(const rapidjson::Value &item, Path path)
{
    Record r;
    if (!item.IsObject() || !item.HasMember("options") || !item["options"].IsString() || !item.HasMember("inputs") ||
        !item["inputs"].IsArray())
        return r;
    r.options = item["options"].GetString();
    for (const auto &one : item["inputs"].GetArray())
    {
        if (!one.IsObject() || !one.HasMember("path") || !one["path"].IsString() || !one.HasMember("size") ||
            !one["size"].IsUint64() || !one.HasMember("time") || !one["time"].IsInt64())
            return {}; // a damaged record proves nothing
        r.inputs.push_back({path(one["path"].GetString()).wstring(), one["size"].GetUint64(), one["time"].GetInt64()});
    }
    return r;
}
}

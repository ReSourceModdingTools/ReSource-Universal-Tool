#pragma once
// What the Packages lane holds to port: a resource-port-selection-v1 document with files, packages and assets.
#include "foundation/core.hpp"
#include "rapidjson/document.h"
#include <string>
#include <vector>

namespace rsr::port_selection
{
using Document = rapidjson::Document;
using Value = rapidjson::Value;
inline constexpr const char *kFields[] = {"files", "packages", "assets"};
inline constexpr const char *kEmpty = R"({"schema":"resource-port-selection-v1","files":[],"packages":[],"assets":[]})";

inline std::string text(const Value &v, const char *key)
{
    return v.IsObject() && v.HasMember(key) && v[key].IsString() ? v[key].GetString() : "";
}
// A selection with its 3 lists present. Throws when the text is not one.
inline Document parse(const std::string &source, const char *problem)
{
    Document d;
    d.Parse(source.c_str());
    if (d.HasParseError() || text(d, "schema") != "resource-port-selection-v1")
        throw Error(problem);
    auto &allocator = d.GetAllocator();
    for (const auto *field : kFields)
    {
        if (!d.HasMember(field))
            d.AddMember(Value(field, allocator), Value(rapidjson::kArrayType), allocator);
        if (!d[field].IsArray())
            throw Error(std::string("Selection field must be an array: ") + field);
    }
    return d;
}
// Files and packages are the same by path, assets by GUID; an asset without a GUID only equals its exact copy.
inline bool same(const Value &a, const Value &b)
{
    if (a.IsString() && b.IsString())
        return !_stricmp(a.GetString(), b.GetString());
    if (a.IsObject() && b.IsObject() && !text(a, "guid").empty())
        return text(a, "guid") == text(b, "guid");
    return a == b;
}
inline void add(Document &d, const char *field, const Value &item)
{
    for (const auto &old : d[field].GetArray())
        if (same(item, old))
            return;
    Value copy;
    copy.CopyFrom(item, d.GetAllocator());
    d[field].PushBack(copy, d.GetAllocator());
}
// Everything of a request that the selection does not hold yet; the older single "asset" counts as 1 of the assets.
inline void merge(Document &d, const Document &request)
{
    for (const auto *field : kFields)
        for (const auto &item : request[field].GetArray())
            add(d, field, item);
    if (request.HasMember("asset") && request["asset"].IsObject())
        add(d, "assets", request["asset"]);
}
// Adds packages to a list of paths, each 1 time. Those the list does not take come back; they stop none of the others.
inline std::vector<std::string> add_packages(Document &list, const std::vector<std::string> &paths, bool source)
{
    if (!list.IsArray())
        list.SetArray();
    std::vector<std::string> refused;
    for (const auto &path : paths)
    {
        const auto ext = path_utf8(path).extension().wstring();
        if (_wcsicmp(ext.c_str(), L".rpak") && (!source || _wcsicmp(ext.c_str(), L".vpk")))
        {
            refused.push_back(path);
            continue;
        }
        const Value item(path.c_str(), list.GetAllocator());
        bool held = false;
        for (const auto &old : list.GetArray())
            held |= same(item, old);
        if (!held)
            list.PushBack(Value(item, list.GetAllocator()), list.GetAllocator());
    }
    return refused;
}
// Takes the request out of its hand-over slot, so 1 request is handled once: a bad one is reported and gone, and
// the same file sent again later is a new request.
inline std::string take(std::string &slot)
{
    std::string request;
    request.swap(slot);
    return request;
}
}

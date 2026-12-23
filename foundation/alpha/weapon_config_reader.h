// Local RSX Alpha config inspection extension. RSX asset readers: r-ex and contributors.
// No third-party parser code copied. Deliberately reports ambiguous merges.
#pragma once
#include <string>
#include <vector>
#include <cmath>
#include <cstdlib>
#include <cctype>
#include <stdexcept>
#include <map>
#include <set>
#include <functional>
namespace AlphaConfig
{
struct Value
{
    std::string scope, key, value, source;
    int line = 0;
    bool ambiguous = false;
};
struct Document
{
    std::string name, text;
    std::vector<std::string> bases;
    std::vector<Value> values;
};
struct Token
{
    std::string text;
    int line;
    bool quoted = false;
};
inline Document Parse(std::string name, std::string text)
{
    if (text.starts_with("\xEF\xBB\xBF"))
        text.erase(0, 3);
    Document d;
    d.name = name;
    d.text = text;
    std::vector<Token> tokens;
    int line = 1;
    for (size_t i = 0; i < text.size();)
    {
        char c = text[i];
        if (c == '\0')
            throw std::runtime_error("Binary data is not a text config");
        if (isspace(static_cast<unsigned char>(c)))
        {
            if (c == '\n')
                ++line;
            ++i;
            continue;
        }
        if (i + 1 < text.size() && text.compare(i, 2, "//") == 0)
        {
            while (i < text.size() && text[i] != '\n')
                ++i;
            continue;
        }
        if (i + 1 < text.size() && text.compare(i, 2, "/*") == 0)
        {
            i += 2;
            while (i + 1 < text.size() && text.compare(i, 2, "*/"))
            {
                if (text[i] == '\n')
                    ++line;
                ++i;
            }
            if (i + 1 >= text.size())
                throw std::runtime_error("Unclosed comment");
            i += 2;
            continue;
        }
        Token t{"", line, c == '"'};
        if (c == '"')
        {
            ++i;
            bool closed = false;
            while (i < text.size())
            {
                c = text[i++];
                if (c == '"')
                {
                    closed = true;
                    break;
                }
                if (c == '\n')
                    ++line;
                if (c == '\\' && i < text.size() && (text[i] == '"' || text[i] == '\\'))
                    c = text[i++];
                t.text += c;
            }
            if (!closed)
                throw std::runtime_error("Unclosed quoted string");
        }
        else if (c == '{' || c == '}')
        {
            t.text = c;
            ++i;
        }
        else
        {
            while (i < text.size() && !isspace(static_cast<unsigned char>(text[i])) && text[i] != '{' && text[i] != '}')
                t.text += text[i++];
        }
        tokens.push_back(std::move(t));
    }
    std::vector<std::string> stack;
    for (size_t i = 0; i < tokens.size();)
    {
        auto key = tokens[i++];
        if (!key.quoted && key.text == "}")
        {
            if (stack.empty())
                throw std::runtime_error("Unexpected closing brace");
            stack.pop_back();
            continue;
        }
        if (i == tokens.size())
            throw std::runtime_error("Missing config value");
        auto value = tokens[i++];
        if (!value.quoted && value.text == "{")
        {
            stack.push_back(key.text);
            continue;
        }
        if (!value.quoted && value.text == "}")
            throw std::runtime_error("Missing scalar value");
        if (key.text == "#base")
        {
            if (!stack.empty())
                throw std::runtime_error("Nested include unsupported");
            d.bases.push_back(value.text);
            continue;
        }
        if (!key.text.empty() && (key.text[0] == '#' || key.text[0] == '['))
            throw std::runtime_error("Unsupported config directive/condition: " + key.text);
        std::string scope;
        for (auto &part : stack)
        {
            if (!scope.empty())
                scope += '/';
            scope += part;
        }
        d.values.push_back({scope, key.text, value.text, name, key.line, false});
    }
    if (!stack.empty())
        throw std::runtime_error("Unclosed config block");
    return d;
}
using Key = std::pair<std::string, std::string>;
using Values = std::map<Key, Value>;
using Fetch = std::function<Document(const std::string &, const std::string &)>;
inline Values Resolve(const Document &d, const Fetch &fetch, std::set<std::string> chain = {})
{
    if (!chain.insert(d.name).second)
        throw std::runtime_error("Config inheritance cycle: " + d.name);
    Values values;
    for (auto &base : d.bases)
        for (auto &pair : Resolve(fetch(d.name, base), fetch, chain))
        {
            auto [it, inserted] = values.emplace(pair);
            if (!inserted)
            {
                if (it->second.value != pair.second.value || pair.second.ambiguous)
                    it->second.ambiguous = true;
            }
        }
    Values local;
    for (const auto &v : d.values)
    {
        Key key{v.scope, v.key};
        auto [it, inserted] = local.emplace(key, v);
        if (!inserted && it->second.value != v.value)
            it->second.ambiguous = true;
    }
    for (auto &pair : local)
        values[pair.first] = pair.second;
    return values;
}
inline bool Seconds(const std::string &text, float &output)
{
    char *end = nullptr;
    output = strtof(text.c_str(), &end);
    return end != text.c_str() && !*end && std::isfinite(output) && output >= 0;
}
}

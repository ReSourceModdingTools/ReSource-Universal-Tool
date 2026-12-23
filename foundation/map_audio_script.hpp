#pragma once
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace rsr::map::sound_script
{
using Text = std::string_view;
struct Reference
{
    std::string name, source;
};
struct Results
{
    std::vector<Reference> refs;
    std::vector<std::string> unresolved;
    std::vector<std::string> banks;
    std::map<std::uint64_t, std::vector<std::size_t>> matches;
    std::vector<std::string> errors;
    std::size_t files{}, missing{}, skipped{};
};

// Argument offsets from the engine functions and the supplied vscripts' call sites
// (including recipient-specific forms in sh_gamemode_winterexpress.nut).
inline int argument(Text method)
{
    static const std::map<Text, int> methods{{"SetSoundName", 0},
                                             {"EmitSoundOnEntity", 1},
                                             {"EmitSoundOnEntityAfterDelay", 1},
                                             {"EmitSoundOnEntityWithSeek", 1},
                                             {"EmitSoundOnEntityWithTimeOffset", 1},
                                             {"EmitSoundOnEntityToTeam", 1},
                                             {"EmitSoundOnEntityToEnemies", 1},
                                             {"EmitSoundOnEntityToTeamExceptPlayer", 1},
                                             {"EmitSoundOnEntityOnlyToPlayer", 2},
                                             {"EmitSoundOnEntityExceptToPlayer", 2},
                                             {"EmitSoundOnEntityOnlyToPlayerWithSeek", 2},
                                             {"EmitSoundOnEntityExceptToPlayerWithSeek", 2},
                                             {"EmitSoundOnEntityOnlyToPlayerWithFadeIn", 2},
                                             {"EmitSoundAtPosition", 2},
                                             {"EmitSoundAtPositionAfterDelay", 2},
                                             {"EmitSoundAtPositionWithSeek", 2},
                                             {"EmitSoundAtPositionWithTimeOffset", 2},
                                             {"EmitSoundAtPositionOnlyToPlayer", 3},
                                             {"EmitSoundAtPositionExceptToPlayer", 3}};
    auto it = methods.find(method);
    return it == methods.end() ? -1 : it->second;
}

// Bounded, file-local candidate collection, never a script interpreter.
// Keep token views only while the caller owns the source buffer.
class Scanner
{
    using Index = std::size_t;
    struct Token
    {
        Text text;
        Index line, scope;
    };
    struct Range
    {
        Index first, last;
    };
    using Values = std::set<std::string>;
    std::vector<Token> tokens;
    std::vector<Index> parent{0};
    std::map<Text, std::vector<Index>> occurrences;
    std::map<Index, Index> functions;
    int budget{};
    bool incomplete{};
    Text at(Index i) const { return i < tokens.size() ? tokens[i].text : Text{}; }
    static bool word(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }
    void tokenize(Text s)
    {
        Index line = 1, scope = 0;
        for (Index i = 0; i < s.size();)
        {
            if (std::isspace(static_cast<unsigned char>(s[i])))
            {
                if (s[i++] == '\n')
                    ++line;
                continue;
            }
            if (s.substr(i, 2) == "//")
            {
                i = s.find('\n', i);
                continue;
            }
            if (s.substr(i, 2) == "/*")
            {
                auto end = s.find("*/", i + 2);
                if (end == s.npos)
                    break;
                line += std::count(s.begin() + i, s.begin() + end, '\n');
                i = end + 2;
                continue;
            }
            Index start = i, row = line;
            char c = s[i++];
            if (c == '"' || c == '\'')
            {
                while (i < s.size())
                {
                    if (s[i] == '\n')
                        ++line;
                    if (s[i++] == c)
                        break;
                    if (s[i - 1] == '\\' && i < s.size())
                        ++i;
                }
            }
            else if (word(c))
            {
                while (i < s.size() && word(s[i]))
                    ++i;
            }
            else if (i < s.size() && s[i] == '=' && Text("=!<>+-").find(c) != Text::npos)
                ++i;
            Text t = s.substr(start, i - start);
            if (t == "}")
                scope = parent[scope];
            if (word(c))
                occurrences[t].push_back(tokens.size());
            tokens.push_back({t, row, scope});
            if (t == "{")
            {
                parent.push_back(scope);
                scope = parent.size() - 1;
            }
        }
    }
    // Top-level commas only, including Source vector arguments.
    std::vector<Range> args(Index open) const
    {
        std::vector<Range> parts;
        int depth = 0;
        Index start = open + 1;
        for (Index i = start; i < tokens.size() && i - start < 2048; ++i)
        {
            auto t = at(i);
            if (!depth && (t == "," || t == ")"))
            {
                parts.push_back({start, i});
                if (t == ")")
                    return parts;
                start = i + 1;
            }
            else if (t == "(" || t == "[" || t == "{" || (t == "<" && i == start))
                ++depth;
            else if (t == ")" || t == "]" || t == "}" || (t == ">" && at(start) == "<"))
                --depth;
            if (depth < 0 || parts.size() > 64)
                break;
        }
        return {};
    }
    Values unknown()
    {
        incomplete = true;
        return {};
    }
    Values evaluate(Range r, int depth = 0)
    {
        auto [b, e] = r;
        if (b >= e || e - b > 256 || depth > 16 || --budget < 0)
            return unknown();
        int nesting = 0;
        Index plus = e, question = e;
        for (Index i = b; i < e; ++i)
        {
            auto t = at(i);
            if (t == "(" || t == "[")
                ++nesting;
            if (t == ")" || t == "]")
                --nesting;
            if (nesting)
                continue;
            if (t == "?" && question == e)
                question = i;
            if (t == ":" && question < e)
            {
                auto a = evaluate({question + 1, i}, depth + 1);
                auto other = evaluate({i + 1, e}, depth + 1);
                a.insert(other.begin(), other.end());
                if (a.size() > 64)
                    return unknown();
                return a;
            }
            if (t == "+" && plus == e)
                plus = i;
        }
        if (nesting || question < e)
            return unknown();
        if (plus < e)
        {
            auto left = evaluate({b, plus}, depth + 1), right = evaluate({plus + 1, e}, depth + 1);
            Values result;
            for (auto &a : left)
                for (auto &z : right)
                {
                    if (result.size() >= 64 || a.size() + z.size() > 1024)
                        return unknown();
                    result.insert(a + z);
                }
            return result;
        }
        if (at(b) == "(" && at(e - 1) == ")")
            return evaluate({b + 1, e - 1}, depth + 1);
        if (e != b + 1)
            return unknown();
        Text name = at(b);
        if (name.size() >= 2 && name.front() == '"' && name.back() == '"' &&
            name.find_first_of("\\\r\n") == Text::npos && name.size() <= 1026)
            return {std::string(name.substr(1, name.size() - 2))};
        if (name.empty() || !word(name.front()))
            return unknown();
        Values out;
        auto merge = [&](Range x) {
            auto v = evaluate(x, depth + 1);
            out.insert(v.begin(), v.end());
        };
        // Include possible branch assignments in the same function. A
        // parameter is traced to explicit same-file calls (e.g. sh_pathfinder_tt_common).
        auto function_of = [&](Index scope) {
            while (scope && !functions.contains(scope))
                scope = parent[scope];
            return scope;
        };
        auto fn = function_of(tokens[b].scope);
        for (Index i : occurrences.at(name))
        {
            if (i >= b)
                break;
            if (--budget < 0)
                return unknown();
            if (at(i - 1) == "." || function_of(tokens[i].scope) != fn)
                continue;
            // Do not leak declarations from a sibling block into this call.
            if (at(i - 1) == "string" || at(i - 1) == "local" || at(i - 1) == "var" || at(i - 1) == "const")
            {
                Index owner = tokens[b].scope;
                while (owner && owner != tokens[i].scope)
                    owner = parent[owner];
                if (owner != tokens[i].scope)
                    continue;
            }
            if (at(i + 1) == "+=" || at(i + 1) == "-=")
                return unknown();
            if (at(i + 1) != "=")
                continue;
            Index end = i + 2;
            while (end < tokens.size() && tokens[end].line == tokens[i].line && at(end) != ";" && at(end) != "}" &&
                   end - i < 260)
                ++end;
            if (at(end) == "+" || at(end) == "?")
                return unknown();
            merge({i + 2, end});
            if (out.size() > 64)
                return unknown();
        }
        if (fn)
        {
            Index method = functions.at(fn);
            auto params = args(method + 1);
            for (Index k = 0; k < params.size(); ++k)
                if (at(params[k].last - 1) == name)
                {
                    for (Index call : occurrences.at(at(method)))
                    {
                        if (--budget < 0)
                            return unknown();
                        if (at(call - 1) == "function" || at(call + 1) != "(")
                            continue;
                        auto actual = args(call + 1);
                        if (k < actual.size())
                            merge(actual[k]);
                        if (out.size() > 64)
                            return unknown();
                    }
                    if (out.empty())
                        return unknown();
                    return out;
                }
            if (!out.empty())
                return out;
            for (Index i : occurrences.at(name))
            {
                if (i >= b)
                    break;
                if (--budget < 0)
                    return unknown();
                if (tokens[i].scope || at(i + 1) != "=" || !(at(i - 1) == "const" || at(i - 2) == "const"))
                    continue;
                Index end = i + 2;
                while (end < tokens.size() && tokens[end].line == tokens[i].line && at(end) != ";")
                    ++end;
                if (at(end) == "+" || at(end) == "?")
                    return unknown();
                merge({i + 2, end});
            }
        }
        if (out.empty() || out.size() > 64)
            return unknown();
        return out;
    }

  public:
    void scan(Text source, Text file, Results &result)
    {
        if (source.find("Sound") == Text::npos)
            return;
        tokens.clear();
        parent.assign(1, 0);
        occurrences.clear();
        functions.clear();
        tokenize(source);
        for (Index i = 1; i < tokens.size(); ++i)
            if (at(i - 1) == "function" && at(i + 1) == "(" && word(at(i).front()))
            {
                auto p = args(i + 1);
                if (!p.empty() && at(p.back().last + 1) == "{" && p.back().last + 2 < tokens.size() &&
                    at(p.back().last + 2) != "}")
                    functions[tokens[p.back().last + 2].scope] = i;
            }
        for (Index i = 0; i < tokens.size(); ++i)
        {
            if (at(i + 1) != "(" || at(i - 1) == "function")
                continue;
            int k = argument(at(i));
            if (k < 0)
                continue;
            auto p = args(i + 1);
            std::string label = std::string(file) + ":" + std::to_string(tokens[i].line) + "  " + std::string(at(i));
            budget = 1024;
            incomplete = false;
            auto names = Index(k) < p.size() ? evaluate(p[k]) : unknown();
            for (auto &name : names)
                if (!name.empty())
                    result.refs.push_back({name, label});
            if (incomplete)
                result.unresolved.push_back(label);
        }
    }
};
}

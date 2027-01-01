// Checks game scripts from the command line: how they are built, without the game, or with the game's own compiler.
#include "modules/ReWire/script_check.hpp"
#include "foundation/squirrel_compile.hpp"
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>

namespace rsr::rewire
{
namespace fs = std::filesystem;
namespace
{
constexpr const char *usage =
    "script-check [--compile FOLDER --game-root GAME]\n"
    "Without --compile it reads script files from standard input, 1 path per line, and checks how they are built\n"
    "and whether the enums they declare have the members they read. After the path a tab and the sides that load the\n"
    "file may follow (SERVER,CLIENT,UI), and after another tab the word enums: then only its enums are looked at.\n"
    "With it the game's own compiler checks the scripts of a mod or script folder on every side.\n"
    "Prints JSON. Exit code 0: nothing wrong. 1: something wrong. 2: the check could not run.";

fs::path path_of(const std::string &text)
{
    return fs::path(std::u8string(text.begin(), text.end()));
}
std::string text_of(const fs::path &path)
{
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

struct Out
{
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> w{buffer};
    void text(const char *key, const std::string &value)
    {
        w.Key(key);
        w.String(value.data(), rapidjson::SizeType(value.size()));
    }
    void errors(const std::vector<Diagnostic> &found)
    {
        w.Key("errors");
        w.StartArray();
        for (const auto &one : found)
        {
            w.StartObject();
            text("side", one.vm);
            text("file", text_of(one.path));
            w.Key("line");
            w.Int(one.line);
            w.Key("column");
            w.Int(one.column);
            text("message", one.message);
            text("code", one.source);
            w.EndObject();
        }
        w.EndArray();
    }
    void print()
    {
        w.EndObject();
        std::cout << buffer.GetString() << '\n';
    }
};
} // namespace

int run_script_check(std::span<const std::string> args)
{
    CompileRequest request;
    for (std::size_t i = 0; i < args.size(); ++i)
    {
        if ((args[i] == "--compile" || args[i] == "--game-root") && i + 1 < args.size())
        {
            (args[i] == "--compile" ? request.workspace : request.game) = path_of(args[i + 1]);
            ++i;
        }
        else
            throw std::runtime_error(usage);
    }
    Out out;
    out.w.StartObject();
    if (!request.workspace.empty())
    {
        if (request.game.empty())
            throw std::runtime_error(usage);
        const std::atomic_bool cancel{false};
        const auto done = compile(request, cancel, [](const std::string &step) { std::cerr << step << std::endl; });
        bool passed = done.failure.empty();
        out.w.Key("sides");
        out.w.StartArray();
        for (const auto &side : done.contexts)
        {
            out.w.StartObject();
            out.text("side", side.vm);
            out.w.Key("ran");
            out.w.Bool(side.ran);
            out.w.Key("passed");
            out.w.Bool(side.passed);
            out.text("why", side.note);
            out.w.EndObject();
            passed = passed && side.passed;
        }
        out.w.EndArray();
        out.errors(done.diagnostics);
        out.text("failure", done.failure);
        out.print();
        return !done.failure.empty() ? 2 : passed ? 0 : 1;
    }
    std::vector<Diagnostic> found;
    std::vector<std::string> unread;
    std::vector<ScriptFile> files;
    int checked = 0;
    for (std::string line; std::getline(std::cin, line);)
    {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            continue;
        std::istringstream parts(line);
        std::string sides, only;
        std::getline(parts, line, '\t');
        std::getline(parts, sides, '\t');
        std::getline(parts, only, '\t');
        unsigned contexts = 0;
        for (const auto &[name, bit] : {std::pair{"SERVER", context_server}, {"CLIENT", context_client}, {"UI", context_ui}})
            if (("," + sides + ",").find("," + std::string(name) + ",") != std::string::npos)
                contexts |= bit;
        std::ifstream file(path_of(line), std::ios::binary);
        std::string text{std::istreambuf_iterator<char>(file), {}};
        if (!file.is_open() || file.bad())
        {
            unread.push_back(line);
            continue;
        }
        ++checked;
        if (only != "enums")
            for (auto &one : check_structure(text, path_of(line)))
                found.push_back(std::move(one));
        files.push_back({path_of(line), std::move(text), contexts});
    }
    for (auto &one : check_enums(files))
        found.push_back(std::move(one));
    out.w.Key("checked");
    out.w.Int(checked);
    out.w.Key("notRead");
    out.w.StartArray();
    for (const auto &one : unread)
        out.w.String(one.data(), rapidjson::SizeType(one.size()));
    out.w.EndArray();
    out.errors(found);
    out.print();
    return found.empty() && unread.empty() ? 0 : 1;
}
} // namespace rsr::rewire

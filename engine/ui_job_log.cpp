#include "engine/ui_job_log.hpp"
#include "engine/ui_kit.hpp"
#include "foundation/job_log.hpp"
#include "foundation/runtime_settings.hpp"
#include "foundation/spawn.hpp"
#include <imgui.h>
#include <rapidjson/document.h>
#include <shellapi.h>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <utility>
#include <string_view>
#include <thread>
#include <vector>

namespace rsr::ui::job_log
{
namespace
{
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

struct Line
{
    const char *text = nullptr; // the whole line, inside a block of Document::blocks
    std::uint32_t length = 0;
    std::uint16_t mark = 0, mark_length = 0, message = 0; // offsets in text
    bool problem = false;
    std::uint32_t pid = 0;
    int item = -1;
    std::string_view word() const { return {text + mark, mark_length}; }
    std::string_view said() const { return {text + message, length - message}; }
};
struct Item
{
    std::string kind, name;
    int parent = -1;
    std::uint32_t pid = 0;
    char state = 'r'; // r running, d done, f failed
};
struct Query
{
    bool problems = false;
    int item = -1;
    std::uint32_t pid = 0;
    std::string search; // lower case
    bool operator==(const Query &) const = default;
};
struct Row // 1 running item
{
    std::string text;
    bool still = false;
};
struct Status
{
    std::string id, tool, title, state, step, last, error, trouble;
    std::uint32_t pid = 0;
    std::uint64_t birth = 0;
    double seconds = 0, updated = 0, remaining = -1, still = 0;
    long long done = 0, total = 0, finished = 0, failed = 0;
    std::vector<Row> items;
    bool live() const { return state == "running" || state == "still"; }
};
struct Job
{
    std::string id, label, state;
};
struct Document
{
    std::deque<std::string> blocks;
    std::vector<Line> lines;
    std::vector<std::uint32_t> shown;
    std::vector<Item> items;
    std::vector<std::uint32_t> workers;
    std::size_t widest = 0;
    unsigned generation = 0; // changes when `shown` starts over
    // Only the reader uses what follows.
    std::uint64_t offset = 0;
    std::string rest;
    std::map<std::uint32_t, std::vector<int>> open;
    std::map<std::uint32_t, int> owner; // item a program or worker process works for
};

std::mutex mutex; // everything below, and the published part of a document
std::condition_variable wake;
std::shared_ptr<Document> document;
Query wanted;
Status status;
std::vector<Job> jobs;
std::string chosen, current; // chosen by the user; the one on show
std::vector<std::string> mine, running;
std::string over;                  // the last one that ended, until its end is known
std::uint64_t looks = 0, over_at = 0; // rounds of the reader
std::string seen;                  // job whose log was open
int full_frame = -1;               // frame of the last whole view
bool copy = false, copied = false;
std::string clipboard;
std::map<std::string, std::string> tools, actions; // id, and "id action", to what people call it
Clock::time_point drawn{};
bool begun = false;

double unix_now()
{
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}
std::string utf8(const fs::path &path)
{
    const auto text = path.u8string();
    return {reinterpret_cast<const char *>(text.data()), text.size()};
}
fs::path folder(const std::string &id)
{
    return workspace_root() / "logs" / id;
}
// Reads from offset to the end; other processes may write to, replace or delete the file meanwhile.
bool read_from(const fs::path &path, std::uint64_t offset, std::string &out)
{
    out.clear();
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER size{}, at{};
    at.QuadPart = LONGLONG(offset);
    bool ok = GetFileSizeEx(file, &size) && SetFilePointerEx(file, at, nullptr, FILE_BEGIN);
    // A long log comes in parts, so its first lines are on screen while the rest is read.
    if (ok && std::uint64_t(size.QuadPart) > offset)
    {
        out.resize(std::size_t(std::min<std::uint64_t>(std::uint64_t(size.QuadPart) - offset, 8u << 20)));
        DWORD got = 0;
        ok = ReadFile(file, out.data(), DWORD(out.size()), &got, nullptr) != 0;
        out.resize(ok ? got : 0);
    }
    CloseHandle(file);
    return ok;
}
std::string seconds(double value)
{
    char text[48];
    if (value < 60)
        std::snprintf(text, sizeof text, "%.0f s", value);
    else if (value < 3600)
        std::snprintf(text, sizeof text, "%d min %d s", int(value) / 60, int(value) % 60);
    else
        std::snprintf(text, sizeof text, "%d h %d min", int(value) / 3600, int(value) / 60 % 60);
    return text;
}
std::string text_of(const rapidjson::Value &object, const char *key)
{
    const auto found = object.FindMember(key);
    return found != object.MemberEnd() && found->value.IsString()
               ? std::string(found->value.GetString(), found->value.GetStringLength())
               : std::string();
}
double number_of(const rapidjson::Value &object, const char *key, double fallback = 0)
{
    const auto found = object.FindMember(key);
    return found != object.MemberEnd() && found->value.IsNumber() ? found->value.GetDouble() : fallback;
}
std::string sentence(std::string text)
{
    if (!text.empty() && text[0] >= 'a' && text[0] <= 'z')
        text[0] = char(text[0] - 32);
    return text;
}
// "studio compile pilot.qc" as "ReMDL: Compile model pilot.qc". A title starts with the id of its tool.
std::string job_name(const std::string &tool, std::string title)
{
    if (title.starts_with(tool) && (title.size() == tool.size() || title[tool.size()] == ' '))
        title.erase(0, tool.size() + 1);
    std::scoped_lock lock(mutex);
    const auto known = tools.find(tool);
    const std::string by = known == tools.end() ? sentence(tool) : known->second;
    if (title.empty())
        return by;
    const auto end = std::min(title.find(' '), title.size());
    const auto action = title.substr(0, end);
    if (const auto found = actions.find(tool + " " + action); found != actions.end())
        title.replace(0, end, found->second);
    else if (action.find_first_of("./:\\") == action.npos) // a word, not a file
        std::replace(title.begin(), title.begin() + std::ptrdiff_t(end), '-', ' ');
    return by + ": " + sentence(title);
}
Status read_status(const std::string &id)
{
    Status out;
    out.id = id;
    const auto [text, state] = rsr::job_log::read_status_file(folder(id));
    rapidjson::Document value;
    if (text.empty() || value.Parse(text.data(), text.size()).HasParseError() || !value.IsObject())
        return out;
    out.tool = text_of(value, "tool");
    if (out.tool.empty()) // ids are the time, the tool and the process
        if (const auto last = id.rfind('-'); last != id.npos && last > 16)
            out.tool = id.substr(16, last - 16);
    out.title = job_name(out.tool, text_of(value, "title"));
    out.state = state;
    out.step = text_of(value, "step");
    out.last = text_of(value, "last");
    out.error = text_of(value, "error");
    out.pid = std::uint32_t(number_of(value, "pid"));
    if (const auto at = value.FindMember("birth"); at != value.MemberEnd() && at->value.IsUint64())
        out.birth = at->value.GetUint64();
    out.seconds = number_of(value, "seconds");
    out.updated = number_of(value, "updated_unix");
    out.remaining = number_of(value, "remaining_seconds", -1);
    out.still = number_of(value, "still_seconds");
    out.done = (long long)number_of(value, "done");
    out.total = (long long)number_of(value, "total");
    out.finished = (long long)number_of(value, "finished");
    out.failed = (long long)number_of(value, "failed");
    if (const auto rows = value.FindMember("items"); out.live() && rows != value.MemberEnd() && rows->value.IsArray())
        for (const auto &row : rows->value.GetArray())
            if (row.IsObject())
            {
                const auto state = text_of(row, "state");
                out.items.push_back({text_of(row, "kind") + " " + text_of(row, "name") + " (" +
                                         seconds(number_of(row, "seconds")) +
                                         (number_of(row, "total") > 0
                                              ? ", " + std::to_string((long long)number_of(row, "done")) + " of " +
                                                    std::to_string((long long)number_of(row, "total"))
                                              : std::string()) +
                                         (state == "slow" ? ", slower than usual" : "") + ")",
                                     state == "still"});
            }
    if (out.state == "crashed")
        out.trouble = "The program closed before the job was finished. " +
                      (out.last.empty() ? std::string("It had not started on anything yet.") : "It was working on " + out.last + ".");
    else if (const auto rows = value.FindMember("failures");
             rows != value.MemberEnd() && rows->value.IsArray() && !rows->value.Empty())
    {
        const auto &row = rows->value[0]; // the first is the cause, later ones hold it
        if (row.IsObject())
            out.trouble = sentence(text_of(row, "kind") + " " + text_of(row, "name")) + " failed. " + sentence(text_of(row, "error"));
    }
    else if (out.state == "failed")
        out.trouble = out.error.empty() ? "The job failed without a message. The last lines of the log show where." : sentence(out.error);
    return out;
}

// ---------------------------------------------------------------- reading
bool one_of(std::string_view word, std::initializer_list<std::string_view> words)
{
    return std::find(words.begin(), words.end(), word) != words.end();
}
std::uint32_t number(std::string_view text)
{
    std::uint32_t value = 0;
    for (const char c : text)
    {
        if (c < '0' || c > '9')
            break;
        value = value * 10 + std::uint32_t(c - '0');
    }
    return value;
}
// The words before the first quote without the count, and the quoted name.
bool item_name(std::string_view text, std::string &kind, std::string &name)
{
    const auto open = text.find('"'), close = open == text.npos ? open : text.find('"', open + 1);
    if (close == text.npos || !open)
        return false;
    auto head = text.substr(0, open - 1);
    if (const auto space = head.rfind(' '); space != head.npos && space + 1 < head.size() &&
                                           head.find_first_not_of("0123456789/", space + 1) == head.npos)
        head = head.substr(0, space);
    kind = head;
    name = text.substr(open + 1, close - open - 1);
    return true;
}
// The marks of the log file as words of the view.
std::string_view shown_word(std::string_view word)
{
    static constexpr std::pair<std::string_view, std::string_view> words[] = {
        {"start", "started"}, {"fail", "failed"},  {"warn", "warning"}, {"still", "stuck"},   {"moves", "goes on"},
        {"lost", "stopped"},  {"run", "runs"},     {"exit", "closed"},   {"worker", "helper"}, {"out", "output"},
        {"info", "note"},     {"beat", "working"}, {"time", "times"}};
    for (const auto &[mark, shown] : words)
        if (word == mark)
            return shown;
    return word;
}
// Adds what a line says about items. New items and workers go to `document` at once, so the caller holds the lock.
void understand(Document &d, Line &line)
{
    const auto word = line.word(), said = line.said();
    line.problem = one_of(word, {"warn", "error", "fail", "lost", "still", "failed", "crashed"});
    if (word == "exit")
        if (const auto at = said.find("exit code "); at != said.npos)
            line.problem = said.substr(at + 10, 2) != "0 " && said.substr(at + 10) != "0";
    if (std::find(d.workers.begin(), d.workers.end(), line.pid) == d.workers.end())
        d.workers.push_back(line.pid);
    auto &open = d.open[line.pid];
    const auto inside = [&](std::uint32_t pid) {
        if (const auto found = d.open.find(pid); found != d.open.end() && !found->second.empty())
            return found->second.back();
        const auto found = d.owner.find(pid);
        return found == d.owner.end() ? -1 : found->second;
    };
    line.item = inside(line.pid);
    std::string kind, name;
    if (word == "start" && item_name(said, kind, name))
    {
        d.items.push_back({kind, name, line.item, line.pid, 'r'});
        line.item = int(d.items.size()) - 1;
        open.push_back(line.item);
    }
    else if (one_of(word, {"done", "fail", "lost", "still", "slow"}) && item_name(said, kind, name))
    {
        const auto same = [&](int i) { return d.items[std::size_t(i)].kind == kind && d.items[std::size_t(i)].name == name; };
        auto *stack = &open;
        auto found = std::find_if(open.rbegin(), open.rend(), same);
        if (found == open.rend()) // the owner writes about items of its workers
            for (auto &[pid, other] : d.open)
                if (const auto there = std::find_if(other.rbegin(), other.rend(), same); there != other.rend())
                {
                    stack = &other;
                    found = there;
                    break;
                }
        if (found != stack->rend())
        {
            line.item = *found;
            if (word != "still" && word != "slow")
            {
                d.items[std::size_t(*found)].state = word == "done" ? 'd' : 'f';
                stack->erase(std::next(found).base());
            }
        }
    }
    else if (word == "run" && said.starts_with("process "))
        d.owner[number(said.substr(8))] = line.item;
    else if (word == "worker")
        if (const auto at = said.rfind(' '); at != said.npos)
            d.owner[line.pid] = line.item = inside(number(said.substr(at + 1)));
}
bool holds(std::string_view text, const std::string &lower)
{
    const auto low = [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; };
    return std::search(text.begin(), text.end(), lower.begin(), lower.end(),
                       [&](char a, char b) { return low(a) == b; }) != text.end();
}
bool passes(const Document &d, const Line &line, const Query &q)
{
    if (q.problems && !line.problem)
        return false;
    if (q.pid && line.pid != q.pid)
        return false;
    if (q.item >= 0)
    {
        int i = line.item;
        while (i >= 0 && i != q.item)
            i = d.items[std::size_t(i)].parent;
        if (i < 0)
            return false;
    }
    return q.search.empty() || holds({line.text, line.length}, q.search) || holds(shown_word(line.word()), q.search);
}
// Takes the next part of the file. True when there was one.
bool take(const std::shared_ptr<Document> &d, const fs::path &path, const Query &query)
{
    std::string data;
    if (!read_from(path, d->offset, data) || data.empty())
        return false;
    d->offset += data.size();
    data.insert(0, d->rest);
    const auto end = data.rfind('\n');
    if (end == data.npos)
    {
        d->rest = std::move(data);
        return true;
    }
    d->rest = data.substr(end + 1);
    data.resize(end + 1);
    std::vector<Line> fresh;
    const std::string *block;
    {
        std::scoped_lock lock(mutex);
        block = &d->blocks.emplace_back(std::move(data));
    }
    for (std::size_t at = 0; at < block->size();)
    {
        const auto stop = block->find('\n', at);
        Line line;
        line.text = block->data() + at;
        line.length = std::uint32_t(stop - at);
        if (line.length && line.text[line.length - 1] == '\r')
            --line.length;
        const std::string_view all{line.text, line.length};
        const auto a = all.find('\t'), b = a == all.npos ? a : all.find('\t', a + 1), c = b == all.npos ? b : all.find('\t', b + 1);
        if (c != all.npos && c < 256)
        {
            line.mark = std::uint16_t(a + 1);
            line.mark_length = std::uint16_t(b - a - 1);
            line.pid = number(all.substr(b + 1));
            line.message = std::uint16_t(c + 1);
        }
        fresh.push_back(line);
        at = stop + 1;
    }
    for (std::size_t i = 0; i < fresh.size();) // short holds of the lock: a frame never waits for a long log
    {
        std::scoped_lock lock(mutex);
        for (const auto part = std::min(fresh.size(), i + 2048); i < part; ++i)
        {
            auto &line = fresh[i];
            understand(*d, line);
            d->widest = std::max<std::size_t>(d->widest, line.length - line.message);
            d->lines.push_back(line);
            if (passes(*d, line, query))
                d->shown.push_back(std::uint32_t(d->lines.size() - 1));
        }
    }
    return true;
}
void list_jobs()
{
    std::vector<Job> found;
    std::map<std::string, Job> known;
    {
        std::scoped_lock lock(mutex);
        for (const auto &job : jobs)
            known[job.id] = job;
    }
    std::error_code ec;
    for (fs::directory_iterator at(workspace_root() / "logs", ec), end; !ec && at != end; at.increment(ec))
    {
        const auto id = utf8(at->path().filename());
        if (id.size() < 18 || id[8] != '-' || id[15] != '-' || !std::isdigit(static_cast<unsigned char>(id[0])))
            continue;
        if (const auto old = known.find(id); old != known.end() && old->second.state != "running" && old->second.state != "still")
        {
            found.push_back(old->second);
            continue;
        }
        const auto state = read_status(id);
        const auto when = id.substr(0, 4) + "-" + id.substr(4, 2) + "-" + id.substr(6, 2) + " " + id.substr(9, 2) + ":" + id.substr(11, 2);
        found.push_back({id, when + "  " + state.title, state.state});
    }
    std::sort(found.begin(), found.end(), [](const Job &a, const Job &b) { return a.id > b.id; });
    std::scoped_lock lock(mutex);
    jobs = std::move(found);
}
// Under the lock: the job the user chose, else the newest of this RUT, else the newest.
std::string on_show()
{
    if (!chosen.empty())
        return chosen;
    for (auto pid = mine.rbegin(); pid != mine.rend(); ++pid)
        for (const auto &job : jobs)
            if (job.id.ends_with(*pid))
                return job.id;
    return jobs.empty() ? std::string() : jobs.front().id;
}
void reader()
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    Query query;
    std::shared_ptr<Document> d;
    std::string id;
    for (;;)
    {
        {
            std::unique_lock lock(mutex);
            // Nobody looks: no reads at all until a view is drawn again.
            wake.wait(lock, [] { return Clock::now() - drawn < std::chrono::seconds(1); });
        }
        list_jobs();
        bool restart = false;
        {
            std::scoped_lock lock(mutex);
            if (const auto next = on_show(); next != id || !d)
            {
                id = current = next;
                d = document = std::make_shared<Document>();
                wanted.item = -1;
                wanted.pid = 0;
                status = {};
                query = wanted;
            }
            else if (!(wanted == query))
            {
                query = wanted;
                restart = true;
            }
        }
        if (restart)
        {
            // This thread is the only one that changes lines, so it may read them without the lock.
            std::vector<std::uint32_t> shown;
            bool stale = false;
            for (std::size_t i = 0; i < d->lines.size() && !stale; ++i)
            {
                if (passes(*d, d->lines[i], query))
                    shown.push_back(std::uint32_t(i));
                if (i % 65536 == 65535)
                {
                    std::scoped_lock lock(mutex);
                    stale = !(wanted == query);
                }
            }
            if (stale)
                continue;
            std::scoped_lock lock(mutex);
            d->shown = std::move(shown);
            ++d->generation;
        }
        bool more = false;
        if (!id.empty())
        {
            auto now = read_status(id); // before the lines: the last look at a finished job then has them all
            more = take(d, folder(id) / "job.log", query);
            if (now.state == "still" || std::any_of(now.items.begin(), now.items.end(), [](const Row &r) { return r.still; }))
                for (auto line = d->lines.rbegin(); line != d->lines.rend(); ++line)
                    if (line->word() == "still")
                    {
                        now.trouble = line->said();
                        break;
                    }
            std::scoped_lock lock(mutex);
            status = std::move(now);
        }
        {
            std::scoped_lock lock(mutex);
            ++looks;
        }
        bool wants = false;
        {
            std::scoped_lock lock(mutex);
            wants = std::exchange(copy, false);
        }
        if (wants)
        {
            std::string text;
            for (const auto i : d->shown)
                text.append(d->lines[i].text, d->lines[i].length).append("\r\n");
            std::scoped_lock lock(mutex);
            clipboard = std::move(text);
            copied = true;
        }
        if (!more)
        {
            std::unique_lock lock(mutex);
            wake.wait_for(lock, std::chrono::milliseconds(250),
                          [&] { return !(wanted == query) || copy || (!chosen.empty() && chosen != id); });
        }
    }
}
void look()
{
    std::scoped_lock lock(mutex);
    const auto now = Clock::now();
    const bool slept = now - drawn >= std::chrono::seconds(1);
    drawn = now;
    if (!begun)
    {
        begun = true;
        std::thread(reader).detach();
    }
    if (slept)
        wake.notify_all();
}

// ---------------------------------------------------------------- drawing
struct Phrase
{
    const char *text;
    Tone tone;
};
Phrase phrase(const Status &s)
{
    if (s.state == "running")
        return {"Working", Tone::Accent};
    if (s.state == "still")
        return {"Stuck", Tone::Err};
    if (s.state == "done")
        return {"Done", Tone::Ok};
    if (s.state == "failed")
        return {"Failed", Tone::Err};
    if (s.state == "crashed")
        return {"Crashed", Tone::Err};
    if (s.state == "cancelled")
        return {"Cancelled", Tone::Dim};
    return {"Starting", Tone::Dim};
}
std::string facts(const Status &s)
{
    std::string out = s.live() ? s.step : std::string();
    const auto add = [&](const std::string &part) { out += (out.empty() ? "" : "   ") + part; };
    if (s.total > 0)
        add(std::to_string(s.done) + " of " + std::to_string(s.total));
    if (s.finished > 0)
        add(std::to_string(s.finished) + (s.finished == 1 ? " item finished" : " items finished"));
    if (s.failed > 0)
        add(std::to_string(s.failed) + " failed");
    const double passed = s.live() ? std::max(0., unix_now() - s.updated) : 0;
    add((s.live() ? "running for " : "took ") + seconds(s.seconds + passed));
    if (s.live() && s.remaining >= 0)
        add("about " + seconds(std::max(0., s.remaining - passed)) + " left");
    return out;
}
struct Place // what 1 view remembers between frames
{
    bool follow = true, output = false;
    float scroll = 0, height = 0;
    unsigned generation = 0;
    std::string job;
    char search[256]{}, find[128]{};
};
std::map<ImGuiID, Place> places;
ImU32 mark_color(std::string_view word, bool problem, ImU32 text, ImU32 dim)
{
    if (one_of(word, {"warn", "still"}))
        return tone_color(Tone::Warn);
    if (problem)
        return tone_color(Tone::Err);
    if (one_of(word, {"done", "ended"}))
        return tone_color(Tone::Ok);
    if (one_of(word, {"step", "start"}))
        return tone_color(Tone::Accent);
    return one_of(word, {"slow", "moves", "info", "job"}) ? text : dim;
}
void open_file(const std::string &id)
{
    const auto path = folder(id) / "job.log";
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
        ShellExecuteW(nullptr, L"open", L"notepad.exe", (L"\"" + path.wstring() + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
}
void pick_job(Place &place, float width, bool raw, const std::string *output, const std::string &id)
{
    std::string label = raw ? "Text of the running tool" : id.empty() ? "No job yet" : id;
    for (const auto &job : jobs)
        if (!raw && job.id == id)
            label = job.label;
    ImGui::SetNextItemWidth(width);
    if (!ImGui::BeginCombo("##job", label.c_str(), ImGuiComboFlags_HeightLarge))
        return;
    if (ImGui::Selectable("Newest job", !raw && chosen.empty()))
    {
        chosen.clear();
        place.output = false;
    }
    if (output && ImGui::Selectable("Text of the running tool", raw))
        place.output = true;
    ImGuiListClipper clip;
    clip.Begin(int(jobs.size()));
    while (clip.Step())
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
        {
            const auto &job = jobs[std::size_t(i)];
            ImGui::PushID(i);
            const auto tone = phrase({.state = job.state}).tone;
            ImGui::PushStyleColor(ImGuiCol_Text, tone == Tone::Err || tone == Tone::Accent ? tone_color(tone)
                                                                                         : ImGui::GetColorU32(ImGuiCol_Text));
            if (ImGui::Selectable(job.label.c_str(), !place.output && chosen == job.id))
            {
                chosen = job.id;
                place.output = false;
                wake.notify_all();
            }
            ImGui::PopStyleColor();
            ImGui::PopID();
        }
    ImGui::EndCombo();
}
void pick_item(Place &place, float width, const Document &d)
{
    std::string label = "Everything";
    if (wanted.item >= 0 && std::size_t(wanted.item) < d.items.size())
        label = d.items[std::size_t(wanted.item)].kind + " " + d.items[std::size_t(wanted.item)].name;
    else if (wanted.pid)
        label = "Program " + std::to_string(wanted.pid);
    ImGui::SetNextItemWidth(width);
    if (!ImGui::BeginCombo("##item", label.c_str(), ImGuiComboFlags_HeightLarge))
        return;
    if (ImGui::IsWindowAppearing())
        ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##find", "Find an item", place.find, sizeof place.find);
    std::string find = place.find;
    std::transform(find.begin(), find.end(), find.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (find.empty() && ImGui::Selectable("Everything", wanted.item < 0 && !wanted.pid))
    {
        wanted.item = -1;
        wanted.pid = 0;
    }
    if (find.empty() && d.workers.size() > 1 && ImGui::TreeNode("Programs of this job"))
    {
        for (const auto pid : d.workers)
            if (ImGui::Selectable(("Program " + std::to_string(pid)).c_str(), wanted.pid == pid))
            {
                wanted.pid = pid;
                wanted.item = -1;
            }
        ImGui::TreePop();
    }
    static std::vector<int> rows; // failed ones first, then what runs, then the newest
    rows.clear();
    for (const char state : {'f', 'r', 'd'})
        for (int i = int(d.items.size()) - 1; i >= 0; --i)
            if (const auto &item = d.items[std::size_t(i)];
                item.state == state && (find.empty() || holds(item.name, find) || holds(item.kind, find)))
                rows.push_back(i);
    ImGuiListClipper clip;
    clip.Begin(int(rows.size()));
    while (clip.Step())
        for (int r = clip.DisplayStart; r < clip.DisplayEnd; ++r)
        {
            const int i = rows[std::size_t(r)];
            const auto &item = d.items[std::size_t(i)];
            ImGui::PushID(i);
            ImGui::PushStyleColor(ImGuiCol_Text, item.state == 'f'   ? tone_color(Tone::Err)
                                                 : item.state == 'r' ? tone_color(Tone::Accent)
                                                                     : ImGui::GetColorU32(ImGuiCol_Text));
            if (ImGui::Selectable((item.kind + " " + item.name).c_str(), wanted.item == i))
            {
                wanted.item = i;
                wanted.pid = 0;
            }
            ImGui::PopStyleColor();
            ImGui::PopID();
        }
    ImGui::EndCombo();
}
void lines(Place &place, const Document &d, ImU32 text, ImU32 dim)
{
    push_font_mono();
    const float high = ImGui::GetTextLineHeightWithSpacing(), wide = ImGui::CalcTextSize("0").x;
    if (place.generation != d.generation || place.job != current)
    {
        place.generation = d.generation;
        place.job = current;
        place.follow = true;
        place.scroll = 0;
    }
    // Following ends when the user scrolls up and starts again at the end.
    const float at = ImGui::GetScrollY(), most = ImGui::GetScrollMaxY(), height = ImGui::GetWindowHeight();
    if (height == place.height)
    {
        if (at < place.scroll - 1)
            place.follow = false;
        else if (at > place.scroll + 1 && at >= most - 1)
            place.follow = true;
    }
    place.height = height;
    place.scroll = at;
    auto *draw = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float left = ImGui::GetWindowPos().x, right = left + ImGui::GetWindowWidth();
    const float markX = 13 * wide, saidX = markX + 9 * wide;
    ImGuiListClipper clip;
    clip.Begin(int(d.shown.size()), high);
    while (clip.Step())
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
        {
            const auto &line = d.lines[d.shown[std::size_t(i)]];
            const float y = origin.y + float(i) * high;
            if (line.problem)
                draw->AddRectFilled({left, y - 1}, {right, y + high - 1},
                                    with_alpha(mark_color(line.word(), true, text, dim), .16f));
            if (line.mark > 11)
            {
                const auto word = shown_word(line.word());
                draw->AddText({origin.x, y}, dim, line.text + 11, line.text + line.mark - 1);
                draw->AddText({origin.x + markX, y}, mark_color(line.word(), line.problem, text, dim), word.data(),
                              word.data() + word.size());
            }
            draw->AddText({origin.x + (line.message ? saidX : 0), y}, line.word() == "out" ? dim : text,
                          line.text + line.message, line.text + line.length);
        }
    ImGui::SetCursorScreenPos(origin);
    ImGui::Dummy({saidX + float(d.widest) * wide, float(d.shown.size()) * high});
    if (place.follow)
    {
        ImGui::SetScrollY(float(d.shown.size()) * high + height);
        place.scroll = std::min(at, most);
    }
    pop_font();
}
}

void started(unsigned long pid)
{
    std::scoped_lock lock(mutex);
    mine.push_back("-" + std::to_string(pid));
    running.push_back(mine.back());
}
void ended(unsigned long pid, unsigned long code)
{
    if (code == kCancelled)
    {
        // The newest log of this process: ids begin with the time.
        std::error_code problem;
        fs::path newest;
        for (const auto &entry : fs::directory_iterator(workspace_root() / "logs", problem))
            if (entry.path().filename().wstring().ends_with(L"-" + std::to_wstring(pid)) &&
                entry.path().filename() > newest.filename())
                newest = entry.path();
        if (!newest.empty())
            std::ofstream(newest / "cancelled");
    }
    std::scoped_lock lock(mutex);
    over = "-" + std::to_string(pid);
    std::erase(running, over);
    over_at = looks;
}
namespace
{
// A job of this program begins or ends; called on the thread that works for it.
void native(const std::string &id, bool begins)
{
    std::scoped_lock lock(mutex);
    if (begins)
    {
        mine.push_back(id);
        running.push_back(id);
        return;
    }
    std::erase(running, id);
    over = id;
    over_at = looks;
}
const bool listens = (rsr::job_log::listen(native), true);
}
bool news()
{
    {
        std::scoped_lock lock(mutex);
        if ((running.empty() && over.empty()) || full_frame + 1 >= ImGui::GetFrameCount())
            return false;
    }
    look();
    std::scoped_lock lock(mutex);
    if (std::any_of(running.begin(), running.end(), [](const auto &end) { return status.id.ends_with(end); }))
        return !status.state.empty();
    if (!running.empty() || looks < over_at + 2)
        return false;
    if (status.id.ends_with(over) && (status.state == "failed" || status.state == "crashed") && seen != status.id)
        return true;
    over.clear();
    return false;
}
void names(std::map<std::string, std::string> of_tools, std::map<std::string, std::string> of_actions)
{
    std::scoped_lock lock(mutex);
    tools = std::move(of_tools);
    actions = std::move(of_actions);
    jobs.clear(); // read again with their names
}
void select(const std::string &job)
{
    std::scoped_lock lock(mutex);
    chosen = job;
    wake.notify_all();
}
bool strip(const char *id, float height)
{
    look();
    const auto &t = tok();
    const float z = met().scale;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.raised);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    ImGui::BeginChild(id, {0, height}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    const ImVec2 p = ImGui::GetWindowPos();
    const float w = ImGui::GetWindowWidth();
    const bool hit = ImGui::InvisibleButton("open", {w, height});
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Open the job log");
    auto *draw = ImGui::GetWindowDrawList();
    if (ImGui::IsItemHovered())
        draw->AddRectFilled(p, {p.x + w, p.y + height}, t.hover);
    std::scoped_lock lock(mutex);
    const auto say = phrase(status);
    draw->AddCircleFilled({p.x + 18 * z, p.y + height / 2}, 5 * z, tone_color(say.tone));
    push_font_small();
    const float y = p.y + (height - ImGui::GetTextLineHeight()) / 2;
    const float x = p.x + 32 * z;
    draw->AddText({x, y}, t.text, say.text);
    const std::string more = status.title + "   " + (status.trouble.empty() ? facts(status) : status.trouble);
    text_fit(draw, {x + ImGui::CalcTextSize(say.text).x + 14 * z, y}, p.x + w - 90 * z,
             status.trouble.empty() ? t.dim : tone_color(Tone::Err), more.c_str());
    draw->AddText({p.x + w - 14 * z - ImGui::CalcTextSize("Show log").x, y}, t.accent, "Show log");
    pop_font();
    ImGui::EndChild();
    ImGui::PopStyleColor();
    return hit;
}
void draw(const char *id, const std::string *output, const Colors &colors)
{
    look();
    const auto &m = met();
    const auto &t = tok();
    const float z = m.scale;
    const ImU32 ground = colors.ground ? colors.ground : t.bg, text = colors.text ? colors.text : t.text,
                dim = colors.dim ? colors.dim : t.dim;
    auto &place = places[ImGui::GetID(id)];
    full_frame = ImGui::GetFrameCount();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ground);
    ImGui::PushStyleColor(ImGuiCol_Text, text);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {12 * z, 8 * z});
    ImGui::BeginChild(id, {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    push_font_small();
    std::unique_lock lock(mutex);
    if (copied)
    {
        copied = false;
        ImGui::SetClipboardText(clipboard.c_str());
        clipboard = {};
    }
    const auto d = document;
    if (!status.live())
        seen = status.id;
    const auto asked = wanted;
    // Until there is a job, the text of the worker is all there is to show.
    const bool raw = place.output || (jobs.empty() && output);
    // Job, filter, item, search and buttons, on 2 rows where 1 is too narrow.
    const float gap = 8 * z, room = ImGui::GetContentRegionAvail().x, buttons = 3 * (m.icon_button + gap);
    const bool two = room < 1050 * z;
    const float share = two ? (room - gap) / 2 : (room - buttons - 170 * z - 3 * gap) / 3;
    pick_job(place, share, raw, output, current);
    ImGui::SameLine(0, gap);
    if (raw)
    {
        const bool take_all = icon_button("##copy", Icon::Copy, "Copy the text");
        lock.unlock();
        pop_font();
        ImGui::BeginChild("output", {0, 0}, 0, ImGuiWindowFlags_HorizontalScrollbar);
        push_font_mono();
        if (output)
        {
            // Only the lines on screen are drawn; the text grows at its end, so the index is carried on.
            static std::vector<std::size_t> starts;
            static const std::string *of = nullptr;
            static std::size_t read = 0;
            if (of != output || output->size() < read)
                starts.assign(1, 0), read = 0, of = output;
            for (auto at = output->find('\n', read); at != output->npos; at = output->find('\n', at + 1))
                starts.push_back(at + 1);
            read = output->size();
            const bool end = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4;
            ImGuiListClipper clip;
            clip.Begin(int(starts.size()), ImGui::GetTextLineHeightWithSpacing());
            while (clip.Step())
                for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
                {
                    const auto a = starts[std::size_t(i)];
                    const auto b = std::size_t(i) + 1 < starts.size() ? starts[std::size_t(i) + 1] - 1 : output->size();
                    ImGui::TextUnformatted(output->data() + a, output->data() + b);
                }
            if (end)
                ImGui::SetScrollHereY(1);
            if (take_all)
                ImGui::SetClipboardText(output->c_str());
        }
        pop_font();
        ImGui::EndChild();
        ImGui::EndChild();
        ImGui::PopStyleColor(2);
        return;
    }
    if (d)
        pick_item(place, share, *d);
    if (!two)
        ImGui::SameLine(0, gap);
    int level = wanted.problems;
    static const char *const levels[] = {"All", "Problems"};
    static const char *const about[] = {"Every line", "Only warnings, errors and stuck items"};
    if (segmented("##level", &level, levels, 2, nullptr, about, 170 * z))
        wanted.problems = level == 1;
    ImGui::SameLine(0, gap);
    if (search_field("##search", place.search, sizeof place.search, "Search the log", nullptr,
                     two ? room - 170 * z - buttons - gap : share))
    {
        wanted.search = place.search;
        std::transform(wanted.search.begin(), wanted.search.end(), wanted.search.begin(),
                       [](unsigned char c) { return char(c < 128 ? std::tolower(c) : c); });
    }
    ImGui::SameLine(0, gap);
    if (icon_button("##follow", Icon::Download, place.follow ? "Following the newest line" : "Go to the newest line and follow",
                    place.follow))
        place.follow = !place.follow;
    ImGui::SameLine(0, gap);
    if (icon_button("##copy", Icon::Copy, "Copy the lines on show"))
        copy = true;
    ImGui::SameLine(0, gap);
    if (icon_button("##file", Icon::File, "Open the log file") && !current.empty())
        open_file(current);
    if (!(asked == wanted) || copy)
        wake.notify_all();
    if (current.empty() || !d)
    {
        ImGui::Dummy({0, 8 * z});
        ImGui::TextUnformatted("No jobs yet. Port, compile, pack or build something and its progress shows here.");
    }
    else
    {
        auto *draw = ImGui::GetWindowDrawList();
        const float high = ImGui::GetTextLineHeight();
        const auto row = [&](float height) {
            const ImVec2 p = ImGui::GetCursorScreenPos();
            ImGui::Dummy({room, height});
            return p;
        };
        const auto say = phrase(status);
        ImVec2 p = row(high);
        draw->AddCircleFilled({p.x + 6 * z, p.y + high / 2}, 5 * z, tone_color(say.tone));
        draw->AddText({p.x + 20 * z, p.y}, text, say.text);
        text_fit(draw, {p.x + 34 * z + ImGui::CalcTextSize(say.text).x, p.y}, p.x + room, dim, facts(status).c_str());
        if (!status.trouble.empty()) // the stuck or failed item, with the reason
        {
            const bool stuck = status.live() && !status.failed;
            const ImU32 ink = tone_color(stuck ? Tone::Warn : Tone::Err);
            p = ImGui::GetCursorScreenPos();
            const auto wrapped = wrap_lines(status.trouble.c_str(), room - 40 * z);
            const float tall = high * float(std::min<std::size_t>(wrapped.size(), 2)) + 12 * z;
            if (ImGui::InvisibleButton("trouble", {room, tall}))
                wanted.problems = true;
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s\nClick to show only the problems", status.trouble.c_str());
            draw->AddRectFilled(p, {p.x + room, p.y + tall}, with_alpha(ink, .18f), 4 * z);
            draw->AddRectFilled(p, {p.x + 4 * z, p.y + tall}, ink, 4 * z);
            draw_icon(draw, stuck ? Icon::Warning : Icon::Error, {p.x + 20 * z, p.y + 6 * z + high / 2}, 16 * z, ink);
            for (std::size_t i = 0; i < std::min<std::size_t>(wrapped.size(), 2); ++i)
                text_fit(draw, {p.x + 34 * z, p.y + 6 * z + float(i) * high}, p.x + room - 6 * z, text, wrapped[i].first,
                         i == 1 && wrapped.size() > 2 ? nullptr : wrapped[i].second);
        }
        else if (status.live() && !status.items.empty())
        {
            std::string now, all;
            for (const auto &item : status.items)
            {
                now += (now.empty() ? "" : "   ") + item.text;
                all += (all.empty() ? "" : "\n") + item.text;
            }
            p = row(high);
            text_fit(draw, p, p.x + room, dim, now.c_str());
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", all.c_str());
        }
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
        ImGui::BeginChild("lines", {0, 0}, 0, ImGuiWindowFlags_HorizontalScrollbar);
        ImGui::PopStyleVar();
        if (d->shown.empty())
            ImGui::TextUnformatted(d->lines.empty() ? "Reading the log" : "Nothing matches. Clear the search or choose All.");
        else
            lines(place, *d, text, dim);
        ImGui::EndChild();
    }
    lock.unlock();
    pop_font();
    ImGui::EndChild();
    ImGui::PopStyleColor(2);
}
}

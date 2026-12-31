#pragma once
// The live log of RUT's jobs, for every module. Python side: foundation/scripts/rut_job_log.py, which writes
// <workspace>/logs/<job>/job.log and status.json; native jobs do the same through foundation/job_log.hpp, and the
// view follows them without being told. A thread of its own reads and filters them, only while a view is on
// screen, so a frame costs the lines it shows however long the log is.
#include <cstdint>
#include <map>
#include <string>

namespace rsr::ui::job_log
{
struct Colors // 0 takes the colour of the theme
{
    std::uint32_t ground = 0, text = 0, dim = 0;
};
// A worker of this RUT started (process id) and ended. The view follows the newest one that has a log.
void started(unsigned long pid);
// code: how it ended; stopped by the user is not a crash.
void ended(unsigned long pid, unsigned long code);
constexpr unsigned long kCancelled = 130; // exit code of a worker the user stopped
bool news(); // one of them runs, or failed since its log was last open: worth a strip
// The whole view in the space left at the cursor: which job, state, filter, search and lines. output: text of the
// running worker, shown for work that keeps no log (nullptr hides that choice).
void draw(const char *id, const std::string *output = nullptr, const Colors &colors = {});
// 1 line with the state of the job. True when it was clicked to open the log.
bool strip(const char *id, float height);
// What people call the tools and their actions. Logs hold ids: "studio" and "studio compile".
void names(std::map<std::string, std::string> tools, std::map<std::string, std::string> actions);
void select(const std::string &job); // folder name below logs; empty follows the newest
}

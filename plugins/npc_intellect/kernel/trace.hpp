// Who of the plugin is at work on this thread: the module, or the query or command a script called. The debugger
// writes it beside everything that happens, so a clip or a schedule can be put down to who asked for it. Engine-free.
#pragma once

#include <string_view>

namespace npci
{
inline thread_local std::string_view t_acting;

// Empty when nobody of the plugin is at work: then it was the game itself.
inline std::string_view acting()
{
    return t_acting;
}

// Names who is at work for as long as it lives. The name has to live as long; the innermost one counts.
class Acting
{
  public:
    explicit Acting(std::string_view who) : before_(t_acting)
    {
        t_acting = who;
    }
    ~Acting()
    {
        t_acting = before_;
    }
    Acting(const Acting&) = delete;
    Acting& operator=(const Acting&) = delete;

  private:
    std::string_view before_;
};
} // namespace npci

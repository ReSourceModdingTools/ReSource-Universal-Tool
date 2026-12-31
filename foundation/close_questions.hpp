#pragma once
#include <cstddef>
#include <functional>
#include <vector>
namespace rsr
{
/* How an answer that takes time stands: a save that runs as a job, or a question another window asks. */
enum class CloseAnswer
{
    Waiting,
    Done,   // the work is safe: closing goes on
    Stopped // the save failed or was cancelled, or the user keeps working
};
/* The questions about unsaved work of 1 closing. A closing can take several tries, because some answers come later: a
   module whose question was answered is not asked again, and work that started after a try still is. */
class CloseQuestions
{
  public:
    /* ask(i): false keeps RUT open. shown(): how many questions were shown so far. True: nothing keeps RUT open. */
    template <class Ask, class Shown> bool pass(std::size_t count, Ask ask, Shown shown)
    {
        if (settled(); waiting())
            return false; // closed again while an answer is on its way
        answered.resize(count);
        for (std::size_t i = 0; i < count; ++i)
        {
            if (answered[i])
                continue;
            const auto before = shown();
            if (!ask(i))
            {
                if (!waiting())
                    end();
                return false;
            }
            answered[i] = shown() != before;
        }
        return true;
    }
    /* A question whose answer takes time returns this: false keeps RUT open until poll() is Done. */
    bool later(std::function<CloseAnswer()> poll)
    {
        pending = std::move(poll);
        return false;
    }
    bool waiting() const
    {
        return bool(pending);
    }
    /* Called again and again while waiting. True once, when closing goes on. */
    bool settled()
    {
        if (!pending)
            return false;
        const auto answer = pending();
        if (answer == CloseAnswer::Waiting)
            return false;
        pending = nullptr;
        if (answer == CloseAnswer::Stopped)
            end();
        return answer == CloseAnswer::Done;
    }
    /* The user keeps working: the next closing asks again. */
    void end()
    {
        answered.clear();
        pending = nullptr;
    }

  private:
    std::vector<bool> answered;
    std::function<CloseAnswer()> pending;
};
void test_close_questions();
}

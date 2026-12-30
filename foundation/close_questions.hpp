#pragma once
#include <cstddef>
#include <vector>
namespace rsr
{
/* The questions about unsaved work of 1 closing. A closing can take several tries, because the ReBuild window answers
   later: a module whose question was answered is not asked again, and work that started after a try still is. */
class CloseQuestions
{
  public:
    /* ask(i): false keeps RUT open. shown(): how many questions were shown so far. True: nothing keeps RUT open. */
    template <class Ask, class Shown> bool pass(std::size_t count, Ask ask, Shown shown)
    {
        answered.resize(count);
        for (std::size_t i = 0; i < count; ++i)
        {
            if (answered[i])
                continue;
            const auto before = shown();
            if (!ask(i))
            {
                end();
                return false;
            }
            answered[i] = shown() != before;
        }
        return true;
    }
    /* The user keeps working: the next closing asks again. */
    void end()
    {
        answered.clear();
    }

  private:
    std::vector<bool> answered;
};
void test_close_questions();
}

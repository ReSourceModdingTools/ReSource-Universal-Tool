// Tests of plugins/npc_intellect/remains/part_pushes_core: pushes keep their own part, and go when it goes.
#include "../plugins/npc_intellect/remains/part_pushes_core.hpp"
#include "npc_intellect_tests.hpp"

#include <vector>

using namespace npci;
using npci_tests::check;

namespace
{
const npci_tests::Suite kSuite("part pushes", [] {
    int hip = 0, knee = 0, head = 0;
    PartPushes waiting;
    waiting.add({&hip, {1, 0, 0}});
    waiting.add({&knee, {0, 2, 0}, true, {5, 6, 7}});
    waiting.add({&head, {0, 0, 3}});
    waiting.add({&knee, {0, 4, 0}});
    waiting.forget(&head);
    const std::vector<PartPush> all = waiting.take();
    check(all.size() == 3 && all[0].body == &hip && all[1].body == &knee && all[2].body == &knee,
          "part pushes: each stays with its own part, in the order it came");
    check(all.size() == 3 && !all[0].at_point && all[1].at_point && all[1].point.z == 7 && all[2].force.y == 4,
          "part pushes: a push keeps its force and its point");
    check(waiting.take().empty(), "part pushes: each is handed out 1 time");
});
} // namespace

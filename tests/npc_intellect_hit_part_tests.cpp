// Tests of plugins/npc_intellect/remains/received_field: the part that was hit arrives with its push.
#include "../plugins/npc_intellect/remains/received_field.hpp"
#include "npc_intellect_tests.hpp"

using namespace npci;
using npci_tests::check;

namespace
{
struct TestField
{
    std::uint32_t flags = 0;
    const char* name = nullptr;
};
struct TestTable
{
    TestField** fields = nullptr;
    std::int32_t count = 0;
};

const npci_tests::Suite kSuite("hit part", [] {
    const ReceivedFieldPlaces at{offsetof(TestTable, fields), offsetof(TestTable, count), offsetof(TestField, name),
                                 offsetof(TestField, flags),  1,                          0x10};
    TestField part{8, "part"}, push{0x30, "push"}, late{0, "late"}, unnamed;
    TestField* list[] = {&unnamed, nullptr, &late, &part, &push};
    const TestTable table{list, 5}, empty;
    const auto bytes = [](const auto& of) { return reinterpret_cast<const unsigned char*>(&of); };
    unsigned char* const found = received_field(bytes(table), at, "part");
    check(found == bytes(part), "hit part: a field is found by its name, past empty places");
    check(!received_field(bytes(table), at, "par") && !received_field(bytes(empty), at, "part"),
          "hit part: no field is found when the table has none of that name");
    check(!arrive_with(found, bytes(late), at) && part.flags == 8,
          "hit part: nothing changes when the push itself is not used early");
    check(arrive_with(found, bytes(push), at) && part.flags == 9 && push.flags == 0x30,
          "hit part: the part is used at once like the push and keeps its other flags");
});
} // namespace

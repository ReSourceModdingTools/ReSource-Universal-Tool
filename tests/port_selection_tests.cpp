// The Packages lane of RePort: how a request joins the selection, and that 1 request is handled once.
#include "modules/RePort/port_selection.hpp"
#include <iostream>
namespace rsr
{
void test_port_selection()
{
    namespace ps = port_selection;
    int line = 0;
    auto check = [&](bool value) {
        ++line;
        if (!value)
            throw Error("Port selection test failed at check " + std::to_string(line));
    };
    auto refused = [](const char *text) {
        try
        {
            ps::parse(text, "refused");
        }
        catch (const Error &)
        {
            return true;
        }
        return false;
    };
    const std::string head = R"({"schema":"resource-port-selection-v1",)";
    check(refused("") && refused("[1]") && refused("not json") && refused(R"({"schema":"other"})"));
    check(refused((head + R"("files":"a.mdl"})").c_str()));

    auto d = ps::parse(ps::kEmpty, "");
    ps::merge(d, ps::parse(head + R"("files":["C:/a.mdl","c:/A.MDL","C:/b.mdl"],"assets":[{"guid":"1","name":"x"}]})", ""));
    check(d["files"].Size() == 2 && d["assets"].Size() == 1);
    ps::merge(d, ps::parse(head + R"("asset":{"guid":"1","name":"other name"}})", ""));
    check(d["assets"].Size() == 1);
    // Assets without a GUID are different assets unless they are the same in every field.
    ps::merge(d, ps::parse(head + R"("asset":{"name":"first"}})", ""));
    ps::merge(d, ps::parse(head + R"("asset":{"name":"second"}})", ""));
    ps::merge(d, ps::parse(head + R"("asset":{"name":"second"}})", ""));
    check(d["assets"].Size() == 3);

    // Every frame looks at the slot. A bad request is seen once, and the same file can be sent again.
    std::string slot = "request.json";
    int handled = 0;
    auto frame = [&] {
        if (!slot.empty())
        {
            ++handled;
            ps::parse(ps::take(slot), "refused"); // the path is no selection: always bad
        }
    };
    for (int i = 0; i < 5; ++i)
        try
        {
            frame();
        }
        catch (const Error &)
        {
        }
    check(handled == 1);
    slot = "request.json";
    try
    {
        frame();
    }
    catch (const Error &)
    {
    }
    check(handled == 2 && slot.empty());

    // A file of another kind between good ones stops none of them.
    ps::Document list;
    auto left = ps::add_packages(list, {"C:/a.rpak", "C:/note.txt", "C:/b.VPK", "c:/A.RPAK"}, true);
    check(list.Size() == 2 && left == std::vector<std::string>{"C:/note.txt"});
    left = ps::add_packages(list, {"C:/c.vpk", "C:/d.rpak"}, false);
    check(list.Size() == 3 && left == std::vector<std::string>{"C:/c.vpk"});
}
}
#ifdef RSR_PORT_SELECTION_TEST_MAIN
int main()
{
    try
    {
        rsr::test_port_selection();
        std::cout << "Port selection tests PASS\n";
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
#endif

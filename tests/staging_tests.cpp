#include "formats/staging.hpp"
#include <atomic>
#include <chrono>
#include <thread>

namespace rsr
{
namespace
{
void need(bool value, const char *message)
{
    if (!value)
        throw Error(std::string("Staging test: ") + message);
}
template <class F> void reject(F &&f)
{
    bool caught = false;
    try
    {
        f();
    }
    catch (const std::exception &)
    {
        caught = true;
    }
    need(caught, "expected rejection");
}
ExportResult one(std::string path, Bytes bytes = {1, 2, 3})
{
    ExportResult result;
    result.files.push_back({std::move(path), std::move(bytes)});
    return result;
}
}
void test_staging()
{
    const auto root =
        fs::temp_directory_path() /
        path_utf8("rsr-staging-tests-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    need(fs::create_directory(root), "private test directory");
    struct Cleanup
    {
        fs::path path;
        ~Cleanup()
        {
            std::error_code ec;
            auto absolute = fs::absolute(path).lexically_normal();
            absolute.make_preferred();
            fs::remove_all(fs::path(L"\\\\?\\" + absolute.native()), ec);
        }
    } cleanup{root};
    {
        StagedExport job(root / "complete");
        std::mutex failures_mutex;
        std::exception_ptr failure;
        std::vector<std::jthread> threads;
        for (unsigned i = 0; i < 8; ++i)
            threads.emplace_back([&, i] {
                try
                {
                    job.accept(
                        one("files/" + std::to_string(i) + ".bin", Bytes(1024 * 1024, static_cast<std::uint8_t>(i))));
                    job.accept(one("shared.bin"));
                }
                catch (...)
                {
                    std::lock_guard lock(failures_mutex);
                    if (!failure)
                        failure = std::current_exception();
                }
            });
        threads.clear();
        if (failure)
            std::rethrow_exception(failure);
        need(job.files().size() == 9, "concurrent staging deduplicated shared payload");
        job.accept(one("SHARED.bin"));
        need(job.files().size() == 9, "case-insensitive identical duplicate");
        for (const auto &file : job.files())
            need(file.sha256.size() == 64, "recorded SHA256");
        need(!fs::exists(root / "complete"), "destination remains unpublished");
        job.publish("{\"passed\":true}");
        need(read_file(root / "complete/shared.bin") == Bytes({1, 2, 3}), "complete original bytes");
        reject([&] { job.publish("{}"); });
        reject([&] { job.accept(one("late.bin")); });
    }
    {
        StagedExport job(root / "complete");
        job.accept(one("shared.bin", {9}));
        job.accept(one("added.bin"));
        job.publish("{}");
        need(read_file(root / "complete/shared.bin") == Bytes({9}), "identically named file overwritten");
        need(fs::exists(root / "complete/added.bin"), "new file merged into existing directory");
    }
    {
        StagedExport job(root / "conflict");
        job.accept(one("same.bin"));
        reject([&] { job.accept(one("SAME.bin", {4})); });
        reject([&] { job.publish("{}"); });
    }
    for (const auto &name : {"../escape.bin", "resource-export.json", "resource-export.json/child"})
    {
        StagedExport job(root / "invalid");
        reject([&] { job.accept(one(name)); });
        reject([&] { job.publish("{}"); });
    }
    need(!fs::exists(root / "conflict"), "failed job is not published");
    {
        StagedExport job(root / "appeared");
        job.accept(one("payload"));
        fs::create_directory(root / "appeared");
        job.publish("{}");
    }
    need(fs::exists(root / "appeared/payload"), "published into a directory that appeared");
    for (int round = 0; round < 32; ++round)
    {
        // Two exports into the same new directory: both see that it is not there yet.
        const auto folder = root / ("shared" + std::to_string(round));
        StagedExport first(folder), second(folder);
        first.accept(one("first.bin"));
        second.accept(one("second.bin"));
        std::atomic<int> ready{};
        std::string failure;
        const auto publish = [&](StagedExport &job) {
            ++ready;
            while (ready < 2)
                std::this_thread::yield();
            job.publish("{}");
        };
        std::jthread other([&] {
            try
            {
                publish(second);
            }
            catch (const std::exception &error)
            {
                failure = error.what();
            }
        });
        publish(first);
        other.join();
        need(failure.empty(), failure.c_str());
        need(fs::exists(folder / "first.bin") && fs::exists(folder / "second.bin"), "both exports are published");
    }
    {
        StagedExport job(root / "long-file");
        const std::string name = "materials/" + std::string(80, 'a') + "/" + std::string(180, 'b') + ".json";
        const auto final_path = fs::absolute(root / "long-file" / path_utf8(name));
        need(final_path.native().size() > 260, "authored long export exceeds legacy MAX_PATH");
        job.accept(one(name));
        job.accept(one(name));
        need(job.files().size() == 1, "long identical file deduplicates");
        job.publish("{}");
        auto native = final_path;
        native.make_preferred();
        need(read_file(fs::path(L"\\\\?\\" + native.native())) == Bytes({1, 2, 3}),
             "long original asset identity and bytes retained");
    }
    {
        auto same = one("material/world/wall_wldc.json");
        same.files.push_back(one("material/world/wall_wldc.uber").files[0]);
        same.files.push_back(one("material/world/wall_wldc_other.json").files[0]);
        name_files_by_guid(same, "material/world/wall_wldc.rpak", 0xaffebe809efe6f1a);
        need(same.files[0].path == "material/world/0xaffebe809efe6f1a.json" &&
                 same.files[1].path == "material/world/0xaffebe809efe6f1a.uber" &&
                 same.files[2].path == "material/world/wall_wldc_other.json",
             "files of an asset with a shared name carry its GUID, and no other file changes");
    }
    need(folders_of_shared_names({{"mdl/robots/marvin/marvin.rmdl", 1}, {"animrig/robots/marvin/Marvin.rrig", 2},
                                  {"mdl/robots/spectre/spectre.rmdl", 3}, {"mdl/a/b.rmdl", 4}, {"mdl/a/b.rrig", 5},
                                  {"lone.rmdl", 6}, {"mdl/lone.rmdl", 7}, {"mdl/c.rmdl", 8}, {"mdl/c.rmdl", 8}}) ==
             std::vector<std::string>{"mdl/robots/marvin", "animrig/robots/marvin", "", "mdl/a/0x0000000000000004",
                                      "mdl/a/0x0000000000000005", "0x0000000000000006", "mdl", "", ""},
         "assets with the same last part of the name export into folders of their own, and no others do");
    for (const auto &item : fs::directory_iterator(root))
        need(path_text(item.path().filename()).find(".partial-") == std::string::npos,
             "owned partial directories cleaned");
}
}

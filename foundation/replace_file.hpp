#pragma once
#include <cstdint>
#include <filesystem>
#include <source_location>
#include <span>

namespace rsr
{
// The one safe way to write a file that may already exist. The constructor writes the bytes to a new file beside the
// target, flushes it and compares it with what was asked for; publish() then puts it in the target's place in 1 step.
// Until publish() has succeeded the old file is untouched, and an unpublished file is removed again.
// Every failure throws Error with the path and the Windows code.
class FileReplacement
{
  public:
    FileReplacement(const std::filesystem::path &target, std::span<const std::uint8_t> bytes,
                    const std::source_location &where = std::source_location::current());
    ~FileReplacement();
    FileReplacement(const FileReplacement &) = delete;
    FileReplacement &operator=(const FileReplacement &) = delete;
    void publish();

  private:
    std::filesystem::path target_, temporary_;
};
void replace_file(const std::filesystem::path &target, std::span<const std::uint8_t> bytes,
                  const std::source_location &where = std::source_location::current());
}

#pragma once
#include <concepts>
#include <string>
#include <string_view>
#include <utility>
namespace rsr
{
// Builds text from strings and whole numbers. A standard stream takes a process-wide lock for its locale each time it is
// created and for each number it writes, so exporters that use one per value make the other threads wait.
class TextOut
{
  public:
    TextOut &operator<<(std::string_view value)
    {
        text_ += value;
        return *this;
    }
    TextOut &operator<<(char value)
    {
        text_ += value;
        return *this;
    }
    template <std::integral T>
        requires(sizeof(T) > 1)
    TextOut &operator<<(T value)
    {
        text_ += std::to_string(value);
        return *this;
    }
    std::string str() && { return std::move(text_); }
    const std::string &str() const & { return text_; }

  private:
    std::string text_;
};
}

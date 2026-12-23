#pragma once
#include <cmath>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
namespace resource::net {
struct Event { std::string name; std::int32_t integer; float scalar; };
class EventQueue {
    std::mutex mutex_;
    std::deque<Event> queue_;
public:
    static bool Valid(std::string_view name) {
        if (name.empty() || name.size() > 64) return false;
        for (char c : name)
            if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '.' || c == ':')) return false;
        return true;
    }
    bool Push(std::string_view name, std::int32_t integer, float scalar) {
        if (!Valid(name) || !std::isfinite(scalar)) return false;
        std::lock_guard lock(mutex_);
        if (queue_.size() >= 256) return false;
        queue_.push_back({std::string(name), integer, scalar}); return true;
    }
    std::optional<Event> Pop() {
        std::lock_guard lock(mutex_);
        if (queue_.empty()) return {};
        auto result = std::move(queue_.front()); queue_.pop_front(); return result;
    }
    void Clear() { std::lock_guard lock(mutex_); queue_.clear(); }
};
}

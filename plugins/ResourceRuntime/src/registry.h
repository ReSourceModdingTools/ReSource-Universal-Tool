#pragma once
#include <bit>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <locale>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace resource::net {
enum class Kind { Int, BigInt, Float, Time };
enum class Scope { Global, Player, Owner };
struct Definition {
    std::string name;
    Kind kind;
    Scope scope;
    double initial, minimum, maximum;
    bool operator==(const Definition&) const = default;
};
inline bool Identifier(std::string_view s) {
    if (s.empty() || s.size() > 48 || s.front() < 'A' || s.front() > 'Z') return false;
    for (char c : s)
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '_')) return false;
    return true;
}
inline std::int32_t EncodeFloat(float value) {
    if (!std::isfinite(value)) throw std::invalid_argument("nonfinite float");
    return std::bit_cast<std::int32_t>(value);
}
inline float DecodeFloat(std::int32_t value) {
    const auto result = std::bit_cast<float>(value);
    if (!std::isfinite(result)) throw std::invalid_argument("nonfinite float bits");
    return result;
}
inline std::string Number(double v) {
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::setprecision(17) << v;
    std::string r = s.str();
    if (r.find_first_of(".eE") == std::string::npos) r += ".0";
    return r;
}
class Registry {
    bool open_ = false, begun_ = false, failed_ = false;
    std::vector<Definition> definitions_;
public:
    // Per-map schema, not a process-wide mutable send table.
    void Begin() {
        if (begun_) throw std::runtime_error("network registration already begun");
        begun_ = open_ = true;
    }
    void End() {
        if (!open_ || failed_) throw std::runtime_error("network schema is not healthy/open");
        open_ = false;
    }
    void Fail() { failed_ = true; open_ = false; }
    const Definition& Find(std::string_view name) const {
        for (const auto& d : definitions_) if (d.name == name) return d;
        throw std::runtime_error("unknown network value");
    }
    static void CheckValue(const Definition& d, double v) {
        if (!std::isfinite(v) || v < d.minimum || v > d.maximum)
            throw std::invalid_argument("network value outside declared range");
        if ((d.kind == Kind::Int || d.kind == Kind::BigInt) && std::trunc(v) != v)
            throw std::invalid_argument("integer value required");
        if ((d.kind == Kind::Float || d.kind == Kind::Time) && !std::isfinite(static_cast<float>(v)))
            throw std::invalid_argument("value exceeds float32 range");
    }
    void Check(const Definition& d) const {
        if (!open_ || failed_) throw std::runtime_error("registration is closed or failed");
        if (!Identifier(d.name)) throw std::invalid_argument("name must be a PascalCase ASCII identifier, at most 48 characters");
        if (static_cast<unsigned>(d.scope) > 2 || static_cast<unsigned>(d.kind) > 3)
            throw std::invalid_argument("unsupported scope or type");
        if (!std::isfinite(d.minimum) || !std::isfinite(d.maximum) || d.minimum > d.maximum)
            throw std::invalid_argument("invalid numeric bounds");
        if ((d.kind == Kind::Int || d.kind == Kind::BigInt) && (d.minimum < INT32_MIN || d.maximum > INT32_MAX))
            throw std::invalid_argument("integer range exceeds int32");
        CheckValue(d, d.initial);
        for (const auto& existing : definitions_)
            if (existing.name == d.name) throw std::runtime_error("duplicate network value name");
        if (definitions_.size() >= 64) throw std::runtime_error("plugin schema limit: 64 definitions");
    }
    void Commit(const Definition& d) { Check(d); definitions_.push_back(d); }
    std::size_t Size() const { return definitions_.size(); }
    const auto& Definitions() const { return definitions_; }
    std::uint16_t Index(std::string_view name) const {
        for (std::size_t i = 0; i < definitions_.size(); ++i) if (definitions_[i].name == name) return static_cast<std::uint16_t>(i);
        throw std::invalid_argument("unknown native field name");
    }
    std::string Fingerprint() const {
        // Stable ordered schema including defaults/bounds; diagnostic, not authentication.
        std::uint64_t hash = 14695981039346656037ull;
        for (const auto& d : definitions_) {
            const auto row = d.name + ":" + std::to_string(int(d.kind)) + ":" +
                std::to_string(int(d.scope)) + ":" + Number(d.initial) + ":" +
                Number(d.minimum) + ":" + Number(d.maximum) + ";";
            for (unsigned char c : row) { hash ^= c; hash *= 1099511628211ull; }
        }
        std::ostringstream out; out << std::hex << hash; return out.str();
    }
};
inline std::string InstallCode(const Definition& d) {
    // All interpolated identifiers are validated; no user-supplied script text.
    if (!Identifier(d.name)) throw std::invalid_argument("invalid accessor identifier");
    if (unsigned(d.scope) > 2 || unsigned(d.kind) > 3) throw std::invalid_argument("unsupported definition");
    const auto q = "\"" + d.name + "\"";
    // No leading "untyped": the in-game runtime compiler rejects that file directive in compiled strings
    // ("expected expression; found keyword untyped", observed 2026-12-10). Both callees are typed globals.
    return "ResourceNet_Preflight(" + q + ")\n" +
        "ResourceNet_Install(" + q + ", " + std::to_string(int(d.kind)) + ", " + std::to_string(int(d.scope)) + ")\n";
}
} // namespace resource::net

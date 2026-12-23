#pragma once
#include "registry.h"
#include <algorithm>
#include <array>
#include <map>
#include <optional>
#include <span>

namespace resource::net::replication {
// Transport-independent C++ state engine. Engine-channel adapters must supply
// authenticated peer identities; incoming clients never supply authoritative values.
constexpr std::size_t MaxCells = 16384, MaxBatch = 16, MaxPacket = 512;
struct Key {
    std::uint16_t field{};
    std::uint32_t entity{}; // Full encoded handle, including serial/generation.
    auto operator<=>(const Key&) const = default;
};
struct Cell { std::uint32_t bits{}; std::uint64_t revision{}; };
struct Change { Key key; std::optional<Cell> value; };
struct Frame {
    std::uint64_t schema{}, epoch{}, sequence{};
    bool reset{}, complete{};
    std::vector<Change> changes;
    std::uint64_t session{};
};
inline std::uint32_t Bits(const Definition& d, double v) {
    Registry::CheckValue(d, v);
    return d.kind == Kind::Int || d.kind == Kind::BigInt ?
        std::bit_cast<std::uint32_t>(static_cast<std::int32_t>(v)) :
        std::bit_cast<std::uint32_t>(static_cast<float>(v));
}
inline double Value(const Definition& d, std::uint32_t bits) {
    const auto value = d.kind == Kind::Int || d.kind == Kind::BigInt ?
        double(std::bit_cast<std::int32_t>(bits)) : double(std::bit_cast<float>(bits));
    Registry::CheckValue(d, value); return value;
}
class Schema {
    std::vector<Definition> definitions_;
public:
    explicit Schema(std::vector<Definition> definitions) : definitions_(std::move(definitions)) {
        if (definitions_.size() > 64) throw std::invalid_argument("schema field budget exceeded");
        std::map<std::string, bool> names;
        for (const auto& d : definitions_) {
            if (!Identifier(d.name) || unsigned(d.kind) > 3 || unsigned(d.scope) > 2 || !names.emplace(d.name, true).second)
                throw std::invalid_argument("invalid/duplicate native schema field");
            if (!std::isfinite(d.minimum) || !std::isfinite(d.maximum) || d.minimum > d.maximum)
                throw std::invalid_argument("invalid native schema range");
            if ((d.kind == Kind::Int || d.kind == Kind::BigInt) && (d.minimum < INT32_MIN || d.maximum > INT32_MAX))
                throw std::invalid_argument("int32 range exceeded");
            Bits(d, d.initial);
        }
    }
    const Definition& At(std::uint16_t field) const {
        if (field >= definitions_.size()) throw std::invalid_argument("unknown native field id");
        return definitions_[field];
    }
    void CheckKey(Key key) const {
        if ((At(key.field).scope == Scope::Global) != (key.entity == 0))
            throw std::invalid_argument("global/entity key mismatch");
    }
};
class Server {
    const Schema& schema_;
    std::uint64_t revision_ = 0;
    std::uint64_t visibilityRevision_ = 0;
    std::map<Key, Cell> cells_;
    std::map<std::uint32_t, std::uint32_t> owners_;
public:
    explicit Server(const Schema& schema) : schema_(schema) {}
    bool Set(Key key, double value) {
        schema_.CheckKey(key); const auto bits = Bits(schema_.At(key.field), value);
        const auto it = cells_.find(key);
        if (it != cells_.end() && it->second.bits == bits) return false;
        if (it == cells_.end() && cells_.size() >= MaxCells) throw std::runtime_error("native value budget exceeded");
        cells_[key] = {bits, ++revision_}; return true;
    }
    double Get(Key key) const {
        schema_.CheckKey(key); const auto it = cells_.find(key);
        return it == cells_.end() ? schema_.At(key.field).initial : Value(schema_.At(key.field), it->second.bits);
    }
    void Owner(std::uint32_t entity, std::uint32_t authenticatedPeer) {
        if (!entity || !authenticatedPeer) throw std::invalid_argument("owner mapping requires nonzero ids");
        if (!owners_.contains(entity) && owners_.size() >= MaxCells) throw std::runtime_error("owner mapping budget exceeded");
        if (owners_.contains(entity) && owners_.at(entity) == authenticatedPeer) return;
        owners_[entity] = authenticatedPeer;
        ++visibilityRevision_;
    }
    void Forget(std::uint32_t entity) {
        if (!entity) throw std::invalid_argument("cannot forget the global namespace");
        owners_.erase(entity);
        ++visibilityRevision_;
        for (auto it = cells_.begin(); it != cells_.end();) {
            if (it->first.entity == entity) it = cells_.erase(it); else ++it;
        }
    }
    void ClearOwner(std::uint32_t entity) { if (owners_.erase(entity)) ++visibilityRevision_; }
    bool Visible(Key key, std::uint32_t authenticatedPeer) const {
        if (schema_.At(key.field).scope != Scope::Owner) return true;
        const auto owner = owners_.find(key.entity);
        return owner != owners_.end() && owner->second == authenticatedPeer;
    }
    const auto& Cells() const { return cells_; }
    auto VisibilityRevision() const { return visibilityRevision_; }
};
class Peer {
    std::uint32_t id_;
    std::uint64_t schema_, epoch_, sequence_ = 0;
    std::uint64_t session_ = 0;
    bool reset_ = true;
    bool initializing_ = true;
    std::uint64_t pendingVisibility_ = 0;
    std::map<Key, Cell> known_;
    std::optional<Frame> pending_;
public:
    Peer(std::uint32_t authenticatedId, std::uint64_t schema, std::uint64_t epoch, std::uint64_t session = 0)
        : id_(authenticatedId), schema_(schema), epoch_(epoch), session_(session) {
        if (!id_ || !epoch_) throw std::invalid_argument("invalid native session identity");
    }
    const Frame* Prepare(const Server& server) {
        // Never send a queued owner-only update after an ownership change.
        if (pending_ && pendingVisibility_ != server.VisibilityRevision()) pending_.reset();
        if (pending_) return &*pending_;
        Frame frame{schema_, epoch_, sequence_ + 1, reset_, false, {}};
        frame.session = session_;
        for (const auto& [key, cell] : known_) {
            if (!server.Cells().contains(key) || !server.Visible(key, id_)) {
                frame.changes.push_back({key, {}});
                if (frame.changes.size() == MaxBatch) break;
            }
        }
        if (frame.changes.size() < MaxBatch) for (const auto& [key, cell] : server.Cells()) {
            if (!server.Visible(key, id_)) continue;
            const auto prior = known_.find(key);
            if (prior == known_.end() || prior->second.revision != cell.revision) {
                frame.changes.push_back({key, cell});
                if (frame.changes.size() == MaxBatch) break;
            }
        }
        frame.complete = frame.changes.size() < MaxBatch;
        if (!frame.reset && !initializing_ && frame.changes.empty()) return nullptr;
        pendingVisibility_ = server.VisibilityRevision(); pending_ = std::move(frame); return &*pending_;
    }
    void EnqueuedReliably() {
        if (!pending_) throw std::runtime_error("no pending native frame");
        for (const auto& change : pending_->changes) {
            if (change.value) known_[change.key] = *change.value; else known_.erase(change.key);
        }
        sequence_ = pending_->sequence; reset_ = false;
        if (pending_->complete) initializing_ = false;
        pending_.reset();
    }
};
class Client {
    const Schema& schema_;
    std::uint64_t expectedSchema_, epoch_ = 0, sequence_ = 0;
    std::uint64_t expectedSession_ = 0;
    bool ready_ = false;
    std::map<Key, Cell> cells_;
public:
    Client(const Schema& schema, std::uint64_t expectedSchema, std::uint64_t session = 0) : schema_(schema), expectedSchema_(expectedSchema), expectedSession_(session) {}
    std::vector<Change> Apply(const Frame& frame) {
        if (frame.schema != expectedSchema_ || frame.session != expectedSession_ || !frame.epoch || frame.changes.size() > MaxBatch)
            throw std::invalid_argument("native protocol/schema mismatch");
        if (frame.reset) {
            if (frame.sequence != 1 || (epoch_ && frame.epoch <= epoch_)) throw std::invalid_argument("invalid reset epoch");
        } else if (frame.epoch != epoch_ || frame.sequence != sequence_ + 1) {
            throw std::invalid_argument("out-of-order native state frame");
        }
        // Validate and allocate new nodes before mutation; avoid copying the entire
        // client cache for each small batch.
        std::map<Key, Cell> additions;
        std::size_t nextSize = frame.reset ? 0 : cells_.size();
        std::map<Key, bool> keys;
        for (const auto& change : frame.changes) {
            schema_.CheckKey(change.key);
            if (!keys.emplace(change.key, true).second) throw std::invalid_argument("duplicate native cell in frame");
            if (change.value) {
                Value(schema_.At(change.key.field), change.value->bits);
                const auto old = frame.reset ? cells_.end() : cells_.find(change.key);
                if (!change.value->revision || (old != cells_.end() && change.value->revision <= old->second.revision))
                    throw std::invalid_argument("nonmonotonic native field revision");
                if (old == cells_.end()) { additions.emplace(change.key, *change.value); ++nextSize; }
            } else if (!frame.reset && cells_.contains(change.key)) --nextSize;
        }
        if (nextSize > MaxCells) throw std::invalid_argument("native cache budget exceeded");
        if (frame.reset) cells_.clear();
        for (const auto& change : frame.changes) {
            if (!change.value) cells_.erase(change.key);
            else if (auto old = cells_.find(change.key); old != cells_.end()) old->second = *change.value;
        }
        cells_.merge(additions); epoch_ = frame.epoch; sequence_ = frame.sequence;
        ready_ = frame.reset ? frame.complete : (ready_ || frame.complete);
        return frame.changes;
    }
    double Get(Key key) const {
        schema_.CheckKey(key); const auto it = cells_.find(key);
        return it == cells_.end() ? schema_.At(key.field).initial : Value(schema_.At(key.field), it->second.bits);
    }
    bool Ready() const { return ready_; }
    const auto& Cells() const { return cells_; }
};
// Fixed little-endian wire format; no structure casts, pointers or unbounded strings.
inline std::vector<std::uint8_t> Encode(const Frame& frame) {
    if (frame.changes.size() > MaxBatch) throw std::invalid_argument("native frame budget exceeded");
    std::vector<std::uint8_t> result;
    auto write = [&](std::uint64_t value, unsigned count) { for (unsigned i = 0; i < count; ++i) result.push_back(std::uint8_t(value >> (i * 8))); };
    write(0x314e5352, 4); write(2, 1); write(frame.schema, 8); write(frame.epoch, 8); write(frame.sequence, 8); write(frame.session, 8);
    write((frame.reset ? 1 : 0) | (frame.complete ? 2 : 0), 1); write(frame.changes.size(), 1);
    for (const auto& change : frame.changes) {
        write(change.key.field, 2); write(change.key.entity, 4); write(change.value ? 1 : 0, 1);
        if (change.value) { write(change.value->bits, 4); write(change.value->revision, 8); }
    }
    if (result.size() > MaxPacket) throw std::invalid_argument("native wire packet budget exceeded");
    return result;
}
inline Frame Decode(std::span<const std::uint8_t> input) {
    if (input.size() > MaxPacket) throw std::invalid_argument("native packet too large");
    std::size_t position = 0;
    auto read = [&](unsigned count) {
        if (count > input.size() - position) throw std::invalid_argument("truncated native packet");
        std::uint64_t value = 0; for (unsigned i = 0; i < count; ++i) value |= std::uint64_t(input[position++]) << (8 * i);
        return value;
    };
    if (read(4) != 0x314e5352 || read(1) != 2) throw std::invalid_argument("unknown native protocol");
    Frame frame; frame.schema = read(8); frame.epoch = read(8); frame.sequence = read(8);
    frame.session = read(8);
    const auto flags = read(1), count = read(1);
    if (flags > 3 || count > MaxBatch) throw std::invalid_argument("invalid native frame header");
    frame.reset = flags & 1; frame.complete = flags & 2;
    for (std::size_t i = 0; i < count; ++i) {
        Change change; change.key.field = std::uint16_t(read(2)); change.key.entity = std::uint32_t(read(4)); const auto present = read(1);
        if (present > 1) throw std::invalid_argument("invalid native operation");
        if (present) change.value = Cell{std::uint32_t(read(4)), read(8)};
        frame.changes.push_back(change);
    }
    if (position != input.size()) throw std::invalid_argument("trailing native packet bytes");
    return frame;
}
}

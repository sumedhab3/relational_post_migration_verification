// methods/hashtable/hashtable_source.cpp
#include "agent.hpp"
#include "datasource.hpp"
#include "measure.hpp"
#include "hashtable_agents.hpp"
#include <unordered_map>
#include <sstream>

// ── Serialization helpers (source and verifier share these) ───────────────
//
// Format: count-map with occurrence counts per key.
//   [4 bytes: N entries][4 bytes: count][4 bytes: len][len bytes: key]...
//
// Storing counts allows the verifier to detect duplicate-count mismatches,
// not just presence/absence differences.

static std::vector<std::byte> serializeMap(const std::unordered_map<std::string, int>& m) {
    std::vector<std::byte> buf;

    auto appendU32 = [&](uint32_t v) {
        for (int i = 0; i < 4; i++)
            buf.push_back(std::byte((v >> (8*i)) & 0xFF));
    };

    appendU32(static_cast<uint32_t>(m.size()));

    for (const auto& [key, cnt] : m) {
        appendU32(static_cast<uint32_t>(cnt));
        appendU32(static_cast<uint32_t>(key.size()));
        for (char c : key)
            buf.push_back(std::byte(c));
    }
    return buf;
}

static std::unordered_map<std::string, int> deserializeMap(const std::vector<std::byte>& buf) {
    std::unordered_map<std::string, int> m;
    size_t pos = 0;

    auto readU32 = [&]() -> uint32_t {
        uint32_t v = 0;
        for (int i = 0; i < 4; i++)
            v |= (static_cast<uint32_t>(buf[pos++]) << (8*i));
        return v;
    };

    uint32_t n = readU32();
    for (uint32_t i = 0; i < n; i++) {
        uint32_t cnt = readU32();
        uint32_t len = readU32();
        std::string key(len, '\0');
        for (char& c : key) c = static_cast<char>(buf[pos++]);
        m[std::move(key)] = static_cast<int>(cnt);
    }
    return m;
}

// ── Source ────────────────────────────────────────────────────────────────
void HashTableSource::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) {
        table_[rowKey(row)]++;
    });
}

Message HashTableSource::nextMessage() {
    msg_ = serializeMap(table_);
    done_ = true;
    return msg_;
}

bool HashTableSource::done() const { return done_; }

// ── Verifier ──────────────────────────────────────────────────────────────
void HashTableVerifier::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) {
        localTable_[rowKey(row)]++;
    });
}

std::optional<Message> HashTableVerifier::process(const Message& msg) {
    auto sourceTable = deserializeMap(msg);

    // Keys in verifier-local that are absent or have a different count in source.
    for (const auto& [key, cnt] : localTable_) {
        auto it = sourceTable.find(key);
        if (it == sourceTable.end() || it->second != cnt)
            differences_.push_back(key);
    }
    // Keys present only in source (not in verifier-local).
    for (const auto& [key, cnt] : sourceTable) {
        if (localTable_.find(key) == localTable_.end())
            differences_.push_back(key);
    }
    done_ = true;
    return std::nullopt;
}

bool HashTableVerifier::done() const { return done_; }

ReconciliationResult HashTableVerifier::result() const {
    return {differences_};
}
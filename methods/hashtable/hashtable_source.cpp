// methods/hashtable/hashtable_source.cpp
#include "agent.hpp"
#include "datasource.hpp"
#include "hashtable_agents.hpp"
#include <unordered_set>
#include <sstream>

// ── Serialization helpers (source and verifier share these) ───────────────
//
// Format: length-prefixed strings, one per entry.
//   [4 bytes: N entries][4 bytes: len1][len1 bytes: key1][4 bytes: len2]...
//
// We use a simple hand-rolled format so we control the byte cost exactly.
// In a real method you might use protobuf or msgpack — the principle is the same.

static std::vector<std::byte> serializeSet(const std::unordered_set<std::string>& s) {
    std::vector<std::byte> buf;

    // Helper: append a uint32 in little-endian
    auto appendU32 = [&](uint32_t v) {
        for (int i = 0; i < 4; i++)
            buf.push_back(std::byte((v >> (8*i)) & 0xFF));
    };

    appendU32(static_cast<uint32_t>(s.size())); // number of entries

    for (const auto& key : s) {
        appendU32(static_cast<uint32_t>(key.size())); // string length
        for (char c : key)
            buf.push_back(std::byte(c));              // string bytes
    }
    return buf;
}

static std::unordered_set<std::string> deserializeSet(const std::vector<std::byte>& buf) {
    std::unordered_set<std::string> s;
    size_t pos = 0;

    auto readU32 = [&]() -> uint32_t {
        uint32_t v = 0;
        for (int i = 0; i < 4; i++)
            v |= (static_cast<uint32_t>(buf[pos++]) << (8*i));
        return v;
    };

    uint32_t count = readU32();
    for (uint32_t i = 0; i < count; i++) {
        uint32_t len = readU32();
        std::string key(len, '\0');
        for (char& c : key) c = static_cast<char>(buf[pos++]);
        s.insert(std::move(key));
    }
    return s;
}

// ── Source ────────────────────────────────────────────────────────────────
void HashTableSource::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) {
        table_.insert(rowKey(row));
    });
}

Message HashTableSource::nextMessage() {
    msg_ = serializeSet(table_);
    done_ = true;
    return msg_;
}

bool HashTableSource::done() const { return done_; }

// ── Verifier ──────────────────────────────────────────────────────────────
void HashTableVerifier::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) {
        localTable_.insert(rowKey(row));
    });
}

std::optional<Message> HashTableVerifier::process(const Message& msg) {
    auto sourceTable = deserializeSet(msg);
    // Both localTable_ and sourceTable are unordered_sets, so each key appears
    // at most once in each loop — no deduplication needed here.
    // IMPORTANT for multi-round methods: if you accumulate differences_ across
    // rounds using a plain std::vector, you MUST deduplicate before result()
    // returns, otherwise repeated keys inflate false-positive counts.
    for (const auto& key : localTable_) {
        if (sourceTable.find(key) == sourceTable.end())
            differences_.push_back(key);
    }
    for (const auto& key : sourceTable) {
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
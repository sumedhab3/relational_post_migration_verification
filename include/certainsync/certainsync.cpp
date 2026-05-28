// certainsync/certainsync.cpp
//
// C++ port of the CertainSync Go library (EGH + OLS invertible Bloom filter).
// Original: https://github.com/toto9820/Rateless-Set-Reconciliation-with-Listing-Guarantees/
//
// Depends on:
//   - xxhash  (include/xxhash.h, linked via -lxxhash)
//   - OpenSSL (openssl/sha.h, linked via -lssl / OpenSSL::Crypto)

#include "certainsync.hpp"

#include <cassert>
#include <cstring>
#include <random>
#include <vector>

#include "xxhash.h"
#include <openssl/sha.h>

// ── Prime sieve ───────────────────────────────────────────────────────────
// Mirrors the Go init() that calls prime.Primes(1_000_000).

static const std::vector<uint64_t>& get_primes() {
    static const std::vector<uint64_t> primes = [] {
        constexpr uint64_t limit = 1'000'000;
        std::vector<bool> sieve(limit + 1, true);
        sieve[0] = sieve[1] = false;
        for (uint64_t i = 2; i * i <= limit; ++i)
            if (sieve[i])
                for (uint64_t j = i * i; j <= limit; j += i)
                    sieve[j] = false;
        std::vector<uint64_t> p;
        p.reserve(78498); // π(10^6)
        for (uint64_t i = 2; i <= limit; ++i)
            if (sieve[i]) p.push_back(i);
        return p;
    }();
    return primes;
}

// ── uint256_t ─────────────────────────────────────────────────────────────

uint256_t uint256_t::zero() { return {}; }

uint256_t uint256_t::from_u64(uint64_t v) {
    uint256_t r;
    r.lo[0] = v;
    return r;
}

// Interprets `bytes` as a big-endian integer up to 32 bytes wide.
uint256_t uint256_t::from_bytes(const uint8_t* bytes, size_t len) {
    uint256_t result = {};
    if (len > 32) len = 32;
    uint8_t buf[32] = {};
    std::memcpy(buf + (32 - len), bytes, len); // right-align (big-endian)
    for (int w = 0; w < 4; ++w) {
        uint64_t word = 0;
        for (int b = 0; b < 8; ++b)
            word = (word << 8) | buf[w * 8 + b];
        result.lo[3 - w] = word; // buf[0..7] → lo[3] (MSW)
    }
    return result;
}

bool uint256_t::is_zero() const {
    return (lo[0] | lo[1] | lo[2] | lo[3]) == 0;
}

bool uint256_t::fits_in_uint64() const {
    return (lo[1] | lo[2] | lo[3]) == 0;
}

uint64_t uint256_t::to_uint64() const { return lo[0]; }

// Computes *this % m using __uint128_t to handle 64-bit carries.
uint64_t uint256_t::mod_u64(uint64_t m) const {
    __uint128_t r = 0;
    for (int i = 3; i >= 0; --i)
        r = ((r << 64) | static_cast<__uint128_t>(lo[i])) % m;
    return static_cast<uint64_t>(r);
}

// Returns *this - 1 with borrow propagation across 64-bit words.
uint256_t uint256_t::sub1() const {
    uint256_t result = *this;
    for (int i = 0; i < 4; ++i) {
        if (result.lo[i] > 0) { result.lo[i]--; break; }
        result.lo[i] = UINT64_MAX; // borrow
    }
    return result;
}

// Emits 32 big-endian bytes: lo[3] (MSW) first, lo[0] (LSW) last.
void uint256_t::to_bytes(uint8_t out[32]) const {
    for (int w = 0; w < 4; ++w) {
        uint64_t word = lo[3 - w];
        for (int b = 0; b < 8; ++b)
            out[w * 8 + b] = static_cast<uint8_t>(word >> (56 - b * 8));
    }
}

uint256_t& uint256_t::operator^=(const uint256_t& o) {
    lo[0] ^= o.lo[0]; lo[1] ^= o.lo[1];
    lo[2] ^= o.lo[2]; lo[3] ^= o.lo[3];
    return *this;
}

uint256_t uint256_t::operator^(const uint256_t& o) const {
    uint256_t r = *this; r ^= o; return r;
}

bool uint256_t::operator==(const uint256_t& o) const {
    return lo[0] == o.lo[0] && lo[1] == o.lo[1] &&
           lo[2] == o.lo[2] && lo[3] == o.lo[3];
}

bool uint256_t::operator!=(const uint256_t& o) const { return !(*this == o); }

// ── Hashers ───────────────────────────────────────────────────────────────

uint256_t XXHash64Hash::hash(const uint256_t& s) const {
    uint8_t bytes[32];
    s.to_bytes(bytes);
    uint64_t h = XXH64(bytes, 32, 0);
    return uint256_t::from_u64(h);
}

uint256_t SHA256Hash::hash(const uint256_t& s) const {
    uint8_t bytes[32];
    s.to_bytes(bytes);
    uint8_t digest[32];
    SHA256(bytes, 32, digest);
    return uint256_t::from_bytes(digest, 32);
}

// ── IBFCell ───────────────────────────────────────────────────────────────

void IBFCell::insert(const uint256_t& s, const CellHasher& hasher) {
    count++;
    xor_sum  ^= s;
    hash_sum ^= hasher.hash(s);
}

void IBFCell::subtract(const IBFCell& other) {
    count    -= other.count;
    xor_sum  ^= other.xor_sum;
    hash_sum ^= other.hash_sum;
}

bool IBFCell::is_pure(const CellHasher& hasher) const {
    if (count != 1 && count != -1) return false;
    return hash_sum == hasher.hash(xor_sum);
}

bool IBFCell::is_zero() const {
    return count == 0 && xor_sum.is_zero() && hash_sum.is_zero();
}

uint256_t IBFCell::get_xor_sum() const { return xor_sum; }

IBFCell IBFCell::clone() const { return *this; }

uint8_t IBFCell::byte_len(const CellHasher& hasher) const {
    return 8 + 2 * hasher.bytes_per_field(); // int64 count + XorSum + HashSum
}

uint64_t IBFCell::bits_len(const CellHasher& hasher) const {
    return static_cast<uint64_t>(byte_len(hasher)) * 8;
}

// ── EGHMapping ────────────────────────────────────────────────────────────

uint64_t EGHMapping::map_symbol(const uint256_t& s, uint64_t iteration) const {
    return s.mod_u64(get_primes()[iteration - 1]);
}

uint64_t EGHMapping::get_additional_cells_count(uint64_t iteration) const {
    return get_primes()[iteration - 1];
}

// ── OLSMapping ────────────────────────────────────────────────────────────
//
// Symbols must lie in [1, order²]. For each iteration k (1-based):
//   latin_square_num = k - 1
//   symbol_index = symbol - 1
//   row = symbol_index / order  (low 64 bits of quotient)
//   col = symbol_index % order
//   k=1: return row
//   k>1: return (col + row * latin_square_num) % order

uint64_t OLSMapping::map_symbol(const uint256_t& symbol, uint64_t iteration) const {
    uint64_t latin_square_num = iteration - 1;
    uint256_t sym_idx = symbol.sub1();

    uint64_t col = sym_idx.mod_u64(order);

    // Long-divide sym_idx by order; keep only the LSB of the quotient
    // (matches Go's .Uint64() call on the quotient uint256).
    __uint128_t r = 0;
    uint64_t row = 0;
    for (int i = 3; i >= 0; --i) {
        __uint128_t chunk = (r << 64) | static_cast<__uint128_t>(sym_idx.lo[i]);
        uint64_t q_word = static_cast<uint64_t>(chunk / order);
        r = chunk % order;
        if (i == 0) row = q_word;
    }

    if (latin_square_num == 0) return row;
    return (col + row * latin_square_num) % order;
}

uint64_t OLSMapping::get_additional_cells_count(uint64_t) const { return order; }

// ── InvertibleBloomFilter ─────────────────────────────────────────────────

InvertibleBloomFilter::InvertibleBloomFilter(const uint256_t& universe_size,
                                              std::shared_ptr<MappingMethod> mapping)
    : universe_size_(universe_size), mapping_(std::move(mapping)) {
    init_hasher();
}

void InvertibleBloomFilter::init_hasher() {
    if (universe_size_.fits_in_uint64())
        hasher_ = std::make_unique<XXHash64Hash>();
    else
        hasher_ = std::make_unique<SHA256Hash>();
}

void InvertibleBloomFilter::copy_from(const InvertibleBloomFilter& src) {
    cells_.resize(src.cells_.size());
    for (size_t i = 0; i < src.cells_.size(); ++i)
        cells_[i] = src.cells_[i].clone();
    universe_size_ = src.universe_size_;
    iteration_     = src.iteration_;
    size_          = src.size_;
    mapping_       = src.mapping_;
    init_hasher();
}

void InvertibleBloomFilter::add_symbols(const std::vector<uint256_t>& symbols) {
    iteration_++;
    uint64_t additional = mapping_->get_additional_cells_count(iteration_);

    if (size_ + additional > static_cast<uint64_t>(cells_.size()))
        cells_.resize(size_ + additional);

    for (const auto& s : symbols) {
        uint64_t j = size_ + mapping_->map_symbol(s, iteration_);
        cells_[j].insert(s, *hasher_);
    }

    size_ += additional;
}

InvertibleBloomFilter InvertibleBloomFilter::subtract(
        const InvertibleBloomFilter& other) const {
    InvertibleBloomFilter diff(universe_size_, mapping_);
    diff.copy_from(*this);
    for (uint64_t j = 0; j < size_; ++j)
        diff.cells_[j].subtract(other.cells_[j]);
    return diff;
}

// Peeling decode. Modifies cells_ in place — call on a copy if you need
// to preserve the original IBF.
DecodeResult InvertibleBloomFilter::decode() {
    DecodeResult result;
    std::vector<uint64_t> pure_list;

    for (;;) {
        if (pure_list.empty()) {
            for (uint64_t j = 0; j < size_; ++j)
                if (cells_[j].is_pure(*hasher_))
                    pure_list.push_back(j);
            if (pure_list.empty()) break;
            continue;
        }

        uint64_t j = pure_list.back();
        pure_list.pop_back();

        if (!cells_[j].is_pure(*hasher_)) continue;

        uint256_t xor_sum = cells_[j].get_xor_sum();
        if (cells_[j].count > 0)
            result.b_without_a.push_back(xor_sum);
        else
            result.a_without_b.push_back(xor_sum);

        // Subtract this element from every cell it was mapped into.
        uint64_t offset = 0;
        for (uint64_t i = 1; i <= iteration_; ++i) {
            uint64_t cell_idx = offset + mapping_->map_symbol(xor_sum, i);
            if (cell_idx != j)
                cells_[cell_idx].subtract(cells_[j]);
            offset += mapping_->get_additional_cells_count(i);
        }
        cells_[j].subtract(cells_[j]); // clear self
    }

    // Decoding succeeded iff the IBF is now fully empty.
    for (uint64_t j = 0; j < size_; ++j) {
        if (!cells_[j].is_zero()) {
            result.ok = false;
            return result;
        }
    }
    result.ok = true;
    return result;
}

bool InvertibleBloomFilter::is_empty() const {
    for (const auto& cell : cells_)
        if (!cell.is_zero()) return false;
    return true;
}

uint64_t InvertibleBloomFilter::get_transmitted_bits_size() const {
    uint64_t total = 0;
    for (const auto& cell : cells_)
        total += cell.bits_len(*hasher_);
    return total;
}

// ── Utilities ─────────────────────────────────────────────────────────────

uint32_t generate_random_salt(uint64_t round_number) {
    std::mt19937_64 rng(round_number);
    return static_cast<uint32_t>(rng());
}

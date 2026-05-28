#pragma once

#include <cstdint>
#include <memory>
#include <vector>

// ── uint256_t ─────────────────────────────────────────────────────────────
// 256-bit unsigned integer. lo[0] is LSB, lo[3] is MSB.
// Byte serialization is big-endian (lo[3] bytes first), matching the Go
// holiman/uint256 library used in the original implementation.

struct uint256_t {
    uint64_t lo[4] = {0, 0, 0, 0};

    static uint256_t zero();
    static uint256_t from_u64(uint64_t v);
    static uint256_t from_bytes(const uint8_t* bytes, size_t len); // big-endian

    bool      is_zero() const;
    bool      fits_in_uint64() const;
    uint64_t  to_uint64() const;
    uint64_t  mod_u64(uint64_t m) const;
    uint256_t sub1() const;                  // returns *this - 1 (no underflow check)
    void      to_bytes(uint8_t out[32]) const; // big-endian, 32 bytes

    uint256_t& operator^=(const uint256_t& o);
    uint256_t  operator^(const uint256_t& o) const;
    bool       operator==(const uint256_t& o) const;
    bool       operator!=(const uint256_t& o) const;
};

// ── CellHasher ────────────────────────────────────────────────────────────

struct CellHasher {
    virtual ~CellHasher() = default;
    virtual uint256_t hash(const uint256_t& s) const = 0;
    virtual uint8_t   bytes_per_field() const = 0; // byte width of XorSum / HashSum
};

// Uses XXH64; appropriate when universe fits in 64 bits.
struct XXHash64Hash final : CellHasher {
    uint256_t hash(const uint256_t& s) const override;
    uint8_t   bytes_per_field() const override { return 8; }
};

// Uses SHA-256; appropriate when universe exceeds 64 bits.
struct SHA256Hash final : CellHasher {
    uint256_t hash(const uint256_t& s) const override;
    uint8_t   bytes_per_field() const override { return 32; }
};

// ── IBFCell ───────────────────────────────────────────────────────────────

struct IBFCell {
    int64_t   count    = 0;
    uint256_t xor_sum;
    uint256_t hash_sum;

    void      insert(const uint256_t& s, const CellHasher& hasher);
    void      subtract(const IBFCell& other);
    bool      is_pure(const CellHasher& hasher) const;
    bool      is_zero() const;
    uint256_t get_xor_sum() const;
    IBFCell   clone() const;
    uint8_t   byte_len(const CellHasher& hasher) const; // 8 + 2*hasher.bytes_per_field()
    uint64_t  bits_len(const CellHasher& hasher) const;
};

// ── MappingMethod ─────────────────────────────────────────────────────────

struct MappingMethod {
    virtual ~MappingMethod() = default;
    virtual uint64_t map_symbol(const uint256_t& s, uint64_t iteration) const = 0;
    virtual uint64_t get_additional_cells_count(uint64_t iteration) const = 0;
};

// Prime-based EGH mapping: maps s → s mod prime[iteration-1].
struct EGHMapping final : MappingMethod {
    uint64_t map_symbol(const uint256_t& s, uint64_t iteration) const override;
    uint64_t get_additional_cells_count(uint64_t iteration) const override;
};

// Orthogonal Latin Square mapping. Symbols must lie in [1, order²].
struct OLSMapping final : MappingMethod {
    uint64_t order;
    explicit OLSMapping(uint64_t order) : order(order) {}
    uint64_t map_symbol(const uint256_t& s, uint64_t iteration) const override;
    uint64_t get_additional_cells_count(uint64_t iteration) const override;
};

// ── InvertibleBloomFilter ─────────────────────────────────────────────────

struct DecodeResult {
    std::vector<uint256_t> b_without_a; // in second set but not first
    std::vector<uint256_t> a_without_b; // in first set but not second
    bool ok = false;
};

class InvertibleBloomFilter {
public:
    InvertibleBloomFilter(const uint256_t& universe_size,
                          std::shared_ptr<MappingMethod> mapping);

    void                  copy_from(const InvertibleBloomFilter& src);
    void                  add_symbols(const std::vector<uint256_t>& symbols);
    InvertibleBloomFilter subtract(const InvertibleBloomFilter& other) const;
    DecodeResult          decode();   // destructive (modifies cells in place)
    bool                  is_empty() const;
    uint64_t              get_transmitted_bits_size() const;

    const std::vector<IBFCell>& get_cells()     const { return cells_; }
    uint64_t                    get_size()       const { return size_; }
    uint64_t                    get_iteration()  const { return iteration_; }
    const CellHasher&           get_hasher()     const { return *hasher_; }

private:
    std::vector<IBFCell>          cells_;
    uint256_t                      universe_size_;
    uint64_t                       iteration_ = 0;
    uint64_t                       size_      = 0;
    std::shared_ptr<MappingMethod> mapping_;
    std::unique_ptr<CellHasher>    hasher_;

    void init_hasher(); // selects XXHash64 vs SHA256 based on universe_size_
};

// ── Utilities ─────────────────────────────────────────────────────────────

uint32_t generate_random_salt(uint64_t round_number);

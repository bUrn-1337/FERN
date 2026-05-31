#pragma once

#include <cstdint>
#include <list>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

// ─── LRUCache ────────────────────────────────────────────────────────────────
//
//  Thread-safe, fixed-capacity Least-Recently-Used cache.
//
//  Key   : filename (std::string)
//  Value : full file contents (std::vector<uint8_t>)
//
//  Internal structure (classic LRU pattern):
//
//    list_  — doubly-linked list of (key, value) pairs in access order.
//             Front = most recently used. Back = least recently used.
//             std::list gives O(1) splice so moving an entry to the front
//             on a cache hit is O(1).
//
//    map_   — unordered_map<key, list iterator> for O(1) lookup.
//             Stores an iterator into list_, which remains valid across
//             splice() calls (std::list iterator stability is guaranteed).
//
//  A single std::mutex protects both structures.  Per-entry locking would
//  be more granular, but the critical sections here are tiny (pointer
//  manipulation only — no disk I/O) so a single mutex is simpler and just
//  as fast.  Per-file locking lives one level up in FileStore, where the
//  critical sections are large enough to justify the complexity.
//
class LRUCache {
public:
    explicit LRUCache(size_t capacity = 64);

    // Returns cached bytes if present (hit), std::nullopt on miss.
    std::optional<std::vector<uint8_t>> get(const std::string& key);

    // Insert or update an entry.  Evicts the LRU entry if at capacity.
    void put(const std::string& key, std::vector<uint8_t> value);

    // Remove an entry.  No-op if the key is not in the cache.
    // Must be called on every write and delete so stale data is never served.
    void invalidate(const std::string& key);

    // ── Stats ────────────────────────────────────────────────────────────────
    struct Stats {
        uint64_t hits;
        uint64_t misses;
    };
    Stats stats() const;

private:
    using Entry    = std::pair<std::string, std::vector<uint8_t>>;
    using ListIter = std::list<Entry>::iterator;

    size_t                                          capacity_;
    mutable std::mutex                              mutex_;
    std::list<Entry>                                list_;   // front = MRU
    std::unordered_map<std::string, ListIter>       map_;
    uint64_t                                        hits_{0};
    uint64_t                                        misses_{0};
};

#pragma once

#include "lru_cache.h"

#include <cstdint>
#include <memory>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <vector>

// ─── FileInfo ─────────────────────────────────────────────────────────────────
struct FileInfo {
    std::string name;   // Filename relative to root
    uint64_t    size;   // Size in bytes
};

// ─── FileStore ────────────────────────────────────────────────────────────────
//
//  Manages all file I/O on the server side.  All operations are relative to a
//  configurable root directory.
//
//  ── Concurrency model ────────────────────────────────────────────────────────
//
//  Per-file reader-writer locking:
//
//    file_mutexes_  maps each filename to its own std::shared_mutex.
//    map_mutex_     is a separate shared_mutex protecting the map itself.
//
//  Why per-file locks instead of one global lock?
//    A global lock serialises every operation — two clients reading different
//    files would block each other even though their data is completely
//    independent.  Per-file granularity lets concurrent readers of the same
//    file proceed in parallel (shared_lock), while a writer of file A does
//    not block readers of file B at all.
//
//  Lock ordering (always taken in this order to prevent deadlock):
//    1. map_mutex_   — acquired to look up / create a file's mutex
//    2. file mutex   — acquired to guard the actual I/O on that file
//
//  ── Cache integration ────────────────────────────────────────────────────────
//
//  read() caches the full file content keyed by filename.  Partial reads
//  (offset > 0 or length > 0) are served from the cache too — the slice is
//  cut from the cached whole.  write() and delete() invalidate the cache
//  entry before touching the filesystem so stale data is never served.
//
class FileStore {
public:
    // root_dir is created if it doesn't already exist.
    // cache_capacity controls the maximum number of files held in the LRU cache.
    explicit FileStore(const std::string& root_dir, size_t cache_capacity = 64);

    // Read up to `length` bytes starting at `offset`.
    // length == 0 means "read the whole file".
    // Returns the bytes read; throws std::runtime_error on failure.
    std::vector<uint8_t> read(const std::string& filename,
                              uint64_t           offset,
                              uint32_t           length) const;

    // Write `data` to `filename` starting at `offset`.
    // Creates the file if it doesn't exist; extends it if necessary.
    // Invalidates the cache entry first.
    // Throws std::runtime_error on failure.
    void write(const std::string&          filename,
               uint64_t                    offset,
               const std::vector<uint8_t>& data);

    // Delete `filename`.  Invalidates the cache entry first.
    // Throws std::runtime_error on failure.
    void remove(const std::string& filename);

    // Return metadata for every regular file directly under root_dir.
    std::vector<FileInfo> list() const;

    // Return size of `filename` in bytes.
    // Throws std::runtime_error if the file does not exist.
    uint64_t stat(const std::string& filename) const;

    // Return cumulative cache hit/miss counters.
    LRUCache::Stats cache_stats() const { return cache_.stats(); }

private:
    std::string root_;
    mutable LRUCache cache_;

    // Per-file reader-writer locks.  unique_ptr because shared_mutex is not
    // movable, so it cannot live directly in an unordered_map that may rehash.
    mutable std::shared_mutex map_mutex_;
    mutable std::unordered_map<std::string,
                               std::unique_ptr<std::shared_mutex>> file_mutexes_;

    // Get (or lazily create) the shared_mutex for `filename`.
    std::shared_mutex& file_mutex(const std::string& filename) const;

    // Resolve `filename` to a safe absolute path under root_.
    // Throws std::runtime_error if the result would escape root_.
    std::string safe_path(const std::string& filename) const;
};

#pragma once

#include <cstdint>
#include <string>
#include <vector>

// ─── FileInfo ─────────────────────────────────────────────────────────────────
struct FileInfo {
    std::string name;   // Filename relative to root
    uint64_t    size;   // Size in bytes
};

// ─── FileStore ────────────────────────────────────────────────────────────────
//
//  Manages all file I/O on the server side.  All operations are relative to a
//  configurable root directory; filenames containing ".." path components are
//  rejected to prevent directory traversal attacks.
//
//  Thread safety: each operation opens/closes its own file descriptor, so
//  concurrent calls from different Session threads are safe as long as the
//  underlying filesystem handles concurrent access (which POSIX guarantees for
//  independent open() calls on the same path).  There is no internal locking
//  here — if you need atomic read-modify-write semantics, add it above this
//  layer.
//
class FileStore {
public:
    // root_dir is created if it doesn't already exist.
    explicit FileStore(const std::string& root_dir);

    // Read up to `length` bytes starting at `offset`.
    // length == 0 means "read the whole file".
    // Returns the bytes read; throws std::runtime_error on failure.
    std::vector<uint8_t> read(const std::string& filename,
                              uint64_t           offset,
                              uint32_t           length) const;

    // Write `data` to `filename` starting at `offset`.
    // Creates the file if it doesn't exist; extends it if necessary.
    // Throws std::runtime_error on failure.
    void write(const std::string&          filename,
               uint64_t                    offset,
               const std::vector<uint8_t>& data);

    // Delete `filename`.  Throws std::runtime_error on failure.
    void remove(const std::string& filename);

    // Return metadata for every file directly under root_dir.
    // Throws std::runtime_error on failure.
    std::vector<FileInfo> list() const;

    // Return size of `filename` in bytes.
    // Throws std::runtime_error if the file does not exist.
    uint64_t stat(const std::string& filename) const;

private:
    std::string root_;

    // Resolve `filename` to a safe absolute path under root_.
    // Throws std::runtime_error if the result escapes root_.
    std::string safe_path(const std::string& filename) const;
};

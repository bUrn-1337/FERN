#include "filestore.h"

#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <stdexcept>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

// ─── Constructor ─────────────────────────────────────────────────────────────

FileStore::FileStore(const std::string& root_dir, size_t cache_capacity)
    : root_(root_dir), cache_(cache_capacity) {
    if (::mkdir(root_.c_str(), 0755) != 0 && errno != EEXIST)
        throw std::runtime_error("Cannot create root dir '" + root_ +
                                 "': " + strerror(errno));
}

// ─── file_mutex ───────────────────────────────────────────────────────────────
//
//  Lazy creation: most files won't need a mutex until they're first accessed.
//  We use a double-checked pattern:
//    1. Shared lock on map_mutex_ to look up existing entry (fast path).
//    2. Unique lock on map_mutex_ to insert if missing.
//  The unique_lock re-checks after acquiring so two threads racing on the
//  same missing key don't both insert.
//
std::shared_mutex& FileStore::file_mutex(const std::string& filename) const {
    {
        std::shared_lock<std::shared_mutex> rlock(map_mutex_);
        auto it = file_mutexes_.find(filename);
        if (it != file_mutexes_.end())
            return *it->second;
    }
    std::unique_lock<std::shared_mutex> wlock(map_mutex_);
    // Second check: another thread may have inserted between the two locks.
    auto& ptr = file_mutexes_[filename];
    if (!ptr)
        ptr = std::make_unique<std::shared_mutex>();
    return *ptr;
}

// ─── safe_path ────────────────────────────────────────────────────────────────

std::string FileStore::safe_path(const std::string& filename) const {
    if (filename.empty())
        throw std::runtime_error("Filename must not be empty");
    if (filename.find("..") != std::string::npos)
        throw std::runtime_error("Filename contains '..' component: " + filename);
    return root_ + "/" + filename;
}

// ─── read ─────────────────────────────────────────────────────────────────────
//
//  Lock order: file shared_lock → cache internal mutex (inside get/put).
//  Multiple readers can hold the shared_lock simultaneously, so concurrent
//  reads of the same file are fully parallel once the first read populates
//  the cache.
//
std::vector<uint8_t> FileStore::read(const std::string& filename,
                                     uint64_t           offset,
                                     uint32_t           length) const {
    std::shared_lock<std::shared_mutex> lock(file_mutex(filename));

    // ── Cache lookup ─────────────────────────────────────────────────────────
    // We always cache the complete file and serve slices from the cached copy.
    // This is correct because the shared_lock above prevents any concurrent
    // writer from modifying the file (or the cache entry) while we're here.
    auto cached = cache_.get(filename);
    if (cached.has_value()) {
        const auto& data = *cached;
        uint64_t file_size = static_cast<uint64_t>(data.size());

        if (offset >= file_size)
            return {};   // Offset past EOF — return empty, not an error

        uint64_t available = file_size - offset;
        uint64_t to_return = (length == 0)
            ? available
            : std::min<uint64_t>(length, available);

        return std::vector<uint8_t>(
            data.begin() + static_cast<ptrdiff_t>(offset),
            data.begin() + static_cast<ptrdiff_t>(offset + to_return));
    }

    // ── Cache miss: read full file from disk ─────────────────────────────────
    const std::string path = safe_path(filename);
    int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0)
        throw std::runtime_error("Cannot open '" + filename +
                                 "': " + strerror(errno));

    struct stat st{};
    if (::fstat(fd, &st) < 0) {
        ::close(fd);
        throw std::runtime_error("fstat failed: " + std::string(strerror(errno)));
    }

    std::vector<uint8_t> full(static_cast<size_t>(st.st_size));
    if (!full.empty()) {
        ssize_t got = ::read(fd, full.data(), full.size());
        if (got < 0) {
            ::close(fd);
            throw std::runtime_error("Read failed for '" + filename +
                                     "': " + strerror(errno));
        }
        full.resize(static_cast<size_t>(got));
    }
    ::close(fd);

    // Populate cache with the full file before slicing.
    cache_.put(filename, full);

    // Slice the caller's requested window.
    uint64_t file_size = static_cast<uint64_t>(full.size());
    if (offset >= file_size)
        return {};

    uint64_t available = file_size - offset;
    uint64_t to_return = (length == 0)
        ? available
        : std::min<uint64_t>(length, available);

    return std::vector<uint8_t>(
        full.begin() + static_cast<ptrdiff_t>(offset),
        full.begin() + static_cast<ptrdiff_t>(offset + to_return));
}

// ─── write ────────────────────────────────────────────────────────────────────

void FileStore::write(const std::string&          filename,
                      uint64_t                    offset,
                      const std::vector<uint8_t>& data) {
    // Exclusive lock: blocks all concurrent readers and other writers.
    std::unique_lock<std::shared_mutex> lock(file_mutex(filename));

    // Invalidate before writing so no reader sees stale cached data.
    cache_.invalidate(filename);

    const std::string path = safe_path(filename);
    int fd = ::open(path.c_str(), O_WRONLY | O_CREAT, 0644);
    if (fd < 0)
        throw std::runtime_error("Cannot open/create '" + filename +
                                 "': " + strerror(errno));

    if (offset > 0 && ::lseek(fd, static_cast<off_t>(offset), SEEK_SET) < 0) {
        ::close(fd);
        throw std::runtime_error("Seek failed for '" + filename +
                                 "': " + strerror(errno));
    }

    const uint8_t* p    = data.data();
    size_t         left = data.size();
    while (left > 0) {
        ssize_t written = ::write(fd, p, left);
        if (written < 0) {
            ::close(fd);
            throw std::runtime_error("Write failed for '" + filename +
                                     "': " + strerror(errno));
        }
        p    += written;
        left -= static_cast<size_t>(written);
    }

    ::close(fd);
}

// ─── remove ───────────────────────────────────────────────────────────────────

void FileStore::remove(const std::string& filename) {
    std::unique_lock<std::shared_mutex> lock(file_mutex(filename));
    cache_.invalidate(filename);

    const std::string path = safe_path(filename);
    if (::unlink(path.c_str()) != 0)
        throw std::runtime_error("Cannot delete '" + filename +
                                 "': " + strerror(errno));
    // Note: the file's entry in file_mutexes_ is not removed here.  It will
    // be reused harmlessly if the file is recreated, and the wasted memory
    // is bounded by the number of unique filenames ever seen.
}

// ─── list ─────────────────────────────────────────────────────────────────────

std::vector<FileInfo> FileStore::list() const {
    DIR* dir = ::opendir(root_.c_str());
    if (!dir)
        throw std::runtime_error("Cannot open root dir: " +
                                 std::string(strerror(errno)));

    std::vector<FileInfo> entries;
    struct dirent* ent;
    while ((ent = ::readdir(dir)) != nullptr) {
        if (ent->d_name[0] == '.')
            continue;
        const std::string full = root_ + "/" + ent->d_name;
        struct stat st{};
        if (::stat(full.c_str(), &st) == 0 && S_ISREG(st.st_mode))
            entries.push_back({ent->d_name, static_cast<uint64_t>(st.st_size)});
    }
    ::closedir(dir);
    return entries;
}

// ─── stat ─────────────────────────────────────────────────────────────────────

uint64_t FileStore::stat(const std::string& filename) const {
    const std::string path = safe_path(filename);
    struct stat st{};
    if (::stat(path.c_str(), &st) != 0)
        throw std::runtime_error("Cannot stat '" + filename +
                                 "': " + strerror(errno));
    return static_cast<uint64_t>(st.st_size);
}

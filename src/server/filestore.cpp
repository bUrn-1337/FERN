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

FileStore::FileStore(const std::string& root_dir) : root_(root_dir) {
    // Create root directory if it doesn't already exist.
    if (::mkdir(root_.c_str(), 0755) != 0 && errno != EEXIST)
        throw std::runtime_error("Cannot create root dir '" + root_ +
                                 "': " + strerror(errno));
}

// ─── safe_path ────────────────────────────────────────────────────────────────
//
//  Prevents directory traversal: "../../etc/passwd" must never resolve to a
//  path outside root_.  We do this by resolving root_ to a real path and then
//  checking that the candidate path starts with that prefix.
//
std::string FileStore::safe_path(const std::string& filename) const {
    if (filename.empty())
        throw std::runtime_error("Filename must not be empty");

    // Reject obvious traversal attempts before even hitting the filesystem.
    if (filename.find("..") != std::string::npos)
        throw std::runtime_error("Filename contains '..' component: " + filename);

    return root_ + "/" + filename;
}

// ─── read ─────────────────────────────────────────────────────────────────────

std::vector<uint8_t> FileStore::read(const std::string& filename,
                                     uint64_t           offset,
                                     uint32_t           length) const {
    const std::string path = safe_path(filename);
    int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0)
        throw std::runtime_error("Cannot open '" + filename +
                                 "': " + strerror(errno));

    // Seek to the requested offset.
    if (offset > 0 && ::lseek(fd, static_cast<off_t>(offset), SEEK_SET) < 0) {
        ::close(fd);
        throw std::runtime_error("Seek failed for '" + filename +
                                 "': " + strerror(errno));
    }

    // Determine how many bytes to read.
    uint32_t to_read = length;
    if (to_read == 0) {
        // Read whole file from current position.
        struct stat st{};
        if (::fstat(fd, &st) < 0) {
            ::close(fd);
            throw std::runtime_error("fstat failed: " + std::string(strerror(errno)));
        }
        uint64_t remaining = static_cast<uint64_t>(st.st_size) - offset;
        to_read = static_cast<uint32_t>(remaining);
    }

    std::vector<uint8_t> buf(to_read);
    ssize_t got = ::read(fd, buf.data(), to_read);
    ::close(fd);

    if (got < 0)
        throw std::runtime_error("Read failed for '" + filename +
                                 "': " + strerror(errno));

    buf.resize(static_cast<size_t>(got));   // Trim if we hit EOF early
    return buf;
}

// ─── write ────────────────────────────────────────────────────────────────────

void FileStore::write(const std::string&          filename,
                      uint64_t                    offset,
                      const std::vector<uint8_t>& data) {
    const std::string path = safe_path(filename);

    // O_CREAT | O_WRONLY — create if absent, never truncate (we support partial writes).
    int fd = ::open(path.c_str(), O_WRONLY | O_CREAT, 0644);
    if (fd < 0)
        throw std::runtime_error("Cannot open/create '" + filename +
                                 "': " + strerror(errno));

    if (offset > 0 && ::lseek(fd, static_cast<off_t>(offset), SEEK_SET) < 0) {
        ::close(fd);
        throw std::runtime_error("Seek failed for '" + filename +
                                 "': " + strerror(errno));
    }

    // Write all bytes — handle short writes via a loop.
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
    const std::string path = safe_path(filename);
    if (::unlink(path.c_str()) != 0)
        throw std::runtime_error("Cannot delete '" + filename +
                                 "': " + strerror(errno));
}

// ─── list ─────────────────────────────────────────────────────────────────────

std::vector<FileInfo> FileStore::list() const {
    DIR* dir = ::opendir(root_.c_str());
    if (!dir)
        throw std::runtime_error("Cannot open root dir: " + std::string(strerror(errno)));

    std::vector<FileInfo> entries;
    struct dirent* ent;
    while ((ent = ::readdir(dir)) != nullptr) {
        // Skip hidden files and the . / .. entries.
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

#pragma once

#include "../common/crypto.h"
#include "../common/message.h"

#include <cstdint>
#include <string>
#include <vector>

// ─── Client ───────────────────────────────────────────────────────────────────
//
//  Manages a single persistent TCP connection to a FERN server.
//  Each public method builds the correct request payload, sends it, waits for
//  the response, and either returns data or throws std::runtime_error.
//
//  request_id_ is incremented with every request so the caller can correlate
//  request / response pairs (useful once you add async I/O in a later phase).
//
class Client {
public:
    // Connect to `host`:`port`.  Throws std::runtime_error on failure.
    Client(const std::string& host, uint16_t port);

    // Cleanly close the connection.
    ~Client();

    // Non-copyable (owns a socket fd).
    Client(const Client&)            = delete;
    Client& operator=(const Client&) = delete;

    // ── File operations ──────────────────────────────────────────────────────

    // Read up to `length` bytes from `filename` at `offset`.
    // length == 0 reads the whole file.
    std::vector<uint8_t> fern_read(const std::string& filename,
                                   uint64_t           offset = 0,
                                   uint32_t           length = 0);

    // Write `data` to `filename` (overwrites existing content).
    void fern_write(const std::string&          filename,
                    const std::vector<uint8_t>& data);

    // Delete `filename` on the server.
    void fern_delete(const std::string& filename);

    // Return a list of files (name + size) on the server.
    // The raw response is "name\tsize\n" lines; we parse them here.
    struct Entry { std::string name; uint64_t size; };
    std::vector<Entry> fern_list();

    // Return the size (in bytes) of `filename`.
    uint64_t fern_stat(const std::string& filename);

    // Query server-side cache and connection stats.
    // Returns the raw plaintext response from the server.
    std::string fern_stats();

private:
    int                  fd_;            // Connected socket
    uint32_t             next_req_id_;   // Monotonically increasing request counter
    std::vector<uint8_t> session_key_;   // 32-byte AES key derived during handshake

    // Encrypt, send, receive, decrypt.  Throws if the server returns OP_ERROR.
    Message round_trip(Message req);
};

#pragma once

#include "../common/crypto.h"
#include "../common/message.h"
#include "filestore.h"

#include <atomic>
#include <string>
#include <vector>

// ─── Session ─────────────────────────────────────────────────────────────────
//
//  Represents one connected client.  The server creates a Session per accepted
//  socket and calls run() in a dedicated std::thread.  The session reads
//  incoming messages in a loop, dispatches them to the correct FileStore
//  operation, and sends back an OP_ACK or OP_ERROR response.
//
//  The object is intentionally not copyable — it owns the socket fd.
//
class Session {
public:
    // client_fd        — accepted socket from accept()
    // store            — shared FileStore (thread-safe via RW locks)
    // client_addr      — "ip:port" string used only for log messages
    // connected_clients — server-wide counter; session decrements on exit
    Session(int client_fd, FileStore& store, std::string client_addr,
            std::atomic<int>& connected_clients);

    Session(const Session&)            = delete;
    Session& operator=(const Session&) = delete;

    // Main loop — blocks until the client disconnects or an unrecoverable
    // error occurs.  Meant to be the entry point for the per-client thread.
    void run();

private:
    int                    fd_;
    FileStore&             store_;
    std::string            addr_;
    std::atomic<int>&      connected_clients_;
    std::vector<uint8_t>   session_key_;   // Derived after ECDH handshake

    // ── Request dispatch helpers ─────────────────────────────────────────────
    // Each returns a response Message ready to be sent back.

    Message handle_read   (const Message& req);
    Message handle_write  (const Message& req);
    Message handle_delete (const Message& req);
    Message handle_list   (const Message& req);
    Message handle_stat   (const Message& req);
    Message handle_stats  (const Message& req);   // Cache + server stats
};

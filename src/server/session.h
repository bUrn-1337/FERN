#pragma once

#include "../common/message.h"
#include "filestore.h"

#include <string>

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
    // client_fd  — accepted socket from accept()
    // store      — shared FileStore (thread-safe at the POSIX level)
    // client_addr — dotted-decimal IP, used only for log messages
    Session(int client_fd, FileStore& store, std::string client_addr);

    // Non-copyable; moving is fine.
    Session(const Session&)            = delete;
    Session& operator=(const Session&) = delete;

    // Main loop — blocks until the client disconnects or an unrecoverable
    // error occurs.  Meant to be the entry point for the per-client thread.
    void run();

private:
    int        fd_;     // Connected socket descriptor
    FileStore& store_;
    std::string addr_;  // "ip:port" string for logging

    // ── Request dispatch helpers ─────────────────────────────────────────────
    // Each returns a response Message ready to be sent back.

    Message handle_read  (const Message& req);
    Message handle_write (const Message& req);
    Message handle_delete(const Message& req);
    Message handle_list  (const Message& req);
    Message handle_stat  (const Message& req);
};

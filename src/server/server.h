#pragma once

#include "filestore.h"

#include <atomic>
#include <string>

// ─── Server ───────────────────────────────────────────────────────────────────
//
//  Owns the listening socket and spawns one std::thread per accepted client
//  connection.  Each thread owns a Session whose lifetime matches the
//  connection.
//
//  Threads are detached so the server does not need to join them on shutdown
//  (acceptable for a dev tool; a production server would track threads for
//  graceful drain).
//
class Server {
public:
    // port      — TCP port to listen on
    // root_dir  — FileStore root directory
    // backlog   — listen() backlog size
    Server(uint16_t port, const std::string& root_dir, int backlog = 10);

    // Bind, listen, and enter the accept loop.  Blocks until stop() is called
    // or an unrecoverable error occurs.
    void run();

    // Signal the accept loop to exit.  Safe to call from a signal handler.
    void stop();

private:
    uint16_t          port_;
    int               backlog_;
    FileStore         store_;
    std::atomic<bool> running_{false};
    int               listen_fd_{-1};

    // Tracks how many client sessions are currently active.
    // Incremented in the accept loop, decremented when a session thread exits.
    // Exposed to Session objects via reference so handle_stats can report it.
    std::atomic<int>  connected_clients_{0};
};

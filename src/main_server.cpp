#include "server/server.h"

#include <csignal>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

// Global pointer so the SIGINT handler can call stop().
static Server* g_server = nullptr;

static void handle_signal(int) {
    if (g_server) g_server->stop();
}

// ─── main ────────────────────────────────────────────────────────────────────

int main(int argc, char* argv[]) {
    uint16_t    port     = 9090;
    std::string root_dir = "./fern_store";

    // Allow: ./fern_server [port] [root_dir]
    if (argc > 1) port     = static_cast<uint16_t>(std::stoi(argv[1]));
    if (argc > 2) root_dir = argv[2];

    // Register Ctrl-C handler for clean shutdown.
    std::signal(SIGINT,  handle_signal);
    std::signal(SIGTERM, handle_signal);

    try {
        Server server(port, root_dir);
        g_server = &server;
        server.run();
    } catch (const std::exception& e) {
        std::cerr << "[fatal] " << e.what() << "\n";
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}

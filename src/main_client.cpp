#include "client/client.h"

#include <cstdlib>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

// ─── Usage ───────────────────────────────────────────────────────────────────

static void print_usage() {
    std::cout <<
        "FERN client — commands:\n"
        "  list                         List files on server\n"
        "  write <filename> <data>      Write <data> to <filename>\n"
        "  read  <filename> [off] [len] Read file (or a slice)\n"
        "  delete <filename>            Delete file on server\n"
        "  stat  <filename>             Print file size\n"
        "  stats                        Print server cache and connection stats\n"
        "  quit / exit                  Disconnect and exit\n"
        "  help                         Show this message\n";
}

// ─── main ────────────────────────────────────────────────────────────────────

int main(int argc, char* argv[]) {
    std::string host = "127.0.0.1";
    uint16_t    port = 9090;

    // Allow: ./fern_client [host] [port]
    if (argc > 1) host = argv[1];
    if (argc > 2) port = static_cast<uint16_t>(std::stoi(argv[2]));

    try {
        Client client(host, port);
        std::cout << "Connected to " << host << ":" << port << "\n";
        print_usage();

        std::string line;
        while (true) {
            std::cout << "fern> ";
            if (!std::getline(std::cin, line)) break;  // EOF (Ctrl-D)

            std::istringstream ss(line);
            std::string        cmd;
            ss >> cmd;
            if (cmd.empty()) continue;

            try {
                // ── list ──────────────────────────────────────────────────
                if (cmd == "list") {
                    auto entries = client.fern_list();
                    if (entries.empty()) {
                        std::cout << "(no files)\n";
                    } else {
                        std::cout << std::left;
                        for (const auto& e : entries)
                            printf("  %-30s  %llu bytes\n",
                                   e.name.c_str(),
                                   static_cast<unsigned long long>(e.size));
                    }
                }

                // ── write ─────────────────────────────────────────────────
                else if (cmd == "write") {
                    std::string filename, data;
                    ss >> filename;
                    std::getline(ss, data);
                    // Trim leading space between filename and data.
                    if (!data.empty() && data.front() == ' ')
                        data.erase(0, 1);

                    if (filename.empty()) {
                        std::cerr << "Usage: write <filename> <data>\n";
                        continue;
                    }

                    client.fern_write(filename,
                                      std::vector<uint8_t>(data.begin(), data.end()));
                    std::cout << "OK: wrote " << data.size()
                              << " bytes to '" << filename << "'\n";
                }

                // ── read ──────────────────────────────────────────────────
                else if (cmd == "read") {
                    std::string filename;
                    uint64_t    offset = 0;
                    uint32_t    length = 0;
                    ss >> filename;
                    if (filename.empty()) {
                        std::cerr << "Usage: read <filename> [offset] [length]\n";
                        continue;
                    }
                    ss >> offset >> length;

                    auto data = client.fern_read(filename, offset, length);
                    std::cout << "--- " << filename << " ("
                              << data.size() << " bytes) ---\n";
                    std::cout.write(reinterpret_cast<const char*>(data.data()),
                                    static_cast<std::streamsize>(data.size()));
                    std::cout << "\n";
                }

                // ── delete ────────────────────────────────────────────────
                else if (cmd == "delete") {
                    std::string filename;
                    ss >> filename;
                    if (filename.empty()) {
                        std::cerr << "Usage: delete <filename>\n";
                        continue;
                    }
                    client.fern_delete(filename);
                    std::cout << "OK: deleted '" << filename << "'\n";
                }

                // ── stat ──────────────────────────────────────────────────
                else if (cmd == "stat") {
                    std::string filename;
                    ss >> filename;
                    if (filename.empty()) {
                        std::cerr << "Usage: stat <filename>\n";
                        continue;
                    }
                    uint64_t size = client.fern_stat(filename);
                    printf("'%s': %llu bytes\n", filename.c_str(),
                           static_cast<unsigned long long>(size));
                }

                // ── stats ─────────────────────────────────────────────────
                else if (cmd == "stats") {
                    std::cout << client.fern_stats() << "\n";
                }

                // ── quit ──────────────────────────────────────────────────
                else if (cmd == "quit" || cmd == "exit") {
                    break;
                }

                // ── help ──────────────────────────────────────────────────
                else if (cmd == "help") {
                    print_usage();
                }

                else {
                    std::cerr << "Unknown command: '" << cmd
                              << "'. Type 'help' for commands.\n";
                }

            } catch (const std::exception& e) {
                std::cerr << "Error: " << e.what() << "\n";
            }
        }

        std::cout << "\nDisconnected.\n";

    } catch (const std::exception& e) {
        std::cerr << "[fatal] " << e.what() << "\n";
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}

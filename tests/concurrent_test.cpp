// concurrent_test.cpp
//
//  Stress-tests the FERN server under concurrent multi-client load.
//
//  Starts an embedded server on a background thread, then spawns
//  NUM_THREADS client threads.  Each client thread does OPS_EACH operations
//  (mix of reads and writes) on a shared set of files, then disconnects.
//
//  After all client threads finish, one last client queries the server stats
//  and prints the cache hit rate — the key resume number this test produces.
//
//  Usage: ./fern_stress_test [port]   (default port: 9091)

#include "server/server.h"
#include "client/client.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <random>
#include <string>
#include <thread>
#include <vector>

// ─── Config ──────────────────────────────────────────────────────────────────

static constexpr int         NUM_THREADS  = 10;
static constexpr int         OPS_EACH     = 100;
static constexpr double      WRITE_RATIO  = 0.30;   // 30 % writes, 70 % reads
static const     std::string TEST_STORE   = "/tmp/fern_stress_store";

static const std::vector<std::string> FILES = {
    "alpha.txt", "beta.txt", "gamma.txt", "delta.txt", "epsilon.txt"
};

// ─── Worker ──────────────────────────────────────────────────────────────────

static void worker(const std::string& host, uint16_t port,
                   int thread_id, std::atomic<int>& errors) {
    try {
        Client client(host, port);

        std::mt19937                          rng(static_cast<unsigned>(thread_id * 31337));
        std::uniform_int_distribution<int>    file_pick(0, static_cast<int>(FILES.size()) - 1);
        std::uniform_real_distribution<double> op_pick(0.0, 1.0);

        for (int i = 0; i < OPS_EACH; ++i) {
            const std::string& fname = FILES[static_cast<size_t>(file_pick(rng))];

            try {
                if (op_pick(rng) < WRITE_RATIO) {
                    // Write: "t<id>-i<iter>-data"
                    std::string payload =
                        "thread" + std::to_string(thread_id) +
                        "_iter"  + std::to_string(i) + "_data";
                    client.fern_write(fname,
                        std::vector<uint8_t>(payload.begin(), payload.end()));
                } else {
                    // Read the whole file (cache-friendly).
                    client.fern_read(fname, 0, 0);
                }
            } catch (const std::exception& e) {
                // A read on a not-yet-written file is not a real error —
                // skip it.  Track genuine errors.
                if (std::strstr(e.what(), "No such file") == nullptr)
                    ++errors;
            }
        }
    } catch (const std::exception& e) {
        std::cerr << "[worker " << thread_id << "] fatal: " << e.what() << "\n";
        ++errors;
    }
}

// ─── main ────────────────────────────────────────────────────────────────────

int main(int argc, char* argv[]) {
    uint16_t port = 9091;
    if (argc > 1) port = static_cast<uint16_t>(std::stoi(argv[1]));

    const std::string host = "127.0.0.1";

    // ── Clean up any leftover store from a previous run ───────────────────────
    std::filesystem::remove_all(TEST_STORE);

    // ── Start an embedded server on a background thread ───────────────────────
    Server server(port, TEST_STORE);
    std::thread server_thread([&server]() { server.run(); });

    // Give the server a moment to bind and enter its accept loop.
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    std::cout << "FERN stress test\n"
              << "  threads : " << NUM_THREADS << "\n"
              << "  ops each: " << OPS_EACH    << "\n"
              << "  files   : " << FILES.size() << " shared\n"
              << "  write % : " << static_cast<int>(WRITE_RATIO * 100) << "%\n\n"
              << "Running…\n";

    // ── Spawn client threads ──────────────────────────────────────────────────
    std::atomic<int> errors{0};
    std::vector<std::thread> threads;
    threads.reserve(NUM_THREADS);

    for (int t = 0; t < NUM_THREADS; ++t)
        threads.emplace_back(worker, host, port, t, std::ref(errors));

    for (auto& t : threads)
        t.join();

    // ── Query final stats ─────────────────────────────────────────────────────
    std::string stats_str;
    try {
        Client stats_client(host, port);
        stats_str = stats_client.fern_stats();
    } catch (const std::exception& e) {
        stats_str = std::string("(stats unavailable: ") + e.what() + ")";
    }

    // ── Shut down server ──────────────────────────────────────────────────────
    server.stop();
    server_thread.join();

    // ── Print results ─────────────────────────────────────────────────────────
    int total_ops = NUM_THREADS * OPS_EACH;
    std::cout << "\nResults:\n"
              << "  total ops : " << total_ops << "\n"
              << "  errors    : " << errors.load() << "\n"
              << "  " << stats_str << "\n";

    // Clean up.
    std::filesystem::remove_all(TEST_STORE);

    return errors.load() == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

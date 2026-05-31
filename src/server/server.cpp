#include "server.h"
#include "session.h"

#include <arpa/inet.h>
#include <cstring>
#include <iostream>
#include <netinet/in.h>
#include <stdexcept>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

// ─── Constructor ─────────────────────────────────────────────────────────────

Server::Server(uint16_t port, const std::string& root_dir, int backlog)
    : port_(port), backlog_(backlog), store_(root_dir) {}

// ─── stop ────────────────────────────────────────────────────────────────────

void Server::stop() {
    running_ = false;
    if (listen_fd_ >= 0) {
        ::shutdown(listen_fd_, SHUT_RDWR);
        ::close(listen_fd_);
        listen_fd_ = -1;
    }
}

// ─── run ─────────────────────────────────────────────────────────────────────

void Server::run() {
    listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd_ < 0)
        throw std::runtime_error("socket(): " + std::string(strerror(errno)));

    int opt = 1;
    ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family      = AF_INET;
    addr.sin_port        = htons(port_);
    addr.sin_addr.s_addr = INADDR_ANY;

    if (::bind(listen_fd_,
               reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        ::close(listen_fd_);
        throw std::runtime_error("bind(): " + std::string(strerror(errno)));
    }

    if (::listen(listen_fd_, backlog_) < 0) {
        ::close(listen_fd_);
        throw std::runtime_error("listen(): " + std::string(strerror(errno)));
    }

    running_ = true;
    std::cout << "[server] FERN listening on port " << port_ << "\n";

    while (running_) {
        sockaddr_in client_addr{};
        socklen_t   client_len = sizeof(client_addr);

        int client_fd = ::accept(listen_fd_,
                                 reinterpret_cast<sockaddr*>(&client_addr),
                                 &client_len);
        if (client_fd < 0) {
            if (!running_) break;
            std::cerr << "[server] accept() error: " << strerror(errno) << "\n";
            continue;
        }

        char ip_buf[INET_ADDRSTRLEN];
        ::inet_ntop(AF_INET, &client_addr.sin_addr, ip_buf, sizeof(ip_buf));
        std::string client_str =
            std::string(ip_buf) + ":" +
            std::to_string(ntohs(client_addr.sin_port));

        ++connected_clients_;

        // Spawn a detached thread; capture by value except the shared
        // store_ and connected_clients_ which are taken by reference via `this`.
        std::thread([client_fd, client_str, this]() {
            Session s(client_fd, store_, client_str, connected_clients_);
            s.run();
            --connected_clients_;
        }).detach();
    }

    std::cout << "[server] shutting down\n";
}

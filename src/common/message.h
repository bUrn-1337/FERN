#pragma once

#include "protocol.h"

#include <arpa/inet.h>   // htonl / ntohl
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

// ─── Message ─────────────────────────────────────────────────────────────────
//
//  A fully-assembled in-memory representation of one FERN protocol message.
//  Use the static factory helpers to build requests, and the recv_* helpers
//  to read messages off a socket.
//
struct Message {
    MessageHeader        header;   // Already in host byte order after recv
    std::vector<uint8_t> payload;

    // ── Serialise ────────────────────────────────────────────────────────────
    //
    //  Returns the complete on-wire bytes (header + payload) ready to pass
    //  to send().  Header fields are converted to network byte order here.
    //
    std::vector<uint8_t> serialise() const {
        MessageHeader wire = header;
        wire.payload_len = htonl(header.payload_len);
        wire.request_id  = htonl(header.request_id);

        std::vector<uint8_t> buf(sizeof(wire) + payload.size());
        std::memcpy(buf.data(), &wire, sizeof(wire));
        if (!payload.empty())
            std::memcpy(buf.data() + sizeof(wire), payload.data(), payload.size());
        return buf;
    }

    // ── Factory helpers ──────────────────────────────────────────────────────

    static Message make(uint8_t op, uint32_t request_id,
                        std::vector<uint8_t> payload = {}) {
        Message m;
        m.header.version     = FERN_VERSION;
        m.header.op          = op;
        m.header.payload_len = static_cast<uint32_t>(payload.size());
        m.header.request_id  = request_id;
        m.payload            = std::move(payload);
        return m;
    }

    static Message make_ack(uint32_t request_id, std::vector<uint8_t> data = {}) {
        return make(OP_ACK, request_id, std::move(data));
    }

    static Message make_error(uint32_t request_id, const std::string& msg) {
        return make(OP_ERROR, request_id,
                    std::vector<uint8_t>(msg.begin(), msg.end()));
    }
};

// ─── I/O helpers ─────────────────────────────────────────────────────────────

// Blocking read of exactly `n` bytes from fd into buf.
// Returns false if the connection was closed cleanly (0-byte read).
// Throws std::runtime_error on genuine errors.
inline bool recv_exact(int fd, void* buf, size_t n) {
    uint8_t* p   = static_cast<uint8_t*>(buf);
    size_t   left = n;
    while (left > 0) {
        ssize_t got = ::recv(fd, p, left, 0);
        if (got == 0) return false;          // Peer closed connection
        if (got < 0)
            throw std::runtime_error("recv failed: " + std::string(strerror(errno)));
        p    += got;
        left -= static_cast<size_t>(got);
    }
    return true;
}

// Read one complete Message from the socket (header then payload).
// Returns false when the peer has closed the connection gracefully.
inline bool recv_message(int fd, Message& out) {
    MessageHeader wire{};
    if (!recv_exact(fd, &wire, sizeof(wire)))
        return false;

    // Convert network → host byte order
    out.header.version     = wire.version;
    out.header.op          = wire.op;
    out.header.payload_len = ntohl(wire.payload_len);
    out.header.request_id  = ntohl(wire.request_id);

    if (out.header.version != FERN_VERSION)
        throw std::runtime_error("Unsupported protocol version: " +
                                 std::to_string(out.header.version));

    out.payload.resize(out.header.payload_len);
    if (out.header.payload_len > 0 &&
        !recv_exact(fd, out.payload.data(), out.header.payload_len))
        throw std::runtime_error("Connection closed mid-payload");

    return true;
}

// Blocking send of all bytes in buf to fd.
inline void send_all(int fd, const std::vector<uint8_t>& buf) {
    const uint8_t* p    = buf.data();
    size_t         left = buf.size();
    while (left > 0) {
        ssize_t sent = ::send(fd, p, left, MSG_NOSIGNAL);
        if (sent < 0)
            throw std::runtime_error("send failed: " + std::string(strerror(errno)));
        p    += sent;
        left -= static_cast<size_t>(sent);
    }
}

inline void send_message(int fd, const Message& m) {
    send_all(fd, m.serialise());
}

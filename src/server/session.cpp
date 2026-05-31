#include "session.h"

#include <arpa/inet.h>
#include <endian.h>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <unistd.h>

// ─── Constructor ─────────────────────────────────────────────────────────────

Session::Session(int client_fd, FileStore& store, std::string client_addr,
                 std::atomic<int>& connected_clients)
    : fd_(client_fd), store_(store), addr_(std::move(client_addr)),
      connected_clients_(connected_clients) {}

// ─── run ─────────────────────────────────────────────────────────────────────

void Session::run() {
    std::cout << "[session] client connected: " << addr_ << "\n";

    try {
        // ── ECDH handshake ───────────────────────────────────────────────────
        // Must complete before any file-operation message is processed.
        // Throws on failure — the outer catch will close the socket.
        session_key_ = crypto::server_handshake(fd_);
        std::cout << "[session] handshake complete: " << addr_ << "\n";

        // ── Encrypted message loop ───────────────────────────────────────────
        // recv_message reads the wire frame (plaintext header + encrypted payload).
        // We decrypt the payload, dispatch, then encrypt the response payload
        // before sending.  If decrypt() throws (GCM tag mismatch), the outer
        // catch closes the connection without sending any response — this is
        // intentional: responding to forged messages helps attackers.
        Message wire;
        while (recv_message(fd_, wire)) {
            // Decrypt then decompress.  If either throws, the outer catch
            // closes the connection.
            wire.payload = crypto::decompress_payload(
                               crypto::decrypt(session_key_, wire.payload));
            wire.header.payload_len = static_cast<uint32_t>(wire.payload.size());

            Message resp;
            try {
                switch (wire.header.op) {
                    case OP_READ:   resp = handle_read   (wire); break;
                    case OP_WRITE:  resp = handle_write  (wire); break;
                    case OP_DELETE: resp = handle_delete (wire); break;
                    case OP_LIST:   resp = handle_list   (wire); break;
                    case OP_STAT:   resp = handle_stat   (wire); break;
                    case OP_STATS:  resp = handle_stats  (wire); break;
                    default:
                        resp = Message::make_error(wire.header.request_id,
                                   "Unknown opcode: " +
                                   std::to_string(wire.header.op));
                }
            } catch (const std::exception& e) {
                // Operation-level error — send OP_ERROR, keep session alive.
                resp = Message::make_error(wire.header.request_id, e.what());
            }

            // Compress then encrypt before sending.
            resp.payload = crypto::encrypt(session_key_,
                               crypto::compress_payload(resp.payload));
            resp.header.payload_len = static_cast<uint32_t>(resp.payload.size());
            send_message(fd_, resp);
        }
    } catch (const std::exception& e) {
        std::cerr << "[session] " << addr_ << " error: " << e.what() << "\n";
    }

    ::close(fd_);
    std::cout << "[session] client disconnected: " << addr_ << "\n";
}

// ─── handle_read ─────────────────────────────────────────────────────────────
//
//  Payload: [uint64_t offset | uint32_t length | filename bytes]
//
Message Session::handle_read(const Message& req) {
    if (req.payload.size() < 12)
        throw std::runtime_error("OP_READ payload too short");

    const uint8_t* p = req.payload.data();

    uint64_t offset;
    uint32_t length;
    std::memcpy(&offset, p,     8); offset = be64toh(offset);
    std::memcpy(&length, p + 8, 4); length = ntohl(length);

    std::string filename(reinterpret_cast<const char*>(p + 12),
                         req.payload.size() - 12);

    auto data = store_.read(filename, offset, length);
    return Message::make_ack(req.header.request_id, std::move(data));
}

// ─── handle_write ────────────────────────────────────────────────────────────
//
//  Payload: [uint16_t name_len | filename (name_len bytes) | data bytes]
//
Message Session::handle_write(const Message& req) {
    if (req.payload.size() < 2)
        throw std::runtime_error("OP_WRITE payload too short");

    const uint8_t* p = req.payload.data();

    uint16_t name_len;
    std::memcpy(&name_len, p, 2);
    name_len = ntohs(name_len);

    if (req.payload.size() < static_cast<size_t>(2 + name_len))
        throw std::runtime_error("OP_WRITE: name_len exceeds payload");

    std::string filename(reinterpret_cast<const char*>(p + 2), name_len);

    const uint8_t* data_start = p + 2 + name_len;
    size_t         data_len   = req.payload.size() - 2 - name_len;

    store_.write(filename, 0,
                 std::vector<uint8_t>(data_start, data_start + data_len));

    return Message::make_ack(req.header.request_id);
}

// ─── handle_delete ───────────────────────────────────────────────────────────
//
//  Payload: filename bytes only.
//
Message Session::handle_delete(const Message& req) {
    if (req.payload.empty())
        throw std::runtime_error("OP_DELETE: filename is empty");

    std::string filename(reinterpret_cast<const char*>(req.payload.data()),
                         req.payload.size());
    store_.remove(filename);
    return Message::make_ack(req.header.request_id);
}

// ─── handle_list ─────────────────────────────────────────────────────────────
//
//  Response payload: newline-separated "filename\tsize" lines.
//
Message Session::handle_list(const Message& req) {
    auto entries = store_.list();

    std::string body;
    for (const auto& e : entries)
        body += e.name + "\t" + std::to_string(e.size) + "\n";

    return Message::make_ack(req.header.request_id,
                             std::vector<uint8_t>(body.begin(), body.end()));
}

// ─── handle_stat ─────────────────────────────────────────────────────────────
//
//  Payload: filename bytes only.
//  Response: uint64_t file size in network byte order.
//
Message Session::handle_stat(const Message& req) {
    if (req.payload.empty())
        throw std::runtime_error("OP_STAT: filename is empty");

    std::string filename(reinterpret_cast<const char*>(req.payload.data()),
                         req.payload.size());

    uint64_t size     = store_.stat(filename);
    uint64_t size_net = htobe64(size);

    return Message::make_ack(
        req.header.request_id,
        std::vector<uint8_t>(reinterpret_cast<const uint8_t*>(&size_net),
                             reinterpret_cast<const uint8_t*>(&size_net) + 8));
}

// ─── handle_stats ────────────────────────────────────────────────────────────
//
//  No request payload.
//  Response payload: space-separated key=value string.
//
Message Session::handle_stats(const Message& req) {
    auto s      = store_.cache_stats();
    uint64_t total = s.hits + s.misses;
    double   rate  = total > 0 ? (100.0 * static_cast<double>(s.hits) /
                                  static_cast<double>(total))
                               : 0.0;

    auto cs = crypto::compression_stats();
    std::ostringstream oss;
    oss << "cache_hits="    << s.hits
        << " cache_misses=" << s.misses
        << " hit_rate="     << std::fixed << std::setprecision(1) << rate << "%"
        << " connected_clients=" << connected_clients_.load()
        << " avg_compression_ratio=";
    if (cs.bytes_in == 0) {
        oss << "N/A";
    } else {
        oss << std::setprecision(2)
            << (static_cast<double>(cs.bytes_out) /
                static_cast<double>(cs.bytes_in));
    }

    std::string body = oss.str();
    return Message::make_ack(req.header.request_id,
                             std::vector<uint8_t>(body.begin(), body.end()));
}

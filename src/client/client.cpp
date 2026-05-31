#include "client.h"

#include <arpa/inet.h>
#include <cstring>
#include <netdb.h>
#include <stdexcept>
#include <sys/socket.h>
#include <unistd.h>
#include <sstream>

// ─── Constructor ─────────────────────────────────────────────────────────────

Client::Client(const std::string& host, uint16_t port)
    : fd_(-1), next_req_id_(1) {

    // Resolve hostname (works for both "localhost" and dotted-decimal IPs).
    addrinfo hints{};
    hints.ai_family   = AF_INET;
    hints.ai_socktype = SOCK_STREAM;

    addrinfo* res = nullptr;
    int rc = ::getaddrinfo(host.c_str(), std::to_string(port).c_str(),
                           &hints, &res);
    if (rc != 0)
        throw std::runtime_error("getaddrinfo: " + std::string(gai_strerror(rc)));

    fd_ = ::socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd_ < 0) {
        ::freeaddrinfo(res);
        throw std::runtime_error("socket(): " + std::string(strerror(errno)));
    }

    if (::connect(fd_, res->ai_addr, res->ai_addrlen) < 0) {
        ::close(fd_);
        ::freeaddrinfo(res);
        throw std::runtime_error("connect() to " + host + ":" +
                                 std::to_string(port) +
                                 " failed: " + strerror(errno));
    }

    ::freeaddrinfo(res);

    // Perform ECDH handshake immediately after connecting.
    // All subsequent messages on this socket are encrypted with the derived key.
    session_key_ = crypto::client_handshake(fd_);
}

// ─── Destructor ───────────────────────────────────────────────────────────────

Client::~Client() {
    if (fd_ >= 0) {
        ::shutdown(fd_, SHUT_RDWR);
        ::close(fd_);
    }
}

// ─── round_trip ───────────────────────────────────────────────────────────────

Message Client::round_trip(Message req) {
    // Compress then encrypt before sending.
    req.payload = crypto::encrypt(session_key_,
                                  crypto::compress_payload(req.payload));
    req.header.payload_len = static_cast<uint32_t>(req.payload.size());
    send_message(fd_, req);

    // Receive, decrypt then decompress.  Either step throws on failure.
    Message wire;
    if (!recv_message(fd_, wire))
        throw std::runtime_error("Server closed connection unexpectedly");
    wire.payload = crypto::decompress_payload(
                       crypto::decrypt(session_key_, wire.payload));
    wire.header.payload_len = static_cast<uint32_t>(wire.payload.size());

    if (wire.header.op == OP_ERROR) {
        std::string err(wire.payload.begin(), wire.payload.end());
        throw std::runtime_error("Server error: " + err);
    }

    return wire;
}

// ─── fern_read ────────────────────────────────────────────────────────────────
//
//  Payload: [ uint64_t offset | uint32_t length | filename bytes ]
//
std::vector<uint8_t> Client::fern_read(const std::string& filename,
                                       uint64_t           offset,
                                       uint32_t           length) {
    // Build payload.
    uint64_t off_net = htobe64(offset);
    uint32_t len_net = htonl(length);

    std::vector<uint8_t> payload(12 + filename.size());
    std::memcpy(payload.data(),     &off_net, 8);
    std::memcpy(payload.data() + 8, &len_net, 4);
    std::memcpy(payload.data() + 12, filename.data(), filename.size());

    auto resp = round_trip(Message::make(OP_READ, next_req_id_++, std::move(payload)));
    return std::move(resp.payload);
}

// ─── fern_write ───────────────────────────────────────────────────────────────
//
//  Payload: [ uint16_t name_len | filename (name_len bytes) | data bytes ]
//
void Client::fern_write(const std::string&          filename,
                        const std::vector<uint8_t>& data) {
    if (filename.size() > 0xFFFF)
        throw std::runtime_error("Filename too long");

    uint16_t name_len     = static_cast<uint16_t>(filename.size());
    uint16_t name_len_net = htons(name_len);

    std::vector<uint8_t> payload(2 + name_len + data.size());
    std::memcpy(payload.data(),              &name_len_net, 2);
    std::memcpy(payload.data() + 2,          filename.data(), name_len);
    std::memcpy(payload.data() + 2 + name_len, data.data(),  data.size());

    round_trip(Message::make(OP_WRITE, next_req_id_++, std::move(payload)));
}

// ─── fern_delete ──────────────────────────────────────────────────────────────

void Client::fern_delete(const std::string& filename) {
    std::vector<uint8_t> payload(filename.begin(), filename.end());
    round_trip(Message::make(OP_DELETE, next_req_id_++, std::move(payload)));
}

// ─── fern_list ────────────────────────────────────────────────────────────────

std::vector<Client::Entry> Client::fern_list() {
    auto resp = round_trip(Message::make(OP_LIST, next_req_id_++));

    std::string body(resp.payload.begin(), resp.payload.end());
    std::vector<Entry> entries;

    std::istringstream ss(body);
    std::string line;
    while (std::getline(ss, line)) {
        auto tab = line.find('\t');
        if (tab == std::string::npos) continue;
        Entry e;
        e.name = line.substr(0, tab);
        e.size = std::stoull(line.substr(tab + 1));
        entries.push_back(std::move(e));
    }
    return entries;
}

// ─── fern_stat ────────────────────────────────────────────────────────────────

uint64_t Client::fern_stat(const std::string& filename) {
    std::vector<uint8_t> payload(filename.begin(), filename.end());
    auto resp = round_trip(Message::make(OP_STAT, next_req_id_++, std::move(payload)));

    if (resp.payload.size() < 8)
        throw std::runtime_error("OP_STAT response too short");

    uint64_t size_net;
    std::memcpy(&size_net, resp.payload.data(), 8);
    return be64toh(size_net);
}

// ─── fern_stats ───────────────────────────────────────────────────────────────

std::string Client::fern_stats() {
    auto resp = round_trip(Message::make(OP_STATS, next_req_id_++));
    return std::string(resp.payload.begin(), resp.payload.end());
}

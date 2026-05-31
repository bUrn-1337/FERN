#pragma once

#include <cstdint>

// ─── Protocol Version ────────────────────────────────────────────────────────
constexpr uint8_t FERN_VERSION = 1;

// ─── Operation Codes ─────────────────────────────────────────────────────────
// Client → Server requests
constexpr uint8_t OP_READ   = 0x01;  // Read bytes from a file
constexpr uint8_t OP_WRITE  = 0x02;  // Write bytes to a file
constexpr uint8_t OP_DELETE = 0x03;  // Delete a file
constexpr uint8_t OP_LIST   = 0x04;  // List files in root
constexpr uint8_t OP_STAT   = 0x05;  // Get file metadata
constexpr uint8_t OP_STATS     = 0x06;  // Query server-side stats (cache hits, clients, …)
constexpr uint8_t OP_HANDSHAKE = 0x07;  // ECDH public key exchange (first message on connect)

// Server → Client responses
constexpr uint8_t OP_ACK    = 0x10;  // Generic success acknowledgement
constexpr uint8_t OP_ERROR  = 0x11;  // Error; payload contains error string

// ─── Wire Header ─────────────────────────────────────────────────────────────
//
//  Every message — both requests and responses — starts with this 10-byte
//  fixed-size header, followed immediately by `payload_len` bytes of payload.
//
//  All multi-byte fields are sent in network byte order (big-endian).
//
//   Offset  Size  Field
//   ------  ----  -----
//        0     1  version      — must equal FERN_VERSION (1)
//        1     1  op           — one of the OP_* constants above
//        2     4  payload_len  — byte count of the payload that follows
//        6     4  request_id   — echoed in the response so the client can
//                               match replies to outstanding requests
//
#pragma pack(push, 1)
struct MessageHeader {
    uint8_t  version;      // Protocol version
    uint8_t  op;           // Operation code (OP_*)
    uint32_t payload_len;  // Payload size in bytes (network byte order)
    uint32_t request_id;   // Echoed back in the response
};
#pragma pack(pop)

static_assert(sizeof(MessageHeader) == 10, "MessageHeader must be exactly 10 bytes");

// ─── OP_READ request payload ─────────────────────────────────────────────────
//
//  After the header: [ uint64_t offset | uint32_t length | filename (rest) ]
//
//  offset   — byte offset into the file to start reading from
//  length   — how many bytes to read (0 = read entire file)
//  filename — UTF-8 path relative to the server root, NOT null-terminated;
//             its length is derived from payload_len - 12
//
// ─── OP_WRITE request payload ────────────────────────────────────────────────
//
//  After the header: [ uint16_t name_len | filename (name_len bytes) | data ]
//
//  name_len — length of the filename that follows
//  filename — UTF-8 path, name_len bytes
//  data     — raw bytes to write; length = payload_len - 2 - name_len
//
// ─── OP_DELETE / OP_STAT request payload ────────────────────────────────────
//
//  After the header: filename only (plain bytes, no length prefix needed
//  because payload_len already encodes it)
//
// ─── OP_STATS request payload ────────────────────────────────────────────────
//
//  No payload (payload_len == 0).
//  Response payload: plaintext key=value pairs, space-separated.
//    e.g. "cache_hits=142 cache_misses=38 hit_rate=78.9% connected_clients=3"
//
// ─── OP_LIST request payload ─────────────────────────────────────────────────
//
//  No payload (payload_len == 0).
//
// ─── OP_ACK response payload ─────────────────────────────────────────────────
//
//  Raw bytes returned by the operation (file data, listing text, etc.).
//  May be empty (payload_len == 0) for write / delete success.
//
// ─── OP_ERROR response payload ───────────────────────────────────────────────
//
//  UTF-8 human-readable error string; not null-terminated.

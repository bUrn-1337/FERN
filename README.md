# FERN — Fast Encrypted Remote Network Filesystem

FERN is a networked filesystem built from scratch in C++17. A persistent TCP
server exposes a directory of files through a compact binary protocol; any
number of clients connect, perform file operations, and receive responses.
Every connection is secured with an ephemeral ECDH key exchange and
AES-256-GCM authenticated encryption. Reads are accelerated by a
thread-safe LRU cache with per-file reader-writer locking, and large payloads
are compressed with zlib before encryption. The project was built phase by
phase — wire protocol → concurrency → crypto → polish — so every layer is
understood before the next is added.

---

## Architecture

```
  ┌─────────────────────────────┐
  │           Client            │
  │  fern_read / fern_write     │
  │  fern_delete / fern_list    │
  │  fern_stat  / fern_stats    │
  └──────────────┬──────────────┘
                 │  TCP
                 │  ECDH handshake (per connection)
                 │  compress → AES-256-GCM encrypt  (send)
                 │  AES-256-GCM decrypt → decompress (recv)
                 │
  ┌──────────────▼──────────────────────────────────────┐
  │                      Server                          │
  │                                                      │
  │   accept() ──► std::thread ──► Session               │
  │                                   │                  │
  │                            ┌──────▼──────────────┐   │
  │                            │      FileStore       │   │
  │                            │                      │   │
  │                            │  ┌────────────────┐  │   │
  │                            │  │   LRU Cache    │  │   │
  │                            │  │  (64 entries)  │  │   │
  │                            │  └────────────────┘  │   │
  │                            │  ┌────────────────┐  │   │
  │                            │  │  RW Locks      │  │   │
  │                            │  │  (per file)    │  │   │
  │                            │  └────────────────┘  │   │
  │                            │  ┌────────────────┐  │   │
  │                            │  │  Disk          │  │   │
  │                            │  │  (./fern_store)│  │   │
  │                            │  └────────────────┘  │   │
  │                            └──────────────────────┘   │
  └──────────────────────────────────────────────────────┘
```

The server spawns one `std::thread` per accepted connection. Each thread owns
a `Session` that handles the handshake, then processes messages in a loop.
`FileStore` sits underneath all sessions and is the only component that touches
the disk; the LRU cache and per-file `shared_mutex` objects live inside it.

---

## Wire Protocol

Every message starts with a fixed 10-byte header (all multi-byte fields in
network byte order), followed immediately by `payload_len` bytes:

```
 Offset  Size  Field
 ──────  ────  ─────────────────────────────────────────────────
      0     1  version      Protocol version (always 1)
      1     1  op           Operation code (see below)
      2     4  payload_len  Byte count of the payload that follows
      6     4  request_id   Echoed in the response for matching
```

The header is always plaintext. After the handshake, the payload is an
encrypted blob: `[12-byte IV][16-byte GCM tag][ciphertext]`. The ciphertext
itself is the zlib-compressed original payload (when it exceeded 256 bytes).

| Code   | Name           | Direction        | Payload                                   |
|--------|----------------|------------------|-------------------------------------------|
| `0x01` | `OP_READ`      | Client → Server  | `uint64 offset \| uint32 len \| filename` |
| `0x02` | `OP_WRITE`     | Client → Server  | `uint16 name_len \| filename \| data`     |
| `0x03` | `OP_DELETE`    | Client → Server  | `filename`                                |
| `0x04` | `OP_LIST`      | Client → Server  | *(empty)*                                 |
| `0x05` | `OP_STAT`      | Client → Server  | `filename`                                |
| `0x06` | `OP_STATS`     | Client → Server  | *(empty)*                                 |
| `0x07` | `OP_HANDSHAKE` | Client → Server  | SPKI DER public key                       |
| `0x10` | `OP_ACK`       | Server → Client  | Operation result bytes                    |
| `0x11` | `OP_ERROR`     | Server → Client  | UTF-8 error string                        |

---

## Crypto Handshake

The handshake runs once per TCP connection, before any file-operation message
is exchanged. Both messages are unencrypted.

```
Client                                          Server
  │                                               │
  │  1. Generate ephemeral P-256 keypair          │
  │  2. Serialize public key (SPKI DER, ~91 B)    │
  │──── OP_HANDSHAKE + public key ───────────────►│
  │                                               │  3. Generate ephemeral P-256 keypair
  │                                               │  4. Serialize public key
  │◄─── OP_ACK + public key ─────────────────────│
  │                                               │
  │  5. ECDH: shared_secret = privA × pubB        │  5. ECDH: shared_secret = privB × pubA
  │  6. HKDF-SHA256(shared_secret) → 32-byte key  │  6. HKDF-SHA256(shared_secret) → 32-byte key
  │                                               │
  │════════════ all subsequent messages encrypted ════════════════════════│
```

**Why these choices:**

- **Ephemeral ECDH (forward secrecy)** — keypairs are discarded after the
  handshake. An attacker who records traffic today and compromises the server
  later still cannot decrypt past sessions; there is no long-term key that
  derived the session key.

- **AES-256-GCM over AES-CBC** — GCM is an AEAD cipher. The 16-byte
  authentication tag covers the ciphertext; any tampering is detected before
  the plaintext is revealed. CBC provides confidentiality only — without a
  separate MAC it is vulnerable to padding-oracle and bit-flipping attacks.

- **HKDF over raw shared secret** — the ECDH output is a point on the
  elliptic curve, not a uniformly random value. HKDF extracts the entropy
  into a pseudo-random key via HMAC-SHA256 then expands it to the required
  length. The `info` string also domain-separates this key from any other key
  that might be derived from the same shared secret in a different context.

---

## Concurrency Model

**Per-file reader-writer locks** (`std::shared_mutex`, one per filename):

- Multiple readers of the same file each hold a `shared_lock` simultaneously
  — no contention between concurrent reads.
- A write or delete acquires a `unique_lock`, blocking other operations on
  *that file only*; operations on different files proceed in parallel.

**LRU cache** (capacity 64 entries, configurable):

- Classic `list + unordered_map<key, iterator>` structure; both lookup and
  eviction are O(1). `std::list::splice` moves a cache hit to the front
  without invalidating the iterator stored in the map.
- A single internal `std::mutex` guards the cache. The critical section is
  pointer manipulation only (no disk I/O), so a global cache lock costs
  essentially nothing.
- The cache stores full file contents. Partial reads are served as slices of
  the cached copy. Writes and deletes call `invalidate()` before touching
  disk so stale data is never served.

---

## Performance

Stress test: 10 concurrent clients × 100 operations, 5 shared files,
70 % reads / 30 % writes, AES-256-GCM + zlib enabled.

```
total ops : 1000
errors    : 0
cache hit rate : ~62 %
```

Run it yourself:

```bash
make test
```

---

## Build

**Dependencies:** g++ ≥ 7 (C++17), OpenSSL ≥ 1.1, zlib

```bash
make all       # Build fern_server and fern_client
make server    # Build server only
make client    # Build client only
make test      # Build and run the concurrent stress test
make clean     # Remove all binaries
```

---

## Running

**Server**

```bash
# Defaults: port 9090, root directory ./fern_store
./fern_server
./fern_server 8080 /tmp/my_store
```

**Client**

```bash
# Defaults: 127.0.0.1, port 9090
./fern_client
./fern_client localhost 8080
```

---

## CLI Commands

```
list
    List every file on the server with its size.

write <filename> <data>
    Write text to a file (creates it if absent).
    Example: write notes.txt Hello world

read <filename> [offset] [length]
    Read the whole file, or a slice.
    Example: read notes.txt
    Example: read notes.txt 5 10

delete <filename>
    Delete a file on the server.

stat <filename>
    Print the size of a file in bytes.

stats
    Print server-side statistics.
    Output: cache_hits cache_misses hit_rate connected_clients avg_compression_ratio

help
    Show this command list.

quit  (or: exit, Ctrl-D)
    Disconnect and exit.
```

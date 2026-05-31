#pragma once

#include <openssl/evp.h>
#include <cstdint>
#include <vector>

// ─── crypto namespace ─────────────────────────────────────────────────────────
//
//  All cryptographic primitives used by FERN.
//
//  Design decisions (interview answers):
//
//  ① Ephemeral ECDH keypairs (forward secrecy)
//     Each connection generates a fresh keypair that is discarded after the
//     handshake.  If an attacker records encrypted traffic today and later
//     compromises the server's long-term identity key, they still cannot
//     decrypt past sessions — there is no long-term private key that was used
//     to derive the session key.
//
//  ② AES-256-GCM over AES-CBC (authenticated encryption)
//     GCM is an AEAD cipher: it simultaneously encrypts and authenticates.
//     A 16-byte tag is computed over the ciphertext; decryption fails if the
//     tag doesn't match, so any bit-flip, reorder, or truncation of the
//     ciphertext is detected before the plaintext is ever revealed.  CBC only
//     provides confidentiality — without a separate MAC an attacker can flip
//     bits in the decrypted plaintext (padding-oracle / bit-flipping attacks).
//
//  ③ HKDF over raw shared secret (proper key derivation)
//     The ECDH output is a point on the curve, not a uniformly random value —
//     it has mathematical structure that makes it unsuitable for direct use as
//     a symmetric key.  HKDF (RFC 5869) first extracts randomness into a
//     pseudo-random key via HMAC, then expands it to the required output
//     length.  The "info" string also domain-separates this key from any other
//     key derived from the same shared secret in a different protocol context.
//
namespace crypto {

// ── Key Exchange ─────────────────────────────────────────────────────────────

// Generate an ephemeral P-256 ECDH keypair.
// Writes the private key to *privkey (caller must call EVP_PKEY_free).
// Returns the public key in SubjectPublicKeyInfo (SPKI) DER format — the
// standard X.509 encoding that OpenSSL can round-trip without deprecated APIs.
std::vector<uint8_t> generate_keypair(EVP_PKEY** privkey);

// Compute the ECDH shared secret from our private key and the peer's
// DER-encoded public key.  Returns the raw shared secret bytes.
std::vector<uint8_t> compute_shared_secret(EVP_PKEY*                    privkey,
                                            const std::vector<uint8_t>& peer_pubkey_der);

// Derive a 256-bit AES session key from the shared secret using HKDF-SHA256.
std::vector<uint8_t> derive_key(const std::vector<uint8_t>& shared_secret);

// ── Symmetric Encryption ─────────────────────────────────────────────────────

// Encrypt plaintext with AES-256-GCM.
// Returns [12-byte random IV | 16-byte GCM tag | ciphertext].
std::vector<uint8_t> encrypt(const std::vector<uint8_t>& key,
                              const std::vector<uint8_t>& plaintext);

// Decrypt a blob produced by encrypt().
// Throws std::runtime_error if the GCM authentication tag is invalid —
// the caller must close the connection immediately without sending a response.
std::vector<uint8_t> decrypt(const std::vector<uint8_t>& key,
                              const std::vector<uint8_t>& blob);

// ── Compression ──────────────────────────────────────────────────────────────
//
//  Payloads are compressed before encryption (encryption kills compressibility,
//  so compressing first is the only effective order).
//
//  Wire layout produced by compress_payload:
//    [1-byte flag: 0x00=raw, 0x01=zlib] [4-byte original_size (big-endian)] [data]
//
//  Compression is skipped when payload <= 256 bytes — small inputs often
//  expand under deflate due to the zlib header and Huffman-table overhead.
//  If the compressed output would be larger than the input anyway, the raw
//  path is taken even for large payloads.

constexpr size_t COMPRESS_THRESHOLD = 256;  // Bytes; payloads at or below skip compression

// Prepend compression header; compress data if it exceeds the threshold.
std::vector<uint8_t> compress_payload(const std::vector<uint8_t>& data);

// Strip compression header and decompress if needed.
// Throws std::runtime_error on zlib failure.
std::vector<uint8_t> decompress_payload(const std::vector<uint8_t>& data);

// Server-wide compression statistics (accumulated across all sessions).
struct CompressionStats {
    uint64_t bytes_in;   // Uncompressed size of payloads that were actually compressed
    uint64_t bytes_out;  // Compressed size of the same payloads
};
CompressionStats compression_stats();

// ── Handshake ─────────────────────────────────────────────────────────────────

// Client side: send our ephemeral public key via OP_HANDSHAKE, receive the
// server's public key in an OP_ACK, compute and return the 32-byte session key.
std::vector<uint8_t> client_handshake(int fd);

// Server side: receive the client's OP_HANDSHAKE, send our public key back,
// compute and return the 32-byte session key.
std::vector<uint8_t> server_handshake(int fd);

} // namespace crypto

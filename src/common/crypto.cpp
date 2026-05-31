#include "crypto.h"
#include "message.h"
#include "protocol.h"

#include <openssl/ec.h>      // EVP_EC_gen
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/rand.h>
#include <openssl/x509.h>   // i2d_PUBKEY, d2i_PUBKEY
#include <zlib.h>

#include <arpa/inet.h>      // htonl / ntohl
#include <atomic>
#include <cstring>
#include <stdexcept>
#include <string>

namespace crypto {

// ─── Internal helpers ────────────────────────────────────────────────────────

// Return the most recent OpenSSL error as a std::string.
static std::string ssl_error() {
    char buf[256];
    ERR_error_string_n(ERR_get_error(), buf, sizeof(buf));
    return buf;
}

// ─── generate_keypair ────────────────────────────────────────────────────────

std::vector<uint8_t> generate_keypair(EVP_PKEY** out_privkey) {
    // EVP_EC_gen is the recommended non-deprecated way to create an EC keypair
    // in OpenSSL 3.x.  "P-256" is an alias for NID_X9_62_prime256v1.
    EVP_PKEY* pkey = EVP_EC_gen("P-256");
    if (!pkey)
        throw std::runtime_error("EVP_EC_gen failed: " + ssl_error());

    *out_privkey = pkey;

    // Serialize the public key as SubjectPublicKeyInfo DER (standard X.509 format).
    // This avoids the deprecated EC_KEY_* point-encoding API while still giving
    // us an unambiguous byte representation we can send over the wire.
    unsigned char* der = nullptr;
    int der_len = i2d_PUBKEY(pkey, &der);
    if (der_len <= 0)
        throw std::runtime_error("i2d_PUBKEY failed: " + ssl_error());

    std::vector<uint8_t> pubkey(der, der + der_len);
    OPENSSL_free(der);
    return pubkey;
}

// ─── compute_shared_secret ───────────────────────────────────────────────────

std::vector<uint8_t> compute_shared_secret(EVP_PKEY*                    privkey,
                                            const std::vector<uint8_t>& peer_der) {
    // Deserialize the peer's DER-encoded SPKI public key.
    const unsigned char* p = peer_der.data();
    EVP_PKEY* peer = d2i_PUBKEY(nullptr, &p, static_cast<long>(peer_der.size()));
    if (!peer)
        throw std::runtime_error("d2i_PUBKEY failed — invalid peer public key: " +
                                 ssl_error());

    EVP_PKEY_CTX* ctx = EVP_PKEY_CTX_new(privkey, nullptr);
    if (!ctx) {
        EVP_PKEY_free(peer);
        throw std::runtime_error("EVP_PKEY_CTX_new failed: " + ssl_error());
    }

    if (EVP_PKEY_derive_init(ctx) <= 0 ||
        EVP_PKEY_derive_set_peer(ctx, peer) <= 0) {
        EVP_PKEY_CTX_free(ctx);
        EVP_PKEY_free(peer);
        throw std::runtime_error("ECDH derive init failed: " + ssl_error());
    }

    // Two-call idiom: first call with nullptr output to get the length.
    size_t secret_len = 0;
    if (EVP_PKEY_derive(ctx, nullptr, &secret_len) <= 0) {
        EVP_PKEY_CTX_free(ctx);
        EVP_PKEY_free(peer);
        throw std::runtime_error("ECDH derive (size query) failed: " + ssl_error());
    }

    std::vector<uint8_t> secret(secret_len);
    if (EVP_PKEY_derive(ctx, secret.data(), &secret_len) <= 0) {
        EVP_PKEY_CTX_free(ctx);
        EVP_PKEY_free(peer);
        throw std::runtime_error("ECDH derive failed: " + ssl_error());
    }

    EVP_PKEY_CTX_free(ctx);
    EVP_PKEY_free(peer);
    secret.resize(secret_len);   // Trim to actual output size
    return secret;
}

// ─── derive_key ──────────────────────────────────────────────────────────────
//
//  HKDF-SHA256 with a fixed salt and an application-specific "info" string.
//  The salt is not secret; it just ensures output diversity across different
//  protocol contexts.  The info string domain-separates this key from any
//  other key that might be derived from the same shared secret.
//
std::vector<uint8_t> derive_key(const std::vector<uint8_t>& shared_secret) {
    static const unsigned char salt[] = "FERN-v1-salt";
    static const unsigned char info[] = "FERN-v1-aes-256-gcm";

    EVP_PKEY_CTX* ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_HKDF, nullptr);
    if (!ctx)
        throw std::runtime_error("HKDF ctx creation failed: " + ssl_error());

    if (EVP_PKEY_derive_init(ctx) <= 0 ||
        EVP_PKEY_CTX_set_hkdf_md(ctx, EVP_sha256()) <= 0 ||
        EVP_PKEY_CTX_set1_hkdf_salt(ctx, salt, sizeof(salt) - 1) <= 0 ||
        EVP_PKEY_CTX_set1_hkdf_key(ctx, shared_secret.data(),
                                    static_cast<int>(shared_secret.size())) <= 0 ||
        EVP_PKEY_CTX_add1_hkdf_info(ctx, info, sizeof(info) - 1) <= 0) {
        EVP_PKEY_CTX_free(ctx);
        throw std::runtime_error("HKDF parameter setup failed: " + ssl_error());
    }

    std::vector<uint8_t> key(32);   // 256-bit AES key
    size_t key_len = 32;
    if (EVP_PKEY_derive(ctx, key.data(), &key_len) <= 0) {
        EVP_PKEY_CTX_free(ctx);
        throw std::runtime_error("HKDF derive failed: " + ssl_error());
    }

    EVP_PKEY_CTX_free(ctx);
    return key;
}

// ─── encrypt ─────────────────────────────────────────────────────────────────
//
//  Output layout: [12-byte IV][16-byte GCM tag][ciphertext]
//
//  In GCM mode EVP_EncryptUpdate produces exactly as many output bytes as
//  input (no padding), and EVP_EncryptFinal_ex produces zero bytes.
//  The tag is extracted separately after finalisation.
//
constexpr int IV_LEN  = 12;
constexpr int TAG_LEN = 16;

std::vector<uint8_t> encrypt(const std::vector<uint8_t>& key,
                              const std::vector<uint8_t>& plaintext) {
    if (key.size() != 32)
        throw std::runtime_error("encrypt: key must be 32 bytes");

    // Generate a fresh random IV for every message.  Reusing an IV with the
    // same key under GCM catastrophically breaks both confidentiality and
    // integrity — using RAND_bytes here prevents that.
    std::vector<uint8_t> iv(IV_LEN);
    if (RAND_bytes(iv.data(), IV_LEN) != 1)
        throw std::runtime_error("RAND_bytes failed: " + ssl_error());

    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    if (!ctx) throw std::runtime_error("EVP_CIPHER_CTX_new failed");

    if (EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), nullptr, nullptr, nullptr) != 1 ||
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, IV_LEN, nullptr) != 1 ||
        EVP_EncryptInit_ex(ctx, nullptr, nullptr, key.data(), iv.data()) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        throw std::runtime_error("AES-GCM encrypt init failed: " + ssl_error());
    }

    std::vector<uint8_t> ciphertext(plaintext.size());
    int out_len = 0;

    if (!plaintext.empty() &&
        EVP_EncryptUpdate(ctx, ciphertext.data(), &out_len,
                          plaintext.data(),
                          static_cast<int>(plaintext.size())) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        throw std::runtime_error("EVP_EncryptUpdate failed: " + ssl_error());
    }

    int final_len = 0;
    if (EVP_EncryptFinal_ex(ctx, ciphertext.data() + out_len, &final_len) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        throw std::runtime_error("EVP_EncryptFinal_ex failed: " + ssl_error());
    }
    ciphertext.resize(static_cast<size_t>(out_len + final_len));

    // Extract 16-byte authentication tag — must be done after Final.
    std::vector<uint8_t> tag(TAG_LEN);
    if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, TAG_LEN, tag.data()) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        throw std::runtime_error("EVP_CTRL_GCM_GET_TAG failed: " + ssl_error());
    }

    EVP_CIPHER_CTX_free(ctx);

    // Assemble output: [IV][tag][ciphertext]
    std::vector<uint8_t> result;
    result.reserve(IV_LEN + TAG_LEN + ciphertext.size());
    result.insert(result.end(), iv.begin(),         iv.end());
    result.insert(result.end(), tag.begin(),        tag.end());
    result.insert(result.end(), ciphertext.begin(), ciphertext.end());
    return result;
}

// ─── decrypt ─────────────────────────────────────────────────────────────────
//
//  EVP_DecryptFinal_ex returns <= 0 if the GCM tag does not match the
//  ciphertext, which means the data was corrupted or tampered with.
//  We throw in that case — callers must close the connection without
//  sending any response (responding to forged messages aids attackers).
//
std::vector<uint8_t> decrypt(const std::vector<uint8_t>& key,
                              const std::vector<uint8_t>& blob) {
    if (key.size() != 32)
        throw std::runtime_error("decrypt: key must be 32 bytes");
    if (static_cast<int>(blob.size()) < IV_LEN + TAG_LEN)
        throw std::runtime_error("decrypt: blob too short to contain IV + tag");

    const uint8_t* iv_ptr  = blob.data();
    const uint8_t* tag_ptr = blob.data() + IV_LEN;
    const uint8_t* ct_ptr  = blob.data() + IV_LEN + TAG_LEN;
    int            ct_len  = static_cast<int>(blob.size()) - IV_LEN - TAG_LEN;

    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    if (!ctx) throw std::runtime_error("EVP_CIPHER_CTX_new failed");

    if (EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), nullptr, nullptr, nullptr) != 1 ||
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, IV_LEN, nullptr) != 1 ||
        EVP_DecryptInit_ex(ctx, nullptr, nullptr, key.data(), iv_ptr) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        throw std::runtime_error("AES-GCM decrypt init failed: " + ssl_error());
    }

    std::vector<uint8_t> plaintext(static_cast<size_t>(ct_len));
    int out_len = 0;

    if (ct_len > 0 &&
        EVP_DecryptUpdate(ctx, plaintext.data(), &out_len, ct_ptr, ct_len) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        throw std::runtime_error("EVP_DecryptUpdate failed: " + ssl_error());
    }

    // Set the expected tag before calling Final — OpenSSL verifies it there.
    if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, TAG_LEN,
                             // const_cast is required by the OpenSSL C API;
                             // the tag bytes are read-only inside OpenSSL.
                             const_cast<uint8_t*>(tag_ptr)) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        throw std::runtime_error("EVP_CTRL_GCM_SET_TAG failed: " + ssl_error());
    }

    int final_len = 0;
    int ret = EVP_DecryptFinal_ex(ctx, plaintext.data() + out_len, &final_len);
    EVP_CIPHER_CTX_free(ctx);

    if (ret <= 0)
        // Do NOT include the OpenSSL error string here — it could leak info.
        throw std::runtime_error(
            "AES-GCM authentication failed: message may have been tampered");

    plaintext.resize(static_cast<size_t>(out_len + final_len));
    return plaintext;
}

// ─── Compression globals ─────────────────────────────────────────────────────
//
//  Only payloads that were actually compressed (size > threshold and the
//  compressed output was smaller) contribute to these counters.
//
static std::atomic<uint64_t> g_comp_bytes_in{0};
static std::atomic<uint64_t> g_comp_bytes_out{0};

// ─── compress_payload ────────────────────────────────────────────────────────
//
//  Wire layout: [1-byte flag][4-byte orig_size (big-endian)][data]
//    flag 0x00 = raw (no compression applied)
//    flag 0x01 = zlib deflate
//
static constexpr uint8_t FLAG_RAW  = 0x00;
static constexpr uint8_t FLAG_ZLIB = 0x01;

std::vector<uint8_t> compress_payload(const std::vector<uint8_t>& data) {
    uint32_t orig_size_net = htonl(static_cast<uint32_t>(data.size()));

    auto make_raw = [&]() {
        std::vector<uint8_t> out(5 + data.size());
        out[0] = FLAG_RAW;
        std::memcpy(out.data() + 1, &orig_size_net, 4);
        std::memcpy(out.data() + 5, data.data(), data.size());
        return out;
    };

    if (data.size() <= COMPRESS_THRESHOLD)
        return make_raw();   // Too small — skip compression

    // Attempt zlib deflate.
    uLongf bound = compressBound(static_cast<uLong>(data.size()));
    std::vector<uint8_t> compressed(static_cast<size_t>(bound));
    uLongf comp_len = bound;

    int rc = ::compress2(compressed.data(), &comp_len,
                         data.data(), static_cast<uLong>(data.size()),
                         Z_DEFAULT_COMPRESSION);

    if (rc != Z_OK || comp_len >= data.size())
        return make_raw();   // Compression failed or expanded the payload

    compressed.resize(static_cast<size_t>(comp_len));

    // Record stats only for payloads that actually shrank.
    g_comp_bytes_in  += data.size();
    g_comp_bytes_out += comp_len;

    std::vector<uint8_t> out(5 + compressed.size());
    out[0] = FLAG_ZLIB;
    std::memcpy(out.data() + 1, &orig_size_net, 4);
    std::memcpy(out.data() + 5, compressed.data(), compressed.size());
    return out;
}

// ─── decompress_payload ──────────────────────────────────────────────────────

std::vector<uint8_t> decompress_payload(const std::vector<uint8_t>& data) {
    if (data.size() < 5)
        throw std::runtime_error("decompress_payload: header missing");

    uint8_t flag = data[0];
    uint32_t orig_size_net;
    std::memcpy(&orig_size_net, data.data() + 1, 4);
    uint32_t orig_size = ntohl(orig_size_net);

    const uint8_t* payload     = data.data() + 5;
    size_t         payload_len = data.size() - 5;

    if (flag == FLAG_RAW)
        return std::vector<uint8_t>(payload, payload + payload_len);

    // Inflate
    std::vector<uint8_t> out(orig_size);
    uLongf out_len = orig_size;
    int rc = ::uncompress(out.data(), &out_len,
                          payload, static_cast<uLong>(payload_len));
    if (rc != Z_OK)
        throw std::runtime_error("zlib uncompress failed (code " +
                                 std::to_string(rc) + ")");

    out.resize(static_cast<size_t>(out_len));
    return out;
}

// ─── compression_stats ───────────────────────────────────────────────────────

CompressionStats compression_stats() {
    return {g_comp_bytes_in.load(), g_comp_bytes_out.load()};
}

// ─── client_handshake ────────────────────────────────────────────────────────

std::vector<uint8_t> client_handshake(int fd) {
    // Generate ephemeral keypair and send public key to server.
    EVP_PKEY* privkey = nullptr;
    auto pubkey = generate_keypair(&privkey);
    send_message(fd, Message::make(OP_HANDSHAKE, 0, pubkey));

    // Receive server's public key.
    Message resp;
    if (!recv_message(fd, resp))
        throw std::runtime_error("Handshake: server closed connection");
    if (resp.header.op != OP_ACK)
        throw std::runtime_error("Handshake: expected OP_ACK from server, got op=" +
                                 std::to_string(resp.header.op));

    // Derive session key and discard the ephemeral private key.
    auto secret     = compute_shared_secret(privkey, resp.payload);
    EVP_PKEY_free(privkey);
    return derive_key(secret);
}

// ─── server_handshake ────────────────────────────────────────────────────────

std::vector<uint8_t> server_handshake(int fd) {
    // Receive client's public key.
    Message req;
    if (!recv_message(fd, req))
        throw std::runtime_error("Handshake: client closed connection");
    if (req.header.op != OP_HANDSHAKE)
        throw std::runtime_error("Handshake: expected OP_HANDSHAKE, got op=" +
                                 std::to_string(req.header.op));

    // Generate our ephemeral keypair and send public key back.
    EVP_PKEY* privkey = nullptr;
    auto pubkey = generate_keypair(&privkey);
    send_message(fd, Message::make(OP_ACK, req.header.request_id, pubkey));

    // Derive session key and discard the ephemeral private key.
    auto secret = compute_shared_secret(privkey, req.payload);
    EVP_PKEY_free(privkey);
    return derive_key(secret);
}

} // namespace crypto

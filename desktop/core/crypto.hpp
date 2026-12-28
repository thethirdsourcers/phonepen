#pragma once
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

/// The few operations the pairing needs, done by the system's own library: CNG on Windows, OpenSSL on Linux.
/// Bytes are kept in strings. Failures of the system throw; bad input from outside returns nothing.
namespace pp::crypto {

struct Key {
    std::string pub;  // P-256 point: 4, X, Y
    std::string priv; // 32 bytes, big-endian
};

Key newKey();
std::string random(size_t n);
std::string sha256(std::string_view);
std::string hmac(std::string_view key, std::string_view data); // SHA-256
std::optional<std::string> agree(const Key& mine, std::string_view theirPub); // big-endian X; nothing if it isn't a point on the curve
std::string seal(std::string_view key, std::string_view nonce, std::string_view plain); // AES-256-GCM: ciphertext, tag
std::optional<std::string> open(std::string_view key, std::string_view nonce, std::string_view sealed);

} // namespace pp::crypto

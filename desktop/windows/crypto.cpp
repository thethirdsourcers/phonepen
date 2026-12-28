#include <windows.h>
#include <bcrypt.h>
#include "../core/crypto.hpp"
#include <algorithm>
#include <stdexcept>
#include <vector>

namespace pp::crypto {

namespace {

UCHAR* bytes(std::string_view s) { return reinterpret_cast<UCHAR*>(const_cast<char*>(s.data())); } // CNG takes its inputs without const
void must(NTSTATUS s) { if (s < 0) throw std::runtime_error("CNG failed"); }

struct KeyHandle {
    BCRYPT_KEY_HANDLE h = nullptr;
    ~KeyHandle() { if (h) BCryptDestroyKey(h); }
};
struct Secret {
    BCRYPT_SECRET_HANDLE h = nullptr;
    ~Secret() { if (h) BCryptDestroySecret(h); }
};

/// CNG's format: magic number, 32, X, Y and for private keys d, all big-endian.
NTSTATUS load(KeyHandle& k, std::string_view pub, std::string_view priv) {
    const BCRYPT_ECCKEY_BLOB head{ULONG(priv.empty() ? BCRYPT_ECDH_PUBLIC_P256_MAGIC : BCRYPT_ECDH_PRIVATE_P256_MAGIC), 32};
    std::string blob(reinterpret_cast<const char*>(&head), sizeof head);
    blob.append(pub.substr(1)).append(priv);
    return BCryptImportKeyPair(BCRYPT_ECDH_P256_ALG_HANDLE, nullptr, priv.empty() ? BCRYPT_ECCPUBLIC_BLOB : BCRYPT_ECCPRIVATE_BLOB, &k.h, bytes(blob), ULONG(blob.size()), 0);
}

std::string hash(BCRYPT_ALG_HANDLE algorithm, std::string_view key, std::string_view data) {
    std::string out(32, 0);
    must(BCryptHash(algorithm, key.empty() ? nullptr : bytes(key), ULONG(key.size()), bytes(data), ULONG(data.size()), bytes(out), 32));
    return out;
}

void aes(KeyHandle& k, std::string_view key) { must(BCryptGenerateSymmetricKey(BCRYPT_AES_GCM_ALG_HANDLE, &k.h, nullptr, 0, bytes(key), ULONG(key.size()), 0)); }

BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO gcm(std::string_view nonce, UCHAR* tag) {
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO i;
    BCRYPT_INIT_AUTH_MODE_INFO(i);
    i.pbNonce = bytes(nonce);
    i.cbNonce = ULONG(nonce.size());
    i.pbTag = tag;
    i.cbTag = 16;
    return i;
}

} // namespace

Key newKey() {
    KeyHandle k;
    must(BCryptGenerateKeyPair(BCRYPT_ECDH_P256_ALG_HANDLE, &k.h, 256, 0));
    must(BCryptFinalizeKeyPair(k.h, 0));
    std::string blob(sizeof(BCRYPT_ECCKEY_BLOB) + 96, 0);
    ULONG n = 0;
    must(BCryptExportKey(k.h, nullptr, BCRYPT_ECCPRIVATE_BLOB, bytes(blob), ULONG(blob.size()), &n, 0));
    blob.erase(0, sizeof(BCRYPT_ECCKEY_BLOB));
    return {"\4" + blob.substr(0, 64), blob.substr(64)};
}

std::string random(size_t n) {
    std::string out(n, 0);
    must(BCryptGenRandom(nullptr, bytes(out), ULONG(n), BCRYPT_USE_SYSTEM_PREFERRED_RNG));
    return out;
}

std::string sha256(std::string_view s) { return hash(BCRYPT_SHA256_ALG_HANDLE, {}, s); }
std::string hmac(std::string_view key, std::string_view data) { return hash(BCRYPT_HMAC_SHA256_ALG_HANDLE, key, data); }

std::optional<std::string> agree(const Key& mine, std::string_view theirPub) {
    KeyHandle me, them;
    Secret s;
    must(load(me, mine.pub, mine.priv));
    if (load(them, theirPub, "") < 0 || BCryptSecretAgreement(me.h, them.h, &s.h, 0) < 0) return {};
    std::string out(32, 0);
    ULONG n = 0;
    must(BCryptDeriveKey(s.h, BCRYPT_KDF_RAW_SECRET, nullptr, bytes(out), 32, &n, 0));
    if (n != 32) return {};
    std::reverse(out.begin(), out.end()); // CNG gives this one little-endian
    return out;
}

std::string seal(std::string_view key, std::string_view nonce, std::string_view plain) {
    KeyHandle k;
    aes(k, key);
    std::string out(plain.size() + 16, 0);
    auto info = gcm(nonce, bytes(out) + plain.size());
    ULONG n = 0;
    must(BCryptEncrypt(k.h, plain.empty() ? nullptr : bytes(plain), ULONG(plain.size()), &info, nullptr, 0, plain.empty() ? nullptr : bytes(out), ULONG(plain.size()), &n, 0));
    return out;
}

std::optional<std::string> open(std::string_view key, std::string_view nonce, std::string_view sealed) {
    KeyHandle k;
    aes(k, key);
    const size_t size = sealed.size() - 16;
    std::string out(size, 0);
    auto info = gcm(nonce, bytes(sealed) + size);
    ULONG n = 0;
    if (BCryptDecrypt(k.h, size ? bytes(sealed) : nullptr, ULONG(size), &info, nullptr, 0, size ? bytes(out) : nullptr, ULONG(size), &n, 0) < 0) return {};
    return out;
}

} // namespace pp::crypto

#include "../core/crypto.hpp"
#include <memory>
#include <openssl/core_names.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/param_build.h>
#include <openssl/rand.h>
#include <source_location>
#include <stdexcept>

namespace pp::crypto {

namespace {

template <auto F> struct Free { template <class T> void operator()(T* p) const { F(p); } };
using PKey = std::unique_ptr<EVP_PKEY, Free<EVP_PKEY_free>>;
using PKeyContext = std::unique_ptr<EVP_PKEY_CTX, Free<EVP_PKEY_CTX_free>>;
using Cipher = std::unique_ptr<EVP_CIPHER_CTX, Free<EVP_CIPHER_CTX_free>>;

const uint8_t* bytes(std::string_view s) { return reinterpret_cast<const uint8_t*>(s.data()); }
uint8_t* bytes(std::string& s) { return reinterpret_cast<uint8_t*>(s.data()); }
void must(bool ok, std::source_location at = std::source_location::current()) { if (!ok) throw std::runtime_error("OpenSSL failed, line " + std::to_string(at.line())); }

PKey load(std::string_view pub, std::string_view priv) {
    std::unique_ptr<OSSL_PARAM_BLD, Free<OSSL_PARAM_BLD_free>> b(OSSL_PARAM_BLD_new());
    std::unique_ptr<BIGNUM, Free<BN_clear_free>> d(priv.empty() ? nullptr : BN_bin2bn(bytes(priv), int(priv.size()), nullptr));
    must(b && OSSL_PARAM_BLD_push_utf8_string(b.get(), OSSL_PKEY_PARAM_GROUP_NAME, "prime256v1", 0) &&
         OSSL_PARAM_BLD_push_octet_string(b.get(), OSSL_PKEY_PARAM_PUB_KEY, pub.data(), pub.size()) &&
         (!d || OSSL_PARAM_BLD_push_BN(b.get(), OSSL_PKEY_PARAM_PRIV_KEY, d.get())));
    std::unique_ptr<OSSL_PARAM, Free<OSSL_PARAM_free>> params(OSSL_PARAM_BLD_to_param(b.get()));
    PKeyContext c(EVP_PKEY_CTX_new_from_name(nullptr, "EC", nullptr));
    must(params && c && EVP_PKEY_fromdata_init(c.get()) > 0);
    EVP_PKEY* key = nullptr;
    if (EVP_PKEY_fromdata(c.get(), &key, d ? EVP_PKEY_KEYPAIR : EVP_PKEY_PUBLIC_KEY, params.get()) <= 0) return nullptr;
    return PKey(key);
}

} // namespace

Key newKey() {
    PKey k(EVP_EC_gen("prime256v1"));
    must(!!k);
    Key out{"", std::string(32, 0)};
    uint8_t* pub = nullptr;
    BIGNUM* d = nullptr;
    const size_t n = EVP_PKEY_get1_encoded_public_key(k.get(), &pub);
    out.pub.assign(reinterpret_cast<char*>(pub), n);
    OPENSSL_free(pub);
    must(n == 65 && out.pub[0] == 4);
    must(EVP_PKEY_get_bn_param(k.get(), OSSL_PKEY_PARAM_PRIV_KEY, &d) && BN_bn2binpad(d, bytes(out.priv), 32) == 32);
    BN_clear_free(d);
    return out;
}

std::string random(size_t n) {
    std::string out(n, 0);
    must(RAND_bytes(bytes(out), int(n)) == 1);
    return out;
}

std::string sha256(std::string_view s) {
    std::string out(32, 0);
    must(EVP_Digest(s.data(), s.size(), bytes(out), nullptr, EVP_sha256(), nullptr));
    return out;
}

std::string hmac(std::string_view key, std::string_view data) {
    std::string out(32, 0);
    must(HMAC(EVP_sha256(), key.data(), int(key.size()), bytes(data), data.size(), bytes(out), nullptr));
    return out;
}

std::optional<std::string> agree(const Key& mine, std::string_view theirPub) {
    const PKey me = load(mine.pub, mine.priv), them = load(theirPub, "");
    must(!!me);
    if (!them) return {};
    PKeyContext check(EVP_PKEY_CTX_new(them.get(), nullptr));
    if (!check || EVP_PKEY_public_check(check.get()) != 1) return {};
    PKeyContext c(EVP_PKEY_CTX_new(me.get(), nullptr));
    must(c && EVP_PKEY_derive_init(c.get()) > 0);
    std::string out(32, 0);
    size_t n = out.size();
    if (EVP_PKEY_derive_set_peer(c.get(), them.get()) <= 0 || EVP_PKEY_derive(c.get(), bytes(out), &n) <= 0 || n != 32) return {};
    return out;
}

std::string seal(std::string_view key, std::string_view nonce, std::string_view plain) {
    Cipher c(EVP_CIPHER_CTX_new());
    std::string out(plain.size() + 16, 0);
    int n = 0;
    must(c && EVP_EncryptInit_ex(c.get(), EVP_aes_256_gcm(), nullptr, bytes(key), bytes(nonce)) &&
         EVP_EncryptUpdate(c.get(), bytes(out), &n, bytes(plain), int(plain.size())) && EVP_EncryptFinal_ex(c.get(), bytes(out) + n, &n) &&
         EVP_CIPHER_CTX_ctrl(c.get(), EVP_CTRL_GCM_GET_TAG, 16, bytes(out) + plain.size()));
    return out;
}

std::optional<std::string> open(std::string_view key, std::string_view nonce, std::string_view sealed) {
    Cipher c(EVP_CIPHER_CTX_new());
    const size_t size = sealed.size() - 16;
    std::string out(size, 0), tag(sealed.substr(size));
    int n = 0;
    must(c && EVP_DecryptInit_ex(c.get(), EVP_aes_256_gcm(), nullptr, bytes(key), bytes(nonce)) &&
         EVP_CIPHER_CTX_ctrl(c.get(), EVP_CTRL_GCM_SET_TAG, 16, tag.data()));
    char none[16];
    if (!EVP_DecryptUpdate(c.get(), bytes(out), &n, bytes(sealed), int(size)) || EVP_DecryptFinal_ex(c.get(), reinterpret_cast<uint8_t*>(none), &n) <= 0) return {};
    return out;
}

} // namespace pp::crypto

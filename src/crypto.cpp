#include "crypto.h"
#include <windows.h>
#include <bcrypt.h>
#include <wincrypt.h>

namespace crypto {
static UCHAR* raw(const Bytes& b) { return (UCHAR*)b.data(); }

Bytes random(size_t n) {
    Bytes r(n, 0);
    BCryptGenRandom(nullptr, raw(r), ULONG(n), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    return r;
}

static Bytes digest(LPCWSTR name, size_t size, const Bytes& data, const Bytes* key) {
    Bytes out(size, 0);
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE h = nullptr;
    if (BCryptOpenAlgorithmProvider(&alg, name, nullptr, key ? BCRYPT_ALG_HANDLE_HMAC_FLAG : 0)) return out;
    if (!BCryptCreateHash(alg, &h, nullptr, 0, key ? raw(*key) : nullptr, key ? ULONG(key->size()) : 0, 0)) {
        BCryptHashData(h, raw(data), ULONG(data.size()), 0);
        BCryptFinishHash(h, raw(out), ULONG(size), 0);
        BCryptDestroyHash(h);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return out;
}
Bytes md5(const Bytes& d) { return digest(BCRYPT_MD5_ALGORITHM, 16, d, nullptr); }
Bytes sha256(const Bytes& d) { return digest(BCRYPT_SHA256_ALGORITHM, 32, d, nullptr); }
Bytes hmac(const Bytes& k, const Bytes& d) { return digest(BCRYPT_SHA256_ALGORITHM, 32, d, &k); }

Bytes hex(const Bytes& d, bool upper) {
    const char* digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    Bytes r;
    for (unsigned char c : d) { r += digits[c >> 4]; r += digits[c & 15]; }
    return r;
}

uint32_t crc32(const Bytes& d) {
    uint32_t c = ~0u;
    for (unsigned char b : d) {
        c ^= b;
        for (int i = 0; i < 8; i++) c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0);
    }
    return ~c;
}

Bytes pad(const Bytes& d) { size_t n = 16 - d.size() % 16; return d + Bytes(n, char(n)); }
bool unpad(Bytes& d) {
    if (d.empty()) return false;
    size_t n = (unsigned char)d.back();
    if (n < 1 || n > 16 || n > d.size()) return false;
    for (size_t i = d.size() - n; i < d.size(); i++) if ((unsigned char)d[i] != n) return false;
    d.resize(d.size() - n);
    return true;
}

struct Aes {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_KEY_HANDLE key = nullptr;
    Aes(const Bytes& k, LPCWSTR mode) {
        if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_AES_ALGORITHM, nullptr, 0)) { alg = nullptr; return; }
        BCryptSetProperty(alg, BCRYPT_CHAINING_MODE, (PUCHAR)mode, ULONG((wcslen(mode) + 1) * sizeof(wchar_t)), 0);
        if (BCryptGenerateSymmetricKey(alg, &key, nullptr, 0, raw(k), ULONG(k.size()), 0)) key = nullptr;
    }
    ~Aes() { if (key) BCryptDestroyKey(key); if (alg) BCryptCloseAlgorithmProvider(alg, 0); }
};

Bytes ecb(const Bytes& k, const Bytes& d, bool encrypt) {
    if (d.empty() || d.size() % 16) return "";
    Aes a(k, BCRYPT_CHAIN_MODE_ECB);
    if (!a.key) return "";
    Bytes out(d.size(), 0);
    ULONG n = 0;
    auto run = encrypt ? BCryptEncrypt : BCryptDecrypt;
    if (run(a.key, raw(d), ULONG(d.size()), nullptr, nullptr, 0, raw(out), ULONG(out.size()), &n, 0)) return "";
    return out;
}

static bool gcm(const Bytes& k, const Bytes& iv, const Bytes& header, const Bytes& in, Bytes& tag, Bytes& out, bool encrypt) {
    Aes a(k, BCRYPT_CHAIN_MODE_GCM);
    if (!a.key) return false;
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
    BCRYPT_INIT_AUTH_MODE_INFO(info);
    info.pbNonce = raw(iv); info.cbNonce = ULONG(iv.size());
    info.pbAuthData = raw(header); info.cbAuthData = ULONG(header.size());
    info.pbTag = raw(tag); info.cbTag = ULONG(tag.size());
    out.assign(in.size(), 0);
    ULONG n = 0;
    auto run = encrypt ? BCryptEncrypt : BCryptDecrypt;
    return !run(a.key, raw(in), ULONG(in.size()), &info, nullptr, 0, raw(out), ULONG(out.size()), &n, 0);
}
Bytes gcmSeal(const Bytes& k, const Bytes& iv, const Bytes& header, const Bytes& d, Bytes& tag) {
    Bytes out;
    tag.assign(16, 0);
    return gcm(k, iv, header, d, tag, out, true) ? out : "";
}
bool gcmOpen(const Bytes& k, const Bytes& iv, const Bytes& header, const Bytes& d, const Bytes& tag, Bytes& out) {
    Bytes t = tag;
    return gcm(k, iv, header, d, t, out, false);
}

static bool dpapi(const Bytes& in, Bytes& out, bool seal) {
    DATA_BLOB a{ DWORD(in.size()), raw(in) }, b{};
    BOOL ok = seal ? CryptProtectData(&a, L"Light Island", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &b)
                   : CryptUnprotectData(&a, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &b);
    if (!ok) return false;
    out.assign((char*)b.pbData, b.cbData);
    SecureZeroMemory(b.pbData, b.cbData);
    LocalFree(b.pbData);
    return true;
}
bool protect(const Bytes& p, Bytes& s) { return dpapi(p, s, true); }
bool unprotect(const Bytes& s, Bytes& p) { return dpapi(s, p, false); }
}

// Thin wrappers over the cryptography built into Windows.
#pragma once
#include <cstdint>
#include <string>

namespace crypto {
using Bytes = std::string;
Bytes random(size_t n);
Bytes md5(const Bytes& data);
Bytes sha256(const Bytes& data);
Bytes hmac(const Bytes& key, const Bytes& data); // HMAC-SHA256
Bytes hex(const Bytes& data, bool upper = false);
uint32_t crc32(const Bytes& data);
Bytes pad(const Bytes& data); // PKCS#7
bool unpad(Bytes& data);
Bytes ecb(const Bytes& key, const Bytes& data, bool encrypt); // whole blocks only
Bytes gcmSeal(const Bytes& key, const Bytes& iv, const Bytes& header, const Bytes& data, Bytes& tag);
bool gcmOpen(const Bytes& key, const Bytes& iv, const Bytes& header, const Bytes& data, const Bytes& tag, Bytes& out);
// Tied to the signed-in Windows user: the file is useless on another PC or account
bool protect(const Bytes& plain, Bytes& sealed);
bool unprotect(const Bytes& sealed, Bytes& plain);
}

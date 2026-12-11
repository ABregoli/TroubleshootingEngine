#pragma once
// Crypto.h - primitive per la modalita' client/server, senza librerie esterne:
//   - byte casuali dal sistema operativo (BCryptGenRandom / getrandom / /dev/urandom)
//   - HMAC-SHA256 (da Auth.h)
//   - ChaCha20 (RFC 8439) + HMAC-SHA256 per cifrare piccoli campi sensibili (encrypt-then-MAC)

#include "Auth.h"

#include <string>
#include <vector>
#include <cstdint>
#include <cstring>
#include <cstdio>

#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#ifdef _MSC_VER
#pragma comment(lib, "bcrypt.lib")
#endif
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace crypto {

using Bytes = std::vector<uint8_t>;

/// byte casuali crittograficamente sicuri; false se il sistema non li fornisce
inline bool randomBytes(uint8_t* out, size_t n)
{
#ifdef _WIN32
    return BCRYPT_SUCCESS(BCryptGenRandom(nullptr, out, static_cast<ULONG>(n), BCRYPT_USE_SYSTEM_PREFERRED_RNG));
#else
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0) return false;
    size_t done = 0;
    while (done < n) {
        ssize_t r = read(fd, out + done, n - done);
        if (r <= 0) { close(fd); return false; }
        done += static_cast<size_t>(r);
    }
    close(fd);
    return true;
#endif
}

inline Bytes random(size_t n)
{
    Bytes b(n);
    if (!randomBytes(b.data(), n)) {
        // non dovrebbe mai succedere: meglio fermarsi che usare valori prevedibili
        std::fprintf(stderr, "Generatore casuale del sistema non disponibile\n");
        std::abort();
    }
    return b;
}

inline std::string randomHex(size_t n) { return auth::toHex(random(n)); }

inline Bytes toBytes(const std::string& s) { return Bytes(s.begin(), s.end()); }

inline Bytes sha256(const std::string& s) { return auth::sha256(toBytes(s)); }
inline std::string sha256Hex(const std::string& s) { return auth::toHex(sha256(s)); }

inline Bytes hmac(const Bytes& key, const std::string& msg) { return auth::hmacSha256(key, toBytes(msg)); }
inline std::string hmacHex(const Bytes& key, const std::string& msg) { return auth::toHex(hmac(key, msg)); }

/// confronto a tempo costante (per firme e codici di verifica)
inline bool equalConst(const std::string& a, const std::string& b)
{
    if (a.size() != b.size()) return false;
    unsigned char diff = 0;
    for (size_t i = 0; i < a.size(); i++) diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    return diff == 0;
}

/********************** ChaCha20 (RFC 8439) **********************/

inline uint32_t rotl32(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }

inline void chachaQuarter(uint32_t& a, uint32_t& b, uint32_t& c, uint32_t& d)
{
    a += b; d ^= a; d = rotl32(d, 16);
    c += d; b ^= c; b = rotl32(b, 12);
    a += b; d ^= a; d = rotl32(d, 8);
    c += d; b ^= c; b = rotl32(b, 7);
}

inline uint32_t load32(const uint8_t* p)
{
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

inline void chachaBlock(const uint8_t key[32], uint32_t counter, const uint8_t nonce[12], uint8_t out[64])
{
    uint32_t s[16] = { 0x61707865, 0x3320646e, 0x79622d32, 0x6b206574 };
    for (int i = 0; i < 8; i++) s[4 + i] = load32(key + 4 * i);
    s[12] = counter;
    for (int i = 0; i < 3; i++) s[13 + i] = load32(nonce + 4 * i);

    uint32_t x[16];
    std::memcpy(x, s, sizeof(x));
    for (int i = 0; i < 10; i++) {
        chachaQuarter(x[0], x[4], x[8], x[12]); chachaQuarter(x[1], x[5], x[9], x[13]);
        chachaQuarter(x[2], x[6], x[10], x[14]); chachaQuarter(x[3], x[7], x[11], x[15]);
        chachaQuarter(x[0], x[5], x[10], x[15]); chachaQuarter(x[1], x[6], x[11], x[12]);
        chachaQuarter(x[2], x[7], x[8], x[13]); chachaQuarter(x[3], x[4], x[9], x[14]);
    }
    for (int i = 0; i < 16; i++) {
        uint32_t v = x[i] + s[i];
        out[4 * i] = uint8_t(v); out[4 * i + 1] = uint8_t(v >> 8);
        out[4 * i + 2] = uint8_t(v >> 16); out[4 * i + 3] = uint8_t(v >> 24);
    }
}

/// cifra/decifra in place (XOR con il flusso ChaCha20)
inline void chacha20Xor(const uint8_t key[32], const uint8_t nonce[12], uint32_t counter, uint8_t* data, size_t len)
{
    uint8_t block[64];
    for (size_t pos = 0; pos < len; pos += 64, counter++) {
        chachaBlock(key, counter, nonce, block);
        size_t n = len - pos < 64 ? len - pos : 64;
        for (size_t i = 0; i < n; i++) data[pos + i] ^= block[i];
    }
}

/// cifra un testo con una chiave di 32 byte: restituisce esadecimale(nonce | testo cifrato | HMAC)
inline std::string seal(const Bytes& key, const std::string& plaintext)
{
    Bytes encKey = hmac(key, "te-enc");
    Bytes macKey = hmac(key, "te-mac");
    Bytes nonce = random(12);
    Bytes data = toBytes(plaintext);
    chacha20Xor(encKey.data(), nonce.data(), 1, data.data(), data.size());

    Bytes msg = nonce;
    msg.insert(msg.end(), data.begin(), data.end());
    Bytes tag = auth::hmacSha256(macKey, msg);
    msg.insert(msg.end(), tag.begin(), tag.end());
    return auth::toHex(msg);
}

/// verifica e decifra il risultato di seal(); false se manomesso o con chiave sbagliata
inline bool open(const Bytes& key, const std::string& sealedHex, std::string& plaintext)
{
    Bytes msg = auth::fromHex(sealedHex);
    if (msg.size() < 12 + 32 || sealedHex.size() != msg.size() * 2) return false;
    Bytes encKey = hmac(key, "te-enc");
    Bytes macKey = hmac(key, "te-mac");

    Bytes body(msg.begin(), msg.end() - 32);
    std::string tag = auth::toHex(Bytes(msg.end() - 32, msg.end()));
    if (!equalConst(tag, auth::toHex(auth::hmacSha256(macKey, body)))) return false;

    Bytes data(body.begin() + 12, body.end());
    chacha20Xor(encKey.data(), body.data(), 1, data.data(), data.size());
    plaintext.assign(data.begin(), data.end());
    return true;
}

} // namespace crypto

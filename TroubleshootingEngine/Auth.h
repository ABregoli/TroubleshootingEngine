#pragma once
// Auth.h - hash delle password (PBKDF2-HMAC-SHA256 con salt casuale), senza librerie esterne.
// Formato salvato nel database:  pbkdf2_sha256$<iterazioni>$<salt esadecimale>$<hash esadecimale>

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <random>
#include <cstdlib>

namespace auth {

class Sha256
{
    uint32_t h[8];
    uint8_t buffer[64];
    uint64_t totalLength = 0;
    size_t bufferLength = 0;

    static uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

    void transform(const uint8_t* block)
    {
        static const uint32_t k[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
            0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
            0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
            0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
            0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };

        uint32_t w[64];
        for (int i = 0; i < 16; i++)
            w[i] = (uint32_t(block[i * 4]) << 24) | (uint32_t(block[i * 4 + 1]) << 16) |
                   (uint32_t(block[i * 4 + 2]) << 8) | uint32_t(block[i * 4 + 3]);
        for (int i = 16; i < 64; i++) {
            uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }

        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; i++) {
            uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            uint32_t ch = (e & f) ^ (~e & g);
            uint32_t t1 = hh + S1 + ch + k[i] + w[i];
            uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = S0 + maj;
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }

public:
    Sha256()
    {
        const uint32_t init[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
        std::memcpy(h, init, sizeof(h));
    }

    void update(const uint8_t* data, size_t length)
    {
        totalLength += length;
        while (length > 0) {
            size_t n = 64 - bufferLength;
            if (n > length) n = length;
            std::memcpy(buffer + bufferLength, data, n);
            bufferLength += n; data += n; length -= n;
            if (bufferLength == 64) { transform(buffer); bufferLength = 0; }
        }
    }

    std::vector<uint8_t> finish()
    {
        uint64_t bits = totalLength * 8;
        uint8_t pad = 0x80;
        update(&pad, 1);
        uint8_t zero = 0;
        while (bufferLength != 56) update(&zero, 1);
        uint8_t len[8];
        for (int i = 0; i < 8; i++) len[i] = uint8_t(bits >> (56 - 8 * i));
        update(len, 8);
        std::vector<uint8_t> out(32);
        for (int i = 0; i < 8; i++) {
            out[i * 4] = uint8_t(h[i] >> 24); out[i * 4 + 1] = uint8_t(h[i] >> 16);
            out[i * 4 + 2] = uint8_t(h[i] >> 8); out[i * 4 + 3] = uint8_t(h[i]);
        }
        return out;
    }
};

inline std::vector<uint8_t> sha256(const std::vector<uint8_t>& data)
{
    Sha256 s;
    s.update(data.data(), data.size());
    return s.finish();
}

inline std::vector<uint8_t> hmacSha256(const std::vector<uint8_t>& key, const std::vector<uint8_t>& message)
{
    std::vector<uint8_t> k = key.size() > 64 ? sha256(key) : key;
    k.resize(64, 0);
    std::vector<uint8_t> ipad(64), opad(64);
    for (int i = 0; i < 64; i++) { ipad[i] = k[i] ^ 0x36; opad[i] = k[i] ^ 0x5c; }

    Sha256 inner;
    inner.update(ipad.data(), 64);
    inner.update(message.data(), message.size());
    std::vector<uint8_t> innerHash = inner.finish();

    Sha256 outer;
    outer.update(opad.data(), 64);
    outer.update(innerHash.data(), innerHash.size());
    return outer.finish();
}

inline std::vector<uint8_t> pbkdf2Sha256(const std::string& password, const std::vector<uint8_t>& salt,
                                         int iterations, size_t length)
{
    std::vector<uint8_t> key(password.begin(), password.end());
    std::vector<uint8_t> out;
    for (uint32_t block = 1; out.size() < length; block++) {
        std::vector<uint8_t> s = salt;
        s.push_back(uint8_t(block >> 24)); s.push_back(uint8_t(block >> 16));
        s.push_back(uint8_t(block >> 8)); s.push_back(uint8_t(block));
        std::vector<uint8_t> u = hmacSha256(key, s);
        std::vector<uint8_t> t = u;
        for (int i = 1; i < iterations; i++) {
            u = hmacSha256(key, u);
            for (size_t j = 0; j < t.size(); j++) t[j] ^= u[j];
        }
        out.insert(out.end(), t.begin(), t.end());
    }
    out.resize(length);
    return out;
}

inline std::string toHex(const std::vector<uint8_t>& data)
{
    static const char* digits = "0123456789abcdef";
    std::string out;
    for (uint8_t b : data) { out += digits[b >> 4]; out += digits[b & 15]; }
    return out;
}

inline std::vector<uint8_t> fromHex(const std::string& hex)
{
    std::vector<uint8_t> out;
    auto val = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i + 1 < hex.size(); i += 2) {
        int hi = val(hex[i]), lo = val(hex[i + 1]);
        if (hi < 0 || lo < 0) return {};
        out.push_back(uint8_t(hi * 16 + lo));
    }
    return out;
}

const int PASSWORD_ITERATIONS = 60000;

/// genera l'hash da salvare nel database per una nuova password
inline std::string hashPassword(const std::string& password)
{
    std::random_device rd;
    std::vector<uint8_t> salt(16);
    for (auto& b : salt) b = uint8_t(rd() & 0xFF);
    std::vector<uint8_t> hash = pbkdf2Sha256(password, salt, PASSWORD_ITERATIONS, 32);
    return "pbkdf2_sha256$" + std::to_string(PASSWORD_ITERATIONS) + "$" + toHex(salt) + "$" + toHex(hash);
}

/// verifica una password contro l'hash salvato (confronto a tempo costante)
inline bool verifyPassword(const std::string& password, const std::string& stored)
{
    std::vector<std::string> parts;
    size_t start = 0, pos;
    while ((pos = stored.find('$', start)) != std::string::npos) {
        parts.push_back(stored.substr(start, pos - start));
        start = pos + 1;
    }
    parts.push_back(stored.substr(start));
    if (parts.size() != 4 || parts[0] != "pbkdf2_sha256") return false;

    int iterations = std::atoi(parts[1].c_str());
    std::vector<uint8_t> salt = fromHex(parts[2]);
    std::vector<uint8_t> expected = fromHex(parts[3]);
    if (iterations <= 0 || salt.empty() || expected.empty()) return false;

    std::vector<uint8_t> actual = pbkdf2Sha256(password, salt, iterations, expected.size());
    uint8_t diff = 0;
    for (size_t i = 0; i < expected.size(); i++) diff |= uint8_t(actual[i] ^ expected[i]);
    return diff == 0;
}

} // namespace auth

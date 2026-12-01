// Small MD5 (RFC 1321) used by the resolvers that sign public request URLs.
// Portable on purpose: the Windows and Android builds must produce identical
// signatures, and Windows' bcrypt is not available on Android.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

namespace hash {

class Md5 {
public:
    Md5() { reset(); }

    void update(const void* data, std::size_t size) {
        const auto* bytes = static_cast<const unsigned char*>(data);
        total += size;
        while (size > 0) {
            std::size_t take = 64 - bufferSize;
            if (take > size) take = size;
            std::memcpy(buffer + bufferSize, bytes, take);
            bufferSize += take;
            bytes += take;
            size -= take;
            if (bufferSize == 64) {
                transform(buffer);
                bufferSize = 0;
            }
        }
    }

    void update(const std::string& text) { update(text.data(), text.size()); }

    // Finishes the digest; the object must not be reused afterwards.
    std::string hex() {
        unsigned long long bits = total * 8;
        unsigned char pad = 0x80;
        update(&pad, 1);
        unsigned char zero = 0;
        while (bufferSize != 56) update(&zero, 1);
        unsigned char length[8];
        for (int i = 0; i < 8; ++i) length[i] = static_cast<unsigned char>(bits >> (8 * i));
        update(length, 8);

        static const char* digits = "0123456789abcdef";
        std::string out;
        out.reserve(32);
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j) {
                unsigned char byte = static_cast<unsigned char>(state[i] >> (8 * j));
                out += digits[byte >> 4];
                out += digits[byte & 0xF];
            }
        return out;
    }

private:
    std::uint32_t state[4]{};
    unsigned char buffer[64]{};
    std::size_t bufferSize = 0;
    unsigned long long total = 0;

    void reset() {
        state[0] = 0x67452301;
        state[1] = 0xefcdab89;
        state[2] = 0x98badcfe;
        state[3] = 0x10325476;
        bufferSize = 0;
        total = 0;
    }

    static std::uint32_t rotate(std::uint32_t x, int c) { return (x << c) | (x >> (32 - c)); }

    void transform(const unsigned char* block) {
        static const std::uint32_t k[64] = {
            0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613,
            0xfd469501, 0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193,
            0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d,
            0x02441453, 0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed,
            0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a, 0xfffa3942, 0x8771f681, 0x6d9d6122,
            0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70, 0x289b7ec6, 0xeaa127fa,
            0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665, 0xf4292244,
            0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
            0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb,
            0xeb86d391};
        static const int s[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
                                  5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
                                  4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                                  6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};

        std::uint32_t m[16];
        for (int i = 0; i < 16; ++i)
            m[i] = std::uint32_t(block[i * 4]) | (std::uint32_t(block[i * 4 + 1]) << 8) |
                   (std::uint32_t(block[i * 4 + 2]) << 16) |
                   (std::uint32_t(block[i * 4 + 3]) << 24);

        std::uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
        for (int i = 0; i < 64; ++i) {
            std::uint32_t f;
            int g;
            if (i < 16) {
                f = (b & c) | (~b & d);
                g = i;
            } else if (i < 32) {
                f = (d & b) | (~d & c);
                g = (5 * i + 1) % 16;
            } else if (i < 48) {
                f = b ^ c ^ d;
                g = (3 * i + 5) % 16;
            } else {
                f = c ^ (b | ~d);
                g = (7 * i) % 16;
            }
            std::uint32_t tmp = d;
            d = c;
            c = b;
            b = b + rotate(a + f + k[i] + m[g], s[i]);
            a = tmp;
        }
        state[0] += a;
        state[1] += b;
        state[2] += c;
        state[3] += d;
    }
};

inline std::string md5Hex(const std::string& text) {
    Md5 md5;
    md5.update(text);
    return md5.hex();
}

} // namespace hash

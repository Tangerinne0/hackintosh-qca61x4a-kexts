#pragma once
#include <stdint.h>
#include <stddef.h>
#include "../shared/Ath10kSecurity.hpp"

#ifdef KERNEL
#include <libkern/libkern.h>
#include <kern/clock.h>
#endif

namespace AthKernelCrypto {

struct SHA1State {
    uint32_t h[5];
    uint64_t totalBytes;
    uint8_t buf[64];
    uint32_t bufLen;
};

inline uint32_t rotl32(uint32_t x, unsigned n) {
    return (x << n) | (x >> (32u - n));
}

__attribute__((noinline)) inline void sha1Transform(uint32_t state[5], const uint8_t block[64]) {
    uint32_t w[16];
    for (unsigned i = 0; i < 16; ++i) {
        w[i] = (uint32_t(block[4 * i]) << 24) |
               (uint32_t(block[4 * i + 1]) << 16) |
               (uint32_t(block[4 * i + 2]) << 8) |
               uint32_t(block[4 * i + 3]);
    }
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3], e = state[4];
    for (unsigned i = 0; i < 80; ++i) {
        uint32_t wt = w[i & 15];
        if (i >= 16) {
            wt = rotl32(w[(i + 13) & 15] ^ w[(i + 8) & 15] ^ w[(i + 2) & 15] ^ w[i & 15], 1);
            w[i & 15] = wt;
        }
        uint32_t f = 0, k = 0;
        if (i < 20) {
            f = (b & c) | ((~b) & d);
            k = 0x5A827999u;
        } else if (i < 40) {
            f = b ^ c ^ d;
            k = 0x6ED9EBA1u;
        } else if (i < 60) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8F1BBCDCu;
        } else {
            f = b ^ c ^ d;
            k = 0xCA62C1D6u;
        }
        uint32_t temp = rotl32(a, 5) + f + e + k + wt;
        e = d;
        d = c;
        c = rotl32(b, 30);
        b = a;
        a = temp;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    AthSecurity::wipe(w, sizeof(w));
}

inline void sha1Init(SHA1State &s) {
    s.h[0] = 0x67452301u;
    s.h[1] = 0xEFCDAB89u;
    s.h[2] = 0x98BADCFEu;
    s.h[3] = 0x10325476u;
    s.h[4] = 0xC3D2E1F0u;
    s.totalBytes = 0;
    s.bufLen = 0;
}

inline void sha1Update(SHA1State &s, const uint8_t *data, size_t len) {
    s.totalBytes += len;
    while (len > 0) {
        size_t take = 64u - s.bufLen;
        if (take > len) take = len;
        AthSecurity::copy(s.buf + s.bufLen, data, take);
        s.bufLen += static_cast<uint32_t>(take);
        data += take;
        len -= take;
        if (s.bufLen == 64u) {
            sha1Transform(s.h, s.buf);
            s.bufLen = 0;
        }
    }
}

inline void sha1Final(SHA1State &s, uint8_t out[20]) {
    uint64_t bits = s.totalBytes * 8ull;
    uint8_t pad = 0x80u;
    sha1Update(s, &pad, 1);
    pad = 0;
    while (s.bufLen != 56u) {
        sha1Update(s, &pad, 1);
    }
    uint8_t lenBe[8];
    for (unsigned i = 0; i < 8; ++i) {
        lenBe[7 - i] = static_cast<uint8_t>(bits >> (8 * i));
    }
    sha1Update(s, lenBe, 8);
    for (unsigned i = 0; i < 5; ++i) {
        out[4 * i]     = static_cast<uint8_t>(s.h[i] >> 24);
        out[4 * i + 1] = static_cast<uint8_t>(s.h[i] >> 16);
        out[4 * i + 2] = static_cast<uint8_t>(s.h[i] >> 8);
        out[4 * i + 3] = static_cast<uint8_t>(s.h[i]);
    }
    AthSecurity::wipe(&s, sizeof(s));
}

__attribute__((noinline)) inline bool hmacSHA1(
    const uint8_t *key, size_t keyLen,
    const uint8_t *msg, size_t msgLen,
    uint8_t out[20])
{
    uint8_t kblock[64]{};
    if (keyLen > 64u) {
        SHA1State ks;
        sha1Init(ks);
        sha1Update(ks, key, keyLen);
        sha1Final(ks, kblock);
    } else if (keyLen > 0) {
        AthSecurity::copy(kblock, key, keyLen);
    }

    uint8_t pad[64];
    for (unsigned i = 0; i < 64; ++i) pad[i] = static_cast<uint8_t>(kblock[i] ^ 0x36u);

    SHA1State inner;
    sha1Init(inner);
    sha1Update(inner, pad, 64);
    if (msgLen > 0) sha1Update(inner, msg, msgLen);
    uint8_t innerDigest[20];
    sha1Final(inner, innerDigest);

    for (unsigned i = 0; i < 64; ++i) pad[i] = static_cast<uint8_t>(kblock[i] ^ 0x5cu);

    SHA1State outer;
    sha1Init(outer);
    sha1Update(outer, pad, 64);
    sha1Update(outer, innerDigest, 20);
    sha1Final(outer, out);

    AthSecurity::wipe(kblock, sizeof(kblock));
    AthSecurity::wipe(pad, sizeof(pad));
    AthSecurity::wipe(innerDigest, sizeof(innerDigest));
    return true;
}

// IEEE 802.11i WPA2-PSK key derivation: PBKDF2-HMAC-SHA1(passphrase, ssid, 4096, 32)
__attribute__((noinline)) inline bool deriveWPA2PMK(
    const uint8_t *pass, size_t passLen,
    const uint8_t *ssid, size_t ssidLen,
    uint8_t pmkOut[32])
{
    if (!pass || passLen < 8 || passLen > 63 || !ssid || ssidLen < 1 || ssidLen > 32) {
        return false;
    }

    // Precompute inner and outer SHA-1 midstates after absorbing the 64-byte key pads.
    uint8_t pad[64]{};
    AthSecurity::copy(pad, pass, passLen);
    for (unsigned i = 0; i < 64; ++i) pad[i] ^= 0x36u;
    SHA1State ipadBase;
    sha1Init(ipadBase);
    sha1Update(ipadBase, pad, 64);

    AthSecurity::wipe(pad, sizeof(pad));
    AthSecurity::copy(pad, pass, passLen);
    for (unsigned i = 0; i < 64; ++i) pad[i] ^= 0x5cu;
    SHA1State opadBase;
    sha1Init(opadBase);
    sha1Update(opadBase, pad, 64);
    AthSecurity::wipe(pad, sizeof(pad));

    uint8_t saltBlock[36]{};
    AthSecurity::copy(saltBlock, ssid, ssidLen);

    for (uint32_t blockIdx = 1; blockIdx <= 2; ++blockIdx) {
        saltBlock[ssidLen]     = 0;
        saltBlock[ssidLen + 1] = 0;
        saltBlock[ssidLen + 2] = 0;
        saltBlock[ssidLen + 3] = static_cast<uint8_t>(blockIdx);

        uint8_t u[20]{}, acc[20]{};
        {
            SHA1State in = ipadBase;
            sha1Update(in, saltBlock, ssidLen + 4);
            sha1Final(in, u);
            SHA1State out = opadBase;
            sha1Update(out, u, 20);
            sha1Final(out, u);
        }
        AthSecurity::copy(acc, u, 20);

        for (unsigned iter = 1; iter < 4096; ++iter) {
            SHA1State in = ipadBase;
            sha1Update(in, u, 20);
            sha1Final(in, u);
            SHA1State out = opadBase;
            sha1Update(out, u, 20);
            sha1Final(out, u);
            for (unsigned j = 0; j < 20; ++j) acc[j] ^= u[j];
        }

        if (blockIdx == 1) {
            AthSecurity::copy(pmkOut, acc, 20);
        } else {
            AthSecurity::copy(pmkOut + 20, acc, 12);
        }
        AthSecurity::wipe(u, sizeof(u));
        AthSecurity::wipe(acc, sizeof(acc));
    }

    AthSecurity::wipe(&ipadBase, sizeof(ipadBase));
    AthSecurity::wipe(&opadBase, sizeof(opadBase));
    AthSecurity::wipe(saltBlock, sizeof(saltBlock));
    return true;
}

static constexpr uint8_t kAESSBox[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
};

static constexpr uint8_t kAESInvSBox[256] = {
    0x52,0x09,0x6a,0xd5,0x30,0x36,0xa5,0x38,0xbf,0x40,0xa3,0x9e,0x81,0xf3,0xd7,0xfb,
    0x7c,0xe3,0x39,0x82,0x9b,0x2f,0xff,0x87,0x34,0x8e,0x43,0x44,0xc4,0xde,0xe9,0xcb,
    0x54,0x7b,0x94,0x32,0xa6,0xc2,0x23,0x3d,0xee,0x4c,0x95,0x0b,0x42,0xfa,0xc3,0x4e,
    0x08,0x2e,0xa1,0x66,0x28,0xd9,0x24,0xb2,0x76,0x5b,0xa2,0x49,0x6d,0x8b,0xd1,0x25,
    0x72,0xf8,0xf6,0x64,0x86,0x68,0x98,0x16,0xd4,0xa4,0x5c,0xcc,0x5d,0x65,0xb6,0x92,
    0x6c,0x70,0x48,0x50,0xfd,0xed,0xb9,0xda,0x5e,0x15,0x46,0x57,0xa7,0x8d,0x9d,0x84,
    0x90,0xd8,0xab,0x00,0x8c,0xbc,0xd3,0x0a,0xf7,0xe4,0x58,0x05,0xb8,0xb3,0x45,0x06,
    0xd0,0x2c,0x1e,0x8f,0xca,0x3f,0x0f,0x02,0xc1,0xaf,0xbd,0x03,0x01,0x13,0x8a,0x6b,
    0x3a,0x91,0x11,0x41,0x4f,0x67,0xdc,0xea,0x97,0xf2,0xcf,0xce,0xf0,0xb4,0xe6,0x73,
    0x96,0xac,0x74,0x22,0xe7,0xad,0x35,0x85,0xe2,0xf9,0x37,0xe8,0x1c,0x75,0xdf,0x6e,
    0x47,0xf1,0x1a,0x71,0x1d,0x29,0xc5,0x89,0x6f,0xb7,0x62,0x0e,0xaa,0x18,0xbe,0x1b,
    0xfc,0x56,0x3e,0x4b,0xc6,0xd2,0x79,0x20,0x9a,0xdb,0xc0,0xfe,0x78,0xcd,0x5a,0xf4,
    0x1f,0xdd,0xa8,0x33,0x88,0x07,0xc7,0x31,0xb1,0x12,0x10,0x59,0x27,0x80,0xec,0x5f,
    0x60,0x51,0x7f,0xa9,0x19,0xb5,0x4a,0x0d,0x2d,0xe5,0x7a,0x9f,0x93,0xc9,0x9c,0xef,
    0xa0,0xe0,0x3b,0x4d,0xae,0x2a,0xf5,0xb0,0xc8,0xeb,0xbb,0x3c,0x83,0x53,0x99,0x61,
    0x17,0x2b,0x04,0x7e,0xba,0x77,0xd6,0x26,0xe1,0x69,0x14,0x63,0x55,0x21,0x0c,0x7d
};

inline uint8_t gfMul(uint8_t a, uint8_t b) {
    uint8_t p = 0;
    for (unsigned i = 0; i < 4; ++i) {
        p ^= static_cast<uint8_t>(-(b & 1u)) & a;
        uint8_t hi = a >> 7;
        a = static_cast<uint8_t>((a << 1) ^ (static_cast<uint8_t>(-hi) & 0x1bu));
        b >>= 1;
    }
    return p;
}

__attribute__((noinline)) inline bool aes128ECBDecrypt(
    const uint8_t key[16],
    const uint8_t in[16],
    uint8_t out[16])
{
    static constexpr uint8_t rcon[10] = {0x01,0x02,0x04,0x08,0x10,0x20,0x40,0x80,0x1b,0x36};
    uint8_t rk[176];
    AthSecurity::copy(rk, key, 16);
    for (unsigned i = 4; i < 44; ++i) {
        uint8_t t[4] = {rk[4*(i-1)], rk[4*(i-1)+1], rk[4*(i-1)+2], rk[4*(i-1)+3]};
        if ((i & 3u) == 0) {
            uint8_t tmp = t[0];
            t[0] = kAESSBox[t[1]] ^ rcon[(i / 4) - 1];
            t[1] = kAESSBox[t[2]];
            t[2] = kAESSBox[t[3]];
            t[3] = kAESSBox[tmp];
        }
        for (unsigned j = 0; j < 4; ++j) {
            rk[4 * i + j] = rk[4 * (i - 4) + j] ^ t[j];
        }
    }

    uint8_t s[16];
    for (unsigned i = 0; i < 16; ++i) s[i] = in[i] ^ rk[160 + i];

    for (int round = 9; round >= 0; --round) {
        // InvShiftRows
        uint8_t tmp = s[13]; s[13] = s[9]; s[9] = s[5]; s[5] = s[1]; s[1] = tmp;
        tmp = s[2]; s[2] = s[10]; s[10] = tmp;
        tmp = s[6]; s[6] = s[14]; s[14] = tmp;
        tmp = s[3]; s[3] = s[7]; s[7] = s[11]; s[11] = s[15]; s[15] = tmp;

        // InvSubBytes + AddRoundKey
        for (unsigned i = 0; i < 16; ++i) {
            s[i] = kAESInvSBox[s[i]] ^ rk[16 * round + i];
        }

        if (round > 0) {
            // InvMixColumns
            for (unsigned c = 0; c < 4; ++c) {
                uint8_t a0 = s[4*c], a1 = s[4*c+1], a2 = s[4*c+2], a3 = s[4*c+3];
                s[4*c]   = gfMul(a0, 0x0eu) ^ gfMul(a1, 0x0bu) ^ gfMul(a2, 0x0du) ^ gfMul(a3, 0x09u);
                s[4*c+1] = gfMul(a0, 0x09u) ^ gfMul(a1, 0x0eu) ^ gfMul(a2, 0x0bu) ^ gfMul(a3, 0x0du);
                s[4*c+2] = gfMul(a0, 0x0du) ^ gfMul(a1, 0x09u) ^ gfMul(a2, 0x0eu) ^ gfMul(a3, 0x0bu);
                s[4*c+3] = gfMul(a0, 0x0bu) ^ gfMul(a1, 0x0du) ^ gfMul(a2, 0x09u) ^ gfMul(a3, 0x0eu);
            }
        }
    }

    AthSecurity::copy(out, s, 16);
    AthSecurity::wipe(rk, sizeof(rk));
    AthSecurity::wipe(s, sizeof(s));
    return true;
}

struct KernelCrypto {
    __attribute__((noinline)) static bool random(uint8_t *p, size_t n) {
        if (!p || !n) return false;
#ifdef KERNEL
        static uint32_t sCounter = 1;
        uint8_t seed[32]{};
        for (unsigned i = 0; i < 6; ++i) {
            uint32_t r = ::random();
            seed[4 * i]     = static_cast<uint8_t>(r >> 24);
            seed[4 * i + 1] = static_cast<uint8_t>(r >> 16);
            seed[4 * i + 2] = static_cast<uint8_t>(r >> 8);
            seed[4 * i + 3] = static_cast<uint8_t>(r);
        }
        uint64_t up = 0, ns = 0;
        clock_get_uptime(&up);
        absolutetime_to_nanoseconds(up, &ns);
        for (unsigned i = 0; i < 8; ++i) seed[24 + i] = static_cast<uint8_t>(ns >> (8 * i));

        size_t pos = 0;
        while (pos < n) {
            uint32_t ctr = ++sCounter;
            uint8_t blockIn[8] = {
                static_cast<uint8_t>(ctr >> 24), static_cast<uint8_t>(ctr >> 16),
                static_cast<uint8_t>(ctr >> 8), static_cast<uint8_t>(ctr),
                static_cast<uint8_t>(pos), 0xA7, 0x10, 0x57
            };
            uint8_t digest[20]{};
            hmacSHA1(seed, sizeof(seed), blockIn, sizeof(blockIn), digest);
            size_t take = n - pos < 20 ? n - pos : 20;
            AthSecurity::copy(p + pos, digest, take);
            pos += take;
            AthSecurity::wipe(digest, sizeof(digest));
        }
        AthSecurity::wipe(seed, sizeof(seed));
        uint8_t nz = 0;
        for (size_t i = 0; i < n; ++i) nz |= p[i];
        if (!nz) p[0] = 0x5Au;
        return true;
#else
        for (size_t i = 0; i < n; ++i) p[i] = static_cast<uint8_t>(i + 51);
        return true;
#endif
    }

    static bool hmac(const uint8_t *k, size_t kl, const uint8_t *p, size_t n, uint8_t *out) {
        return hmacSHA1(k, kl, p, n, out);
    }

    static bool decrypt(const uint8_t *key, const uint8_t *in, uint8_t *out) {
        return aes128ECBDecrypt(key, in, out);
    }
};

} // namespace AthKernelCrypto

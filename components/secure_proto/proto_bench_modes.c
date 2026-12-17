#include "proto_bench_modes.h"

#include <string.h>

static const uint8_t AES_SBOX[256] = {
    0x63,0x7C,0x77,0x7B,0xF2,0x6B,0x6F,0xC5,0x30,0x01,0x67,0x2B,0xFE,0xD7,0xAB,0x76,
    0xCA,0x82,0xC9,0x7D,0xFA,0x59,0x47,0xF0,0xAD,0xD4,0xA2,0xAF,0x9C,0xA4,0x72,0xC0,
    0xB7,0xFD,0x93,0x26,0x36,0x3F,0xF7,0xCC,0x34,0xA5,0xE5,0xF1,0x71,0xD8,0x31,0x15,
    0x04,0xC7,0x23,0xC3,0x18,0x96,0x05,0x9A,0x07,0x12,0x80,0xE2,0xEB,0x27,0xB2,0x75,
    0x09,0x83,0x2C,0x1A,0x1B,0x6E,0x5A,0xA0,0x52,0x3B,0xD6,0xB3,0x29,0xE3,0x2F,0x84,
    0x53,0xD1,0x00,0xED,0x20,0xFC,0xB1,0x5B,0x6A,0xCB,0xBE,0x39,0x4A,0x4C,0x58,0xCF,
    0xD0,0xEF,0xAA,0xFB,0x43,0x4D,0x33,0x85,0x45,0xF9,0x02,0x7F,0x50,0x3C,0x9F,0xA8,
    0x51,0xA3,0x40,0x8F,0x92,0x9D,0x38,0xF5,0xBC,0xB6,0xDA,0x21,0x10,0xFF,0xF3,0xD2,
    0xCD,0x0C,0x13,0xEC,0x5F,0x97,0x44,0x17,0xC4,0xA7,0x7E,0x3D,0x64,0x5D,0x19,0x73,
    0x60,0x81,0x4F,0xDC,0x22,0x2A,0x90,0x88,0x46,0xEE,0xB8,0x14,0xDE,0x5E,0x0B,0xDB,
    0xE0,0x32,0x3A,0x0A,0x49,0x06,0x24,0x5C,0xC2,0xD3,0xAC,0x62,0x91,0x95,0xE4,0x79,
    0xE7,0xC8,0x37,0x6D,0x8D,0xD5,0x4E,0xA9,0x6C,0x56,0xF4,0xEA,0x65,0x7A,0xAE,0x08,
    0xBA,0x78,0x25,0x2E,0x1C,0xA6,0xB4,0xC6,0xE8,0xDD,0x74,0x1F,0x4B,0xBD,0x8B,0x8A,
    0x70,0x3E,0xB5,0x66,0x48,0x03,0xF6,0x0E,0x61,0x35,0x57,0xB9,0x86,0xC1,0x1D,0x9E,
    0xE1,0xF8,0x98,0x11,0x69,0xD9,0x8E,0x94,0x9B,0x1E,0x87,0xE9,0xCE,0x55,0x28,0xDF,
    0x8C,0xA1,0x89,0x0D,0xBF,0xE6,0x42,0x68,0x41,0x99,0x2D,0x0F,0xB0,0x54,0xBB,0x16
};

static const uint8_t AES_RCON[11] = {
    0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x1B, 0x36
};

static const uint64_t GHASH_LAST4[16] = {
    0x0000000000000000ULL, 0x1C20000000000000ULL, 0x3840000000000000ULL, 0x2460000000000000ULL,
    0x7080000000000000ULL, 0x6CA0000000000000ULL, 0x48C0000000000000ULL, 0x54E0000000000000ULL,
    0xE100000000000000ULL, 0xFD20000000000000ULL, 0xD940000000000000ULL, 0xC560000000000000ULL,
    0x9180000000000000ULL, 0x8DA0000000000000ULL, 0xA9C0000000000000ULL, 0xB5E0000000000000ULL
};

static uint32_t g_te[4][256];
static uint16_t g_crc16_lut[256];
static bool     g_tables_ready = false;

static inline uint8_t xtime(uint8_t x)
{
    return (uint8_t)((x << 1) ^ ((x & 0x80U) ? 0x1BU : 0x00U));
}

static inline uint32_t load_u32_be(const uint8_t *b)
{
    return ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) |
           ((uint32_t)b[2] << 8)  | (uint32_t)b[3];
}

static inline void store_u32_be(uint8_t *b, uint32_t v)
{
    b[0] = (uint8_t)(v >> 24);
    b[1] = (uint8_t)(v >> 16);
    b[2] = (uint8_t)(v >> 8);
    b[3] = (uint8_t)v;
}

static inline uint64_t load_u64_be(const uint8_t *b)
{
    return ((uint64_t)load_u32_be(b) << 32) | (uint64_t)load_u32_be(b + 4);
}

static inline void store_u64_be(uint8_t *b, uint64_t v)
{
    store_u32_be(b, (uint32_t)(v >> 32));
    store_u32_be(b + 4, (uint32_t)v);
}

static void init_lookup_tables(void)
{
    if (g_tables_ready) {
        return;
    }
    for (uint32_t i = 0; i < 256; i++) {
        uint8_t s  = AES_SBOX[i];
        uint8_t s2 = xtime(s);
        uint8_t s3 = (uint8_t)(s2 ^ s);
        g_te[0][i] = ((uint32_t)s2 << 24) | ((uint32_t)s << 16) | ((uint32_t)s << 8) | (uint32_t)s3;
        g_te[1][i] = ((uint32_t)s3 << 24) | ((uint32_t)s2 << 16) | ((uint32_t)s << 8) | (uint32_t)s;
        g_te[2][i] = ((uint32_t)s << 24)  | ((uint32_t)s3 << 16) | ((uint32_t)s2 << 8) | (uint32_t)s;
        g_te[3][i] = ((uint32_t)s << 24)  | ((uint32_t)s << 16) | ((uint32_t)s3 << 8) | (uint32_t)s2;

        uint16_t crc = (uint16_t)(i << 8);
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x8000U) ? (uint16_t)((crc << 1) ^ 0x1021U) : (uint16_t)(crc << 1);
        }
        g_crc16_lut[i] = crc;
    }
    g_tables_ready = true;
}

static void aes128_key_expansion(const uint8_t key[16], uint8_t rk_bytes[176], uint32_t rk_words[44])
{
    memcpy(rk_bytes, key, 16);
    for (int i = 4; i < 44; i++) {
        uint8_t temp[4];
        memcpy(temp, &rk_bytes[(i - 1) * 4], 4);
        if ((i % 4) == 0) {
            uint8_t t = temp[0];
            temp[0] = (uint8_t)(AES_SBOX[temp[1]] ^ AES_RCON[i / 4]);
            temp[1] = AES_SBOX[temp[2]];
            temp[2] = AES_SBOX[temp[3]];
            temp[3] = AES_SBOX[t];
        }
        for (int j = 0; j < 4; j++) {
            rk_bytes[i * 4 + j] = (uint8_t)(rk_bytes[(i - 4) * 4 + j] ^ temp[j]);
        }
    }
    for (int i = 0; i < 44; i++) {
        rk_words[i] = load_u32_be(&rk_bytes[i * 4]);
    }
}

/* ========================================================================= */
/* 1. SW_C: AES-128 & GHASH bit-by-bit viet bang C thuan                     */
/* ========================================================================= */

static void sw_c_aes128_encrypt_block(const uint8_t rk[176], const uint8_t in[16], uint8_t out[16])
{
    uint8_t s[16];
    for (int i = 0; i < 16; i++) {
        s[i] = (uint8_t)(in[i] ^ rk[i]);
    }

    for (int round = 1; round <= 10; round++) {
        for (int i = 0; i < 16; i++) {
            s[i] = AES_SBOX[s[i]];
        }
        /* ShiftRows */
        uint8_t tmp = s[1];
        s[1] = s[5]; s[5] = s[9]; s[9] = s[13]; s[13] = tmp;

        tmp = s[2]; s[2] = s[10]; s[10] = tmp;
        tmp = s[6]; s[6] = s[14]; s[14] = tmp;

        tmp = s[15];
        s[15] = s[11]; s[11] = s[7]; s[7] = s[3]; s[3] = tmp;

        if (round < 10) {
            for (int c = 0; c < 16; c += 4) {
                uint8_t a0 = s[c], a1 = s[c + 1], a2 = s[c + 2], a3 = s[c + 3];
                uint8_t all = (uint8_t)(a0 ^ a1 ^ a2 ^ a3);
                s[c]     ^= (uint8_t)(all ^ xtime((uint8_t)(a0 ^ a1)));
                s[c + 1] ^= (uint8_t)(all ^ xtime((uint8_t)(a1 ^ a2)));
                s[c + 2] ^= (uint8_t)(all ^ xtime((uint8_t)(a2 ^ a3)));
                s[c + 3] ^= (uint8_t)(all ^ xtime((uint8_t)(a3 ^ a0)));
            }
        }
        const uint8_t *rkp = &rk[round * 16];
        for (int i = 0; i < 16; i++) {
            s[i] ^= rkp[i];
        }
    }
    memcpy(out, s, 16);
}

static void sw_c_gf128_mul(const uint8_t x[16], const uint8_t h[16], uint8_t z_out[16])
{
    uint8_t z[16] = {0};
    uint8_t v[16];
    memcpy(v, h, 16);

    for (int i = 0; i < 16; i++) {
        uint8_t xi = x[i];
        for (int bit = 7; bit >= 0; bit--) {
            if ((xi >> bit) & 1U) {
                for (int k = 0; k < 16; k++) {
                    z[k] ^= v[k];
                }
            }
            uint8_t lsb = (uint8_t)(v[15] & 1U);
            for (int k = 15; k > 0; k--) {
                v[k] = (uint8_t)((v[k] >> 1) | ((v[k - 1] & 1U) << 7));
            }
            v[0] >>= 1;
            if (lsb) {
                v[0] ^= 0xE1U;
            }
        }
    }
    memcpy(z_out, z, 16);
}

/* ========================================================================= */
/* 2. SW_ASM: T-table AES + 4-bit Shoup GHASH + Xtensa Inline Assembly       */
/* ========================================================================= */

static inline void xor16_asm(uint8_t *dst, const uint8_t *a, const uint8_t *b)
{
#ifdef __XTENSA__
    uint32_t va, vb;
    asm volatile(
        "l32i %[va], %[a], 0\n\t"  "l32i %[vb], %[b], 0\n\t"  "xor %[va], %[va], %[vb]\n\t"  "s32i %[va], %[dst], 0\n\t"
        "l32i %[va], %[a], 4\n\t"  "l32i %[vb], %[b], 4\n\t"  "xor %[va], %[va], %[vb]\n\t"  "s32i %[va], %[dst], 4\n\t"
        "l32i %[va], %[a], 8\n\t"  "l32i %[vb], %[b], 8\n\t"  "xor %[va], %[va], %[vb]\n\t"  "s32i %[va], %[dst], 8\n\t"
        "l32i %[va], %[a], 12\n\t" "l32i %[vb], %[b], 12\n\t" "xor %[va], %[va], %[vb]\n\t"  "s32i %[va], %[dst], 12\n\t"
        : [va] "=&r" (va), [vb] "=&r" (vb)
        : [dst] "r" (dst), [a] "r" (a), [b] "r" (b)
        : "memory"
    );
#else
    for (int i = 0; i < 16; i++) {
        dst[i] = (uint8_t)(a[i] ^ b[i]);
    }
#endif
}

static inline uint32_t aes_round_word_asm(uint32_t w0, uint32_t w1, uint32_t w2, uint32_t w3, uint32_t rk)
{
    uint32_t dst;
#ifdef __XTENSA__
    uint32_t idx, val, ptr;
    asm volatile(
        "extui %[idx], %[w0], 24, 8\n\t"
        "addx4 %[ptr], %[idx], %[te]\n\t"
        "l32i  %[dst], %[ptr], 0\n\t"
        "addmi %[ptr], %[te], 1024\n\t"
        "extui %[idx], %[w1], 16, 8\n\t"
        "addx4 %[ptr], %[idx], %[ptr]\n\t"
        "l32i  %[val], %[ptr], 0\n\t"
        "xor   %[dst], %[dst], %[val]\n\t"
        "addmi %[ptr], %[te], 2048\n\t"
        "extui %[idx], %[w2], 8, 8\n\t"
        "addx4 %[ptr], %[idx], %[ptr]\n\t"
        "l32i  %[val], %[ptr], 0\n\t"
        "xor   %[dst], %[dst], %[val]\n\t"
        "addmi %[ptr], %[te], 3072\n\t"
        "extui %[idx], %[w3], 0, 8\n\t"
        "addx4 %[ptr], %[idx], %[ptr]\n\t"
        "l32i  %[val], %[ptr], 0\n\t"
        "xor   %[dst], %[dst], %[val]\n\t"
        : [dst] "=&r" (dst), [idx] "=&r" (idx), [val] "=&r" (val), [ptr] "=&r" (ptr)
        : [w0] "r" (w0), [w1] "r" (w1), [w2] "r" (w2), [w3] "r" (w3), [te] "r" (g_te)
    );
    dst ^= rk;
#else
    dst = g_te[0][(w0 >> 24) & 0xFFU] ^
          g_te[1][(w1 >> 16) & 0xFFU] ^
          g_te[2][(w2 >> 8)  & 0xFFU] ^
          g_te[3][w3         & 0xFFU] ^ rk;
#endif
    return dst;
}

static void sw_asm_aes128_encrypt_block(const uint32_t rk[44], const uint8_t in[16], uint8_t out[16])
{
    uint32_t s0 = load_u32_be(in + 0)  ^ rk[0];
    uint32_t s1 = load_u32_be(in + 4)  ^ rk[1];
    uint32_t s2 = load_u32_be(in + 8)  ^ rk[2];
    uint32_t s3 = load_u32_be(in + 12) ^ rk[3];

    for (int r = 1; r <= 9; r++) {
        const uint32_t *rkp = &rk[r * 4];
        uint32_t t0 = aes_round_word_asm(s0, s1, s2, s3, rkp[0]);
        uint32_t t1 = aes_round_word_asm(s1, s2, s3, s0, rkp[1]);
        uint32_t t2 = aes_round_word_asm(s2, s3, s0, s1, rkp[2]);
        uint32_t t3 = aes_round_word_asm(s3, s0, s1, s2, rkp[3]);
        s0 = t0; s1 = t1; s2 = t2; s3 = t3;
    }

    const uint32_t *rk10 = &rk[40];
    uint32_t o0 = (((uint32_t)AES_SBOX[(s0 >> 24) & 0xFFU] << 24) |
                   ((uint32_t)AES_SBOX[(s1 >> 16) & 0xFFU] << 16) |
                   ((uint32_t)AES_SBOX[(s2 >> 8)  & 0xFFU] << 8)  |
                   (uint32_t)AES_SBOX[s3          & 0xFFU]) ^ rk10[0];
    uint32_t o1 = (((uint32_t)AES_SBOX[(s1 >> 24) & 0xFFU] << 24) |
                   ((uint32_t)AES_SBOX[(s2 >> 16) & 0xFFU] << 16) |
                   ((uint32_t)AES_SBOX[(s3 >> 8)  & 0xFFU] << 8)  |
                   (uint32_t)AES_SBOX[s0          & 0xFFU]) ^ rk10[1];
    uint32_t o2 = (((uint32_t)AES_SBOX[(s2 >> 24) & 0xFFU] << 24) |
                   ((uint32_t)AES_SBOX[(s3 >> 16) & 0xFFU] << 16) |
                   ((uint32_t)AES_SBOX[(s0 >> 8)  & 0xFFU] << 8)  |
                   (uint32_t)AES_SBOX[s1          & 0xFFU]) ^ rk10[2];
    uint32_t o3 = (((uint32_t)AES_SBOX[(s3 >> 24) & 0xFFU] << 24) |
                   ((uint32_t)AES_SBOX[(s0 >> 16) & 0xFFU] << 16) |
                   ((uint32_t)AES_SBOX[(s1 >> 8)  & 0xFFU] << 8)  |
                   (uint32_t)AES_SBOX[s2          & 0xFFU]) ^ rk10[3];

    store_u32_be(out + 0,  o0);
    store_u32_be(out + 4,  o1);
    store_u32_be(out + 8,  o2);
    store_u32_be(out + 12, o3);
}

static void init_shoup_ghash_table(const uint8_t h[16], uint64_t hh[16], uint64_t hl[16])
{
    hh[0] = 0;
    hl[0] = 0;
    uint64_t vh = load_u64_be(h);
    uint64_t vl = load_u64_be(h + 8);
    hh[8] = vh;
    hl[8] = vl;

    for (int i = 4; i > 0; i >>= 1) {
        uint64_t odd = vl & 1ULL;
        vl = (vl >> 1) | (vh << 63);
        vh >>= 1;
        if (odd) {
            vh ^= 0xE100000000000000ULL;
        }
        hh[i] = vh;
        hl[i] = vl;
    }

    for (int i = 2; i < 16; i <<= 1) {
        for (int j = 1; j < i; j++) {
            hh[i + j] = hh[i] ^ hh[j];
            hl[i + j] = hl[i] ^ hl[j];
        }
    }
}

static void sw_asm_ghash_mul(const uint8_t x[16], const uint64_t hh[16], const uint64_t hl[16], uint8_t out[16])
{
    uint64_t zh = 0;
    uint64_t zl = 0;

    for (int i = 15; i >= 0; i--) {
        uint8_t b = x[i];
        uint8_t lo_nib = b & 0x0FU;
        uint8_t hi_nib = (uint8_t)(b >> 4);

        uint8_t rem = (uint8_t)(zl & 0x0FU);
        zl = (zl >> 4) | (zh << 60);
        zh = (zh >> 4) ^ GHASH_LAST4[rem] ^ hh[lo_nib];
        zl ^= hl[lo_nib];

        rem = (uint8_t)(zl & 0x0FU);
        zl = (zl >> 4) | (zh << 60);
        zh = (zh >> 4) ^ GHASH_LAST4[rem] ^ hh[hi_nib];
        zl ^= hl[hi_nib];
    }
    store_u64_be(out, zh);
    store_u64_be(out + 8, zl);
}

/* ========================================================================= */
/* 3. CRC-16/CCITT-FALSE bang LUT + Xtensa Inline Assembly                   */
/* ========================================================================= */

uint16_t proto_crc16_ccitt_asm(const uint8_t *data, size_t len)
{
    init_lookup_tables();
    uint32_t crc = 0xFFFFU;
    if (data == NULL || len == 0) {
        return (uint16_t)crc;
    }

#ifdef __XTENSA__
    uint32_t b, hi, idx, addr, t;
    asm volatile(
        "beqz  %[len], 2f\n\t"
        "1:\n\t"
        "l8ui  %[b], %[p], 0\n\t"
        "extui %[hi], %[crc], 8, 8\n\t"
        "xor   %[idx], %[hi], %[b]\n\t"
        "addx2 %[addr], %[idx], %[lut]\n\t"
        "l16ui %[t], %[addr], 0\n\t"
        "slli  %[crc], %[crc], 8\n\t"
        "xor   %[crc], %[crc], %[t]\n\t"
        "extui %[crc], %[crc], 0, 16\n\t"
        "addi  %[p], %[p], 1\n\t"
        "addi  %[len], %[len], -1\n\t"
        "bnez  %[len], 1b\n\t"
        "2:\n\t"
        : [crc] "+&r" (crc), [p] "+&r" (data), [len] "+&r" (len),
          [b] "=&r" (b), [hi] "=&r" (hi), [idx] "=&r" (idx),
          [addr] "=&r" (addr), [t] "=&r" (t)
        : [lut] "r" (g_crc16_lut)
        : "memory"
    );
#else
    for (size_t i = 0; i < len; i++) {
        crc = ((crc << 8) ^ g_crc16_lut[((crc >> 8) ^ data[i]) & 0xFFU]) & 0xFFFFU;
    }
#endif
    return (uint16_t)crc;
}

/* ========================================================================= */
/* 4. NIST SP 800-38D AES-128-GCM cho SW_C va SW_ASM                         */
/* ========================================================================= */

static void aes_block_dispatch(const proto_bench_ctx_t *ctx, bool use_asm, const uint8_t in[16], uint8_t out[16])
{
    if (use_asm) {
        sw_asm_aes128_encrypt_block(ctx->rk_words, in, out);
    } else {
        sw_c_aes128_encrypt_block(ctx->rk_bytes, in, out);
    }
}

static void ghash_block_update(const proto_bench_ctx_t *ctx, bool use_asm, uint8_t x[16], const uint8_t blk[16])
{
    uint8_t tmp[16];
    if (use_asm) {
        xor16_asm(tmp, x, blk);
        sw_asm_ghash_mul(tmp, ctx->ghash_hh, ctx->ghash_hl, x);
    } else {
        for (int i = 0; i < 16; i++) {
            tmp[i] = (uint8_t)(x[i] ^ blk[i]);
        }
        sw_c_gf128_mul(tmp, ctx->h_subkey, x);
    }
}

static void sw_gcm_ghash(const proto_bench_ctx_t *ctx,
                         bool use_asm,
                         const uint8_t *aad, size_t aad_len,
                         const uint8_t *cipher, size_t cipher_len,
                         uint8_t out_ghash[16])
{
    uint8_t x[16] = {0};
    uint8_t blk[16];

    size_t off = 0;
    while (off < aad_len) {
        size_t chunk = (aad_len - off >= 16U) ? 16U : (aad_len - off);
        memset(blk, 0, sizeof(blk));
        memcpy(blk, aad + off, chunk);
        ghash_block_update(ctx, use_asm, x, blk);
        off += chunk;
    }

    off = 0;
    while (off < cipher_len) {
        size_t chunk = (cipher_len - off >= 16U) ? 16U : (cipher_len - off);
        memset(blk, 0, sizeof(blk));
        memcpy(blk, cipher + off, chunk);
        ghash_block_update(ctx, use_asm, x, blk);
        off += chunk;
    }

    store_u64_be(blk, (uint64_t)aad_len * 8ULL);
    store_u64_be(blk + 8, (uint64_t)cipher_len * 8ULL);
    ghash_block_update(ctx, use_asm, x, blk);

    memcpy(out_ghash, x, 16);
}

static void sw_gcm_gctr(const proto_bench_ctx_t *ctx,
                        bool use_asm,
                        const uint8_t icb[16],
                        const uint8_t *in,
                        size_t len,
                        uint8_t *out)
{
    uint8_t cb[16];
    uint8_t keystream[16];
    memcpy(cb, icb, 16);

    size_t off = 0;
    while (off < len) {
        size_t chunk = (len - off >= 16U) ? 16U : (len - off);
        aes_block_dispatch(ctx, use_asm, cb, keystream);
        if (use_asm && chunk == 16U) {
            xor16_asm(out + off, in + off, keystream);
        } else {
            for (size_t i = 0; i < chunk; i++) {
                out[off + i] = (uint8_t)(in[off + i] ^ keystream[i]);
            }
        }
        uint32_t ctr = load_u32_be(cb + 12) + 1U;
        store_u32_be(cb + 12, ctr);
        off += chunk;
    }
}

static void sw_gcm_crypt_and_tag(const proto_bench_ctx_t *ctx,
                                 bool use_asm,
                                 const uint8_t nonce[PROTO_NONCE_LEN],
                                 const uint8_t *aad, size_t aad_len,
                                 const uint8_t *plain, size_t len,
                                 uint8_t *cipher,
                                 uint8_t tag[PROTO_TAG_LEN])
{
    uint8_t j0[16] = {0};
    uint8_t icb[16];
    uint8_t e_j0[16];
    uint8_t s[16];

    memcpy(j0, nonce, PROTO_NONCE_LEN);
    j0[15] = 0x01;

    memcpy(icb, j0, 16);
    icb[15] = 0x02;

    sw_gcm_gctr(ctx, use_asm, icb, plain, len, cipher);
    sw_gcm_ghash(ctx, use_asm, aad, aad_len, cipher, len, s);
    aes_block_dispatch(ctx, use_asm, j0, e_j0);

    if (use_asm) {
        xor16_asm(tag, e_j0, s);
    } else {
        for (int i = 0; i < 16; i++) {
            tag[i] = (uint8_t)(e_j0[i] ^ s[i]);
        }
    }
}

static bool sw_gcm_auth_decrypt(const proto_bench_ctx_t *ctx,
                                bool use_asm,
                                const uint8_t nonce[PROTO_NONCE_LEN],
                                const uint8_t *aad, size_t aad_len,
                                const uint8_t tag[PROTO_TAG_LEN],
                                const uint8_t *cipher, size_t len,
                                uint8_t *plain)
{
    uint8_t j0[16] = {0};
    uint8_t icb[16];
    uint8_t e_j0[16];
    uint8_t s[16];
    uint8_t calc_tag[16];

    memcpy(j0, nonce, PROTO_NONCE_LEN);
    j0[15] = 0x01;

    memcpy(icb, j0, 16);
    icb[15] = 0x02;

    sw_gcm_ghash(ctx, use_asm, aad, aad_len, cipher, len, s);
    aes_block_dispatch(ctx, use_asm, j0, e_j0);

    if (use_asm) {
        xor16_asm(calc_tag, e_j0, s);
    } else {
        for (int i = 0; i < 16; i++) {
            calc_tag[i] = (uint8_t)(e_j0[i] ^ s[i]);
        }
    }

    uint8_t diff = 0;
    for (int i = 0; i < PROTO_TAG_LEN; i++) {
        diff |= (uint8_t)(calc_tag[i] ^ tag[i]);
    }
    if (diff != 0U) {
        return false;
    }

    sw_gcm_gctr(ctx, use_asm, icb, cipher, len, plain);
    return true;
}

/* ========================================================================= */
/* 5. API CONG KHAI 4 CHE DO                                                 */
/* ========================================================================= */

const char *proto_bench_mode_name(proto_bench_mode_t mode)
{
    switch (mode) {
    case PROTO_MODE_SW_C:   return "SW_C";
    case PROTO_MODE_SW_ASM: return "SW_ASM";
    case PROTO_MODE_HW_C:   return "HW_C";
    case PROTO_MODE_HW_ASM: return "HW_ASM";
    default:                return "UNKNOWN";
    }
}

proto_err_t proto_bench_init(proto_bench_ctx_t *ctx, const uint8_t key[PROTO_AES_KEY_LEN])
{
    if (ctx == NULL || key == NULL) {
        return PROTO_ERR_INVALID_ARG;
    }
    memset(ctx, 0, sizeof(*ctx));
    init_lookup_tables();

    proto_err_t err = proto_crypto_init(&ctx->hw_ctx, key);
    if (err != PROTO_OK) {
        return err;
    }

    aes128_key_expansion(key, ctx->rk_bytes, ctx->rk_words);
    uint8_t zero[16] = {0};
    sw_asm_aes128_encrypt_block(ctx->rk_words, zero, ctx->h_subkey);
    init_shoup_ghash_table(ctx->h_subkey, ctx->ghash_hh, ctx->ghash_hl);
    ctx->initialized = true;
    return PROTO_OK;
}

void proto_bench_deinit(proto_bench_ctx_t *ctx)
{
    if (ctx != NULL && ctx->initialized) {
        proto_crypto_deinit(&ctx->hw_ctx);
        memset(ctx->rk_bytes, 0, sizeof(ctx->rk_bytes));
        memset(ctx->rk_words, 0, sizeof(ctx->rk_words));
        memset(ctx->h_subkey, 0, sizeof(ctx->h_subkey));
        ctx->initialized = false;
    }
}

static proto_err_t pack_frame_with_crc_mode(const proto_frame_t *frame,
                                            bool use_asm_crc,
                                            uint8_t *out_buf,
                                            size_t out_buf_size,
                                            size_t *out_len)
{
    size_t total_len = PROTO_OVERHEAD_LEN + frame->payload_len;
    if (out_buf_size < total_len) {
        return PROTO_ERR_INVALID_ARG;
    }

    out_buf[0] = PROTO_SOF_0;
    out_buf[1] = PROTO_SOF_1;
    proto_write_u32_le(&out_buf[2], frame->session_id);
    proto_write_u32_le(&out_buf[6], frame->seq_id);
    out_buf[10] = frame->payload_len;

    memcpy(&out_buf[PROTO_HEADER_LEN], frame->payload, frame->payload_len);
    size_t tag_offset = PROTO_HEADER_LEN + frame->payload_len;
    memcpy(&out_buf[tag_offset], frame->tag, PROTO_TAG_LEN);

    size_t crc_offset = tag_offset + PROTO_TAG_LEN;
    uint16_t crc = use_asm_crc
                   ? proto_crc16_ccitt_asm(out_buf, crc_offset)
                   : proto_crc16_ccitt(out_buf, crc_offset);
    proto_write_u16_le(&out_buf[crc_offset], crc);
    *out_len = total_len;
    return PROTO_OK;
}

static proto_err_t unpack_frame_with_crc_mode(const uint8_t *raw_buf,
                                              size_t raw_len,
                                              bool use_asm_crc,
                                              proto_frame_t *out_frame)
{
    if (raw_len < (PROTO_OVERHEAD_LEN + PROTO_MIN_PAYLOAD_LEN) || raw_len > PROTO_MAX_FRAME_LEN) {
        return PROTO_ERR_BAD_LENGTH;
    }
    if (raw_buf[0] != PROTO_SOF_0 || raw_buf[1] != PROTO_SOF_1) {
        return PROTO_ERR_BAD_SOF;
    }
    uint8_t payload_len = raw_buf[10];
    if (payload_len < PROTO_MIN_PAYLOAD_LEN || payload_len > PROTO_MAX_PAYLOAD_LEN) {
        return PROTO_ERR_BAD_LENGTH;
    }
    if (raw_len != (size_t)(PROTO_OVERHEAD_LEN + payload_len)) {
        return PROTO_ERR_BAD_LENGTH;
    }

    size_t crc_offset = PROTO_HEADER_LEN + payload_len + PROTO_TAG_LEN;
    uint16_t expected_crc = use_asm_crc
                            ? proto_crc16_ccitt_asm(raw_buf, crc_offset)
                            : proto_crc16_ccitt(raw_buf, crc_offset);
    uint16_t received_crc = proto_read_u16_le(&raw_buf[crc_offset]);
    if (expected_crc != received_crc) {
        return PROTO_ERR_BAD_CRC;
    }

    memset(out_frame, 0, sizeof(*out_frame));
    out_frame->session_id = proto_read_u32_le(&raw_buf[2]);
    out_frame->seq_id = proto_read_u32_le(&raw_buf[6]);
    out_frame->payload_len = payload_len;
    memcpy(out_frame->payload, &raw_buf[PROTO_HEADER_LEN], payload_len);
    memcpy(out_frame->tag, &raw_buf[PROTO_HEADER_LEN + payload_len], PROTO_TAG_LEN);
    return PROTO_OK;
}

proto_err_t proto_bench_encrypt_and_pack(proto_bench_ctx_t *ctx,
                                         proto_bench_mode_t mode,
                                         uint32_t session_id,
                                         uint32_t seq_id,
                                         const uint8_t *plaintext,
                                         uint8_t payload_len,
                                         uint8_t *out_buf,
                                         size_t out_buf_size,
                                         size_t *out_len)
{
    if (ctx == NULL || !ctx->initialized || plaintext == NULL || out_buf == NULL || out_len == NULL) {
        return PROTO_ERR_INVALID_ARG;
    }
    if (payload_len < PROTO_MIN_PAYLOAD_LEN || payload_len > PROTO_MAX_PAYLOAD_LEN) {
        return PROTO_ERR_BAD_LENGTH;
    }
    if (mode == PROTO_MODE_HW_C) {
        return proto_encrypt_and_pack(&ctx->hw_ctx, session_id, seq_id,
                                      plaintext, payload_len, out_buf, out_buf_size, out_len);
    }

    uint8_t aad[PROTO_AAD_LEN];
    uint8_t nonce[PROTO_NONCE_LEN];
    proto_build_aad(session_id, seq_id, payload_len, aad);
    proto_build_nonce(session_id, seq_id, nonce);

    proto_frame_t enc_frame = {0};
    enc_frame.session_id = session_id;
    enc_frame.seq_id = seq_id;
    enc_frame.payload_len = payload_len;

    if (mode == PROTO_MODE_HW_ASM) {
        int ret = mbedtls_gcm_crypt_and_tag(&ctx->hw_ctx.gcm,
                                            MBEDTLS_GCM_ENCRYPT,
                                            payload_len,
                                            nonce, sizeof(nonce),
                                            aad, sizeof(aad),
                                            plaintext,
                                            enc_frame.payload,
                                            PROTO_TAG_LEN,
                                            enc_frame.tag);
        if (ret != 0) {
            return PROTO_ERR_AUTH_FAIL;
        }
        return pack_frame_with_crc_mode(&enc_frame, true, out_buf, out_buf_size, out_len);
    }

    bool use_asm = (mode == PROTO_MODE_SW_ASM);
    sw_gcm_crypt_and_tag(ctx, use_asm, nonce, aad, sizeof(aad),
                         plaintext, payload_len, enc_frame.payload, enc_frame.tag);
    return pack_frame_with_crc_mode(&enc_frame, use_asm, out_buf, out_buf_size, out_len);
}

proto_err_t proto_bench_unpack_and_decrypt(proto_bench_ctx_t *ctx,
                                           proto_bench_mode_t mode,
                                           const uint8_t *raw_buf,
                                           size_t raw_len,
                                           proto_replay_state_t *replay_state,
                                           proto_frame_t *out_plain_frame,
                                           bool *out_new_session)
{
    if (ctx == NULL || !ctx->initialized || raw_buf == NULL || replay_state == NULL || out_plain_frame == NULL) {
        return PROTO_ERR_INVALID_ARG;
    }
    if (mode == PROTO_MODE_HW_C) {
        return proto_unpack_and_decrypt(&ctx->hw_ctx, raw_buf, raw_len,
                                        replay_state, out_plain_frame, out_new_session);
    }
    if (out_new_session != NULL) {
        *out_new_session = false;
    }

    bool use_asm_crc = (mode == PROTO_MODE_SW_ASM || mode == PROTO_MODE_HW_ASM);
    proto_frame_t enc_frame;
    proto_err_t err = unpack_frame_with_crc_mode(raw_buf, raw_len, use_asm_crc, &enc_frame);
    if (err != PROTO_OK) {
        return err;
    }

    bool newer = (enc_frame.session_id > replay_state->last_session_id) ||
                 (enc_frame.session_id == replay_state->last_session_id &&
                  enc_frame.seq_id > replay_state->last_seq_id);
    if (!newer) {
        return PROTO_ERR_REPLAY;
    }

    uint8_t aad[PROTO_AAD_LEN];
    uint8_t nonce[PROTO_NONCE_LEN];
    proto_build_aad(enc_frame.session_id, enc_frame.seq_id, enc_frame.payload_len, aad);
    proto_build_nonce(enc_frame.session_id, enc_frame.seq_id, nonce);

    memset(out_plain_frame, 0, sizeof(*out_plain_frame));
    out_plain_frame->session_id = enc_frame.session_id;
    out_plain_frame->seq_id = enc_frame.seq_id;
    out_plain_frame->payload_len = enc_frame.payload_len;
    memcpy(out_plain_frame->tag, enc_frame.tag, PROTO_TAG_LEN);

    if (mode == PROTO_MODE_HW_ASM) {
        int ret = mbedtls_gcm_auth_decrypt(&ctx->hw_ctx.gcm,
                                           enc_frame.payload_len,
                                           nonce, sizeof(nonce),
                                           aad, sizeof(aad),
                                           enc_frame.tag, PROTO_TAG_LEN,
                                           enc_frame.payload,
                                           out_plain_frame->payload);
        if (ret != 0) {
            memset(out_plain_frame, 0, sizeof(*out_plain_frame));
            return PROTO_ERR_AUTH_FAIL;
        }
    } else {
        bool use_asm = (mode == PROTO_MODE_SW_ASM);
        if (!sw_gcm_auth_decrypt(ctx, use_asm, nonce, aad, sizeof(aad),
                                 enc_frame.tag, enc_frame.payload, enc_frame.payload_len,
                                 out_plain_frame->payload)) {
            memset(out_plain_frame, 0, sizeof(*out_plain_frame));
            return PROTO_ERR_AUTH_FAIL;
        }
    }

    if (enc_frame.session_id > replay_state->last_session_id && out_new_session != NULL) {
        *out_new_session = true;
    }
    replay_state->last_session_id = enc_frame.session_id;
    replay_state->last_seq_id = enc_frame.seq_id;
    return PROTO_OK;
}

bool proto_bench_self_test(proto_bench_ctx_t *ctx)
{
    if (ctx == NULL || !ctx->initialized) {
        return false;
    }

    uint8_t plain[64];
    for (int i = 0; i < 64; i++) {
        plain[i] = (uint8_t)(i * 7 + 3);
    }

    uint8_t ref_frame[PROTO_MAX_FRAME_LEN];
    size_t  ref_len = 0;
    uint8_t cur_frame[PROTO_MAX_FRAME_LEN];
    size_t  cur_len = 0;

    for (int m = 0; m < 4; m++) {
        proto_bench_mode_t mode = (proto_bench_mode_t)m;
        if (proto_bench_encrypt_and_pack(ctx, mode, 999U, 123U, plain, 64,
                                         cur_frame, sizeof(cur_frame), &cur_len) != PROTO_OK) {
            return false;
        }
        if (m == 0) {
            ref_len = cur_len;
            memcpy(ref_frame, cur_frame, cur_len);
        } else {
            if (cur_len != ref_len || memcmp(cur_frame, ref_frame, ref_len) != 0) {
                return false;
            }
        }

        proto_replay_state_t rs = { .last_session_id = 999U, .last_seq_id = 122U };
        proto_frame_t dec_frame;
        if (proto_bench_unpack_and_decrypt(ctx, mode, cur_frame, cur_len,
                                           &rs, &dec_frame, NULL) != PROTO_OK) {
            return false;
        }
        if (dec_frame.payload_len != 64 || memcmp(dec_frame.payload, plain, 64) != 0) {
            return false;
        }
    }
    return true;
}

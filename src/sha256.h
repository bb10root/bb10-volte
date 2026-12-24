/* SPDX-License-Identifier: MIT */
#ifndef SHA256_H
#define SHA256_H

#include <stddef.h>
#include <stdint.h>

typedef struct
{
    uint32_t state[8];
    uint64_t bits;
    uint32_t buf_len;
    unsigned char buf[64];
} sha256_ctx_t;

static inline uint32_t sha256_rotr(uint32_t x, uint32_t n)
{
    return (x >> n) | (x << (32U - n));
}

static inline void sha256_compress(sha256_ctx_t *ctx, const unsigned char block[64])
{
    static const uint32_t k[64] = {
        0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
        0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
        0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
        0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U, 0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
        0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
        0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
        0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
        0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U
    };
    uint32_t w[64];
    uint32_t a, b, c, d, e, f, g, h;
    size_t i;

    for (i = 0; i < 16U; i++)
    {
        w[i] = ((uint32_t)block[i * 4U] << 24) |
               ((uint32_t)block[i * 4U + 1U] << 16) |
               ((uint32_t)block[i * 4U + 2U] << 8) |
               ((uint32_t)block[i * 4U + 3U]);
    }
    for (i = 16U; i < 64U; i++)
    {
        uint32_t s0 = sha256_rotr(w[i - 15U], 7U) ^ sha256_rotr(w[i - 15U], 18U) ^ (w[i - 15U] >> 3);
        uint32_t s1 = sha256_rotr(w[i - 2U], 17U) ^ sha256_rotr(w[i - 2U], 19U) ^ (w[i - 2U] >> 10);
        w[i] = w[i - 16U] + s0 + w[i - 7U] + s1;
    }

    a = ctx->state[0];
    b = ctx->state[1];
    c = ctx->state[2];
    d = ctx->state[3];
    e = ctx->state[4];
    f = ctx->state[5];
    g = ctx->state[6];
    h = ctx->state[7];

    for (i = 0; i < 64U; i++)
    {
        uint32_t S1 = sha256_rotr(e, 6U) ^ sha256_rotr(e, 11U) ^ sha256_rotr(e, 25U);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t temp1 = h + S1 + ch + k[i] + w[i];
        uint32_t S0 = sha256_rotr(a, 2U) ^ sha256_rotr(a, 13U) ^ sha256_rotr(a, 22U);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = S0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    ctx->state[0] += a;
    ctx->state[1] += b;
    ctx->state[2] += c;
    ctx->state[3] += d;
    ctx->state[4] += e;
    ctx->state[5] += f;
    ctx->state[6] += g;
    ctx->state[7] += h;
}

static inline void sha256_init(sha256_ctx_t *ctx)
{
    ctx->state[0] = 0x6a09e667U;
    ctx->state[1] = 0xbb67ae85U;
    ctx->state[2] = 0x3c6ef372U;
    ctx->state[3] = 0xa54ff53aU;
    ctx->state[4] = 0x510e527fU;
    ctx->state[5] = 0x9b05688cU;
    ctx->state[6] = 0x1f83d9abU;
    ctx->state[7] = 0x5be0cd19U;
    ctx->bits = 0U;
    ctx->buf_len = 0U;
}

static inline void sha256_update(sha256_ctx_t *ctx, const unsigned char *data, size_t len)
{
    size_t i = 0;

    ctx->bits += (uint64_t)len * 8U;
    if (ctx->buf_len > 0U)
    {
        size_t need = 64U - ctx->buf_len;
        size_t copy = len < need ? len : need;
        for (i = 0; i < copy; i++)
            ctx->buf[ctx->buf_len + i] = data[i];
        ctx->buf_len += (uint32_t)copy;
        if (ctx->buf_len == 64U)
        {
            sha256_compress(ctx, ctx->buf);
            ctx->buf_len = 0U;
        }
        i = copy;
    }

    while (i + 64U <= len)
    {
        sha256_compress(ctx, data + i);
        i += 64U;
    }

    while (i < len)
        ctx->buf[ctx->buf_len++] = data[i++];
}

static inline void sha256_final(sha256_ctx_t *ctx, unsigned char out[32])
{
    uint64_t bits = ctx->bits;
    size_t i;

    ctx->buf[ctx->buf_len++] = 0x80U;
    if (ctx->buf_len > 56U)
    {
        while (ctx->buf_len < 64U)
            ctx->buf[ctx->buf_len++] = 0x00U;
        sha256_compress(ctx, ctx->buf);
        ctx->buf_len = 0U;
    }
    while (ctx->buf_len < 56U)
        ctx->buf[ctx->buf_len++] = 0x00U;

    for (i = 0; i < 8U; i++)
        ctx->buf[56U + i] = (unsigned char)((bits >> (56U - i * 8U)) & 0xffU);
    sha256_compress(ctx, ctx->buf);

    for (i = 0; i < 8U; i++)
    {
        out[i * 4U] = (unsigned char)((ctx->state[i] >> 24) & 0xffU);
        out[i * 4U + 1U] = (unsigned char)((ctx->state[i] >> 16) & 0xffU);
        out[i * 4U + 2U] = (unsigned char)((ctx->state[i] >> 8) & 0xffU);
        out[i * 4U + 3U] = (unsigned char)(ctx->state[i] & 0xffU);
    }
}

#endif /* SHA256_H */

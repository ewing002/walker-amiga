/* RNC ProPack method 1 decoder with Walker's per-file literal encryption.
 * Own implementation (no external code). Used both by the CLI tool and the native port.
 *
 * Encryption: literal bytes are XORed with the low byte of a 16-bit key, and the key
 * is rotated right by one after every non-empty literal run.
 */
#include "rnc.h"
#include <string.h>

static uint16_t crctab[256];
static int crc_ready;

uint16_t rnc_crc(const uint8_t *p, size_t n)
{
    if (!crc_ready) {
        for (int i = 0; i < 256; i++) {
            uint16_t v = (uint16_t)i;
            for (int j = 0; j < 8; j++) v = (v & 1) ? (uint16_t)((v >> 1) ^ 0xA001) : (uint16_t)(v >> 1);
            crctab[i] = v;
        }
        crc_ready = 1;
    }
    uint16_t c = 0;
    while (n--) { c ^= *p++; c = (uint16_t)((c >> 8) ^ crctab[c & 0xFF]); }
    return c;
}

static uint32_t be32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }

typedef struct {
    const uint8_t *p, *end;
    uint32_t buf;
    int cnt;
} bits_t;

static uint32_t lw(const bits_t *b, const uint8_t *p)
{
    uint32_t lo = p < b->end ? p[0] : 0, hi = p + 1 < b->end ? p[1] : 0;
    return lo | (hi << 8);
}
static void adv(bits_t *b, int n)
{
    b->buf >>= n; b->cnt -= n;
    if (b->cnt < 16) { b->p += 2; b->buf |= lw(b, b->p) << b->cnt; b->cnt += 16; }
}
static uint32_t rd(bits_t *b, int n)
{
    uint32_t v = b->buf & ((1u << n) - 1);
    adv(b, n);
    return v;
}
static void fix(bits_t *b)
{
    b->cnt -= 16;
    b->buf &= (1u << b->cnt) - 1;
    b->buf |= lw(b, b->p) << b->cnt;
    b->cnt += 16;
}

typedef struct { uint32_t code; int len, val; } huf_ent;
typedef struct { huf_ent e[32]; int n; } huf_t;

static uint32_t mirror(uint32_t x, int n)
{
    uint32_t r = 0;
    for (int i = 0; i < n; i++) { r = (r << 1) | (x & 1); x >>= 1; }
    return r;
}
static void read_huf(huf_t *h, bits_t *b)
{
    int num = (int)rd(b, 5), len[32], maxl = 1, k = 0;
    h->n = 0;
    if (!num) return;
    for (int i = 0; i < num; i++) { len[i] = (int)rd(b, 4); if (len[i] > maxl) maxl = len[i]; }
    uint32_t code = 0;
    for (int l = 1; l <= maxl; l++) {
        for (int j = 0; j < num; j++)
            if (len[j] == l) { h->e[k].code = mirror(code, l); h->e[k].len = l; h->e[k].val = j; code++; k++; }
        code <<= 1;
    }
    h->n = k;
}
static long huf_rd(const huf_t *h, bits_t *b)
{
    int i;
    for (i = 0; i < h->n; i++)
        if ((b->buf & ((1u << h->e[i].len) - 1)) == h->e[i].code) break;
    if (i == h->n) return -1;
    adv(b, h->e[i].len);
    long v = h->e[i].val;
    if (v >= 2) { int nb = (int)v - 1; v = (1L << nb) | (long)rd(b, nb); }
    return v;
}

int rnc_header(const uint8_t *in, size_t insz, rnc_info *info)
{
    if (insz < 18 || in[0] != 'R' || in[1] != 'N' || in[2] != 'C') return RNC_ERR_HEADER;
    info->method = in[3];
    info->unpacked = be32(in + 4);
    info->packed = be32(in + 8);
    info->crc_unpacked = (uint16_t)((in[12] << 8) | in[13]);
    info->crc_packed = (uint16_t)((in[14] << 8) | in[15]);
    if (info->method != 1) return RNC_ERR_METHOD;
    if (info->packed + 18 > insz) return RNC_ERR_HEADER;
    return 0;
}

int rnc_unpack(const uint8_t *in, size_t insz, uint8_t *out, size_t outsz, uint16_t key)
{
    rnc_info inf;
    int e = rnc_header(in, insz, &inf);
    if (e) return e;
    if (outsz < inf.unpacked) return RNC_ERR_SIZE;
    bits_t b;
    b.p = in + 18; b.end = in + 18 + inf.packed;
    b.buf = lw(&b, b.p); b.cnt = 16;
    adv(&b, 2); /* bit0 = packed, bit1 = encrypted */
    uint8_t *o = out, *oend = out + inf.unpacked;
    huf_t raw, dist, len;
    while (o < oend) {
        read_huf(&raw, &b); read_huf(&dist, &b); read_huf(&len, &b);
        long chunks = (long)rd(&b, 16);
        for (;;) {
            long n = huf_rd(&raw, &b);
            if (n < 0) return RNC_ERR_DATA;
            if (n) {
                if (o + n > oend || b.p + n > b.end) return RNC_ERR_DATA;
                while (n--) *o++ = (uint8_t)(*b.p++ ^ key);
                key = (uint16_t)((key >> 1) | (key << 15));
                fix(&b);
            }
            if (--chunks <= 0) break;
            long d = huf_rd(&dist, &b), l = huf_rd(&len, &b);
            if (d < 0 || l < 0) return RNC_ERR_DATA;
            d += 1; l += 2;
            if (o - out < d || o + l > oend) return RNC_ERR_DATA;
            while (l--) { *o = o[-d]; o++; }
        }
    }
    if (rnc_crc(out, inf.unpacked) != inf.crc_unpacked) return RNC_ERR_CRC;
    return 0;
}

/* The key only touches literal bytes, so CRC(out(k)) is affine in the key bits:
 * 17 decodes + a 65536-step search. Returns number of keys written. */
int rnc_solve(const uint8_t *in, size_t insz, uint8_t *work, size_t worksz, uint16_t *keys, int maxkeys)
{
    rnc_info inf;
    if (rnc_header(in, insz, &inf) || worksz < inf.unpacked) return 0;
    uint16_t c0, d[16];
    rnc_unpack(in, insz, work, worksz, 0); c0 = rnc_crc(work, inf.unpacked);
    for (int i = 0; i < 16; i++) {
        rnc_unpack(in, insz, work, worksz, (uint16_t)(1u << i));
        d[i] = (uint16_t)(rnc_crc(work, inf.unpacked) ^ c0);
    }
    uint16_t want = (uint16_t)(c0 ^ inf.crc_unpacked);
    int found = 0;
    for (uint32_t k = 0; k <= 0xFFFF && found < maxkeys; k++) {
        uint16_t acc = 0;
        for (int i = 0; i < 16; i++) if (k & (1u << i)) acc ^= d[i];
        if (acc == want) keys[found++] = (uint16_t)k;
    }
    return found;
}

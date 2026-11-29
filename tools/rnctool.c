/* rnctool solve <in>                 -> prints key(s)
 * rnctool unp <in> <keyhex> <out>    -> unpack (CRC checked)
 * rnctool auto <in> <out>            -> solve + unpack with first key
 * rnctool scan <in>                  -> list embedded RNC blocks that unpack with any key
 */
#include "../src/rnc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t *load(const char *fn, size_t *sz)
{
    FILE *f = fopen(fn, "rb");
    if (!f) { perror(fn); exit(1); }
    fseek(f, 0, SEEK_END); *sz = (size_t)ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *p = malloc(*sz + 16);
    if (fread(p, 1, *sz, f) != *sz) exit(1);
    fclose(f);
    return p;
}
static void save(const char *fn, const uint8_t *p, size_t n)
{
    FILE *f = fopen(fn, "wb");
    if (!f) { perror(fn); exit(1); }
    fwrite(p, 1, n, f); fclose(f);
}

int main(int argc, char **argv)
{
    if (argc < 3) { fprintf(stderr, "usage: rnctool solve|unp|auto|scan ...\n"); return 1; }
    size_t sz; uint8_t *in = load(argv[2], &sz);
    static uint8_t work[0x400000];
    uint16_t keys[16];
    if (!strcmp(argv[1], "solve")) {
        int n = rnc_solve(in, sz, work, sizeof work, keys, 16);
        for (int i = 0; i < n; i++) printf("%04x\n", keys[i]);
        if (!n) printf("NONE\n");
        return 0;
    }
    if (!strcmp(argv[1], "unp") && argc >= 5) {
        unsigned k; sscanf(argv[3], "%x", &k);
        int e = rnc_unpack(in, sz, work, sizeof work, (uint16_t)k);
        rnc_info inf; rnc_header(in, sz, &inf);
        fprintf(stderr, "%s: err=%d size=%u\n", argv[2], e, inf.unpacked);
        if (e) return 2;
        save(argv[4], work, inf.unpacked);
        return 0;
    }
    if (!strcmp(argv[1], "auto") && argc >= 4) {
        int n = rnc_solve(in, sz, work, sizeof work, keys, 16);
        if (!n) { fprintf(stderr, "%s: no key\n", argv[2]); return 2; }
        int e = rnc_unpack(in, sz, work, sizeof work, keys[0]);
        rnc_info inf; rnc_header(in, sz, &inf);
        printf("%s key=%04x (%d keys) size=%u err=%d\n", argv[2], keys[0], n, inf.unpacked, e);
        if (e) return 2;
        save(argv[3], work, inf.unpacked);
        return 0;
    }
    if (!strcmp(argv[1], "scan")) {
        for (size_t i = 0; i + 18 < sz; i++) {
            if (in[i] != 'R' || in[i + 1] != 'N' || in[i + 2] != 'C' || in[i + 3] != 1) continue;
            rnc_info inf;
            if (rnc_header(in + i, sz - i, &inf)) continue;
            int n = rnc_solve(in + i, sz - i, work, sizeof work, keys, 16);
            int e = n ? rnc_unpack(in + i, sz - i, work, sizeof work, keys[0]) : -9;
            printf("0x%06zx unpacked=%u packed=%u keys=%d key0=%04x err=%d\n", i, inf.unpacked, inf.packed, n, n ? keys[0] : 0, e);
        }
        return 0;
    }
    fprintf(stderr, "bad args\n");
    return 1;
}

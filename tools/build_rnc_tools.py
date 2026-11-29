#!/usr/bin/env python3
"""
Builds two small C tools on top of Lab313's RNC ProPack decompiled source
(https://github.com/lab313ru/rnc_propack_source, tested at commit 499e8128):

  rnc_solve <file.rnc>            -> prints the 16-bit decryption key(s) (hex)
  rnc_unp   <file.rnc> <keyhex> <out.bin>   -> unpacks, prints CRC check to stderr

Why patches are needed:
  * Walker's RNC1 files have the "encrypted" header bit set and use a per-file
    16-bit key. The stock tool refuses to run without -k, and refuses key 0.
  * The stock tool mallocs 0xFFFF for its window/decoded buffers and overflows
    on our larger files -> enlarged to 0x400000.
  * CRC failure is turned into a warning in rnc_unp (the solver needs the raw CRC).

Key recovery trick (rnc_solve):
  The key only XORs literal bytes ((key ^ byte) & 0xFF, then ror.w key by 1 after
  every literal run). The LZ structure does not depend on the key, so the output
  is base_output XOR mask(key), and mask() is linear in the key bits. RNC's CRC-16
  is linear too, so CRC(out(k)) = c0 ^ XOR_{bit i of k} d_i, where d_i is the CRC
  change caused by key bit i. 17 decodes (key 0 and the 16 single-bit keys) then
  a 65536-step lookup gives the key(s) whose CRC matches the header's unpacked CRC.
  Tiny files can have several equivalent keys (all give identical output).
  If several non-equivalent keys match, pick the one whose output has the lowest
  byte entropy / most zero bytes (wrong keys scramble literals).

Usage:  python3 build_rnc_tools.py <path-to-rnc_propack_source>
"""
import os, re, subprocess, sys

src_dir = sys.argv[1] if len(sys.argv) > 1 else 'rnc_src'
main_c = open(os.path.join(src_dir, 'main.c')).read()

# cut off the original main()
cut = main_c.index('int main(int argc, char *argv[])')
lib = main_c[:cut]

# 1) never refuse an encrypted stream, but still consume the flag bit
lib = lib.replace(
    'if (input_bits(v, 1) && !v->enc_key) // key is needed, but not specified as argument',
    'if (input_bits(v, 1) && 0)')
# 2) bigger work buffers
lib = lib.replace('malloc(0xFFFF)', 'malloc(0x400000)')

solve_main = r'''
static uint16 run_key(vars_t *v, vars_t *tmpl, uint16 k) {
    memcpy(v, tmpl, sizeof(vars_t));
    v->enc_key = k;
    do_unpack(v);
    return v->unpacked_crc_real;
}
int main(int argc, char *argv[]) {
    if (argc < 2) { fprintf(stderr, "usage: rnc_solve file.rnc\n"); return 1; }
    FILE *in = fopen(argv[1], "rb"); if (!in) return 1;
    fseek(in, 0, SEEK_END); long sz = ftell(in); fseek(in, 0, SEEK_SET);
    vars_t *v = init_vars();
    v->input = (uint8*)malloc(sz + 16);
    if (fread(v->input, sz, 1, in) != 1) return 1; fclose(in);
    v->output = (uint8*)malloc(MAX_BUF_SIZE); v->temp = (uint8*)malloc(MAX_BUF_SIZE);
    v->puse_mode = 'u'; v->file_size = sz; v->read_start_offset = 0;
    static vars_t tmpl; memcpy(&tmpl, v, sizeof(vars_t));
    uint16 target = (v->input[12] << 8) | v->input[13];
    uint16 c0 = run_key(v, &tmpl, 0), d[16];
    for (int i = 0; i < 16; i++) d[i] = run_key(v, &tmpl, (uint16)(1u << i)) ^ c0;
    uint16 want = c0 ^ target; int found = 0;
    for (unsigned k = 0; k <= 0xFFFF; k++) {
        uint16 acc = 0;
        for (int i = 0; i < 16; i++) if (k & (1u << i)) acc ^= d[i];
        if (acc == want) { printf("%04x\n", k); if (++found > 8) break; }
    }
    if (!found) printf("NONE\n");
    return 0;
}
'''

unp_lib = lib.replace('    if (v->unpacked_crc != v->unpacked_crc_real)\n        return 5;',
                      '    /* crc check reported by caller */')
unp_main = r'''
int main(int argc, char *argv[]) {
    if (argc < 4) { fprintf(stderr, "usage: rnc_unp in.rnc keyhex out.bin\n"); return 1; }
    FILE *in = fopen(argv[1], "rb"); if (!in) return 1;
    fseek(in, 0, SEEK_END); long sz = ftell(in); fseek(in, 0, SEEK_SET);
    vars_t *v = init_vars();
    v->input = (uint8*)malloc(sz + 16);
    if (fread(v->input, sz, 1, in) != 1) return 1; fclose(in);
    v->output = (uint8*)malloc(MAX_BUF_SIZE); v->temp = (uint8*)malloc(MAX_BUF_SIZE);
    v->puse_mode = 'u'; v->file_size = sz; v->read_start_offset = 0;
    unsigned k = 0; sscanf(argv[2], "%x", &k); v->enc_key = (uint16)k;
    int e = do_unpack(v);
    uint16 target = (v->input[12] << 8) | v->input[13];
    fprintf(stderr, "err=%d crc=%04x want=%04x %s out=%zu\n", e, v->unpacked_crc_real, target,
            v->unpacked_crc_real == target ? "OK" : "MISMATCH", v->output_offset);
    FILE *o = fopen(argv[3], "wb"); fwrite(v->output, v->output_offset, 1, o); fclose(o);
    return v->unpacked_crc_real == target ? 0 : 2;
}
'''
for name, body in (('rnc_solve', lib + solve_main), ('rnc_unp', unp_lib + unp_main)):
    c = name + '.c'
    open(c, 'w').write(body)
    subprocess.check_call(['gcc', '-O2', '-w', '-o', name, c])
    print('built', name)

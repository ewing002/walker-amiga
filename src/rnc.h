#ifndef WALKER_RNC_H
#define WALKER_RNC_H
#include <stdint.h>
#include <stddef.h>

enum { RNC_OK = 0, RNC_ERR_HEADER = -1, RNC_ERR_METHOD = -2, RNC_ERR_SIZE = -3, RNC_ERR_DATA = -4, RNC_ERR_CRC = -5 };

typedef struct {
    int method;
    uint32_t unpacked, packed;
    uint16_t crc_unpacked, crc_packed;
} rnc_info;

int rnc_header(const uint8_t *in, size_t insz, rnc_info *info);
int rnc_unpack(const uint8_t *in, size_t insz, uint8_t *out, size_t outsz, uint16_t key);
int rnc_solve(const uint8_t *in, size_t insz, uint8_t *work, size_t worksz, uint16_t *keys, int maxkeys);
uint16_t rnc_crc(const uint8_t *p, size_t n);

#endif

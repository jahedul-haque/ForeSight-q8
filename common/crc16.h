#ifndef COMMON_CRC16_H
#define COMMON_CRC16_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Calculate CRC16-CCITT (Polynomial 0x1021, Initial Value 0xFFFF).
 * @param data Pointer to input byte buffer.
 * @param length Number of bytes to compute CRC over.
 * @return 16-bit computed checksum.
 */
static inline uint16_t crc16_ccitt(const uint8_t *data, size_t length) {
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < length; i++) {
        crc ^= (uint16_t)data[i] << 8;
        for (int bit = 0; bit < 8; bit++) {
            if (crc & 0x8000) {
                crc = (crc << 1) ^ 0x1021;
            } else {
                crc = crc << 1;
            }
        }
    }
    return crc;
}

#ifdef __cplusplus
}
#endif

#endif /* COMMON_CRC16_H */

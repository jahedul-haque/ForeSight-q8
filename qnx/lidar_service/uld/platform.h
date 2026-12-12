#ifndef _PLATFORM_H_
#define _PLATFORM_H_

#include <stdint.h>
#include <string.h>
#include "platform_config.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef DEFAULT_I2C_BUFFER_LEN
#define DEFAULT_I2C_BUFFER_LEN 32
#endif

/**
 * @brief QNX SDP 8.0 Platform Context for ST VL53L5CX ToF Sensor.
 * Uses QNX native /dev/i2cX resource manager via <hw/i2c.h> devctl().
 */
typedef struct {
    uint16_t address;   /* 8-bit I2C address (default 0x52 = 7-bit 0x29 << 1) */
    int      i2c_fd;    /* Open file descriptor to /dev/i2c1 (or -1 if mock) */
} VL53L5CX_Platform;

#ifdef __cplusplus
}
#endif

#endif /* _PLATFORM_H_ */

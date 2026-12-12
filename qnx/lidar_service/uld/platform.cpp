/**
 ******************************************************************************
 * @file    platform.cpp
 * @author  STMicroelectronics
 * @version V1.0.0
 * @date    11 November 2021
 * @brief   Implementation of the platform dependent APIs.
 ******************************************************************************
 * @attention
 *
 * <h2><center>&copy; COPYRIGHT(c) 2021 STMicroelectronics</center></h2>
 *
 * Redistribution and use in source and binary forms, with or without modification,
 * are permitted provided that the following conditions are met:
 *   1. Redistributions of source code must retain the above copyright notice,
 *      this list of conditions and the following disclaimer.
 *   2. Redistributions in binary form must reproduce the above copyright notice,
 *      this list of conditions and the following disclaimer in the documentation
 *      and/or other materials provided with the distribution.
 *   3. Neither the name of STMicroelectronics nor the names of its contributors
 *      may be used to endorse or promote products derived from this software
 *      without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
 * SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
 * CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
 * OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 *
 ******************************************************************************
 */

/* The platform implementation is adapted for QNX devctl-based I2C. */

#include "vl53l5cx_class.h"
#include <stdio.h>
#include <errno.h>
#include <string.h>

#if defined(__QNXNTO__)
#include <devctl.h>
#include <hw/i2c.h>
#include <unistd.h>
#elif defined(_WIN32)
#include <windows.h>
#else
#include <unistd.h>
#endif

uint8_t VL53L5CX::RdByte(
    VL53L5CX_Platform *p_platform,
    uint16_t RegisterAddress,
    uint8_t *p_value)
{
    return RdMulti(p_platform, RegisterAddress, p_value, 1);
}

uint8_t VL53L5CX::WrByte(
    VL53L5CX_Platform *p_platform,
    uint16_t RegisterAddress,
    uint8_t value)
{
    return WrMulti(p_platform, RegisterAddress, &value, 1);
}

uint8_t VL53L5CX::WrMulti(
    VL53L5CX_Platform *p_platform,
    uint16_t RegisterAddress,
    uint8_t *p_values,
    uint32_t size)
{
    if (!p_platform || p_platform->i2c_fd < 0 || !p_values) {
        return 1;
    }

#if defined(__QNXNTO__)
    uint32_t offset = 0;
    uint8_t addr_7bit = (uint8_t)((p_platform->address >> 1) & 0x7F);
    uint8_t msg[sizeof(i2c_send_t) + 2 + DEFAULT_I2C_BUFFER_LEN];

    while (offset < size) {
        uint32_t chunk = size - offset;
        if (chunk > DEFAULT_I2C_BUFFER_LEN) {
            chunk = DEFAULT_I2C_BUFFER_LEN;
        }

        i2c_send_t *hdr = (i2c_send_t *)msg;
        hdr->slave.addr = addr_7bit;
        hdr->slave.fmt  = I2C_ADDRFMT_7BIT;
        hdr->len        = 2U + chunk;
        hdr->stop       = 1U;

        uint16_t reg = (uint16_t)(RegisterAddress + offset);
        uint8_t *payload = msg + sizeof(i2c_send_t);
        payload[0] = (uint8_t)(reg >> 8);
        payload[1] = (uint8_t)(reg & 0xFF);
        memcpy(payload + 2, p_values + offset, chunk);

        int rc = devctl(p_platform->i2c_fd, DCMD_I2C_SEND, msg,
                        sizeof(i2c_send_t) + 2U + chunk, NULL);
        if (rc != EOK) {
            static int s_wr_err = 0;
            if (s_wr_err++ < 5) {
                fprintf(stderr, "[vl53l5cx] DCMD_I2C_SEND reg=0x%04X err=%d (%s)\n",
                        reg, rc, strerror(rc));
            }
            return 1;
        }
        offset += chunk;
    }
    return 0;
#else
    (void)RegisterAddress;
    (void)size;
    return 1;
#endif
}

uint8_t VL53L5CX::RdMulti(
    VL53L5CX_Platform *p_platform,
    uint16_t RegisterAddress,
    uint8_t *p_values,
    uint32_t size)
{
    if (!p_platform || p_platform->i2c_fd < 0 || !p_values) {
        return 1;
    }

#if defined(__QNXNTO__)
    uint32_t offset = 0;
    uint8_t addr_7bit = (uint8_t)((p_platform->address >> 1) & 0x7F);
    uint8_t msg[sizeof(i2c_sendrecv_t) + DEFAULT_I2C_BUFFER_LEN];

    while (offset < size) {
        uint32_t chunk = size - offset;
        if (chunk > DEFAULT_I2C_BUFFER_LEN) {
            chunk = DEFAULT_I2C_BUFFER_LEN;
        }

        i2c_sendrecv_t *hdr = (i2c_sendrecv_t *)msg;
        hdr->slave.addr = addr_7bit;
        hdr->slave.fmt  = I2C_ADDRFMT_7BIT;
        hdr->send_len   = 2U;
        hdr->recv_len   = chunk;
        hdr->stop       = 1U;

        uint16_t reg = (uint16_t)(RegisterAddress + offset);
        uint8_t *data = msg + sizeof(i2c_sendrecv_t);
        data[0] = (uint8_t)(reg >> 8);
        data[1] = (uint8_t)(reg & 0xFF);

        uint32_t data_buf_len = (chunk > 2U) ? chunk : 2U;
        int rc = devctl(p_platform->i2c_fd, DCMD_I2C_SENDRECV, msg,
                        sizeof(i2c_sendrecv_t) + data_buf_len, NULL);
        if (rc != EOK) {
            static int s_rd_err = 0;
            if (s_rd_err++ < 5) {
                fprintf(stderr, "[vl53l5cx] DCMD_I2C_SENDRECV reg=0x%04X err=%d (%s)\n",
                        reg, rc, strerror(rc));
            }
            return 1;
        }

        memcpy(p_values + offset, data, chunk);
        offset += chunk;
    }
    return 0;
#else
    (void)RegisterAddress;
    (void)size;
    return 1;
#endif
}

void VL53L5CX::SwapBuffer(
    uint8_t *buffer,
    uint16_t size)
{
    uint32_t i, tmp;
    for (i = 0; i < size; i += 4) {
        tmp = ((uint32_t)buffer[i] << 24)
            | ((uint32_t)buffer[i + 1] << 16)
            | ((uint32_t)buffer[i + 2] << 8)
            | ((uint32_t)buffer[i + 3]);
        memcpy(&buffer[i], &tmp, 4);
    }
}

uint8_t VL53L5CX::WaitMs(
    VL53L5CX_Platform *p_platform,
    uint32_t TimeMs)
{
    (void)p_platform;
#if defined(_WIN32)
    Sleep(TimeMs);
#else
    usleep(TimeMs * 1000U);
#endif
    return 0;
}

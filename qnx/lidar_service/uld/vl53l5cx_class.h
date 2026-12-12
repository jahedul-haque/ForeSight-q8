/**
 ******************************************************************************
 * @file    vl53l5cx_class.h
 * @author  STMicroelectronics
 * @version V1.0.0
 * @date    11 November 2021
 * @brief   Abstract Class for VL53L5CX sensor.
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

/* The class interface is adapted for the QNX I2C transport. */

#ifndef __VL53L5CX_CLASS_H
#define __VL53L5CX_CLASS_H

#include <stdint.h>
#include <string.h>
#include "platform.h"
#include "vl53l5cx_api.h"

class VL53L5CX {
  public:
    VL53L5CX(int i2c_fd = -1, uint16_t addr_8bit = VL53L5CX_DEFAULT_I2C_ADDRESS) {
      memset((void *)&_dev, 0, sizeof(VL53L5CX_Configuration));
      _dev.platform.address = addr_8bit;
      _dev.platform.i2c_fd  = i2c_fd;
      p_dev = &_dev;
    }

    virtual ~VL53L5CX() {}

    void set_i2c_fd(int fd) {
      _dev.platform.i2c_fd = fd;
    }

    uint8_t vl53l5cx_is_alive(uint8_t *p_is_alive);
    uint8_t vl53l5cx_init();
    uint8_t vl53l5cx_set_i2c_address(uint16_t i2c_address);
    uint8_t vl53l5cx_get_power_mode(uint8_t *p_power_mode);
    uint8_t vl53l5cx_set_power_mode(uint8_t power_mode);
    uint8_t vl53l5cx_start_ranging();
    uint8_t vl53l5cx_stop_ranging();
    uint8_t vl53l5cx_check_data_ready(uint8_t *p_isReady);
    uint8_t vl53l5cx_get_ranging_data(VL53L5CX_ResultsData *p_results);
    uint8_t vl53l5cx_get_resolution(uint8_t *p_resolution);
    uint8_t vl53l5cx_set_resolution(uint8_t resolution);
    uint8_t vl53l5cx_get_ranging_frequency_hz(uint8_t *p_frequency_hz);
    uint8_t vl53l5cx_set_ranging_frequency_hz(uint8_t frequency_hz);
    uint8_t vl53l5cx_get_integration_time_ms(uint32_t *p_integration_time_ms);
    uint8_t vl53l5cx_set_integration_time_ms(uint32_t integration_time_ms);
    uint8_t vl53l5cx_get_sharpener_percent(uint8_t *p_sharpener_percent);
    uint8_t vl53l5cx_set_sharpener_percent(uint8_t sharpener_percent);
    uint8_t vl53l5cx_get_target_order(uint8_t *p_target_order);
    uint8_t vl53l5cx_set_target_order(uint8_t target_order);
    uint8_t vl53l5cx_get_ranging_mode(uint8_t *p_ranging_mode);
    uint8_t vl53l5cx_set_ranging_mode(uint8_t ranging_mode);
    uint8_t vl53l5cx_dci_read_data(uint8_t *data, uint32_t index, uint16_t data_size);
    uint8_t vl53l5cx_dci_write_data(uint8_t *data, uint32_t index, uint16_t data_size);
    uint8_t vl53l5cx_dci_replace_data(uint8_t *data, uint32_t index, uint16_t data_size,
                                      uint8_t *new_data, uint16_t new_data_size, uint16_t new_data_pos);

    void SwapBuffer(uint8_t *buffer, uint16_t size);

    uint8_t get_stream_count(void) {
      return _dev.streamcount;
    }

  protected:
    uint8_t _vl53l5cx_poll_for_answer(uint8_t size, uint8_t pos, uint16_t address,
                                      uint8_t mask, uint8_t expected_value);
    uint8_t _vl53l5cx_send_offset_data(uint8_t resolution);
    uint8_t _vl53l5cx_send_xtalk_data(uint8_t resolution);

    uint8_t RdByte(VL53L5CX_Platform *p_platform, uint16_t RegisterAddress, uint8_t *p_value);
    uint8_t WrByte(VL53L5CX_Platform *p_platform, uint16_t RegisterAddress, uint8_t value);
    uint8_t RdMulti(VL53L5CX_Platform *p_platform, uint16_t RegisterAddress, uint8_t *p_values, uint32_t size);
    uint8_t WrMulti(VL53L5CX_Platform *p_platform, uint16_t RegisterAddress, uint8_t *p_values, uint32_t size);
    uint8_t WaitMs(VL53L5CX_Platform *p_platform, uint32_t TimeMs);

    VL53L5CX_Configuration _dev;
    VL53L5CX_Configuration *p_dev;
};

#endif /* __VL53L5CX_CLASS_H */

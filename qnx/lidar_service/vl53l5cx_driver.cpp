#include "vl53l5cx_driver.h"
#include "uld/vl53l5cx_class.h"
#include "../../common/lidar_protocol.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <math.h>
#include <fcntl.h>

#if defined(__QNXNTO__)
#include <unistd.h>
#include <devctl.h>
#include <hw/i2c.h>
#elif defined(_WIN32)
#include <windows.h>
#else
#include <unistd.h>
#endif

static VL53L5CX *s_sensor = NULL;
static int s_i2c_fd = -1;
static bool s_hw_active = false;
static bool s_sweep_mode = false;
static int32_t s_manual_dist_mm = -1; /* -1 = automatic/safe or sweep */
static uint8_t s_manual_sector = LIDAR_SECTOR_CENTER;
static uint32_t s_sim_tick = 0;

int vl53l5cx_drv_init(const char *i2c_dev, bool force_mock, bool sweep_mode) {
    s_hw_active = false;
    s_sweep_mode = sweep_mode;
    s_manual_dist_mm = -1;

#if defined(__QNXNTO__)
    if (!force_mock && i2c_dev) {
        s_i2c_fd = open(i2c_dev, O_RDWR);
        if (s_i2c_fd >= 0) {
            unsigned bus_speed = 400000;
            if (devctl(s_i2c_fd, DCMD_I2C_SET_BUS_SPEED, &bus_speed, sizeof(bus_speed), NULL) != EOK) {
                bus_speed = 100000;
                devctl(s_i2c_fd, DCMD_I2C_SET_BUS_SPEED, &bus_speed, sizeof(bus_speed), NULL);
            }

            s_sensor = new VL53L5CX(s_i2c_fd, VL53L5CX_DEFAULT_I2C_ADDRESS);
            uint8_t is_alive = 0;
            uint8_t alive_rc = s_sensor->vl53l5cx_is_alive(&is_alive);
            if (alive_rc != VL53L5CX_STATUS_OK || !is_alive) {
                /* Retry once at 100 kHz in case jumper wires / pull-ups cannot handle 400 kHz */
                bus_speed = 100000;
                devctl(s_i2c_fd, DCMD_I2C_SET_BUS_SPEED, &bus_speed, sizeof(bus_speed), NULL);
                alive_rc = s_sensor->vl53l5cx_is_alive(&is_alive);
            }
            if (alive_rc == VL53L5CX_STATUS_OK && is_alive) {
                printf("[lidar_service] VL53L5CX detected on %s (0x29 @ %u Hz). Uploading 84KB firmware...\n",
                       i2c_dev, bus_speed);
                uint8_t init_rc = s_sensor->vl53l5cx_init();
                if (init_rc == VL53L5CX_STATUS_OK) {
                    s_sensor->vl53l5cx_set_resolution(VL53L5CX_RESOLUTION_4X4);
                    s_sensor->vl53l5cx_set_ranging_frequency_hz(15);
                    s_sensor->vl53l5cx_set_target_order(VL53L5CX_TARGET_ORDER_CLOSEST);
                    if (s_sensor->vl53l5cx_start_ranging() == VL53L5CX_STATUS_OK) {
                        s_hw_active = true;
                        printf("[lidar_service] VL53L5CX hardware ranging active (4x4 @ 15 Hz)!\n");
                        return 0;
                    }
                }
                fprintf(stderr, "[lidar_service] VL53L5CX init failed (rc=%u); falling back to bench sim\n", init_rc);
            } else {
                static bool s_logged_not_found = false;
                if (!s_logged_not_found) {
                    fprintf(stderr, "[lidar_service] VL53L5CX not detected on %s (alive_rc=%u, is_alive=%u); probing every 10s (NOT CONN)\n",
                            i2c_dev, alive_rc, is_alive);
                    s_logged_not_found = true;
                }
            }
            delete s_sensor;
            s_sensor = NULL;
            close(s_i2c_fd);
            s_i2c_fd = -1;
        } else {
            static bool s_logged_open_err = false;
            if (!s_logged_open_err) {
                fprintf(stderr, "[lidar_service] Cannot open '%s': %s; probing every 10s (NOT CONN)\n",
                        i2c_dev, strerror(errno));
                s_logged_open_err = true;
            }
        }
    } else {
        printf("[lidar_service] Running in bench simulation mode (--mock, sweep=%s)\n", sweep_mode ? "ON" : "OFF");
    }
#else
    (void)i2c_dev;
    (void)force_mock;
    printf("[lidar_service] Host simulation mode active (sweep=%s)\n", sweep_mode ? "ON" : "OFF");
#endif

    return 0;
}

bool vl53l5cx_drv_read_frame(uint16_t zones_4x4_mm[16],
                             uint16_t *min_dist_mm,
                             uint8_t *closest_zone,
                             uint8_t *sector,
                             bool *hw_active) {
    if (!zones_4x4_mm || !min_dist_mm || !closest_zone || !sector || !hw_active) {
        return false;
    }

    *hw_active = s_hw_active;

    if (s_hw_active && s_sensor) {
        uint8_t ready = 0;
        if (s_sensor->vl53l5cx_check_data_ready(&ready) != VL53L5CX_STATUS_OK || !ready) {
            return false;
        }

        VL53L5CX_ResultsData results;
        if (s_sensor->vl53l5cx_get_ranging_data(&results) != VL53L5CX_STATUS_OK) {
            return false;
        }

        uint16_t best_dist = 4000;
        uint8_t best_zone = 5;

        for (int i = 0; i < 16; i++) {
            uint8_t st = results.target_status[i];
            int16_t d = results.distance_mm[i];
            if ((st == 5 || st == 9) && results.nb_target_detected[i] > 0 && d > 0 && d < 4000) {
                zones_4x4_mm[i] = (uint16_t)d;
                if ((uint16_t)d < best_dist) {
                    best_dist = (uint16_t)d;
                    best_zone = (uint8_t)i;
                }
            } else {
                zones_4x4_mm[i] = 4000;
            }
        }

        *min_dist_mm = best_dist;
        *closest_zone = best_zone;
        uint8_t col = best_zone % 4;
        if (col == 0) *sector = LIDAR_SECTOR_LEFT;
        else if (col == 3) *sector = LIDAR_SECTOR_RIGHT;
        else *sector = LIDAR_SECTOR_CENTER;

        return true;
    }

    /* Bench Simulation Mode (15 Hz synthetic VL53L5CX 4x4 matrix) */
    s_sim_tick++;
    uint16_t base_dist = 1250; /* Safe open-road baseline (> 500 mm) */
    uint8_t sim_sector = LIDAR_SECTOR_CENTER;

    if (s_manual_dist_mm >= 0) {
        base_dist = (uint16_t)s_manual_dist_mm;
        sim_sector = s_manual_sector;
    } else if (s_sweep_mode) {
        /* 12-second smooth wave between 1400 mm and 180 mm */
        float phase = (float)(s_sim_tick % 180) / 180.0f; /* 180 ticks @ 15 Hz = 12s */
        float s = 0.5f + 0.5f * cosf(phase * 6.2831853f);
        base_dist = (uint16_t)(180.0f + s * 1220.0f);
        sim_sector = (uint8_t)((s_sim_tick / 180) % 3);
    }

    uint16_t best_dist = 4000;
    uint8_t best_zone = 5;
    int target_col = (sim_sector == LIDAR_SECTOR_LEFT) ? 0 : ((sim_sector == LIDAR_SECTOR_RIGHT) ? 3 : 1);

    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            int idx = r * 4 + c;
            int col_diff = abs(c - target_col);
            int jitter = (int)((s_sim_tick * 7 + idx * 13) % 9) - 4;
            int d = (int)base_dist + col_diff * 95 + (r == 1 || r == 2 ? 0 : 40) + jitter;
            if (d < 40) d = 40;
            if (d > 4000) d = 4000;
            zones_4x4_mm[idx] = (uint16_t)d;
            if ((uint16_t)d < best_dist) {
                best_dist = (uint16_t)d;
                best_zone = (uint8_t)idx;
            }
        }
    }

    *min_dist_mm = best_dist;
    *closest_zone = best_zone;
    *sector = sim_sector;
    return true;
}

void vl53l5cx_drv_set_sim_distance(int32_t dist_mm, uint8_t sector) {
    s_manual_dist_mm = dist_mm;
    s_manual_sector = sector;
}

void vl53l5cx_drv_set_sweep(bool enable) {
    s_sweep_mode = enable;
}

bool vl53l5cx_drv_is_hw_active(void) {
    return s_hw_active;
}

void vl53l5cx_drv_close(void) {
    if (s_sensor) {
        if (s_hw_active) {
            s_sensor->vl53l5cx_stop_ranging();
        }
        delete s_sensor;
        s_sensor = NULL;
    }
    if (s_i2c_fd >= 0) {
#if defined(__QNXNTO__) || !defined(_WIN32)
        close(s_i2c_fd);
#endif
        s_i2c_fd = -1;
    }
    s_hw_active = false;
}

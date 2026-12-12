#ifndef LIDAR_VL53L5CX_DRIVER_H
#define LIDAR_VL53L5CX_DRIVER_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize VL53L5CX ToF sensor over QNX I2C or activate bench mock fallback.
 * @param i2c_dev    e.g. "/dev/i2c1"
 * @param force_mock If true, skips hardware probe and runs in bench simulation mode
 * @param sweep_mode If true in sim mode, runs periodic proximity sweep
 * @return 0 on success (always succeeds via hardware or bench fallback)
 */
int vl53l5cx_drv_init(const char *i2c_dev, bool force_mock, bool sweep_mode);

/**
 * @brief Acquire one 4x4 multizone ToF frame and find minimum valid distance.
 */
bool vl53l5cx_drv_read_frame(uint16_t zones_4x4_mm[16],
                             uint16_t *min_dist_mm,
                             uint8_t *closest_zone,
                             uint8_t *sector,
                             bool *hw_active);

/**
 * @brief Bench/simulation controls (accessible via /dev/lidar_proximity write)
 */
void vl53l5cx_drv_set_sim_distance(int32_t dist_mm, uint8_t sector);
void vl53l5cx_drv_set_sweep(bool enable);
bool vl53l5cx_drv_is_hw_active(void);
void vl53l5cx_drv_close(void);

#ifdef __cplusplus
}
#endif

#endif /* LIDAR_VL53L5CX_DRIVER_H */

#ifndef FIRMWARE_IMU_H
#define FIRMWARE_IMU_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int16_t accel_x_mg;
    int16_t accel_y_mg;
    int16_t accel_z_mg;
    int16_t gyro_x_dps_x10;
    int16_t gyro_y_dps_x10;
    int16_t gyro_z_dps_x10;
    bool    valid;
} imu_data_t;

int imu_init(void);
void imu_sample_step(void);
bool imu_get_data(imu_data_t *out_data);

#ifdef __cplusplus
}
#endif

#endif /* FIRMWARE_IMU_H */

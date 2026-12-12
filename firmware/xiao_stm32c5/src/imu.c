#include "imu.h"
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(imu, LOG_LEVEL_INF);

#define LSM6DS3_I2C_ADDR        0x6Au
#define LSM6DS3_CTRL1_XL        0x10u   /* Accelerometer control register */
#define LSM6DS3_CTRL2_G         0x11u   /* Gyroscope control register */
#define LSM6DS3_OUTX_L_G        0x22u   /* Gyro output starting address (6 bytes) */
#define LSM6DS3_OUTX_L_XL       0x28u   /* Accel output starting address (6 bytes) */

static const struct device *s_i2c_dev = NULL;
static imu_data_t s_imu_data = {0};
static struct k_mutex s_imu_mutex;

int imu_init(void) {
    k_mutex_init(&s_imu_mutex);

    s_i2c_dev = DEVICE_DT_GET_OR_NULL(DT_NODELABEL(i2c2));
    if (!s_i2c_dev || !device_is_ready(s_i2c_dev)) {
        LOG_WRN("I2C2 bus not ready");
        return -ENODEV;
    }

    /* Configure Accelerometer: 104 Hz ODR, +/- 2g full-scale */
    uint8_t xl_cfg[2] = {LSM6DS3_CTRL1_XL, 0x40u};
    if (i2c_write(s_i2c_dev, xl_cfg, 2, LSM6DS3_I2C_ADDR) != 0) {
        LOG_ERR("Failed to configure LSM6DS3 Accelerometer");
        return -EIO;
    }

    /* Configure Gyroscope: 104 Hz ODR, 250 dps full-scale */
    uint8_t g_cfg[2] = {LSM6DS3_CTRL2_G, 0x40u};
    if (i2c_write(s_i2c_dev, g_cfg, 2, LSM6DS3_I2C_ADDR) != 0) {
        LOG_ERR("Failed to configure LSM6DS3 Gyroscope");
        return -EIO;
    }

    LOG_INF("LSM6DS3TR-C 6-axis IMU initialized on I2C2");
    return 0;
}

void imu_sample_step(void) {
    if (!s_i2c_dev || !device_is_ready(s_i2c_dev)) return;

    uint8_t reg;
    uint8_t raw_xl[6];
    uint8_t raw_g[6];

    reg = LSM6DS3_OUTX_L_XL;
    if (i2c_write_read(s_i2c_dev, LSM6DS3_I2C_ADDR, &reg, 1, raw_xl, 6) != 0) {
        return;
    }

    reg = LSM6DS3_OUTX_L_G;
    if (i2c_write_read(s_i2c_dev, LSM6DS3_I2C_ADDR, &reg, 1, raw_g, 6) != 0) {
        return;
    }

    int16_t raw_ax = (int16_t)((uint16_t)raw_xl[1] << 8u | raw_xl[0]);
    int16_t raw_ay = (int16_t)((uint16_t)raw_xl[3] << 8u | raw_xl[2]);
    int16_t raw_az = (int16_t)((uint16_t)raw_xl[5] << 8u | raw_xl[4]);

    int16_t raw_gx = (int16_t)((uint16_t)raw_g[1] << 8u | raw_g[0]);
    int16_t raw_gy = (int16_t)((uint16_t)raw_g[3] << 8u | raw_g[2]);
    int16_t raw_gz = (int16_t)((uint16_t)raw_g[5] << 8u | raw_g[4]);

    k_mutex_lock(&s_imu_mutex, K_MSEC(2));

    /* Convert to mg: at +/-2g full scale, sensitivity is 0.061 mg/LSB */
    s_imu_data.accel_x_mg = (int16_t)((float)raw_ax * 0.061f);
    s_imu_data.accel_y_mg = (int16_t)((float)raw_ay * 0.061f);
    s_imu_data.accel_z_mg = (int16_t)((float)raw_az * 0.061f);

    /* Convert to 0.1 dps: at 250 dps full scale, sensitivity is 8.75 mdps/LSB = 0.0875 (0.1 dps) */
    s_imu_data.gyro_x_dps_x10 = (int16_t)((float)raw_gx * 0.0875f);
    s_imu_data.gyro_y_dps_x10 = (int16_t)((float)raw_gy * 0.0875f);
    s_imu_data.gyro_z_dps_x10 = (int16_t)((float)raw_gz * 0.0875f);
    s_imu_data.valid = true;

    k_mutex_unlock(&s_imu_mutex);
}

bool imu_get_data(imu_data_t *out_data) {
    if (!out_data) return false;
    k_mutex_lock(&s_imu_mutex, K_MSEC(2));
    *out_data = s_imu_data;
    k_mutex_unlock(&s_imu_mutex);
    return out_data->valid;
}

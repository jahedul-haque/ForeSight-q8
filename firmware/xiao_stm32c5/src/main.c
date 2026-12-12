#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/logging/log.h>

#include "protocol.h"
#include "can_obd.h"
#include "imu.h"
#include "sim.h"

LOG_MODULE_REGISTER(main, LOG_LEVEL_INF);

static const struct device *s_cdc_dev = NULL;
static uint32_t s_packet_counter = 0;

static void on_host_command(host_cmd_type_t cmd) {
    switch (cmd) {
        case CMD_TYPE_SIM_ON:
            LOG_INF("Host Command: Bench Simulator ON");
            sim_set_active(true);
            break;
        case CMD_TYPE_SIM_OFF:
            LOG_INF("Host Command: Bench Simulator OFF (Switching to CAN/IMU HW)");
            sim_set_active(false);
            break;
        case CMD_TYPE_FAULT_MISFIRE:
            LOG_INF("Host Command: Inject FAULT_MISFIRE (P0300)");
            sim_inject_fault(FAULT_MISFIRE);
            break;
        case CMD_TYPE_FAULT_OVERHEAT:
            LOG_INF("Host Command: Inject FAULT_OVERHEAT (P0117 / 108C)");
            sim_inject_fault(FAULT_OVERHEAT);
            break;
        case CMD_TYPE_FAULT_BRAKE:
            LOG_INF("Host Command: Inject FAULT_HARSH_BRAKE (-0.78g)");
            sim_inject_fault(FAULT_HARSH_BRAKE);
            break;
        case CMD_TYPE_FAULT_CLEAR:
            LOG_INF("Host Command: Clear Faults");
            sim_inject_fault(FAULT_NONE);
            break;
        default:
            break;
    }
}

int main(void) {
    LOG_INF("Starting Seeed Studio XIAO STM32C5 Telemetry Bridge...");

    s_cdc_dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));

    /* Wait for USB CDC ACM device ready */
    if (!device_is_ready(s_cdc_dev)) {
        LOG_ERR("CDC ACM device not ready");
        return -1;
    }

    /* Initialize Protocol engine with interrupt-driven ring buffer */
    protocol_init(s_cdc_dev, on_host_command);

    /* Initialize hardware peripherals */
    can_obd_init();
    imu_init();
    sim_init();

    LOG_INF("System ready. Streaming telemetry at 100 Hz...");

    uint64_t next_tick_us = k_ticks_to_us_near64(k_uptime_ticks());
    const uint64_t period_us = 10000; /* 10 ms = 100 Hz */

    while (1) {
        uint64_t now_us = k_ticks_to_us_near64(k_uptime_ticks());
        telemetry_packet_t pkt;

        /* Always sample live onboard IMU */
        imu_sample_step();
        imu_data_t imu;
        bool has_imu = imu_get_data(&imu);

        if (sim_is_active()) {
            sim_step_10ms(now_us, &pkt);
            if (has_imu) {
                /* Hardware tilt overrides synthetic simulation */
                pkt.accel_x_mg = imu.accel_x_mg;
                pkt.accel_y_mg = imu.accel_y_mg;
                pkt.accel_z_mg = imu.accel_z_mg;
                pkt.gyro_x_dps_x10 = imu.gyro_x_dps_x10;
                pkt.gyro_y_dps_x10 = imu.gyro_y_dps_x10;
                pkt.gyro_z_dps_x10 = imu.gyro_z_dps_x10;
                pkt.flags |= TELEM_FLAG_IMU_VALID;
            }
        } else {
            /* Hardware Mode: poll CAN and IMU */
            can_obd_poll_step();

            can_obd_data_t obd;
            can_obd_get_data(&obd);

            memset(&pkt, 0, sizeof(pkt));
            pkt.magic = PROTOCOL_MAGIC;
            pkt.version = PROTOCOL_VERSION;
            pkt.flags = TELEM_FLAG_CAN_ACTIVE;
            if (obd.voltage_valid) pkt.flags |= TELEM_FLAG_VOLTAGE_VALID;
            if (obd.coolant_valid) pkt.flags |= TELEM_FLAG_COOLANT_VALID;
            if (obd.dtc_count > 0) pkt.flags |= TELEM_FLAG_DTC_ACTIVE;
            if (has_imu) pkt.flags |= TELEM_FLAG_IMU_VALID;

            pkt.sequence = ++s_packet_counter;
            pkt.timestamp_us = now_us;
            pkt.rpm = obd.rpm;
            pkt.speed_kph = obd.speed_kph;
            pkt.coolant_temp_c = obd.coolant_temp_c;
            pkt.throttle_pct = obd.throttle_pct;
            pkt.engine_load_pct = obd.engine_load_pct;
            pkt.battery_mv = obd.battery_mv ? obd.battery_mv : 13800;
            pkt.fuel_level_pct = obd.fuel_level_pct;
            pkt.intake_temp_c = obd.intake_temp_c;
            pkt.dtc_count = obd.dtc_count;
            memcpy(pkt.dtc_primary, obd.dtc_primary, sizeof(pkt.dtc_primary));

            pkt.accel_x_mg = imu.accel_x_mg;
            pkt.accel_y_mg = imu.accel_y_mg;
            pkt.accel_z_mg = imu.accel_z_mg;
            pkt.gyro_x_dps_x10 = imu.gyro_x_dps_x10;
            pkt.gyro_y_dps_x10 = imu.gyro_y_dps_x10;
            pkt.gyro_z_dps_x10 = imu.gyro_z_dps_x10;
        }

        /* Non-blocking transmit via interrupt-driven ring buffer */
        protocol_send_packet(&pkt);

        /* Deterministic 100 Hz scheduling */
        next_tick_us += period_us;
        uint64_t current_us = k_ticks_to_us_near64(k_uptime_ticks());
        if (next_tick_us > current_us) {
            k_usleep(next_tick_us - current_us);
        } else {
            /* Overrun catch-up */
            next_tick_us = current_us;
        }
    }

    return 0;
}

#include "can_obd.h"
#include <string.h>
#include <stdio.h>
#include <zephyr/kernel.h>
#include <zephyr/drivers/can.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(can_obd, LOG_LEVEL_INF);

static const struct device *s_can_dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_canbus));
static can_obd_data_t s_obd_data = {0};
static struct k_mutex s_data_mutex;
static uint32_t s_voltage_time_ms;
static uint32_t s_coolant_time_ms;
static uint32_t s_rpm_time_ms;
static uint32_t s_speed_time_ms;
static bool s_rpm_seen;
static bool s_speed_seen;

static const uint8_t s_poll_pids[] = {
    OBD_PID_RPM,
    OBD_PID_SPEED,
    OBD_PID_COOLANT_TEMP,
    OBD_PID_THROTTLE,
    OBD_PID_ENGINE_LOAD,
    OBD_PID_MODULE_VOLT,
    OBD_PID_INTAKE_TEMP,
    OBD_PID_FUEL_LEVEL
};
#define NUM_POLL_PIDS (sizeof(s_poll_pids) / sizeof(s_poll_pids[0]))
static size_t s_pid_idx = 0;

static void parse_dtc_code(uint8_t b1, uint8_t b2, char *out_str) {
    if (b1 == 0 && b2 == 0) {
        out_str[0] = '\0';
        return;
    }
    char type_char;
    switch ((b1 >> 6) & 0x03) {
        case 0: type_char = 'P'; break;
        case 1: type_char = 'C'; break;
        case 2: type_char = 'B'; break;
        default: type_char = 'U'; break;
    }
    snprintf(out_str, 6, "%c%X%02X", type_char, (b1 >> 4) & 0x03, ((b1 & 0x0F) << 8) | b2);
}

static void can_rx_callback(const struct device *dev, struct can_frame *frame, void *user_data) {
    ARG_UNUSED(dev);
    ARG_UNUSED(user_data);

    if (frame->dlc < 3) return;

    k_mutex_lock(&s_data_mutex, K_MSEC(10));

    /* Check ISO 15765-4 / OBD-II response */
    uint8_t mode = frame->data[1];
    if (mode == 0x41) { /* Mode 01 response */
        uint8_t pid = frame->data[2];
        s_obd_data.valid = true;

        switch (pid) {
            case OBD_PID_RPM:
                if (frame->dlc >= 5) {
                    s_obd_data.rpm = ((uint16_t)frame->data[3] * 256 + frame->data[4]) / 4;
                    s_rpm_time_ms = k_uptime_get_32();
                    s_rpm_seen = true;
                }
                break;
            case OBD_PID_SPEED:
                if (frame->dlc >= 4) {
                    s_obd_data.speed_kph = frame->data[3];
                    s_speed_time_ms = k_uptime_get_32();
                    s_speed_seen = true;
                }
                break;
            case OBD_PID_COOLANT_TEMP:
                if (frame->dlc >= 4) {
                    int coolant = (int)frame->data[3] - 40;
                    s_obd_data.coolant_valid = coolant <= INT8_MAX;
                    s_obd_data.coolant_temp_c = s_obd_data.coolant_valid ?
                        (int8_t)coolant : INT8_MAX;
                    s_coolant_time_ms = k_uptime_get_32();
                }
                break;
            case OBD_PID_THROTTLE:
                s_obd_data.throttle_pct = (uint8_t)(((uint32_t)frame->data[3] * 100) / 255);
                break;
            case OBD_PID_ENGINE_LOAD:
                s_obd_data.engine_load_pct = (uint8_t)(((uint32_t)frame->data[3] * 100) / 255);
                break;
            case OBD_PID_MODULE_VOLT:
                if (frame->dlc >= 5) {
                    s_obd_data.battery_mv = (uint16_t)frame->data[3] * 256 + frame->data[4];
                    s_obd_data.voltage_valid = s_obd_data.battery_mv != 0;
                    s_voltage_time_ms = k_uptime_get_32();
                }
                break;
            case OBD_PID_INTAKE_TEMP:
                s_obd_data.intake_temp_c = (int8_t)((int)frame->data[3] - 40);
                break;
            case OBD_PID_FUEL_LEVEL:
                s_obd_data.fuel_level_pct = (uint8_t)(((uint32_t)frame->data[3] * 100) / 255);
                break;
            default:
                break;
        }
    } else if (mode == 0x43) { /* Mode 03 DTC response */
        uint8_t num_dtcs = frame->data[2];
        s_obd_data.dtc_count = num_dtcs;
        if (num_dtcs > 0 && frame->dlc >= 5) {
            parse_dtc_code(frame->data[3], frame->data[4], s_obd_data.dtc_primary);
        } else {
            s_obd_data.dtc_primary[0] = '\0';
        }
    }

    k_mutex_unlock(&s_data_mutex);
}

int can_obd_init(void) {
    k_mutex_init(&s_data_mutex);

    if (!device_is_ready(s_can_dev)) {
        LOG_WRN("CAN device not ready, running in simulated mode");
        return -ENODEV;
    }

    int ret = can_set_mode(s_can_dev, CAN_MODE_NORMAL);
    if (ret != 0) {
        LOG_ERR("Failed to set CAN normal mode: %d", ret);
        return ret;
    }

    ret = can_start(s_can_dev);
    if (ret != 0) {
        LOG_ERR("Failed to start CAN controller: %d", ret);
        return ret;
    }

    /* Set up filter for ECU responses */
    struct can_filter filter = {
        .flags = 0,
        .id = OBD_CAN_RESP_ID,
        .mask = 0x7F8
    };

    ret = can_add_rx_filter(s_can_dev, can_rx_callback, NULL, &filter);
    if (ret < 0) {
        LOG_ERR("Failed to attach CAN RX filter: %d", ret);
        return ret;
    }

    LOG_INF("CAN OBD-II subsystem initialized at 500 kbps");
    return 0;
}

void can_obd_poll_step(void) {
    if (!device_is_ready(s_can_dev)) return;

    struct can_frame req_frame = {
        .flags = 0,
        .id = OBD_CAN_REQ_ID,
        .dlc = 8,
        .data = {0x02, 0x01, s_poll_pids[s_pid_idx], 0x55, 0x55, 0x55, 0x55, 0x55}
    };

    can_send(s_can_dev, &req_frame, K_MSEC(5), NULL, NULL);

    s_pid_idx = (s_pid_idx + 1) % NUM_POLL_PIDS;
}

bool can_obd_get_data(can_obd_data_t *out_data) {
    if (!out_data) return false;
    if (k_mutex_lock(&s_data_mutex, K_MSEC(5)) != 0) {
        *out_data = (can_obd_data_t){0};
        return false;
    }
    *out_data = s_obd_data;
    uint32_t now = k_uptime_get_32();
    out_data->coolant_valid = out_data->coolant_valid && now - s_coolant_time_ms <= 1000U;
    out_data->voltage_valid = out_data->voltage_valid && s_rpm_seen && s_speed_seen &&
        now - s_voltage_time_ms <= 1000U && now - s_rpm_time_ms <= 1000U &&
        now - s_speed_time_ms <= 1000U;
    k_mutex_unlock(&s_data_mutex);
    return out_data->valid;
}

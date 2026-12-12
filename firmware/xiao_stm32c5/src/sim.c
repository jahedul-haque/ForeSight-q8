#include "sim.h"
#include <string.h>
#include <math.h>

static bool s_sim_active = true;
static sim_fault_t s_fault = FAULT_NONE;
static uint32_t s_sim_seq = 0;

/* Physics state */
static float s_speed = 0.0f;
static float s_rpm = 850.0f;
static uint8_t s_gear = 1;
static float s_throttle = 45.0f;
static float s_coolant = 90.0f;
static float s_sim_time = 0.0f;

/* Gear ratios (speed kph per 1000 RPM) */
static const float s_gear_ratio[7] = {
    0.0f,   /* N */
    7.5f,   /* 1st */
    13.2f,  /* 2nd */
    20.0f,  /* 3rd */
    27.5f,  /* 4th */
    35.0f,  /* 5th */
    42.0f   /* 6th */
};

void sim_init(void) {
    s_sim_active = true;
    s_fault = FAULT_NONE;
    s_speed = 0.0f;
    s_rpm = 850.0f;
    s_gear = 1;
    s_throttle = 45.0f;
    s_coolant = 90.0f;
    s_sim_time = 0.0f;
    s_sim_seq = 0;
}

void sim_set_active(bool active) {
    s_sim_active = active;
}

bool sim_is_active(void) {
    return s_sim_active;
}

void sim_inject_fault(sim_fault_t fault) {
    s_fault = fault;
}

void sim_step_10ms(uint64_t timestamp_us, telemetry_packet_t *pkt) {
    if (!pkt) return;
    s_sim_time += 0.01f;
    s_sim_seq++;

    /* Fault-specific overrides & physics */
    int16_t accel_y_mg = 0;
    int16_t accel_x_mg = 0;
    uint8_t dtc_count = 0;
    char dtc_primary[6] = {0};
    uint8_t flags = TELEM_FLAG_SIM_ACTIVE | TELEM_FLAG_IMU_VALID;

    if (s_fault == FAULT_HARSH_BRAKE) {
        /* Emergency brake deceleration */
        s_throttle = 0.0f;
        s_speed -= 2.5f; /* Sharp deceleration */
        if (s_speed < 0.0f) s_speed = 0.0f;
        s_rpm = 900.0f + s_speed * 20.0f;
        accel_y_mg = -780; /* -0.78g harsh deceleration */
        flags |= TELEM_FLAG_BRAKE_ACTIVE;
    } else {
        /* Smooth driving cycle with cruise hysteresis (prevents 100 Hz speed/RPM oscillation) */
        static bool s_cruising = false;
        if (s_speed >= 125.0f) s_cruising = true;
        else if (s_speed <= 105.0f) s_cruising = false;

        if (!s_cruising) {
            s_throttle = 60.0f + 10.0f * sinf(s_sim_time * 0.5f);
            s_rpm += 22.0f;
            if (s_rpm > 5500.0f && s_gear < 6) {
                /* Upshift */
                s_gear++;
                s_rpm = 3100.0f;
            }
            s_speed = (s_rpm / 1000.0f) * s_gear_ratio[s_gear];
            accel_y_mg = 220; /* +0.22g forward acceleration */
        } else {
            /* Stable highway cruise */
            s_throttle = 25.0f;
            s_rpm = 3050.0f + 80.0f * sinf(s_sim_time * 1.2f);
            s_speed = (s_rpm / 1000.0f) * s_gear_ratio[s_gear];
            accel_y_mg = (int16_t)(20.0f * sinf(s_sim_time));
        }

        /* Lateral G-forces from sinusoidal steering/curve simulation */
        accel_x_mg = (int16_t)(250.0f * sinf(s_sim_time * 0.8f) * (s_speed / 100.0f));
    }

    /* Misfire Fault Simulation (P0300) */
    if (s_fault == FAULT_MISFIRE) {
        flags |= TELEM_FLAG_DTC_ACTIVE;
        dtc_count = 1;
        strncpy(dtc_primary, "P0300", sizeof(dtc_primary) - 1);
        /* Add noticeable RPM jitter / engine shudder */
        float shudder = ((s_sim_seq % 5) - 2) * 120.0f;
        s_rpm += shudder;
        if (s_rpm < 650.0f) s_rpm = 650.0f;
    }

    /* Overheat Fault Simulation (P0117) */
    if (s_fault == FAULT_OVERHEAT) {
        flags |= TELEM_FLAG_DTC_ACTIVE;
        dtc_count = 1;
        strncpy(dtc_primary, "P0117", sizeof(dtc_primary) - 1);
        if (s_coolant < 108.0f) {
            s_coolant += 0.04f; /* Gradual heat buildup */
        }
    } else {
        /* Nominal operating temperature regulation */
        if (s_coolant > 90.0f) s_coolant -= 0.02f;
        else if (s_coolant < 88.0f) s_coolant += 0.02f;
    }

    /* Fill packet */
    memset(pkt, 0, sizeof(*pkt));
    pkt->magic = PROTOCOL_MAGIC;
    pkt->version = PROTOCOL_VERSION;
    pkt->flags = flags;
    pkt->sequence = s_sim_seq;
    pkt->timestamp_us = timestamp_us;

    pkt->rpm = (uint16_t)s_rpm;
    pkt->speed_kph = (uint8_t)s_speed;
    pkt->coolant_temp_c = (int8_t)s_coolant;
    pkt->throttle_pct = (uint8_t)s_throttle;
    pkt->engine_load_pct = (uint8_t)(s_throttle * 0.85f);
    pkt->battery_mv = 13850 + (int16_t)(150.0f * sinf(s_sim_time * 0.3f));
    pkt->fuel_level_pct = 72;
    pkt->intake_temp_c = 28;
    pkt->gear = s_gear;
    pkt->dtc_count = dtc_count;
    memcpy(pkt->dtc_primary, dtc_primary, sizeof(pkt->dtc_primary));

    pkt->accel_x_mg = accel_x_mg;
    pkt->accel_y_mg = accel_y_mg;
    pkt->accel_z_mg = 981; /* 1G Earth gravity */
    pkt->gyro_x_dps_x10 = (int16_t)(accel_x_mg / 15);
    pkt->gyro_y_dps_x10 = (int16_t)(accel_y_mg / 20);
    pkt->gyro_z_dps_x10 = (int16_t)(accel_x_mg / 10);
}

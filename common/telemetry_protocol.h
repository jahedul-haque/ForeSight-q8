#ifndef COMMON_TELEMETRY_PROTOCOL_H
#define COMMON_TELEMETRY_PROTOCOL_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PROTOCOL_MAGIC              0xAA55
#define PROTOCOL_VERSION            0x01

/* Telemetry Flag Bits */
#define TELEM_FLAG_SIM_ACTIVE       (1U << 0)
#define TELEM_FLAG_CAN_ACTIVE       (1U << 1)
#define TELEM_FLAG_DTC_ACTIVE       (1U << 2)
#define TELEM_FLAG_IMU_VALID        (1U << 3)
#define TELEM_FLAG_BRAKE_ACTIVE     (1U << 4)
#define TELEM_FLAG_VOLTAGE_VALID    (1U << 5) /* Fresh module voltage, RPM and speed */
#define TELEM_FLAG_COOLANT_VALID    (1U << 6) /* Fresh, representable coolant reading */
#define TELEM_FLAG_SIM_EV_WARNING   (1U << 7) /* Bench fixture only */

/* Fixed packet size: 48 bytes */
#pragma pack(push, 1)
typedef struct {
    /* Header (8 bytes) */
    uint16_t magic;             /* 0xAA55 */
    uint8_t  version;           /* 0x01 */
    uint8_t  flags;             /* TELEM_FLAG_* */
    uint32_t sequence;          /* Monotonically increasing counter */

    /* Timestamp (8 bytes) */
    uint64_t timestamp_us;      /* Microseconds since MCU boot */

    /* OBD-II Telemetry Payload (18 bytes) */
    uint16_t rpm;               /* 0 - 8000 RPM */
    uint8_t  speed_kph;         /* 0 - 255 km/h */
    int8_t   coolant_temp_c;    /* -40 to +215 deg C */
    uint8_t  throttle_pct;      /* 0 - 100 % */
    uint8_t  engine_load_pct;   /* 0 - 100 % */
    uint16_t battery_mv;        /* e.g. 13800 = 13.80V */
    uint8_t  fuel_level_pct;    /* 0 - 100 % */
    int8_t   intake_temp_c;     /* -40 to +215 deg C */
    uint8_t  dtc_count;         /* Number of active DTCs */
    char     dtc_primary[6];    /* Null-terminated, e.g. "P0300" */
    uint8_t  gear;              /* 0=N, 1-6=Forward, 7=R */

    /* 6-Axis IMU Payload (12 bytes) */
    int16_t  accel_x_mg;        /* Lateral acceleration in milli-G (+: Right, -: Left) */
    int16_t  accel_y_mg;        /* Longitudinal acceleration in milli-G (+: Accel, -: Brake) */
    int16_t  accel_z_mg;        /* Vertical acceleration in milli-G (+: Up, -: Down) */
    int16_t  gyro_x_dps_x10;    /* Roll rate in 0.1 deg/s */
    int16_t  gyro_y_dps_x10;    /* Pitch rate in 0.1 deg/s */
    int16_t  gyro_z_dps_x10;    /* Yaw rate in 0.1 deg/s */

    /* Frame Integrity (2 bytes) */
    uint16_t crc16;             /* CRC16-CCITT across entire packet excluding crc16 */
} telemetry_packet_t;
#pragma pack(pop)

#define TELEMETRY_PACKET_SIZE       sizeof(telemetry_packet_t)
#define TELEMETRY_CRC_PAYLOAD_SIZE  (sizeof(telemetry_packet_t) - sizeof(uint16_t))

/* Control Commands sent over USB Serial from Host -> Bridge */
#define CMD_SIM_ON         "SIM:ON\n"
#define CMD_SIM_OFF        "SIM:OFF\n"
#define CMD_FAULT_MISFIRE  "FAULT:MISFIRE\n"
#define CMD_FAULT_OVERHEAT "FAULT:OVERHEAT\n"
#define CMD_FAULT_BRAKE    "FAULT:BRAKE\n"
#define CMD_FAULT_CLEAR    "FAULT:CLEAR\n"

#ifdef __cplusplus
}
#endif

#endif /* COMMON_TELEMETRY_PROTOCOL_H */

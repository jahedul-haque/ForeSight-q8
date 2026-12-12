#ifndef COMMON_LIDAR_PROTOCOL_H
#define COMMON_LIDAR_PROTOCOL_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LIDAR_RESMGR_PATH               "/dev/lidar_proximity"
#define LIDAR_SHM_NAME                  "/lidar_shm"
#define CLUSTER_UI_IPC_NAME             "foresight_cluster_ui"

#define VL53L5CX_I2C_DEFAULT_BUS        "/dev/i2c1"
#define VL53L5CX_I2C_7BIT_ADDR          0x29

#define LIDAR_DEFAULT_THRESHOLD_MM      500     /* 50 cm: Too Close alert threshold */
#define LIDAR_CRITICAL_THRESHOLD_MM     250     /* 25 cm: Critical collision alert */
#define LIDAR_ALERT_EXPIRY_MS           650     /* UI clears alert if no fresh TOO_CLOSE msg arrives */

/* QNX Native Message Type (> _IO_MAX 0x1FF) sent ONLY when distance <= threshold_mm */
#define LIDAR_MSG_TYPE_TOO_CLOSE        0x1001

typedef enum {
    LIDAR_SECTOR_LEFT   = 0,
    LIDAR_SECTOR_CENTER = 1,
    LIDAR_SECTOR_RIGHT  = 2
} lidar_sector_t;

typedef enum {
    LIDAR_SEVERITY_NONE     = 0,
    LIDAR_SEVERITY_WARNING  = 1,
    LIDAR_SEVERITY_CRITICAL = 2
} lidar_severity_t;

/*
 * Event-driven IPC message sent from lidar_service -> cluster_ui
 * ONLY transmitted when measured distance is too close (<= threshold_mm).
 */
typedef struct {
    uint16_t msg_type;              /* LIDAR_MSG_TYPE_TOO_CLOSE */
    uint16_t min_distance_mm;       /* Closest valid zone distance in mm */
    uint16_t threshold_mm;          /* Active threshold in mm */
    uint8_t  closest_zone;          /* 0..15 (4x4 grid index) */
    uint8_t  sector;                /* lidar_sector_t */
    uint8_t  severity;              /* lidar_severity_t */
    uint8_t  hw_active;             /* 1 = Real VL53L5CX I2C, 0 = Bench Sim */
    uint16_t reserved;
    uint32_t alert_seq;             /* Increments ONLY on transmitted alerts */
    uint64_t timestamp_ns;
    uint16_t zone_distances_mm[16]; /* 4x4 spatial matrix snapshot (mm) */
} lidar_alert_msg_t;

/* Diagnostic status exposed by /dev/lidar_proximity resource manager */
typedef struct {
    uint32_t hw_present;
    uint32_t sim_active;
    uint32_t threshold_mm;
    uint32_t min_distance_mm;
    uint32_t frames_polled;
    uint32_t ui_alerts_sent;        /* Remains constant when distance > threshold_mm */
    uint64_t last_poll_ns;
    uint16_t zones_4x4_mm[16];
} lidar_diag_status_t;

/* Lightweight read-only service health snapshot in /lidar_shm */
typedef struct {
    volatile uint32_t seqlock;
    uint32_t service_pid;
    uint32_t hw_present;
    uint32_t min_distance_mm;
    uint32_t frames_polled;
    uint32_t ui_alerts_sent;
    uint32_t restart_count;
    uint64_t last_poll_ns;
} lidar_shm_data_t;

static inline bool lidar_shm_read(const lidar_shm_data_t *shm, lidar_shm_data_t *dest) {
    if (!shm || !dest) return false;
    for (int retry = 0; retry < 10; retry++) {
        uint32_t s1 = shm->seqlock;
        if (s1 & 1U) continue;
        *dest = *shm;
        uint32_t s2 = shm->seqlock;
        if (s1 == s2) return true;
    }
    return false;
}

#ifdef __cplusplus
}
#endif

#endif /* COMMON_LIDAR_PROTOCOL_H */

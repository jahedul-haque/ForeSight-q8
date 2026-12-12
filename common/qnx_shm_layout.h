#ifndef COMMON_QNX_SHM_LAYOUT_H
#define COMMON_QNX_SHM_LAYOUT_H

#include <stdint.h>
#include <stdbool.h>
#include "telemetry_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VEH_SHM_NAME                "/veh_shm"
#define VEH_RESMGR_PATH             "/dev/veh_telemetry"
#define AI_IPC_NAME                 "foresight_ai_copilot"

/* User QNX Message Type (> _IO_MAX 0x1FF) for keyboard-triggered AI invocation */
#define AI_MSG_TYPE_ANALYZE         0x1003
#define AI_MSG_TYPE_STRESS_RESTART  0x1004
#define AI_MSG_TYPE_MAINTENANCE     0x1005

typedef struct {
    uint16_t msg_type;              /* AI_MSG_TYPE_ANALYZE */
    uint16_t fault_override;        /* 0=None, 1=P0300, 2=P0117, 3=Brake */
    uint32_t request_seq;
} ai_analyze_msg_t;

/* QNX Pulse codes for asynchronous event notifications */
#define PULSE_CODE_TELEMETRY_UPDATE 0x10
#define PULSE_CODE_DTC_ALERT        0x11
#define PULSE_CODE_AI_STREAM_CHUNK  0x12
#define PULSE_CODE_AI_STREAM_DONE   0x13
#define PULSE_CODE_AI_HEARTBEAT     0x14

/* AI Diagnostic State */
typedef enum {
    AI_STATUS_IDLE = 0,
    AI_STATUS_ANALYZING,
    AI_STATUS_STREAMING,
    AI_STATUS_STRESS_TESTING,
    AI_STATUS_CRASHED,
    AI_STATUS_RECOVERING
} ai_status_t;

/* Ring buffer size for streaming AI text responses */
#define AI_RESPONSE_BUFFER_MAX      2048

/* Acquisition Jitter & Communication Stats */
typedef struct {
    uint32_t current_jitter_us;
    uint32_t min_jitter_us;
    uint32_t max_jitter_us;
    uint32_t avg_jitter_us;
    uint64_t packets_received;
    uint64_t packets_dropped;
    float    packet_rate_hz;
    uint64_t last_packet_time_ns;
} telem_jitter_stats_t;

/* QNX Adaptive Partitioning Scheduler (APS) CPU stats */
typedef struct {
    float partition_critical_pct;      /* lidar + veh_resmgr + cluster_ui (65% budget) */
    float partition_ai_pct;            /* ai_copilot (15% base budget, low priority) */
    float partition_infotainment_pct;  /* mp3_service (10% base budget, low priority) */
    float partition_system_pct;        /* kernel / system (10% budget) */
    float total_cpu_load_pct;          /* Sum of active CPU */
} qnx_aps_stats_t;

/* Master Shared Memory Layout */
typedef struct {
    /* Seqlock: Writer increments before and after write.
     * Odd = write in progress, Even = stable readable snapshot. */
    volatile uint32_t seqlock;

    /* Vehicle Telemetry Snapshot */
    telemetry_packet_t telemetry;

    /* Acquisition Jitter & Health Metrics */
    telem_jitter_stats_t jitter;

    /* QNX APS Partition CPU Load Metrics */
    qnx_aps_stats_t aps;

    /* AI Co-Pilot State & Streaming Diagnostic Output */
    volatile uint32_t ai_status;             /* ai_status_t */
    volatile uint32_t ai_token_seq;          /* Increments on each new token */
    volatile uint32_t ai_request_seq;        /* Incremented ONLY when user presses [A] key */
    volatile uint32_t injected_fault;        /* 0=None, 1=P0300, 2=P0117, 3=Brake (owned by UI) */
    char              ai_response_text[AI_RESPONSE_BUFFER_MAX];
    uint32_t          ai_response_length;
    uint32_t          ai_crash_count;        /* Incremented on AI thread/HAM restart */
    volatile uint32_t ai_stress_req_seq;     /* Incremented when user presses [S] key */
    volatile uint32_t ai_worker_tid_seq;     /* Increments each AI worker thread respawn */
    volatile uint32_t ai_service_pid;        /* Live PID of ai_copilot */
    volatile uint32_t ecu_service_pid;       /* Live PID of veh_resmgr (ECU telemetry) */
    uint32_t          ecu_restart_count;     /* Incremented if ECU telemetry service restarts */
    uint32_t          ecu_mock_mode;         /* 1 = Bench Sim, 0 = Live ECU serial */
} veh_shm_data_t;

/**
 * @brief Helper to perform a lock-free read of the telemetry snapshot without tearing dest.
 * @param shm Pointer to mapped shared memory.
 * @param dest Destination struct for copied telemetry (only written on consistent read).
 * @return true if successfully read consistent snapshot.
 */
static inline bool veh_shm_read_telemetry(const veh_shm_data_t *shm, telemetry_packet_t *dest) {
    if (!shm || !dest) return false;
    telemetry_packet_t scratch;
    for (int retry = 0; retry < 16; retry++) {
        uint32_t s1 = shm->seqlock;
        if (s1 & 1U) continue; /* Write in progress */
        scratch = shm->telemetry;
        uint32_t s2 = shm->seqlock;
        if (s1 == s2) {
            *dest = scratch;
            return true;
        }
    }
    return false;
}

#ifdef __cplusplus
}
#endif

#endif /* COMMON_QNX_SHM_LAYOUT_H */

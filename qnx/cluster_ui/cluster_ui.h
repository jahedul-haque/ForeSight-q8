#ifndef CLUSTER_UI_H
#define CLUSTER_UI_H

#include <stdint.h>
#include <stdbool.h>
#include <telemetry_protocol.h>
#include <qnx_shm_layout.h>
#include <lidar_protocol.h>
#include <mp3_protocol.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WINDOW_WIDTH  1920
#define WINDOW_HEIGHT 1080

/* QNX 8.0 Cockpit Color Palette (RGBA) */
#define COLOR_BG            0x060A10FF  /* QNX 8.0 Obsidian midnight */
#define COLOR_PANEL_BG      0x0C131FFF  /* QNX Deep Slate surface */
#define COLOR_SUBPANEL_BG   0x080D16FF  /* Inner recessed track */
#define COLOR_BORDER        0x1B2D44FF  /* Cool QNX steel hairline */
#define COLOR_TEXT_PRIMARY  0xF1F5F9FF  /* Crisp automotive white */
#define COLOR_TEXT_MUTED    0x7A8FA6FF  /* Cool slate secondary */
#define COLOR_ACCENT_BLUE   0x0078D4FF  /* QNX Cobalt (High-Prio group) */
#define COLOR_ACCENT_CYAN   0x00D4FFFF  /* QNX 8.0 signature electric cyan */
#define COLOR_ACCENT_TEAL   0x14B8A6FF  /* QNX Teal (Low-Prio group) */
#define COLOR_ACCENT_GREEN  0x10B981FF  /* Healthy / Nominal */
#define COLOR_ACCENT_YELLOW 0xF59E0BFF  /* Warning / CPU Stress */
#define COLOR_ACCENT_RED    0xEF4444FF  /* Critical Alert / Fault */
#define COLOR_ACCENT_PURPLE COLOR_ACCENT_TEAL

typedef enum {
    SVC_IDX_DISTANCE = 0,
    SVC_IDX_ECU      = 1,
    SVC_IDX_CLUSTER  = 2,
    SVC_IDX_AI       = 3,
    SVC_IDX_MP3      = 4,
    SVC_IDX_COUNT    = 5
} svc_slot_t;

typedef struct {
    uint32_t pid;
    float    cpu_pct;     /* Normalized 0.0 - 100.0% across SoC cores */
    float    mem_mb;      /* Resident / private memory in MiB */
    bool     valid;
} service_proc_metrics_t;

typedef struct {
    float fps;
    uint32_t dropped_frames;
    uint64_t frame_count;
    uint64_t last_fps_update_ns;
    uint32_t frames_in_second;
} render_perf_stats_t;

typedef struct {
    veh_shm_data_t *shm;
    const mp3_shm_data_t *mp3_shm;
    const lidar_shm_data_t *lidar_shm;
    telemetry_packet_t current_telem;
    telem_jitter_stats_t current_jitter;
    mp3_shm_data_t current_mp3;
    lidar_shm_data_t current_lidar_shm;
    bool mp3_connected;
    bool lidar_connected;

    /* Stabilized gauge & numeric readout values (prevents 60Hz needle/digit flicker) */
    float smooth_speed_kph;
    float smooth_rpm;
    uint16_t display_speed_kph;
    uint16_t display_rpm;

    /* Event-driven Distance Sensor Proximity Alert State (populated ONLY on TOO_CLOSE IPC msg) */
    bool lidar_alert_active;
    lidar_alert_msg_t last_lidar_alert;
    uint32_t lidar_msgs_received;
    bool lidar_sim_close_active;

    render_perf_stats_t perf;
    service_proc_metrics_t svc_metrics[SVC_IDX_COUNT];
    float total_svc_cpu_pct;
    float total_svc_mem_mb;
    int stress_active;
    int selected_fault;
    uint32_t ai_call_count;
} cluster_state_t;

void cluster_state_init(cluster_state_t *state, veh_shm_data_t *shm);
void cluster_state_update(cluster_state_t *state);

#ifdef __cplusplus
}
#endif

#endif /* CLUSTER_UI_H */

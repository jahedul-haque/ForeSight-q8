#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ai_panel.h"
#include "infotainment_panel.h"
#include "render_gauges.h"
#include "render_hud.h"

int write_cockpit_snapshot(const char *path) {
    veh_shm_data_t vehicle = {
        .ecu_service_pid = 1,
        .ecu_mock_mode = 1,
        .ai_status = AI_STATUS_IDLE,
        .ai_response_text =
            "P0300 / RANDOM OR MULTIPLE-CYLINDER MISFIRE\n\n"
            "Record freeze-frame data and check for companion codes. "
            "Inspect ignition, fuel and intake systems using the vehicle service information."
    };
    cluster_state_t state = {
        .shm = &vehicle,
        .current_telem = {
            .flags = TELEM_FLAG_SIM_ACTIVE | TELEM_FLAG_DTC_ACTIVE |
                     TELEM_FLAG_IMU_VALID | TELEM_FLAG_BRAKE_ACTIVE,
            .rpm = 2180, .speed_kph = 18, .coolant_temp_c = 88, .gear = 2,
            .fuel_level_pct = 68, .battery_mv = 13800,
            .accel_x_mg = 120, .accel_y_mg = -720, .accel_z_mg = 1000,
            .dtc_count = 1, .dtc_primary = "P0300"
        },
        .current_jitter = { .packets_received = 100 },
        .current_mp3 = {
            .state = MP3_STATE_PAUSED, .track_count = 1, .volume_pct = 65,
            .duration_sec = 8, .elapsed_sec = 3, .sample_rate_hz = 44100, .channels = 2,
            .priority = 8,
            .spectrum_bars = {54, 79, 92, 77, 62, 45, 37, 31, 27, 22, 24, 19, 17, 15, 12, 9},
            .track_name = "DEMO TONE"
        },
        .mp3_connected = true,
        .lidar_connected = true,
        .lidar_alert_active = true,
        .lidar_msgs_received = 1,
        .last_lidar_alert = {
            .min_distance_mm = 210, .threshold_mm = 500, .closest_zone = 5,
            .sector = LIDAR_SECTOR_CENTER, .severity = LIDAR_SEVERITY_CRITICAL,
            .zone_distances_mm = {800, 690, 670, 800, 660, 210, 410, 630,
                                  690, 330, 450, 750, 950, 850, 870, 960}
        },
        .smooth_speed_kph = 18,
        .smooth_rpm = 2180,
        .display_speed_kph = 18,
        .display_rpm = 2180
    };
    uint32_t *pixels = malloc((size_t)WINDOW_WIDTH * WINDOW_HEIGHT * sizeof(*pixels));
    if (!pixels) return 1;

    for (size_t i = 0; i < (size_t)WINDOW_WIDTH * WINDOW_HEIGHT; ++i) {
        pixels[i] = COLOR_BG;
    }
    render_gauges_init();
    render_hud_init();
    infotainment_panel_init();
    ai_panel_init();
    render_gauges_draw(&state, pixels, WINDOW_WIDTH, WINDOW_HEIGHT);
    render_hud_draw(&state, pixels, WINDOW_WIDTH, WINDOW_HEIGHT);
    infotainment_panel_draw(&state, pixels, WINDOW_WIDTH, WINDOW_HEIGHT);
    ai_panel_draw(&state, pixels, WINDOW_WIDTH, WINDOW_HEIGHT);
    render_hud_draw_string(pixels, WINDOW_WIDTH, WINDOW_HEIGHT, 1550, 22,
                           "BENCH PREVIEW", COLOR_ACCENT_YELLOW, 2);

    FILE *out = fopen(path, "wb");
    if (!out) {
        perror(path);
        free(pixels);
        return 1;
    }

    int failed = fprintf(out, "P6\n%d %d\n255\n", WINDOW_WIDTH, WINDOW_HEIGHT) < 0;
    unsigned char row[WINDOW_WIDTH * 3];
    for (int y = 0; y < WINDOW_HEIGHT && !failed; ++y) {
        for (int x = 0; x < WINDOW_WIDTH; ++x) {
            uint32_t rgba = pixels[(size_t)y * WINDOW_WIDTH + x];
            row[3 * x] = (unsigned char)(rgba >> 24);
            row[3 * x + 1] = (unsigned char)(rgba >> 16);
            row[3 * x + 2] = (unsigned char)(rgba >> 8);
        }
        failed = fwrite(row, sizeof(row), 1, out) != 1;
    }
    if (fclose(out) != 0) failed = 1;
    free(pixels);
    if (failed) fprintf(stderr, "Could not write snapshot to %s\n", path);
    return failed;
}

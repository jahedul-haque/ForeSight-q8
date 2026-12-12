#include "render_gauges.h"
#include "render_hud.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define M_PI 3.14159265358979323846

static inline void set_pixel(uint32_t *fb, int w, int h, int x, int y, uint32_t color) {
    if (x >= 0 && x < w && y >= 0 && y < h) {
        fb[y * w + x] = color;
    }
}

static void fill_box(uint32_t *fb, int w, int h, int x0, int y0, int bw, int bh, uint32_t col) {
    for (int y = y0; y < y0 + bh; y++) {
        if (y < 0 || y >= h) continue;
        for (int x = x0; x < x0 + bw; x++) {
            if (x >= 0 && x < w) fb[y * w + x] = col;
        }
    }
}

static void draw_line(uint32_t *fb, int w, int h, int x0, int y0, int x1, int y1, uint32_t color) {
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy, e2;
    while (1) {
        set_pixel(fb, w, h, x0, y0, color);
        if (x0 == x1 && y0 == y1) break;
        e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static void draw_circle_arc(uint32_t *fb, int w, int h, int cx, int cy, int radius,
                            float start_angle_rad, float end_angle_rad, uint32_t color) {
    int steps = (int)(radius * 3.5f);
    for (int i = 0; i <= steps; i++) {
        float angle = start_angle_rad + (end_angle_rad - start_angle_rad) * ((float)i / (float)steps);
        int px = cx + (int)(radius * cosf(angle));
        int py = cy + (int)(radius * sinf(angle));
        set_pixel(fb, w, h, px, py, color);
        set_pixel(fb, w, h, px + 1, py, color);
    }
}

static void draw_filled_circle(uint32_t *fb, int w, int h, int cx, int cy, int radius, uint32_t color) {
    for (int dy = -radius; dy <= radius; dy++) {
        int dx_limit = (int)sqrtf((float)(radius * radius - dy * dy));
        for (int dx = -dx_limit; dx <= dx_limit; dx++) {
            set_pixel(fb, w, h, cx + dx, cy + dy, color);
        }
    }
}

static void draw_needle(uint32_t *fb, int w, int h, int cx, int cy, float angle_rad, int length, uint32_t color) {
    int tip_x = cx + (int)(length * cosf(angle_rad));
    int tip_y = cy + (int)(length * sinf(angle_rad));

    float perp_angle = angle_rad + (float)(M_PI / 2.0);
    int b1_x = cx + (int)(6.0f * cosf(perp_angle));
    int b1_y = cy + (int)(6.0f * sinf(perp_angle));
    int b2_x = cx - (int)(6.0f * cosf(perp_angle));
    int b2_y = cy - (int)(6.0f * sinf(perp_angle));

    draw_line(fb, w, h, b1_x, b1_y, tip_x, tip_y, color);
    draw_line(fb, w, h, b2_x, b2_y, tip_x, tip_y, color);
    draw_line(fb, w, h, cx, cy, tip_x, tip_y, color);
    draw_filled_circle(fb, w, h, cx, cy, 10, COLOR_PANEL_BG);
    draw_circle_arc(fb, w, h, cx, cy, 10, 0, 2.0f * (float)M_PI, color);
}

void render_gauges_init(void) {
}

void render_gauges_draw(const cluster_state_t *state, uint32_t *fb, int w, int h) {
    if (!state || !fb) return;

    char buf[96];

    /* Clear only the gauge & alert region (retains surrounding static panels) */
    int zone_w = (w >= 1600) ? 1142 : (w / 2);
    int zone_y0 = 68;
    int zone_y1 = (h >= 736) ? 734 : h;
    if (zone_w > 0 && zone_y1 > zone_y0) {
        for (int x = 0; x < zone_w; x++) {
            fb[zone_y0 * w + x] = COLOR_BG;
        }
        const size_t row_bytes = (size_t)zone_w * sizeof(uint32_t);
        for (int y = zone_y0 + 1; y < zone_y1; y++) {
            memcpy(fb + (size_t)y * w, fb + (size_t)zone_y0 * w, row_bytes);
        }
    }

    /* Top Cluster Strip: High-Priority Distance Sensor Status (Calm unless <= 500mm alert!) */
    if (state->lidar_alert_active) {
        const lidar_alert_msg_t *al = &state->last_lidar_alert;
        uint32_t alert_bg = (al->severity == LIDAR_SEVERITY_CRITICAL) ? 0x5C1216FF : 0x572B08FF;
        uint32_t alert_bd = (al->severity == LIDAR_SEVERITY_CRITICAL) ? COLOR_ACCENT_RED : COLOR_ACCENT_YELLOW;
        int ax = 25, ay = 78, aw = 1100, ah = 96;

        fill_box(fb, w, h, ax, ay, aw, ah, alert_bg);
        fill_box(fb, w, h, ax, ay, aw, 3, alert_bd);
        fill_box(fb, w, h, ax, ay + ah - 3, aw, 3, alert_bd);
        fill_box(fb, w, h, ax, ay, 3, ah, alert_bd);
        fill_box(fb, w, h, ax + aw - 3, ay, 3, ah, alert_bd);

        const char *sec_name = (al->sector == LIDAR_SECTOR_LEFT) ? "LEFT" :
                               (al->sector == LIDAR_SECTOR_RIGHT) ? "RIGHT" : "CENTER";
        snprintf(buf, sizeof(buf), "OBSTACLE CLOSE: %u MM (%s)", al->min_distance_mm, sec_name);
        render_hud_draw_string(fb, w, h, ax + 20, ay + 16, buf, COLOR_TEXT_PRIMARY, 2);

        snprintf(buf, sizeof(buf), "%s | ZONE %u | ALERTS %u",
                 al->hw_active ? "SENSOR" : "SIMULATED", al->closest_zone, state->lidar_msgs_received);
        render_hud_draw_string(fb, w, h, ax + 20, ay + 52, buf, COLOR_ACCENT_YELLOW, 2);

        /* Compact 4x4 Distance Sensor Spatial Grid */
        int gx = ax + aw - 120, gy = ay + 10;
        for (int r = 0; r < 4; r++) {
            for (int c = 0; c < 4; c++) {
                uint16_t d = al->zone_distances_mm[r * 4 + c];
                uint32_t zc = (d > 0 && d <= LIDAR_CRITICAL_THRESHOLD_MM) ? COLOR_ACCENT_RED :
                              (d > 0 && d <= al->threshold_mm) ? COLOR_ACCENT_YELLOW : COLOR_SUBPANEL_BG;
                fill_box(fb, w, h, gx + c * 22, gy + r * 19, 18, 15, zc);
            }
        }
    } else if (state->lidar_connected && !state->current_lidar_shm.hw_present &&
               state->current_lidar_shm.frames_polled > 0) {
        fill_box(fb, w, h, 25, 82, 540, 34, COLOR_PANEL_BG);
        fill_box(fb, w, h, 25, 82, 4, 34, COLOR_ACCENT_YELLOW);
        render_hud_draw_string(fb, w, h, 42, 92, "DISTANCE SENSOR: SIMULATION", COLOR_ACCENT_YELLOW, 2);
    } else if (!state->lidar_connected || !state->current_lidar_shm.hw_present) {
        fill_box(fb, w, h, 25, 82, 540, 34, COLOR_PANEL_BG);
        fill_box(fb, w, h, 25, 82, 4, 34, COLOR_ACCENT_RED);
        render_hud_draw_string(fb, w, h, 42, 92, "DISTANCE SENSOR: NOT CONNECTED", COLOR_ACCENT_RED, 2);
    } else {
        /* Calm minimal status badge when clear */
        fill_box(fb, w, h, 25, 82, 540, 34, COLOR_PANEL_BG);
        fill_box(fb, w, h, 25, 82, 4, 34, COLOR_ACCENT_GREEN);
        snprintf(buf, sizeof(buf), "DISTANCE SENSOR: CLEAR (ALERTS: %u)",
                 state->lidar_msgs_received);
        render_hud_draw_string(fb, w, h, 42, 92, buf, COLOR_ACCENT_GREEN, 2);
    }

    /* Speedometer Dial (Left) */
    int speed_cx = 310, speed_cy = 345, speed_r = 165;
    float start_angle = (float)(M_PI * 0.75);
    float end_angle   = (float)(M_PI * 2.25);
    draw_circle_arc(fb, w, h, speed_cx, speed_cy, speed_r, start_angle, end_angle, COLOR_BORDER);
    draw_circle_arc(fb, w, h, speed_cx, speed_cy, speed_r - 3, start_angle, end_angle, COLOR_ACCENT_BLUE);

    float speed_frac = state->smooth_speed_kph / 220.0f;
    if (speed_frac < 0.0f) speed_frac = 0.0f;
    if (speed_frac > 1.0f) speed_frac = 1.0f;
    float speed_needle_angle = start_angle + speed_frac * (end_angle - start_angle);
    draw_needle(fb, w, h, speed_cx, speed_cy, speed_needle_angle, speed_r - 22, COLOR_ACCENT_CYAN);

    snprintf(buf, sizeof(buf), "%3u", state->display_speed_kph);
    render_hud_draw_string(fb, w, h, speed_cx - 27, speed_cy + 58, buf, COLOR_TEXT_PRIMARY, 3);
    render_hud_draw_string(fb, w, h, speed_cx - 24, speed_cy + 92, "KM/H", COLOR_ACCENT_CYAN, 2);

    /* Center Car Info Pillar (Gear, Fuel, Battery) */
    fill_box(fb, w, h, 500, 252, 140, 178, COLOR_PANEL_BG);
    fill_box(fb, w, h, 500, 252, 140, 2, COLOR_BORDER);
    fill_box(fb, w, h, 500, 428, 140, 2, COLOR_BORDER);
    render_hud_draw_string(fb, w, h, 546, 264, "GEAR", COLOR_TEXT_MUTED, 2);
    if (state->current_telem.gear == 0) {
        snprintf(buf, sizeof(buf), "N ");
    } else if (state->current_telem.gear == 7) {
        snprintf(buf, sizeof(buf), "R ");
    } else {
        snprintf(buf, sizeof(buf), "D%u", state->current_telem.gear);
    }
    render_hud_draw_string(fb, w, h, 550, 290, buf, COLOR_ACCENT_CYAN, 3);
    snprintf(buf, sizeof(buf), "FUEL %u%%", state->current_telem.fuel_level_pct);
    render_hud_draw_string(fb, w, h, 522, 344, buf, COLOR_TEXT_PRIMARY, 2);
    snprintf(buf, sizeof(buf), "%.1f V", (float)state->current_telem.battery_mv / 1000.0f);
    render_hud_draw_string(fb, w, h, 534, 382, buf, COLOR_ACCENT_GREEN, 2);

    bool ecu_has_data = (state->shm && state->shm->ecu_mock_mode != 2U && state->current_jitter.packets_received > 0);
    if (!ecu_has_data) {
        fill_box(fb, w, h, 480, 444, 180, 28, COLOR_PANEL_BG);
        fill_box(fb, w, h, 480, 444, 4, 28, COLOR_ACCENT_RED);
        render_hud_draw_string(fb, w, h, 494, 451, "ECU:NOT CONN", COLOR_ACCENT_RED, 2);
    }

    /* Tachometer Dial (Middle Right) */
    int tacho_cx = 830, tacho_cy = 345, tacho_r = 165;
    draw_circle_arc(fb, w, h, tacho_cx, tacho_cy, tacho_r, start_angle, end_angle, COLOR_BORDER);
    draw_circle_arc(fb, w, h, tacho_cx, tacho_cy, tacho_r - 3, start_angle,
                    start_angle + 0.75f * (end_angle - start_angle), COLOR_ACCENT_CYAN);
    draw_circle_arc(fb, w, h, tacho_cx, tacho_cy, tacho_r - 3,
                    start_angle + 0.75f * (end_angle - start_angle), end_angle, COLOR_ACCENT_RED);

    float rpm_frac = state->smooth_rpm / 8000.0f;
    if (rpm_frac < 0.0f) rpm_frac = 0.0f;
    if (rpm_frac > 1.0f) rpm_frac = 1.0f;
    float tacho_needle_angle = start_angle + rpm_frac * (end_angle - start_angle);
    uint32_t needle_color = (state->display_rpm >= 6000) ? COLOR_ACCENT_RED : COLOR_ACCENT_CYAN;
    draw_needle(fb, w, h, tacho_cx, tacho_cy, tacho_needle_angle, tacho_r - 22, needle_color);

    snprintf(buf, sizeof(buf), "%4u", state->display_rpm);
    render_hud_draw_string(fb, w, h, tacho_cx - 36, tacho_cy + 58, buf, COLOR_TEXT_PRIMARY, 3);
    render_hud_draw_string(fb, w, h, tacho_cx - 18, tacho_cy + 92, "RPM", COLOR_TEXT_MUTED, 2);

    /* ECU G-Force Circle (Compact Bottom Center of Gauges) */
    int g_cx = 570, g_cy = 610, g_r = 68;
    draw_circle_arc(fb, w, h, g_cx, g_cy, g_r, 0, (float)(2.0 * M_PI), COLOR_BORDER);
    draw_circle_arc(fb, w, h, g_cx, g_cy, g_r / 2, 0, (float)(2.0 * M_PI), COLOR_SUBPANEL_BG);
    draw_line(fb, w, h, g_cx - g_r, g_cy, g_cx + g_r, g_cy, COLOR_BORDER);
    draw_line(fb, w, h, g_cx, g_cy - g_r, g_cx, g_cy + g_r, COLOR_BORDER);

    int dot_x = g_cx + (int)((float)state->current_telem.accel_x_mg * ((float)g_r / 1000.0f));
    int dot_y = g_cy - (int)((float)state->current_telem.accel_y_mg * ((float)g_r / 1000.0f));

    float g_total = sqrtf((float)(state->current_telem.accel_x_mg * state->current_telem.accel_x_mg +
                                  state->current_telem.accel_y_mg * state->current_telem.accel_y_mg)) / 1000.0f;
    uint32_t g_color = COLOR_ACCENT_GREEN;
    if (g_total >= 0.7f) g_color = COLOR_ACCENT_RED;
    else if (g_total >= 0.4f) g_color = COLOR_ACCENT_YELLOW;

    bool imu_valid = (state->current_telem.flags & TELEM_FLAG_IMU_VALID) != 0;
    if (imu_valid) draw_filled_circle(fb, w, h, dot_x, dot_y, 6, g_color);
    render_hud_draw_string(fb, w, h, g_cx - 66, g_cy + g_r + 12,
                           imu_valid ? "IMU G-FORCE" : "IMU NO DATA", COLOR_TEXT_MUTED, 2);

    if (imu_valid && state->current_telem.accel_y_mg <= -700) {
        fill_box(fb, w, h, 700, 644, 260, 40, COLOR_ACCENT_YELLOW);
        snprintf(buf, sizeof(buf), "HARD BRAKE %.2F G", state->current_telem.accel_y_mg / 1000.0);
        render_hud_draw_string(fb, w, h, 712, 657, buf, COLOR_BG, 2);
    }

    /* Coolant Temperature Bar */
    int temp_x = 90, temp_y = 550, temp_w = 22, temp_h = 130;
    for (int y = temp_y; y < temp_y + temp_h; y++) {
        set_pixel(fb, w, h, temp_x, y, COLOR_BORDER);
        set_pixel(fb, w, h, temp_x + temp_w, y, COLOR_BORDER);
    }
    float temp_fill = ((float)state->current_telem.coolant_temp_c - 40.0f) / 80.0f;
    if (temp_fill < 0.0f) temp_fill = 0.0f;
    if (temp_fill > 1.0f) temp_fill = 1.0f;
    int fill_h = (int)(temp_fill * temp_h);
    uint32_t temp_col = (state->current_telem.coolant_temp_c > 102) ? COLOR_ACCENT_RED : COLOR_ACCENT_CYAN;
    fill_box(fb, w, h, temp_x + 1, temp_y + temp_h - fill_h, temp_w - 1, fill_h, temp_col);

    snprintf(buf, sizeof(buf), "COOLANT %d C", state->current_telem.coolant_temp_c);
    render_hud_draw_string(fb, w, h, 36, temp_y + temp_h + 12, buf, COLOR_TEXT_MUTED, 2);

    /* Active ECU DTC Telltale Indicator */
    if (state->current_telem.flags & TELEM_FLAG_DTC_ACTIVE) {
        int tell_x = 830, tell_y = 610;
        fill_box(fb, w, h, tell_x - 130, tell_y - 20, 260, 40, COLOR_ACCENT_RED);
        snprintf(buf, sizeof(buf), "ECU FAULT: %.5s",
                 state->current_telem.dtc_primary[0] ? state->current_telem.dtc_primary : "DTC");
        render_hud_draw_string(fb, w, h, tell_x - 102, tell_y - 8, buf, COLOR_TEXT_PRIMARY, 2);
    }
}

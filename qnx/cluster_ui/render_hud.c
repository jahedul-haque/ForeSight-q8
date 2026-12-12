#include "render_hud.h"
#include <stdio.h>
#include <string.h>

/* Minimalist 5x7 ASCII bitmap font (supports SPACE '..' to '_') */
static const uint8_t font5x7[96][5] = {
    [' ' - ' '] = {0x00, 0x00, 0x00, 0x00, 0x00},
    ['!' - ' '] = {0x00, 0x00, 0x5F, 0x00, 0x00},
    ['#' - ' '] = {0x14, 0x7F, 0x14, 0x7F, 0x14},
    ['%' - ' '] = {0x23, 0x13, 0x08, 0x64, 0x62},
    ['&' - ' '] = {0x36, 0x49, 0x55, 0x22, 0x50},
    ['(' - ' '] = {0x00, 0x1C, 0x22, 0x41, 0x00},
    [')' - ' '] = {0x00, 0x41, 0x22, 0x1C, 0x00},
    ['*' - ' '] = {0x14, 0x08, 0x3E, 0x08, 0x14},
    ['+' - ' '] = {0x08, 0x08, 0x3E, 0x08, 0x08},
    [',' - ' '] = {0x00, 0x50, 0x30, 0x00, 0x00},
    ['-' - ' '] = {0x08, 0x08, 0x08, 0x08, 0x08},
    ['.' - ' '] = {0x00, 0x60, 0x60, 0x00, 0x00},
    ['/' - ' '] = {0x20, 0x10, 0x08, 0x04, 0x02},
    ['0' - ' '] = {0x3E, 0x51, 0x49, 0x45, 0x3E},
    ['1' - ' '] = {0x00, 0x42, 0x7F, 0x40, 0x00},
    ['2' - ' '] = {0x42, 0x61, 0x51, 0x49, 0x46},
    ['3' - ' '] = {0x21, 0x41, 0x45, 0x4B, 0x31},
    ['4' - ' '] = {0x18, 0x14, 0x12, 0x7F, 0x10},
    ['5' - ' '] = {0x27, 0x45, 0x45, 0x45, 0x39},
    ['6' - ' '] = {0x3C, 0x4A, 0x49, 0x49, 0x30},
    ['7' - ' '] = {0x01, 0x71, 0x09, 0x05, 0x03},
    ['8' - ' '] = {0x36, 0x49, 0x49, 0x49, 0x36},
    ['9' - ' '] = {0x06, 0x49, 0x49, 0x29, 0x1E},
    [':' - ' '] = {0x00, 0x36, 0x36, 0x00, 0x00},
    ['<' - ' '] = {0x08, 0x14, 0x22, 0x41, 0x00},
    ['=' - ' '] = {0x14, 0x14, 0x14, 0x14, 0x14},
    ['>' - ' '] = {0x00, 0x41, 0x22, 0x14, 0x08},
    ['A' - ' '] = {0x7E, 0x11, 0x11, 0x11, 0x7E},
    ['B' - ' '] = {0x7F, 0x49, 0x49, 0x49, 0x36},
    ['C' - ' '] = {0x3E, 0x41, 0x41, 0x41, 0x22},
    ['D' - ' '] = {0x7F, 0x41, 0x41, 0x22, 0x1C},
    ['E' - ' '] = {0x7F, 0x49, 0x49, 0x49, 0x41},
    ['F' - ' '] = {0x7F, 0x09, 0x09, 0x09, 0x01},
    ['G' - ' '] = {0x3E, 0x41, 0x49, 0x49, 0x7A},
    ['H' - ' '] = {0x7F, 0x08, 0x08, 0x08, 0x7F},
    ['I' - ' '] = {0x00, 0x41, 0x7F, 0x41, 0x00},
    ['J' - ' '] = {0x20, 0x40, 0x41, 0x3F, 0x01},
    ['K' - ' '] = {0x7F, 0x08, 0x14, 0x22, 0x41},
    ['L' - ' '] = {0x7F, 0x40, 0x40, 0x40, 0x40},
    ['M' - ' '] = {0x7F, 0x02, 0x0C, 0x02, 0x7F},
    ['N' - ' '] = {0x7F, 0x04, 0x08, 0x10, 0x7F},
    ['O' - ' '] = {0x3E, 0x41, 0x41, 0x41, 0x3E},
    ['P' - ' '] = {0x7F, 0x09, 0x09, 0x09, 0x06},
    ['Q' - ' '] = {0x3E, 0x41, 0x51, 0x21, 0x5E},
    ['R' - ' '] = {0x7F, 0x09, 0x19, 0x29, 0x46},
    ['S' - ' '] = {0x46, 0x49, 0x49, 0x49, 0x31},
    ['T' - ' '] = {0x01, 0x01, 0x7F, 0x01, 0x01},
    ['U' - ' '] = {0x3F, 0x40, 0x40, 0x40, 0x3F},
    ['V' - ' '] = {0x1F, 0x20, 0x40, 0x20, 0x1F},
    ['W' - ' '] = {0x3F, 0x40, 0x38, 0x40, 0x3F},
    ['X' - ' '] = {0x63, 0x14, 0x08, 0x14, 0x63},
    ['Y' - ' '] = {0x07, 0x08, 0x70, 0x08, 0x07},
    ['Z' - ' '] = {0x61, 0x51, 0x49, 0x45, 0x43},
    ['[' - ' '] = {0x00, 0x7F, 0x41, 0x41, 0x00},
    [']' - ' '] = {0x00, 0x41, 0x41, 0x7F, 0x00},
    ['_' - ' '] = {0x40, 0x40, 0x40, 0x40, 0x40},
    ['|' - ' '] = {0x00, 0x00, 0x7F, 0x00, 0x00}
};

static void draw_char(uint32_t *fb, int w, int h, int x, int y, char c, uint32_t color, int scale) {
    if (c >= 'a' && c <= 'z') c -= 32; /* Uppercase */
    if (c < ' ' || c > '|') c = ' ';

    int idx = c - ' ';
    for (int col = 0; col < 5; col++) {
        uint8_t line = font5x7[idx][col];
        for (int row = 0; row < 7; row++) {
            if (line & (1 << row)) {
                for (int sy = 0; sy < scale; sy++) {
                    for (int sx = 0; sx < scale; sx++) {
                        int px = x + col * scale + sx;
                        int py = y + row * scale + sy;
                        if (px >= 0 && px < w && py >= 0 && py < h) {
                            fb[py * w + px] = color;
                        }
                    }
                }
            }
        }
    }
}

void render_hud_draw_string(uint32_t *fb, int w, int h, int x, int y, const char *str, uint32_t color, int scale) {
    int cur_x = x;
    while (*str) {
        draw_char(fb, w, h, cur_x, y, *str, color, scale);
        cur_x += 6 * scale;
        str++;
    }
}

static inline void draw_string(uint32_t *fb, int w, int h, int x, int y, const char *str, uint32_t color, int scale) {
    render_hud_draw_string(fb, w, h, x, y, str, color, scale);
}

void render_hud_init(void) {
}

static void hud_fill_rect(uint32_t *fb, int w, int h, int x, int y, int rw, int rh, uint32_t col) {
    for (int py = y; py < y + rh; py++) {
        if (py < 0 || py >= h) continue;
        for (int px = x; px < x + rw; px++) {
            if (px >= 0 && px < w) fb[py * w + px] = col;
        }
    }
}

static void hud_draw_border(uint32_t *fb, int w, int h, int x, int y, int rw, int rh, uint32_t col) {
    hud_fill_rect(fb, w, h, x, y, rw, 2, col);
    hud_fill_rect(fb, w, h, x, y + rh - 2, rw, 2, col);
    hud_fill_rect(fb, w, h, x, y, 2, rh, col);
    hud_fill_rect(fb, w, h, x + rw - 2, y, 2, rh, col);
}

static void draw_service_row(uint32_t *fb, int w, int h, int x, int y, int rw,
                             const char *name, const char *prio,
                             const char *status, uint32_t st_col, uint32_t restarts,
                             const service_proc_metrics_t *m) {
    char line[96];
    draw_string(fb, w, h, x + 14, y, name, COLOR_TEXT_PRIMARY, 2);
    draw_string(fb, w, h, x + 162, y, prio, COLOR_TEXT_MUTED, 2);
    draw_string(fb, w, h, x + 260, y, status, st_col, 2);

    snprintf(line, sizeof(line), "RST:%u", restarts);
    draw_string(fb, w, h, x + rw - 102, y, line,
                (restarts > 0) ? COLOR_ACCENT_YELLOW : COLOR_TEXT_MUTED, 2);

    if (m && m->valid) {
        uint32_t cpu_col = (m->cpu_pct >= 50.0f) ? COLOR_ACCENT_RED :
                           (m->cpu_pct >= 20.0f) ? COLOR_ACCENT_YELLOW : COLOR_ACCENT_CYAN;
        snprintf(line, sizeof(line), "CPU:%5.1f%%", m->cpu_pct);
        draw_string(fb, w, h, x + 24, y + 21, line, cpu_col, 2);

        snprintf(line, sizeof(line), "MEM:%5.1f MB", m->mem_mb);
        draw_string(fb, w, h, x + 178, y + 21, line, COLOR_TEXT_PRIMARY, 2);
    } else {
        draw_string(fb, w, h, x + 24, y + 21, "CPU: --.-%   MEM: --.- MB", COLOR_TEXT_MUTED, 2);
    }
}

void render_hud_draw(const cluster_state_t *state, uint32_t *fb, int w, int h) {
    if (!state || !fb) return;

    /* Top QNX 8.0 Status Bar */
    int bar_h = 64;
    hud_fill_rect(fb, w, h, 0, 0, w, bar_h, COLOR_PANEL_BG);
    hud_fill_rect(fb, w, h, 0, bar_h, w, 2, COLOR_ACCENT_BLUE);

    draw_string(fb, w, h, 24, 22, "FORESIGHT Q8", COLOR_ACCENT_CYAN, 2);

    char buf[128];
    uint32_t fps_col = (state->perf.fps >= 25.0f) ? COLOR_ACCENT_GREEN : COLOR_ACCENT_YELLOW;
    snprintf(buf, sizeof(buf), "LOOP: %.1f HZ", state->perf.fps);
    draw_string(fb, w, h, 213, 22, buf, fps_col, 2);

    uint32_t drop_col = (state->perf.dropped_frames == 0) ? COLOR_ACCENT_GREEN : COLOR_ACCENT_RED;
    snprintf(buf, sizeof(buf), "LATE: %u", state->perf.dropped_frames);
    draw_string(fb, w, h, 388, 22, buf, drop_col, 2);

    bool ecu_has_data = (state->current_jitter.packets_received > 0);
    bool ecu_is_sim  = (state->shm && (state->shm->ecu_mock_mode == 1U || (state->current_telem.flags & TELEM_FLAG_SIM_ACTIVE)) && ecu_has_data);
    bool ecu_is_live = (state->shm && state->shm->ecu_mock_mode == 0U && ecu_has_data && !ecu_is_sim);
    uint32_t jitter_col = ecu_is_live
        ? ((state->current_jitter.avg_jitter_us < 1000) ? COLOR_ACCENT_GREEN : COLOR_ACCENT_YELLOW)
        : (ecu_is_sim ? COLOR_ACCENT_YELLOW : COLOR_ACCENT_RED);
    if (ecu_is_live || ecu_is_sim) {
        snprintf(buf, sizeof(buf), "ECU:%s %u US", ecu_is_sim ? "SIM" : "USB", state->current_jitter.current_jitter_us);
    } else {
        snprintf(buf, sizeof(buf), "ECU:NO CONN");
    }
    draw_string(fb, w, h, 550, 22, buf, jitter_col, 2);

    snprintf(buf, sizeof(buf), "CPU:%4.1f%%", state->total_svc_cpu_pct);
    draw_string(fb, w, h, 745, 22, buf,
                (state->total_svc_cpu_pct >= 60.0f) ? COLOR_ACCENT_YELLOW : COLOR_ACCENT_CYAN, 2);

    snprintf(buf, sizeof(buf), "MEM:%5.1f MB", state->total_svc_mem_mb);
    draw_string(fb, w, h, 915, 22, buf, COLOR_TEXT_PRIMARY, 2);

    bool lidar_hw_ok = (state->lidar_connected && state->current_lidar_shm.hw_present != 0);
    bool lidar_sim = state->lidar_connected && !lidar_hw_ok && state->current_lidar_shm.frames_polled > 0;
    uint32_t dist_col = state->lidar_alert_active ? COLOR_ACCENT_RED :
                        (lidar_hw_ok ? COLOR_ACCENT_GREEN : (lidar_sim ? COLOR_ACCENT_YELLOW : COLOR_ACCENT_RED));
    snprintf(buf, sizeof(buf), "DIST:%s",
             state->lidar_alert_active ? "CLOSE" : (lidar_hw_ok ? "CLEAR" : (lidar_sim ? "SIM" : "NO CONN")));
    draw_string(fb, w, h, 1120, 22, buf, dist_col, 2);

    uint32_t total_rst = (state->shm ? (state->shm->ai_crash_count + state->shm->ecu_restart_count) : 0)
                       + (state->mp3_connected ? state->current_mp3.restart_count : 0)
                       + (state->lidar_connected ? state->current_lidar_shm.restart_count : 0);
    snprintf(buf, sizeof(buf), "RST:%u", total_rst);
    draw_string(fb, w, h, 1320, 22, buf, (total_rst > 0) ? COLOR_ACCENT_YELLOW : COLOR_TEXT_MUTED, 2);

    /* Bottom-Left Grouped Services, CPU/Memory & Restart Monitor Card */
    int card_x = 20;
    int card_y = 736;
    int card_w = (w >= 1600) ? 1110 : (w / 2 - 20);
    int card_h = h - card_y - 16;

    hud_fill_rect(fb, w, h, card_x, card_y, card_w, card_h, COLOR_PANEL_BG);
    hud_draw_border(fb, w, h, card_x, card_y, card_w, card_h, COLOR_BORDER);

    draw_string(fb, w, h, card_x + 18, card_y + 12,
                "QNX 8.0 SERVICES (CPU & MEMORY)", COLOR_ACCENT_CYAN, 2);
    snprintf(buf, sizeof(buf), "CPU:%4.1f%%  MEM:%5.1f MB  RST:%u",
             state->total_svc_cpu_pct, state->total_svc_mem_mb, total_rst);
    draw_string(fb, w, h, card_x + card_w - 418, card_y + 12,
                buf, (total_rst > 0) ? COLOR_ACCENT_YELLOW : COLOR_ACCENT_GREEN, 2);

    /* Two side-by-side priority group boxes: HIGH PRIORITY vs LOW PRIORITY */
    int grp_y = card_y + 44;
    int grp_h = card_h - 82;
    int grp_w = (card_w - 48) / 2;
    int hi_x = card_x + 16;
    int lo_x = hi_x + grp_w + 16;

    /* HIGH PRIORITY GROUP */
    hud_fill_rect(fb, w, h, hi_x, grp_y, grp_w, grp_h, COLOR_SUBPANEL_BG);
    hud_draw_border(fb, w, h, hi_x, grp_y, grp_w, grp_h, COLOR_ACCENT_BLUE);
    draw_string(fb, w, h, hi_x + 14, grp_y + 10,
                "HIGH PRIORITY [FIFO]", COLOR_ACCENT_BLUE, 2);
    hud_fill_rect(fb, w, h, hi_x + 10, grp_y + 32, grp_w - 20, 1, COLOR_BORDER);

    const char *dist_st = state->lidar_alert_active ? "ALERT" :
                          (lidar_hw_ok ? "LIVE" : (lidar_sim ? "SIM" : "NOT CONN"));
    uint32_t dist_scol = state->lidar_alert_active ? COLOR_ACCENT_RED :
                         (lidar_hw_ok ? COLOR_ACCENT_GREEN : (lidar_sim ? COLOR_ACCENT_YELLOW : COLOR_ACCENT_RED));
    uint32_t dist_rst = state->lidar_connected ? state->current_lidar_shm.restart_count : 0;

    bool ecu_up = (state->shm && state->shm->ecu_service_pid != 0);
    const char *ecu_st = "NOT CONN";
    uint32_t ecu_scol = COLOR_ACCENT_RED;
    if (ecu_up && (state->shm->ecu_mock_mode == 1U || (state->current_telem.flags & TELEM_FLAG_SIM_ACTIVE)) && ecu_has_data) {
        ecu_st = "SIM";
        ecu_scol = COLOR_ACCENT_YELLOW;
    } else if (ecu_up && ecu_is_live) {
        ecu_st = "LIVE";
        ecu_scol = COLOR_ACCENT_GREEN;
    }
    uint32_t ecu_rst = state->shm ? state->shm->ecu_restart_count : 0;

    draw_service_row(fb, w, h, hi_x, grp_y + 42, grp_w, "DIST SENSOR", "FIFO 55",
                     dist_st, dist_scol, dist_rst, &state->svc_metrics[SVC_IDX_DISTANCE]);
    hud_fill_rect(fb, w, h, hi_x + 12, grp_y + 92, grp_w - 24, 1, COLOR_BORDER);

    draw_service_row(fb, w, h, hi_x, grp_y + 102, grp_w, "ECU TELEM", "FIFO 50",
                     ecu_st, ecu_scol, ecu_rst, &state->svc_metrics[SVC_IDX_ECU]);
    hud_fill_rect(fb, w, h, hi_x + 12, grp_y + 152, grp_w - 24, 1, COLOR_BORDER);

    char cls_fps[16];
    snprintf(cls_fps, sizeof(cls_fps), "%.0f HZ", state->perf.fps);
    draw_service_row(fb, w, h, hi_x, grp_y + 162, grp_w, "CLUSTER UI", "FIFO 40",
                     cls_fps, COLOR_ACCENT_GREEN, 0, &state->svc_metrics[SVC_IDX_CLUSTER]);

    /* LOW PRIORITY GROUP */
    hud_fill_rect(fb, w, h, lo_x, grp_y, grp_w, grp_h, COLOR_SUBPANEL_BG);
    hud_draw_border(fb, w, h, lo_x, grp_y, grp_w, grp_h, COLOR_ACCENT_TEAL);
    draw_string(fb, w, h, lo_x + 14, grp_y + 10,
                "LOW PRIORITY [RR]", COLOR_ACCENT_TEAL, 2);
    hud_fill_rect(fb, w, h, lo_x + 10, grp_y + 32, grp_w - 20, 1, COLOR_BORDER);

    uint32_t ai_st_code = state->shm ? state->shm->ai_status : AI_STATUS_IDLE;
    const char *ai_st_str = "READY";
    uint32_t ai_scol = COLOR_ACCENT_GREEN;
    if (ai_st_code == AI_STATUS_STRESS_TESTING || state->stress_active) {
        ai_st_str = "STRESS";
        ai_scol = COLOR_ACCENT_YELLOW;
    } else if (ai_st_code == AI_STATUS_CRASHED || ai_st_code == AI_STATUS_RECOVERING) {
        ai_st_str = "RESTART";
        ai_scol = COLOR_ACCENT_RED;
    } else if (ai_st_code == AI_STATUS_ANALYZING || ai_st_code == AI_STATUS_STREAMING) {
        ai_st_str = "BUSY";
        ai_scol = COLOR_ACCENT_CYAN;
    }
    uint32_t ai_rst = state->shm ? state->shm->ai_crash_count : 0;

    const char *mp3_st_str = "WAIT";
    uint32_t mp3_scol = COLOR_TEXT_MUTED;
    if (state->mp3_connected) {
        if (state->current_mp3.stress_active == 1) {
            mp3_st_str = "STRESS";
            mp3_scol = COLOR_ACCENT_YELLOW;
        } else if (state->current_mp3.stress_active == 2) {
            mp3_st_str = "RESTART";
            mp3_scol = COLOR_ACCENT_RED;
        } else if (state->current_mp3.state == MP3_STATE_PLAYING) {
            mp3_st_str = "PLAY";
            mp3_scol = COLOR_ACCENT_GREEN;
        } else {
            mp3_st_str = "PAUSED";
            mp3_scol = COLOR_ACCENT_CYAN;
        }
    }
    uint32_t mp3_rst = state->mp3_connected ? state->current_mp3.restart_count : 0;

    draw_service_row(fb, w, h, lo_x, grp_y + 42, grp_w, "DTC GUIDE", "RR 9",
                     ai_st_str, ai_scol, ai_rst, &state->svc_metrics[SVC_IDX_AI]);
    hud_fill_rect(fb, w, h, lo_x + 12, grp_y + 92, grp_w - 24, 1, COLOR_BORDER);

    draw_service_row(fb, w, h, lo_x, grp_y + 102, grp_w, "MP3 AUDIO", "RR 8",
                     mp3_st_str, mp3_scol, mp3_rst, &state->svc_metrics[SVC_IDX_MP3]);
    hud_fill_rect(fb, w, h, lo_x + 12, grp_y + 152, grp_w - 24, 1, COLOR_BORDER);

    snprintf(buf, sizeof(buf), "TOTAL SVC CPU: %4.1f%%   MEM: %5.1f MB",
             state->total_svc_cpu_pct, state->total_svc_mem_mb);
    draw_string(fb, w, h, lo_x + 16, grp_y + 164, buf, COLOR_ACCENT_CYAN, 2);
    draw_string(fb, w, h, lo_x + 16, grp_y + 190,
                "SEPARATE PROCESSES | WORKER WATCHDOGS", COLOR_TEXT_MUTED, 2);

    /* Bottom Single-Line Stress & Control Legend (Clear scale=2) */
    draw_string(fb, w, h, card_x + 18, card_y + card_h - 28,
                "[S] STRESS DIAG   [K] STRESS AUDIO   [D] TEST DIST   [M] SIM FAULT",
                COLOR_ACCENT_YELLOW, 2);
}

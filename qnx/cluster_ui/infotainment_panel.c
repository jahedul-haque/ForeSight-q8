#include "infotainment_panel.h"
#include "render_hud.h"
#include <stdio.h>
#include <string.h>

void infotainment_panel_init(void) {
}

static void fill_rect(uint32_t *fb, int w, int h, int x, int y, int rw, int rh, uint32_t col) {
    for (int py = y; py < y + rh; py++) {
        if (py < 0 || py >= h) continue;
        for (int px = x; px < x + rw; px++) {
            if (px < 0 || px >= w) continue;
            fb[py * w + px] = col;
        }
    }
}

static void draw_rect_border(uint32_t *fb, int w, int h, int x, int y, int rw, int rh, uint32_t col) {
    fill_rect(fb, w, h, x, y, rw, 2, col);
    fill_rect(fb, w, h, x, y + rh - 2, rw, 2, col);
    fill_rect(fb, w, h, x, y, 2, rh, col);
    fill_rect(fb, w, h, x + rw - 2, y, 2, rh, col);
}

void infotainment_panel_draw(const cluster_state_t *state, uint32_t *fb, int w, int h) {
    if (!state || !fb) return;

    int panel_w = (w >= 1600) ? 750 : (w / 2 - 20);
    if (panel_w < 400) panel_w = 400;
    int panel_x = w - panel_w - 20;
    int panel_y = 78;
    int panel_h = 418;

    bool mp3_stress = (state->mp3_connected && state->current_mp3.stress_active != 0);
    uint32_t border_col = mp3_stress ? COLOR_ACCENT_YELLOW : COLOR_ACCENT_TEAL;

    fill_rect(fb, w, h, panel_x, panel_y, panel_w, panel_h, COLOR_PANEL_BG);
    draw_rect_border(fb, w, h, panel_x, panel_y, panel_w, panel_h, border_col);

    /* Header */
    render_hud_draw_string(fb, w, h, panel_x + 20, panel_y + 16,
                           "MEDIA PLAYER", COLOR_ACCENT_TEAL, 2);

    char meta[128];
    if (state->mp3_connected) {
        snprintf(meta, sizeof(meta), "RR %u | VOL %u%% | RST %u | %s",
                 state->current_mp3.priority,
                 state->current_mp3.volume_pct,
                 state->current_mp3.restart_count,
                 state->current_mp3.audio_hw_active ? "SPEAKER" : "SILENT");
    } else {
        snprintf(meta, sizeof(meta), "WAITING FOR AUDIO SERVICE...");
    }
    render_hud_draw_string(fb, w, h, panel_x + 20, panel_y + 40, meta, COLOR_TEXT_MUTED, 2);

    fill_rect(fb, w, h, panel_x, panel_y + 62, panel_w, 2, COLOR_BORDER);

    if (state->mp3_connected) {
        const mp3_shm_data_t *m = &state->current_mp3;
        bool playing = (m->state == MP3_STATE_PLAYING);

        /* Status Badge */
        const char *st_txt = playing ? "[PLAYING]" : "[PAUSED]";
        uint32_t st_col = playing ? COLOR_ACCENT_GREEN : COLOR_ACCENT_YELLOW;
        if (m->stress_active == 1) {
            st_txt = "[CPU STRESS]";
            st_col = COLOR_ACCENT_YELLOW;
        } else if (m->stress_active == 2) {
            st_txt = "[RESTARTING]";
            st_col = COLOR_ACCENT_RED;
        }
        render_hud_draw_string(fb, w, h, panel_x + 20, panel_y + 74, st_txt, st_col, 2);

        char idx_buf[32];
        snprintf(idx_buf, sizeof(idx_buf), "TRACK %u/%u", m->track_index + 1, m->track_count);
        render_hud_draw_string(fb, w, h, panel_x + panel_w - 170, panel_y + 74, idx_buf, COLOR_TEXT_MUTED, 2);

        /* Track Title */
        char title[48];
        snprintf(title, sizeof(title), "%.42s", m->track_name[0] ? m->track_name : "NO TRACK");
        render_hud_draw_string(fb, w, h, panel_x + 20, panel_y + 106, title, COLOR_TEXT_PRIMARY, 2);

        /* Progress Bar */
        int bar_x = panel_x + 20;
        int bar_y = panel_y + 142;
        int bar_w = panel_w - 40;
        int bar_h = 12;
        fill_rect(fb, w, h, bar_x, bar_y, bar_w, bar_h, COLOR_SUBPANEL_BG);
        float frac = (m->duration_sec > 0) ? ((float)m->elapsed_sec / (float)m->duration_sec) : 0.0f;
        if (frac > 1.0f) frac = 1.0f;
        int prog_w = (int)(frac * (float)bar_w);
        fill_rect(fb, w, h, bar_x, bar_y, prog_w, bar_h, COLOR_ACCENT_TEAL);

        char time_buf[64];
        snprintf(time_buf, sizeof(time_buf), "%02u:%02u / %02u:%02u",
                 m->elapsed_sec / 60, m->elapsed_sec % 60,
                 m->duration_sec / 60, m->duration_sec % 60);
        render_hud_draw_string(fb, w, h, bar_x, bar_y + 20, time_buf, COLOR_TEXT_MUTED, 2);

        /* 16-Band Real-Time Audio Spectrum Analyzer */
        int spec_x = panel_x + 20;
        int spec_y = panel_y + 198;
        int spec_w = panel_w - 40;
        int spec_h = 140;
        fill_rect(fb, w, h, spec_x, spec_y, spec_w, spec_h, COLOR_SUBPANEL_BG);
        draw_rect_border(fb, w, h, spec_x, spec_y, spec_w, spec_h, COLOR_BORDER);

        int slot_w = spec_w / 16;
        for (int b = 0; b < 16; b++) {
            uint8_t val = m->spectrum_bars[b];
            int bh = ((int)val * (spec_h - 16)) / 100;
            if (bh < 4) bh = 4;
            int bx = spec_x + b * slot_w + 6;
            int bw = slot_w - 12;
            int by = spec_y + spec_h - 8 - bh;
            uint32_t bcol = (val > 70) ? COLOR_ACCENT_CYAN : COLOR_ACCENT_TEAL;
            fill_rect(fb, w, h, bx, by, bw, bh, bcol);
        }
    } else {
        render_hud_draw_string(fb, w, h, panel_x + 20, panel_y + 120,
                               "START AUDIO SERVICE TO ENABLE MEDIA", COLOR_TEXT_MUTED, 2);
    }

    /* Infotainment Controls Footer */
    int ctrl_y = panel_y + panel_h - 68;
    fill_rect(fb, w, h, panel_x, ctrl_y, panel_w, 2, COLOR_BORDER);
    render_hud_draw_string(fb, w, h, panel_x + 20, ctrl_y + 12,
                           "[P] PLAY/PAUSE   [N] NEXT   [-/+] VOL", COLOR_ACCENT_CYAN, 2);
    render_hud_draw_string(fb, w, h, panel_x + 20, ctrl_y + 40,
                           "[K] TEST AUDIO WATCHDOG", COLOR_ACCENT_YELLOW, 2);
}

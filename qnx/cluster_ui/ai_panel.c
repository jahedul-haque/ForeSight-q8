#include "ai_panel.h"
#include "render_hud.h"
#include <stdio.h>
#include <string.h>

void ai_panel_init(void) {
}

/* Helper to render word-wrapped text using the 5x7 bitmap font */
static void draw_wrapped_text(uint32_t *fb, int w, int h, int x, int y, int max_chars_per_line, const char *text, uint32_t color, int scale, int max_y) {
    if (!text || !*text) return;

    char line_buf[128];
    int line_idx = 0;
    int cur_y = y;
    int line_spacing = 9 * scale;

    const char *p = text;
    while (*p) {
        /* Find next word */
        const char *word_start = p;
        while (*p && *p != ' ' && *p != '\n') p++;
        int word_len = (int)(p - word_start);

        if (line_idx + word_len + (line_idx > 0 ? 1 : 0) > max_chars_per_line) {
            /* Flush current line */
            line_buf[line_idx] = '\0';
            render_hud_draw_string(fb, w, h, x, cur_y, line_buf, color, scale);
            cur_y += line_spacing;
            line_idx = 0;
            if (cur_y > max_y) break;
        }

        if (line_idx > 0) line_buf[line_idx++] = ' ';
        for (int i = 0; i < word_len && line_idx < (int)sizeof(line_buf) - 1; i++) {
            line_buf[line_idx++] = word_start[i];
        }

        if (*p == '\n') {
            line_buf[line_idx] = '\0';
            render_hud_draw_string(fb, w, h, x, cur_y, line_buf, color, scale);
            cur_y += line_spacing;
            line_idx = 0;
            p++;
            if (cur_y > max_y) break;
        } else if (*p == ' ') {
            p++;
        }
    }

    if (line_idx > 0 && cur_y <= max_y) {
        line_buf[line_idx] = '\0';
        render_hud_draw_string(fb, w, h, x, cur_y, line_buf, color, scale);
    }
}

void ai_panel_draw(const cluster_state_t *state, uint32_t *fb, int w, int h) {
    if (!state || !fb) return;

    /* Position cleanly in the bottom-right quadrant below Media Player */
    int panel_w = (w >= 1600) ? 750 : (w / 2 - 20);
    if (panel_w < 400) panel_w = 400;
    int panel_x = w - panel_w - 20;
    int panel_y = 512;
    int panel_h = h - panel_y - 16;

    uint32_t ai_st = state->shm ? state->shm->ai_status : AI_STATUS_IDLE;
    uint32_t ai_rst = state->shm ? state->shm->ai_crash_count : 0;

    /* Background panel fill */
    for (int y = panel_y; y < panel_y + panel_h; y++) {
        for (int x = panel_x; x < panel_x + panel_w; x++) {
            fb[y * w + x] = COLOR_PANEL_BG;
        }
    }

    /* Outer Border (2px crisp QNX style) */
    uint32_t border_col = COLOR_ACCENT_CYAN;
    if ((state->current_telem.flags & TELEM_FLAG_DTC_ACTIVE) || ai_st == AI_STATUS_CRASHED) {
        border_col = COLOR_ACCENT_RED;
    } else if (ai_st == AI_STATUS_STRESS_TESTING || ai_st == AI_STATUS_RECOVERING || state->stress_active) {
        border_col = COLOR_ACCENT_YELLOW;
    }

    for (int y = panel_y; y < panel_y + 2; y++)
        for (int x = panel_x; x < panel_x + panel_w; x++) fb[y * w + x] = border_col;
    for (int y = panel_y + panel_h - 2; y < panel_y + panel_h; y++)
        for (int x = panel_x; x < panel_x + panel_w; x++) fb[y * w + x] = border_col;
    for (int y = panel_y; y < panel_y + panel_h; y++) {
        fb[y * w + panel_x] = border_col;
        fb[y * w + panel_x + 1] = border_col;
        fb[y * w + panel_x + panel_w - 2] = border_col;
        fb[y * w + panel_x + panel_w - 1] = border_col;
    }

    /* Header Banner */
    render_hud_draw_string(fb, w, h, panel_x + 20, panel_y + 16,
                           "VEHICLE DIAGNOSTICS", COLOR_ACCENT_CYAN, 2);
    {
        char sub[96];
        snprintf(sub, sizeof(sub), "RR 9 | RESTARTS: %u | ON-DEMAND DTC GUIDE", ai_rst);
        render_hud_draw_string(fb, w, h, panel_x + 20, panel_y + 42, sub, COLOR_TEXT_MUTED, 2);
    }

    /* Sub-header divider line */
    int div_y = panel_y + 64;
    for (int x = panel_x; x < panel_x + panel_w; x++) {
        fb[div_y * w + x] = COLOR_BORDER;
    }

    /* Real-Time AI Status Tag */
    int status_y = div_y + 12;
    if (ai_st == AI_STATUS_ANALYZING) {
        render_hud_draw_string(fb, w, h, panel_x + 20, status_y, "CHECKING FAULT CODE...", COLOR_ACCENT_CYAN, 2);
    } else if (ai_st == AI_STATUS_STREAMING) {
        render_hud_draw_string(fb, w, h, panel_x + 20, status_y, "WRITING DIAGNOSTIC RESPONSE...", COLOR_ACCENT_CYAN, 2);
    } else if (ai_st == AI_STATUS_CRASHED) {
        render_hud_draw_string(fb, w, h, panel_x + 20, status_y, "STATUS: [CPU WATCHDOG FAULT - KILLING THREAD]", COLOR_ACCENT_RED, 2);
    } else if (ai_st == AI_STATUS_RECOVERING) {
        render_hud_draw_string(fb, w, h, panel_x + 20, status_y, "STATUS: [RESTARTING WORKER THREAD...]", COLOR_ACCENT_YELLOW, 2);
    } else if (ai_st == AI_STATUS_STRESS_TESTING || state->stress_active) {
        render_hud_draw_string(fb, w, h, panel_x + 20, status_y, "STATUS: [CPU STRESS ACTIVE]", COLOR_ACCENT_YELLOW, 2);
    } else if (state->current_telem.flags & TELEM_FLAG_DTC_ACTIVE) {
        char dtc_buf[64];
        snprintf(dtc_buf, sizeof(dtc_buf), "ECU FAULT [%.5s] - PRESS [A] FOR DIAGNOSIS",
                 state->current_telem.dtc_primary[0] ? state->current_telem.dtc_primary : "DTC");
        render_hud_draw_string(fb, w, h, panel_x + 20, status_y, dtc_buf, COLOR_ACCENT_RED, 2);
    } else {
        render_hud_draw_string(fb, w, h, panel_x + 20, status_y, "STATUS: [READY - PRESS [A] FOR ECU CHECK]", COLOR_ACCENT_GREEN, 2);
    }

    /* Divider */
    div_y = status_y + 26;
    for (int x = panel_x; x < panel_x + panel_w; x++) {
        fb[div_y * w + x] = COLOR_BORDER;
    }

    /* Stabilized AI Diagnostic Text (never flashes blank between updates) */
    int text_y = div_y + 14;
    int ctrl_y = panel_y + panel_h - 68;
    int max_chars = (panel_w - 40) / 12;

    static char s_cached_ai_text[AI_RESPONSE_BUFFER_MAX] =
        "Press [A] for a diagnostic description. Press [S] to exercise the diagnostics watchdog.";

    if (state->shm && state->shm->ai_response_text[0] != '\0') {
        if (strcmp(s_cached_ai_text, state->shm->ai_response_text) != 0) {
            strncpy(s_cached_ai_text, state->shm->ai_response_text, sizeof(s_cached_ai_text) - 1);
            s_cached_ai_text[sizeof(s_cached_ai_text) - 1] = '\0';
        }
    }

    draw_wrapped_text(fb, w, h, panel_x + 20, text_y, max_chars, s_cached_ai_text, COLOR_TEXT_PRIMARY, 2, ctrl_y - 20);

    /* Bottom Controls Footer (Simple Car Controls) */
    for (int x = panel_x; x < panel_x + panel_w; x++) {
        fb[ctrl_y * w + x] = COLOR_BORDER;
    }

    render_hud_draw_string(fb, w, h, panel_x + 20, ctrl_y + 12,
                           "[A] EXPLAIN DTC   [M] ECU FAULT   [D] TEST DIST", COLOR_ACCENT_CYAN, 2);
    render_hud_draw_string(fb, w, h, panel_x + 20, ctrl_y + 40,
                           "[Z] MAINTENANCE   [S] DIAGNOSTICS STRESS", COLOR_ACCENT_YELLOW, 2);
}

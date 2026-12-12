#include "spi_display.h"
#include "render_hud.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>

#if defined(__QNXNTO__)
#include <errno.h>
#include <unistd.h>
#include <devctl.h>
#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <hw/io-spi.h>
#elif defined(_WIN32)
#include <windows.h>
#else
#include <unistd.h>
#endif

#define TFT_WIDTH       320
#define TFT_HEIGHT      240
#define SPI_CHUNK_BYTES 4096

/* BCM2711 (Raspberry Pi 4) GPIO physical base in Low Peripheral mode */
#define BCM2711_GPIO_PHYS_BASE  0xFE200000ULL
#define BCM2711_GPIO_MAP_SIZE   0x100U
#define GPIO_GPFSEL0_OFF        0x00U
#define GPIO_GPSET0_OFF         0x1CU
#define GPIO_GPCLR0_OFF         0x28U

static int s_spi_fd = -1;
static volatile bool s_active = false;
static spi_display_cfg_t s_cfg;
static volatile uint32_t *s_gpio_base = NULL;
static uint8_t s_tx_buf[TFT_WIDTH * TFT_HEIGHT * 2];

#if defined(__QNXNTO__)
static pthread_t s_spi_thread;
static pthread_mutex_t s_snap_lock = PTHREAD_MUTEX_INITIALIZER;
static cluster_state_t s_latest_state;
static volatile bool s_snap_dirty = false;

static void *spi_worker_thread(void *arg) {
    (void)arg;
    struct sched_param param;
    param.sched_priority = 35; /* Critical SPI display thread (< HDMI 40, >> AI 9 & MP3 8) */
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &param);

    while (s_active) {
        bool do_draw = false;
        cluster_state_t snap;
        pthread_mutex_lock(&s_snap_lock);
        if (s_snap_dirty) {
            snap = s_latest_state;
            s_snap_dirty = false;
            do_draw = true;
        }
        pthread_mutex_unlock(&s_snap_lock);

        if (do_draw) {
            spi_display_render_cockpit(&snap);
        } else {
            usleep(5000);
        }
    }
    return NULL;
}
#endif

static void msleep_portable(uint32_t ms) {
#if defined(_WIN32)
    Sleep(ms);
#else
    usleep(ms * 1000U);
#endif
}

static void gpio_set_output(int pin) {
    if (!s_gpio_base || pin < 0 || pin > 31) return;
    uint32_t reg_idx = (uint32_t)pin / 10U;
    uint32_t shift   = ((uint32_t)pin % 10U) * 3U;
    uint32_t val     = s_gpio_base[reg_idx];
    val &= ~(7U << shift);
    val |=  (1U << shift); /* 001 = Output */
    s_gpio_base[reg_idx] = val;
}

static void gpio_write(int pin, int level) {
    if (!s_gpio_base || pin < 0 || pin > 31) return;
    if (level) {
        s_gpio_base[GPIO_GPSET0_OFF / 4U] = (1U << (uint32_t)pin);
    } else {
        s_gpio_base[GPIO_GPCLR0_OFF / 4U] = (1U << (uint32_t)pin);
    }
}

static void spi_write_bytes(const uint8_t *data, size_t len) {
#if defined(__QNXNTO__)
    if (s_spi_fd < 0 || !data || len == 0) return;
    size_t offset = 0;
    while (offset < len) {
        size_t chunk = len - offset;
        if (chunk > SPI_CHUNK_BYTES) chunk = SPI_CHUNK_BYTES;
        ssize_t w = write(s_spi_fd, data + offset, chunk);
        if (w <= 0) break;
        offset += (size_t)w;
    }
#else
    (void)data;
    (void)len;
#endif
}

static void tft_write_cmd(uint8_t cmd) {
    gpio_write(s_cfg.dc_gpio, 0);
    spi_write_bytes(&cmd, 1);
}

static void tft_write_data(const uint8_t *data, size_t len) {
    gpio_write(s_cfg.dc_gpio, 1);
    spi_write_bytes(data, len);
}

static void tft_write_cmd_data(uint8_t cmd, const uint8_t *data, size_t len) {
    tft_write_cmd(cmd);
    if (data && len > 0) {
        tft_write_data(data, len);
    }
}

static void ili9341_init_sequence(void) {
    /* Hardware reset pulse if RST pin is wired */
    if (s_cfg.rst_gpio >= 0) {
        gpio_write(s_cfg.rst_gpio, 1);
        msleep_portable(10);
        gpio_write(s_cfg.rst_gpio, 0);
        msleep_portable(20);
        gpio_write(s_cfg.rst_gpio, 1);
        msleep_portable(120);
    }

    /* Turn on backlight pin if configured (PiTFT GPIO 18) */
    if (s_cfg.bl_gpio >= 0) {
        gpio_write(s_cfg.bl_gpio, 1);
    }

    tft_write_cmd(0x01); /* Software Reset */
    msleep_portable(120);

    const uint8_t pwr_a[] = {0x39, 0x2C, 0x00, 0x34, 0x02};
    tft_write_cmd_data(0xCB, pwr_a, sizeof(pwr_a));

    const uint8_t pwr_b[] = {0x00, 0xC1, 0x30};
    tft_write_cmd_data(0xCF, pwr_b, sizeof(pwr_b));

    const uint8_t drv_a[] = {0x85, 0x00, 0x78};
    tft_write_cmd_data(0xE8, drv_a, sizeof(drv_a));

    const uint8_t drv_b[] = {0x00, 0x00};
    tft_write_cmd_data(0xEA, drv_b, sizeof(drv_b));

    const uint8_t pwr_seq[] = {0x64, 0x03, 0x12, 0x81};
    tft_write_cmd_data(0xED, pwr_seq, sizeof(pwr_seq));

    const uint8_t pump[] = {0x20};
    tft_write_cmd_data(0xF7, pump, sizeof(pump));

    const uint8_t pwr1[] = {0x23};
    tft_write_cmd_data(0xC0, pwr1, sizeof(pwr1));

    const uint8_t pwr2[] = {0x10};
    tft_write_cmd_data(0xC1, pwr2, sizeof(pwr2));

    const uint8_t vcom1[] = {0x3E, 0x28};
    tft_write_cmd_data(0xC5, vcom1, sizeof(vcom1));

    const uint8_t vcom2[] = {0x86};
    tft_write_cmd_data(0xC7, vcom2, sizeof(vcom2));

    /* Landscape 320x240 BGR: MV=1 (0x20) + BGR (0x08) = 0x28, or 180-deg flip = 0xE8 */
    uint8_t madctl = s_cfg.rotate_180 ? 0xE8 : 0x28;
    tft_write_cmd_data(0x36, &madctl, 1);

    const uint8_t pixfmt[] = {0x55}; /* 16-bit RGB565 */
    tft_write_cmd_data(0x3A, pixfmt, sizeof(pixfmt));

    const uint8_t frmctr[] = {0x00, 0x18};
    tft_write_cmd_data(0xB1, frmctr, sizeof(frmctr));

    const uint8_t dispfn[] = {0x08, 0x82, 0x27};
    tft_write_cmd_data(0xB6, dispfn, sizeof(dispfn));

    tft_write_cmd(0x11); /* Sleep Out */
    msleep_portable(120);

    tft_write_cmd(0x29); /* Display ON */
    msleep_portable(20);
}

int spi_display_init(const spi_display_cfg_t *cfg) {
    if (!cfg || !cfg->spi_dev) return -1;
    s_cfg = *cfg;
    if (s_cfg.clock_hz == 0) s_cfg.clock_hz = 32000000U;
    s_active = false;

#if defined(__QNXNTO__)
    ThreadCtl(_NTO_TCTL_IO, 0);

    void *gptr = mmap_device_memory(NULL, BCM2711_GPIO_MAP_SIZE,
                                    PROT_READ | PROT_WRITE | PROT_NOCACHE,
                                    0, BCM2711_GPIO_PHYS_BASE);
    if (gptr == MAP_FAILED) {
        perror("[spi_display] mmap_device_memory(BCM2711 GPIO) failed (run with sudo)");
        return -1;
    }
    s_gpio_base = (volatile uint32_t *)gptr;

    gpio_set_output(s_cfg.dc_gpio);
    gpio_set_output(s_cfg.rst_gpio);
    gpio_set_output(s_cfg.bl_gpio);

    s_spi_fd = open(s_cfg.spi_dev, O_RDWR);
    if (s_spi_fd < 0) {
        fprintf(stderr, "[spi_display] Failed to open %s: %s (start spi-bcm2711 first)\n",
                s_cfg.spi_dev, strerror(errno));
        munmap_device_memory((void *)s_gpio_base, BCM2711_GPIO_MAP_SIZE);
        s_gpio_base = NULL;
        return -1;
    }

    spi_cfg_t scfg;
    scfg.mode = SPI_MODE_WORD_WIDTH_8 | SPI_MODE_BODER_MSB; /* Mode 0: CPOL=0, CPHA=0 */
    scfg.clock_rate = s_cfg.clock_hz;
    if (devctl(s_spi_fd, DCMD_SPI_SET_CONFIG, &scfg, sizeof(scfg), NULL) != EOK) {
        fprintf(stderr, "[spi_display] Warning: DCMD_SPI_SET_CONFIG failed (%s)\n", strerror(errno));
    }

    ili9341_init_sequence();
    s_active = true;
    pthread_create(&s_spi_thread, NULL, spi_worker_thread, NULL);
    printf("[spi_display] Adafruit 2.8\" ILI9341 initialized on %s (%u Hz, DC=GPIO%d, RST=GPIO%d, BL=GPIO%d)\n",
           s_cfg.spi_dev, s_cfg.clock_hz, s_cfg.dc_gpio, s_cfg.rst_gpio, s_cfg.bl_gpio);
    return 0;
#else
    printf("[spi_display] Host mode: SPI TFT backend stubbed (%s)\n", s_cfg.spi_dev);
    return -1;
#endif
}

static void tft_rect(uint32_t *fb32, int x0, int y0, int rw, int rh, uint32_t col) {
    for (int y = y0; y < y0 + rh; y++) {
        if (y < 0 || y >= TFT_HEIGHT) continue;
        for (int x = x0; x < x0 + rw; x++) {
            if (x >= 0 && x < TFT_WIDTH) fb32[y * TFT_WIDTH + x] = col;
        }
    }
}

static void tft_border(uint32_t *fb32, int x, int y, int rw, int rh, uint32_t col) {
    tft_rect(fb32, x, y, rw, 1, col);
    tft_rect(fb32, x, y + rh - 1, rw, 1, col);
    tft_rect(fb32, x, y, 1, rh, col);
    tft_rect(fb32, x + rw - 1, y, 1, rh, col);
}

void spi_display_render_cockpit(const cluster_state_t *state) {
    if (!s_active || !state) return;

    static uint32_t tft_fb[TFT_WIDTH * TFT_HEIGHT];
    char buf[64];

    for (int i = 0; i < TFT_WIDTH * TFT_HEIGHT; i++) {
        tft_fb[i] = COLOR_BG;
    }

    /* 1. Top RTOS Status Bar (0..22) */
    tft_rect(tft_fb, 0, 0, TFT_WIDTH, 22, COLOR_PANEL_BG);
    tft_rect(tft_fb, 0, 22, TFT_WIDTH, 1, COLOR_ACCENT_BLUE);
    render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 6, 7, "QNX 8.0", COLOR_ACCENT_CYAN, 1);

    snprintf(buf, sizeof(buf), "FPS:%.0f", state->perf.fps);
    render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 66, 7, buf, COLOR_ACCENT_GREEN, 1);

    snprintf(buf, sizeof(buf), "DRP:%u", state->perf.dropped_frames);
    render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 122, 7, buf,
                           state->perf.dropped_frames == 0 ? COLOR_ACCENT_GREEN : COLOR_ACCENT_RED, 1);

    uint32_t total_rst = (state->shm ? (state->shm->ai_crash_count + state->shm->ecu_restart_count) : 0)
                       + (state->mp3_connected ? state->current_mp3.restart_count : 0)
                       + (state->lidar_connected ? state->current_lidar_shm.restart_count : 0);
    snprintf(buf, sizeof(buf), "CPU:%.0f%%", state->total_svc_cpu_pct);
    render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 168, 7, buf, COLOR_ACCENT_CYAN, 1);

    snprintf(buf, sizeof(buf), "MEM:%.0fM", state->total_svc_mem_mb);
    render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 224, 7, buf, COLOR_TEXT_PRIMARY, 1);

    snprintf(buf, sizeof(buf), "R:%u", total_rst);
    render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 286, 7, buf,
                           total_rst > 0 ? COLOR_ACCENT_YELLOW : COLOR_TEXT_MUTED, 1);

    /* 2. Upper Main Zone: Either High-Priority Distance Alert OR Cluster Gauges (26..140) */
    if (state->lidar_alert_active) {
        const lidar_alert_msg_t *al = &state->last_lidar_alert;
        uint32_t bg = (al->severity == LIDAR_SEVERITY_CRITICAL) ? 0x5C1216FF : 0x572B08FF;
        uint32_t bd = (al->severity == LIDAR_SEVERITY_CRITICAL) ? COLOR_ACCENT_RED : COLOR_ACCENT_YELLOW;
        tft_rect(tft_fb, 6, 28, TFT_WIDTH - 12, 110, bg);
        tft_border(tft_fb, 6, 28, TFT_WIDTH - 12, 110, bd);

        const char *sec = (al->sector == LIDAR_SECTOR_LEFT) ? "LEFT" :
                          (al->sector == LIDAR_SECTOR_RIGHT) ? "RIGHT" : "CENTER";
        render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 16, 36, "! DISTANCE: TOO CLOSE !", COLOR_TEXT_PRIMARY, 1);
        snprintf(buf, sizeof(buf), "%u MM", al->min_distance_mm);
        render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 16, 56, buf, COLOR_ACCENT_YELLOW, 2);

        snprintf(buf, sizeof(buf), "SECTOR:%s  ZONE:%u", sec, al->closest_zone);
        render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 16, 86, buf, COLOR_TEXT_PRIMARY, 1);

        snprintf(buf, sizeof(buf), "SPD:%u KM/H | RPM:%u", state->current_telem.speed_kph, state->current_telem.rpm);
        render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 16, 112, buf, COLOR_ACCENT_CYAN, 1);

        /* Compact 4x4 Distance grid */
        for (int r = 0; r < 4; r++) {
            for (int c = 0; c < 4; c++) {
                uint16_t d = al->zone_distances_mm[r * 4 + c];
                uint32_t zc = (d <= LIDAR_CRITICAL_THRESHOLD_MM) ? COLOR_ACCENT_RED :
                              (d <= al->threshold_mm) ? COLOR_ACCENT_YELLOW : COLOR_SUBPANEL_BG;
                tft_rect(tft_fb, 224 + c * 20, 42 + r * 20, 17, 17, zc);
            }
        }
    } else {
        /* Left Card: Speedometer + Coolant */
        tft_rect(tft_fb, 6, 28, 150, 110, COLOR_PANEL_BG);
        tft_border(tft_fb, 6, 28, 150, 110, COLOR_ACCENT_BLUE);
        render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 14, 34, "SPEED", COLOR_TEXT_MUTED, 1);
        snprintf(buf, sizeof(buf), "%3u", state->display_speed_kph);
        render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 24, 52, buf, COLOR_ACCENT_CYAN, 3);
        render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 96, 66, "KM/H", COLOR_TEXT_PRIMARY, 1);

        int spd_w = (int)((state->smooth_speed_kph * 134.0f) / 220.0f);
        if (spd_w < 0) spd_w = 0;
        if (spd_w > 134) spd_w = 134;
        tft_rect(tft_fb, 14, 88, 134, 8, COLOR_SUBPANEL_BG);
        tft_rect(tft_fb, 14, 88, spd_w, 8, COLOR_ACCENT_CYAN);

        snprintf(buf, sizeof(buf), "TEMP:%dC GEAR:%u", state->current_telem.coolant_temp_c, state->current_telem.gear);
        render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 14, 106, buf,
                               state->current_telem.coolant_temp_c > 102 ? COLOR_ACCENT_RED : COLOR_TEXT_PRIMARY, 1);
        render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 14, 122, "DIST: CLEAR", COLOR_ACCENT_GREEN, 1);

        /* Right Card: Tachometer + ECU */
        tft_rect(tft_fb, 164, 28, 150, 110, COLOR_PANEL_BG);
        tft_border(tft_fb, 164, 28, 150, 110,
                   (state->current_telem.flags & TELEM_FLAG_DTC_ACTIVE) ? COLOR_ACCENT_RED : COLOR_ACCENT_BLUE);
        render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 172, 34, "TACHOMETER", COLOR_TEXT_MUTED, 1);
        snprintf(buf, sizeof(buf), "%4u", state->display_rpm);
        render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 178, 52, buf,
                               state->display_rpm >= 6000 ? COLOR_ACCENT_RED : COLOR_ACCENT_CYAN, 3);
        render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 260, 66, "RPM", COLOR_TEXT_PRIMARY, 1);

        int rpm_w = (int)((state->smooth_rpm * 134.0f) / 8000.0f);
        if (rpm_w < 0) rpm_w = 0;
        if (rpm_w > 134) rpm_w = 134;
        tft_rect(tft_fb, 172, 88, 134, 8, COLOR_SUBPANEL_BG);
        tft_rect(tft_fb, 172, 88, rpm_w, 8,
                 state->display_rpm >= 6000 ? COLOR_ACCENT_RED : COLOR_ACCENT_CYAN);

        if (state->current_telem.flags & TELEM_FLAG_DTC_ACTIVE) {
            snprintf(buf, sizeof(buf), "! ECU FAULT: %s !",
                     state->current_telem.dtc_primary[0] ? state->current_telem.dtc_primary : "DTC");
            render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 172, 108, buf, COLOR_ACCENT_RED, 1);
        } else {
            snprintf(buf, sizeof(buf), "ECU X:%+d Y:%+d",
                     state->current_telem.accel_x_mg, state->current_telem.accel_y_mg);
            render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 172, 108, buf, COLOR_ACCENT_CYAN, 1);
        }
        snprintf(buf, sizeof(buf), "JITTER: %u US", state->current_jitter.current_jitter_us);
        render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 172, 122, buf, COLOR_TEXT_MUTED, 1);
    }

    /* 3. Bottom Left: Low-Prio Infotainment MP3 Service (144..234) */
    tft_rect(tft_fb, 6, 144, 150, 90, COLOR_PANEL_BG);
    tft_border(tft_fb, 6, 144, 150, 90, COLOR_ACCENT_PURPLE);
    render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 12, 150, "MP3 AUDIO [RR 8]", COLOR_ACCENT_PURPLE, 1);
    if (state->mp3_connected) {
        bool play = (state->current_mp3.state == MP3_STATE_PLAYING);
        render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 12, 164,
                               play ? "[PLAY]" : "[PAUSE]",
                               play ? COLOR_ACCENT_GREEN : COLOR_ACCENT_YELLOW, 1);
        snprintf(buf, sizeof(buf), "%.14s", state->current_mp3.track_name);
        render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 62, 164, buf, 0xFFFFFFFF, 1);

        /* Mini 8-bar spectrum */
        for (int b = 0; b < 8; b++) {
            int bh = (state->current_mp3.spectrum_bars[b * 2] * 32) / 100;
            if (bh < 2) bh = 2;
            tft_rect(tft_fb, 16 + b * 16, 214 - bh, 11, bh, COLOR_ACCENT_PURPLE);
        }
        snprintf(buf, sizeof(buf), "%02u:%02u VOL:%u%%",
                 state->current_mp3.elapsed_sec / 60,
                 state->current_mp3.elapsed_sec % 60,
                 state->current_mp3.volume_pct);
        render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 12, 222, buf, COLOR_TEXT_MUTED, 1);
    } else {
        render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 12, 184, "NO AUDIO SVC", COLOR_TEXT_MUTED, 1);
    }

    /* 4. Bottom Right: Low-Prio Edge-AI Diagnostic Service (144..234) */
    tft_rect(tft_fb, 164, 144, 150, 90, COLOR_PANEL_BG);
    tft_border(tft_fb, 164, 144, 150, 90,
               (state->current_telem.flags & TELEM_FLAG_DTC_ACTIVE) ? COLOR_ACCENT_RED : COLOR_ACCENT_CYAN);
    render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 170, 150, "DTC GUIDE [RR 9]", COLOR_ACCENT_CYAN, 1);

    const char *ai_line1 = "STANDBY: PRESS [A]";
    const char *ai_line2 = "ON-DEMAND ONLY";
    uint32_t ai_col = COLOR_ACCENT_GREEN;
    uint32_t ai_st = state->shm ? state->shm->ai_status : AI_STATUS_IDLE;
    if (ai_st == AI_STATUS_ANALYZING || ai_st == AI_STATUS_STREAMING) {
        ai_col = COLOR_ACCENT_CYAN;
        ai_line1 = "AI ANALYZING...";
        ai_line2 = "PLEASE WAIT";
    } else if (state->current_telem.flags & TELEM_FLAG_DTC_ACTIVE) {
        ai_col = COLOR_ACCENT_RED;
        if (strstr(state->current_telem.dtc_primary, "P0300")) {
            ai_line1 = "P0300 MISFIRE";
            ai_line2 = "PRESS [A] FOR AI";
        } else {
            ai_line1 = "P0117 OVERHEAT";
            ai_line2 = "PRESS [A] FOR AI";
        }
    } else if (state->stress_active) {
        ai_col = COLOR_ACCENT_YELLOW;
        ai_line1 = "AI LOAD: HIGH";
        ai_line2 = "UI UNSTALLED!";
    }
    render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 170, 168, ai_line1, ai_col, 1);
    render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 170, 184, ai_line2, 0xFFFFFFFF, 1);
    render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 170, 206, "ISOLATED MMU", COLOR_TEXT_MUTED, 1);
    snprintf(buf, sizeof(buf), "AI RST:%u", state->shm ? state->shm->ai_crash_count : 0);
    render_hud_draw_string(tft_fb, TFT_WIDTH, TFT_HEIGHT, 170, 220, buf, COLOR_TEXT_MUTED, 1);

    /* 5. Convert RGBA8888 -> RGB565 Big-Endian and Push Frame Window to ILI9341 */
    for (int i = 0; i < TFT_WIDTH * TFT_HEIGHT; i++) {
        uint32_t p = tft_fb[i];
        uint8_t r = (uint8_t)((p >> 24) & 0xFF);
        uint8_t g = (uint8_t)((p >> 16) & 0xFF);
        uint8_t b = (uint8_t)((p >>  8) & 0xFF);
        uint16_t c565 = (uint16_t)(((r & 0xF8U) << 8) | ((g & 0xFCU) << 3) | (b >> 3));
        s_tx_buf[i * 2]     = (uint8_t)(c565 >> 8);
        s_tx_buf[i * 2 + 1] = (uint8_t)(c565 & 0xFF);
    }

    const uint8_t caset[4] = {0x00, 0x00, (TFT_WIDTH - 1) >> 8, (TFT_WIDTH - 1) & 0xFF};
    const uint8_t paset[4] = {0x00, 0x00, (TFT_HEIGHT - 1) >> 8, (TFT_HEIGHT - 1) & 0xFF};
    tft_write_cmd_data(0x2A, caset, 4);
    tft_write_cmd_data(0x2B, paset, 4);
    tft_write_cmd_data(0x2C, s_tx_buf, sizeof(s_tx_buf));
}

void spi_display_submit_frame(const cluster_state_t *state) {
    if (!s_active || !state) return;
#if defined(__QNXNTO__)
    pthread_mutex_lock(&s_snap_lock);
    s_latest_state = *state;
    s_snap_dirty = true;
    pthread_mutex_unlock(&s_snap_lock);
#else
    (void)state;
#endif
}

bool spi_display_is_active(void) {
    return s_active;
}

void spi_display_close(void) {
    bool was_active = s_active;
    s_active = false;
#if defined(__QNXNTO__)
    if (was_active) {
        pthread_join(s_spi_thread, NULL);
    }
    if (s_spi_fd >= 0) {
        close(s_spi_fd);
        s_spi_fd = -1;
    }
    if (s_gpio_base) {
        munmap_device_memory((void *)s_gpio_base, BCM2711_GPIO_MAP_SIZE);
        s_gpio_base = NULL;
    }
#else
    (void)was_active;
#endif
}

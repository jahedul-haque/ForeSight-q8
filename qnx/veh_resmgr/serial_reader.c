#include "serial_reader.h"
#include <crc16.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>

#ifndef _WIN32
#include <unistd.h>
#include <fcntl.h>
#include <termios.h>
#include <errno.h>
#ifdef __QNXNTO__
#include <sys/neutrino.h>
#endif
#ifndef CRTSCTS
#ifdef IHFLOW
#define CRTSCTS (IHFLOW | OHFLOW)
#else
#define CRTSCTS 0
#endif
#endif
#else
#include <windows.h>
#endif

static uint64_t get_time_ns(void) {
#if defined(__QNXNTO__)
    uint64_t nsec;
    ClockTime(CLOCK_MONOTONIC, NULL, &nsec);
    return nsec;
#elif defined(_WIN32)
    static LARGE_INTEGER freq;
    static BOOL initialized = FALSE;
    if (!initialized) {
        QueryPerformanceFrequency(&freq);
        initialized = TRUE;
    }
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    return (uint64_t)((counter.QuadPart * 1000000000ULL) / freq.QuadPart);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
#endif
}

int serial_reader_open(serial_reader_ctx_t *ctx, const char *device_path, bool mock_mode) {
    if (!ctx) return -1;
    memset(ctx, 0, sizeof(*ctx));
    ctx->fd = -1;
    ctx->is_mock = mock_mode;
    ctx->stats.min_jitter_us = 999999;
    ctx->stats.max_jitter_us = 0;
    ctx->stats.avg_jitter_us = 0;

    if (mock_mode) {
        printf("[serial_reader] Initialized in MOCK simulation mode\n");
        return 0;
    }

#ifndef _WIN32
    int fd = open(device_path, O_RDWR | O_NOCTTY);
    if (fd < 0) {
        return -1;
    }

    struct termios tio;
    if (tcgetattr(fd, &tio) != 0) {
        perror("[serial_reader] tcgetattr() failed");
        close(fd);
        return -1;
    }

    cfmakeraw(&tio);
    cfsetispeed(&tio, B115200);
    cfsetospeed(&tio, B115200);

    tio.c_cflag |= (CLOCAL | CREAD | CS8);
    tio.c_cflag &= ~(PARENB | CSTOPB | CRTSCTS);
    tio.c_cc[VMIN] = 1;
    tio.c_cc[VTIME] = 1; /* 100 ms timeout */

    if (tcsetattr(fd, TCSANOW, &tio) != 0) {
        perror("[serial_reader] tcsetattr() failed");
        close(fd);
        return -1;
    }

    ctx->fd = fd;
    printf("[serial_reader] Connected to real serial port %s at 115200 baud\n", device_path);
    return 0;
#else
    printf("[serial_reader] Native COM on Windows not opened directly, falling back to mock\n");
    ctx->is_mock = true;
    return 0;
#endif
}

void serial_reader_close(serial_reader_ctx_t *ctx) {
    if (!ctx) return;
#ifndef _WIN32
    if (ctx->fd >= 0) {
        close(ctx->fd);
        ctx->fd = -1;
    }
#endif
}

int serial_reader_send_command(serial_reader_ctx_t *ctx, const char *cmd) {
    if (!ctx || !cmd) return -1;
    if (ctx->is_mock) {
        printf("[serial_reader] Mock received command: %s", cmd);
        return 0;
    }
#ifndef _WIN32
    if (ctx->fd >= 0) {
        size_t len = strlen(cmd);
        ssize_t written = write(ctx->fd, cmd, len);
        return (written == (ssize_t)len) ? 0 : -1;
    }
#endif
    return -1;
}

static void update_jitter_stats(serial_reader_ctx_t *ctx, uint64_t now_ns) {
    if (ctx->last_arrival_time_ns > 0) {
        uint64_t delta_ns = now_ns - ctx->last_arrival_time_ns;
        const uint64_t expected_interval_ns = 10000000ULL; /* 10 ms = 100 Hz */
        
        int64_t diff_ns = (int64_t)delta_ns - (int64_t)expected_interval_ns;
        if (diff_ns < 0) diff_ns = -diff_ns;

        uint32_t jitter_us = (uint32_t)(diff_ns / 1000ULL);
        ctx->stats.current_jitter_us = jitter_us;

        if (jitter_us < ctx->stats.min_jitter_us) ctx->stats.min_jitter_us = jitter_us;
        if (jitter_us > ctx->stats.max_jitter_us) ctx->stats.max_jitter_us = jitter_us;

        /* Exponential moving average */
        if (ctx->stats.packets_received == 1) {
            ctx->stats.avg_jitter_us = jitter_us;
        } else {
            ctx->stats.avg_jitter_us = (uint32_t)((ctx->stats.avg_jitter_us * 15 + jitter_us) / 16);
        }

        ctx->stats.packet_rate_hz = 1000000000.0f / (float)delta_ns;
    }

    ctx->last_arrival_time_ns = now_ns;
    ctx->stats.last_packet_time_ns = now_ns;
    ctx->stats.packets_received++;
}

bool serial_reader_read_packet(serial_reader_ctx_t *ctx, telemetry_packet_t *pkt) {
    if (!ctx || !pkt) return false;

    if (ctx->is_mock) {
        /* Generate mock telemetry packet at 100 Hz */
        static uint32_t mock_seq = 0;
        static float mock_speed = 0.0f;
        static float mock_rpm = 850.0f;
        static uint8_t mock_gear = 1;
        static float mock_time = 0.0f;
        static bool mock_voltage_trend;
        static bool mock_coolant_rise;
        static bool mock_ev_warning;

        if (mock_seq == 0) {
            const char *scenario = getenv("FORESIGHT_MOCK_VOLTAGE_TREND");
            mock_voltage_trend = scenario && strcmp(scenario, "1") == 0;
            scenario = getenv("FORESIGHT_MOCK_COOLANT_RISE");
            mock_coolant_rise = scenario && strcmp(scenario, "1") == 0;
            scenario = getenv("FORESIGHT_MOCK_EV_WARNING");
            mock_ev_warning = scenario && strcmp(scenario, "1") == 0;
        }
        mock_time += 0.01f;
        mock_seq++;

        /* Physics calculation */
        if (mock_speed < 110.0f) {
            mock_rpm += 25.0f;
            if (mock_rpm > 5200.0f && mock_gear < 6) {
                mock_gear++;
                mock_rpm = 3000.0f;
            }
        } else {
            mock_rpm = 2800.0f + 150.0f * sinf(mock_time * 2.0f);
        }

        const float ratios[] = {0.0f, 7.5f, 13.2f, 20.0f, 27.5f, 35.0f, 42.0f};
        mock_speed = (mock_rpm / 1000.0f) * ratios[mock_gear];

        memset(pkt, 0, sizeof(*pkt));
        pkt->magic = PROTOCOL_MAGIC;
        pkt->version = PROTOCOL_VERSION;
        pkt->flags = TELEM_FLAG_SIM_ACTIVE | TELEM_FLAG_IMU_VALID;
        pkt->sequence = mock_seq;
        pkt->timestamp_us = get_time_ns() / 1000ULL;
        pkt->rpm = (uint16_t)mock_rpm;
        pkt->speed_kph = (uint8_t)mock_speed;
        pkt->coolant_temp_c = 91;
        if (mock_coolant_rise) {
            uint32_t step = mock_seq / 150;
            if (step > 20) step = 20;
            pkt->coolant_temp_c += (int8_t)step;
        }
        if (mock_ev_warning) pkt->flags |= TELEM_FLAG_SIM_EV_WARNING;
        pkt->throttle_pct = 48;
        pkt->engine_load_pct = 42;
        pkt->battery_mv = 13820;
        if (mock_voltage_trend) {
            /* Bench fixture: 200 mV per 5 simulated seconds, then a flat reading. */
            uint32_t step = mock_seq / 500;
            if (step > 6) step = 6;
            pkt->battery_mv = (uint16_t)(pkt->battery_mv - 200 * step);
        }
        pkt->fuel_level_pct = 68;
        pkt->intake_temp_c = 26;
        pkt->gear = mock_gear;
        pkt->dtc_count = 0;
        pkt->accel_x_mg = (int16_t)(180.0f * sinf(mock_time * 0.8f));
        pkt->accel_y_mg = (int16_t)(150.0f * cosf(mock_time * 0.4f));
        if (mock_coolant_rise && ((mock_seq >= 500 && mock_seq < 530) ||
                                  (mock_seq >= 1800 && mock_seq < 1830))) {
            pkt->accel_y_mg = -780;
        }
        pkt->accel_z_mg = 981;
        pkt->gyro_z_dps_x10 = (int16_t)(pkt->accel_x_mg / 10);

        pkt->crc16 = crc16_ccitt((const uint8_t *)pkt, TELEMETRY_CRC_PAYLOAD_SIZE);

        update_jitter_stats(ctx, get_time_ns());
        return true;
    }

#ifndef _WIN32
    /* Real serial reading with packet sync */
    uint8_t byte;
    uint8_t *dest = (uint8_t *)pkt;
    size_t bytes_read = 0;

    /* Step 1: Scan for magic 0xAA55 */
    while (bytes_read < 2) {
        ssize_t n = read(ctx->fd, &byte, 1);
        if (n <= 0) {
            if (n == 0 || (errno != EAGAIN && errno != EINTR)) {
                close(ctx->fd);
                ctx->fd = -1;
            }
            return false;
        }

        if (bytes_read == 0 && byte == (PROTOCOL_MAGIC & 0xFF)) {
            dest[0] = byte;
            bytes_read = 1;
        } else if (bytes_read == 1) {
            if (byte == ((PROTOCOL_MAGIC >> 8) & 0xFF)) {
                dest[1] = byte;
                bytes_read = 2;
            } else if (byte == (PROTOCOL_MAGIC & 0xFF)) {
                dest[0] = byte;
                bytes_read = 1;
            } else {
                bytes_read = 0;
            }
        }
    }

    /* Step 2: Read remaining payload */
    while (bytes_read < sizeof(telemetry_packet_t)) {
        ssize_t n = read(ctx->fd, dest + bytes_read, sizeof(telemetry_packet_t) - bytes_read);
        if (n <= 0) {
            if (n == 0 || (errno != EAGAIN && errno != EINTR)) {
                close(ctx->fd);
                ctx->fd = -1;
            } else {
                ctx->stats.packets_dropped++;
            }
            return false;
        }
        bytes_read += n;
    }

    /* Step 3: Verify CRC16 */
    uint16_t computed_crc = crc16_ccitt(dest, TELEMETRY_CRC_PAYLOAD_SIZE);
    if (computed_crc != pkt->crc16) {
        ctx->stats.packets_dropped++;
        return false;
    }

    /* Step 4: Update jitter stats */
    update_jitter_stats(ctx, get_time_ns());
    return true;
#else
    return false;
#endif
}

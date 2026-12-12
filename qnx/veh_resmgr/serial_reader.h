#ifndef VEH_RESMGR_SERIAL_READER_H
#define VEH_RESMGR_SERIAL_READER_H

#include <stdint.h>
#include <stdbool.h>
#include <telemetry_protocol.h>
#include <qnx_shm_layout.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int fd;
    bool is_mock;
    uint32_t expected_seq;
    uint64_t last_arrival_time_ns;
    uint64_t arrival_interval_ns;
    telem_jitter_stats_t stats;
} serial_reader_ctx_t;

int serial_reader_open(serial_reader_ctx_t *ctx, const char *device_path, bool mock_mode);
void serial_reader_close(serial_reader_ctx_t *ctx);
bool serial_reader_read_packet(serial_reader_ctx_t *ctx, telemetry_packet_t *pkt);
int serial_reader_send_command(serial_reader_ctx_t *ctx, const char *cmd);

#ifdef __cplusplus
}
#endif

#endif /* VEH_RESMGR_SERIAL_READER_H */

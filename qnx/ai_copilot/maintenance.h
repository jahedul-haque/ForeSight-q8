#ifndef FORESIGHT_MAINTENANCE_H
#define FORESIGHT_MAINTENANCE_H

#include <stddef.h>
#include <telemetry_protocol.h>

enum { BRAKE_HISTORY_SECONDS = 3600, COOLANT_HISTORY_SAMPLES = 31 };

typedef struct {
    telemetry_packet_t latest;
    uint64_t packet_ms;
    uint64_t sample_ms;
    uint64_t moving_ms;
    uint16_t readings[6];
    unsigned count;
    uint64_t brake_start_ms;
    bool brake_history_started;
    uint32_t brake_history[BRAKE_HISTORY_SECONDS];
    int8_t coolant_history[COOLANT_HISTORY_SAMPLES];
    uint64_t coolant_times[COOLANT_HISTORY_SAMPLES];
    uint64_t coolant_ms;
    unsigned coolant_count;
    bool braking;
    bool connected;
} maintenance_t;

void maintenance_observe(maintenance_t *state, const telemetry_packet_t *packet, uint64_t now_ms);
void maintenance_report(const maintenance_t *state, char *out, size_t size);

#endif

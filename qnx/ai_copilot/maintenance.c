#include "maintenance.h"
#include <stdio.h>
#include <string.h>

enum {
    SAMPLE_INTERVAL_MS = 5000,
    PACKET_TIMEOUT_MS = 1000,
    SCORE_STEP_MV = 200,
    COOLANT_INTERVAL_MS = 10000,
    SIM_COOLANT_INTERVAL_MS = 1000,
    COOLANT_TREND_STEP_C = 8
};

static void observe_coolant(maintenance_t *state, bool simulated, uint64_t now_ms) {
    const telemetry_packet_t *packet = &state->latest;
    if ((!simulated && !(packet->flags & TELEM_FLAG_COOLANT_VALID)) ||
        !packet->rpm || packet->coolant_temp_c < 80) {
        state->coolant_count = 0;
        return;
    }
    unsigned interval = simulated ? SIM_COOLANT_INTERVAL_MS : COOLANT_INTERVAL_MS;
    if (state->coolant_count && now_ms - state->coolant_ms < interval) return;
    if (state->coolant_count && now_ms - state->coolant_ms > 2 * interval) {
        state->coolant_count = 0;
    }
    if (state->coolant_count == COOLANT_HISTORY_SAMPLES) {
        memmove(state->coolant_history, state->coolant_history + 1, sizeof(state->coolant_history) - 1);
        memmove(state->coolant_times, state->coolant_times + 1,
                sizeof(state->coolant_times) - sizeof(state->coolant_times[0]));
        state->coolant_count--;
    }
    state->coolant_times[state->coolant_count] = now_ms;
    state->coolant_history[state->coolant_count++] = packet->coolant_temp_c;
    state->coolant_ms = now_ms;
}

void maintenance_observe(maintenance_t *state, const telemetry_packet_t *packet, uint64_t now_ms) {
    if (!packet || packet->magic != PROTOCOL_MAGIC || packet->version != PROTOCOL_VERSION ||
        !(packet->flags & (TELEM_FLAG_SIM_ACTIVE | TELEM_FLAG_CAN_ACTIVE))) {
        state->connected = false;
        state->count = 0;
        state->coolant_count = 0;
        state->braking = false;
        return;
    }

    if (state->packet_ms && (packet->timestamp_us < state->latest.timestamp_us ||
        ((packet->flags ^ state->latest.flags) & TELEM_FLAG_SIM_ACTIVE))) {
        *state = (maintenance_t){0};
    }
    if (state->connected && packet->timestamp_us == state->latest.timestamp_us) {
        if (now_ms - state->packet_ms > PACKET_TIMEOUT_MS) {
            state->connected = false;
            state->count = 0;
            state->coolant_count = 0;
            state->braking = false;
        }
        return;
    }
    if (!state->connected && state->packet_ms &&
        packet->timestamp_us == state->latest.timestamp_us) return;

    if (state->connected && now_ms - state->packet_ms > PACKET_TIMEOUT_MS) {
        state->count = 0;
        state->coolant_count = 0;
        state->braking = false;
    } else if (state->connected && state->latest.speed_kph) {
        state->moving_ms += now_ms - state->packet_ms;
    }
    state->latest = *packet;
    state->packet_ms = now_ms;
    state->connected = true;

    bool has_brake_data = (packet->flags & (TELEM_FLAG_BRAKE_ACTIVE | TELEM_FLAG_IMU_VALID)) != 0;
    if (has_brake_data && !state->brake_history_started) {
        state->brake_start_ms = now_ms;
        state->brake_history_started = true;
    }
    /* A lower release threshold avoids counting oscillations around -0.70 g. */
    bool braking = (packet->flags & TELEM_FLAG_BRAKE_ACTIVE) ||
        ((packet->flags & TELEM_FLAG_IMU_VALID) && packet->accel_y_mg <= (state->braking ? -500 : -700));
    if (braking && !state->braking) {
        uint32_t second = (uint32_t)(now_ms / 1000) + 1;
        state->brake_history[second % BRAKE_HISTORY_SECONDS] = second;
    }
    state->braking = braking;

    bool simulated = (packet->flags & TELEM_FLAG_SIM_ACTIVE) != 0;
    observe_coolant(state, simulated, now_ms);
    /* Live comparisons use an uninterrupted stationary idle window. */
    if (!packet->battery_mv || (!simulated &&
        (!(packet->flags & TELEM_FLAG_VOLTAGE_VALID) || packet->speed_kph ||
         packet->rpm < 600 || packet->rpm > 1200))) {
        state->count = 0;
        return;
    }
    if (state->count && now_ms - state->sample_ms < SAMPLE_INTERVAL_MS) return;
    if (state->count && now_ms - state->sample_ms > 2 * SAMPLE_INTERVAL_MS) state->count = 0;

    if (state->count == 6) {
        memmove(state->readings, state->readings + 1, 5 * sizeof(state->readings[0]));
        state->count--;
    }
    state->readings[state->count++] = packet->battery_mv;
    state->sample_ms = now_ms;
}

static void describe_coolant(const maintenance_t *state, bool simulated, char *out, size_t size) {
    const telemetry_packet_t *packet = &state->latest;
    if ((packet->flags & TELEM_FLAG_DTC_ACTIVE) && strncmp(packet->dtc_primary, "P0217", 5) == 0) {
        snprintf(out, size, "ECU reports P0217 engine overtemperature. Follow the vehicle warning and owner's manual.");
        return;
    }
    if (!simulated && !(packet->flags & TELEM_FLAG_COOLANT_VALID)) {
        snprintf(out, size, "Fresh coolant temperature unavailable.");
        return;
    }
    if (state->coolant_count < COOLANT_HISTORY_SAMPLES) {
        snprintf(out, size, "Coolant %d C. Trend pending. Collect warm-engine readings.",
                 packet->coolant_temp_c);
        return;
    }
    const int8_t *samples = state->coolant_history;
    int earlier = (samples[0] + samples[1] + samples[2]) / 3;
    const int8_t *tail = samples + COOLANT_HISTORY_SAMPLES - 3;
    int recent = (tail[0] + tail[1] + tail[2]) / 3;
    unsigned elapsed = (unsigned)((state->coolant_times[COOLANT_HISTORY_SAMPLES - 2] -
                                  state->coolant_times[1]) / 1000);
    snprintf(out, size, "Coolant trend %d to %d C over %u s. %s",
             earlier, recent, elapsed,
             recent - earlier >= COOLANT_TREND_STEP_C ?
             "Coolant rose over this window. Monitor the vehicle temperature indication." :
             "Change below the prototype rising-trend threshold.");
}

static void describe_braking(const maintenance_t *state, char *out, size_t size) {
    if (!state->brake_history_started) {
        snprintf(out, size, "Braking history unavailable.");
        return;
    }
    uint32_t second = (uint32_t)(state->packet_ms / 1000) + 1;
    unsigned count = 0;
    for (unsigned i = 0; i < BRAKE_HISTORY_SECONDS; ++i) {
        uint32_t observed = state->brake_history[i];
        if (observed && second - observed < BRAKE_HISTORY_SECONDS) count++;
    }
    unsigned minutes = (unsigned)((state->packet_ms - state->brake_start_ms) / 60000);
    if (minutes >= 60) {
        snprintf(out, size, "Hard brakes in last 60 min: %u observed.", count);
    } else {
        snprintf(out, size, "Hard brakes observed: %u in %u min of history (up to 60 min).",
                 count, minutes);
    }
}

void maintenance_report(const maintenance_t *state, char *out, size_t size) {
    if (!state->connected) {
        snprintf(out, size, "FORESIGHT Q8 - MAINTENANCE\nNo fresh ECU telemetry. Score unavailable.");
        return;
    }

    const telemetry_packet_t *packet = &state->latest;
    bool simulated = (packet->flags & TELEM_FLAG_SIM_ACTIVE) != 0;
    char coolant[180], braking[100];
    describe_coolant(state, simulated, coolant, sizeof(coolant));
    describe_braking(state, braking, sizeof(braking));
    const char *ev_warning = simulated && (packet->flags & TELEM_FLAG_SIM_EV_WARNING) ?
        "SIMULATED EV BMS THERMAL WARNING\n" : "";
    char voltage[30] = "unavailable";
    if (packet->battery_mv && (simulated || (packet->flags & TELEM_FLAG_VOLTAGE_VALID))) {
        snprintf(voltage, sizeof(voltage), "%u mV", packet->battery_mv);
    }
    char result[176];
    if (state->count == 6) {
        int earlier = (state->readings[0] + state->readings[1] + state->readings[2]) / 3;
        int recent = (state->readings[3] + state->readings[4] + state->readings[5]) / 3;
        int score = earlier > recent ? (earlier - recent) / SCORE_STEP_MV : 0;
        if (score > 3) score = 3;
        snprintf(result, sizeof(result),
                 "Voltage trend %d/3. Earlier %d mV. Recent %d mV.\n%s",
                 score, earlier, recent, score ?
                 "Voltage declined in this window. Consider a battery and charging system check." :
                 "Voltage change is below the prototype warning threshold.");
    } else {
        snprintf(result, sizeof(result), "Score pending (%u/6 samples). %s",
                 state->count, simulated ? "Let the simulation run." :
                 "Requires fresh module voltage at stationary idle.");
    }
    snprintf(out, size,
             "FORESIGHT Q8 - %s\n%s%s\n%s\n%s\n"
             "ECU: %s | %u RPM | %u KM/H | LOAD %u%%\n"
             "Intake air %d C | Ambient unavailable | Fuel %u%%\n"
             "Throttle %u%% | Gear %u | Codes %u (%.5s)\n"
             "Moving time observed: %u s\n"
             "Battery current unavailable. Trend score is an experimental indicator.",
             simulated ? "SIMULATED MAINTENANCE" : "MAINTENANCE",
             ev_warning, coolant, braking, result,
             voltage, packet->rpm, packet->speed_kph, packet->engine_load_pct,
             packet->intake_temp_c, packet->fuel_level_pct,
             packet->throttle_pct, packet->gear, packet->dtc_count,
             packet->dtc_count && packet->dtc_primary[0] ? packet->dtc_primary : "none",
             (unsigned)(state->moving_ms / 1000));
}

#ifndef FIRMWARE_SIM_H
#define FIRMWARE_SIM_H

#include <stdint.h>
#include <stdbool.h>
#include <telemetry_protocol.h>
#include "protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    FAULT_NONE = 0,
    FAULT_MISFIRE,     /* P0300 cylinder misfire */
    FAULT_OVERHEAT,    /* P0117 coolant overheat */
    FAULT_HARSH_BRAKE  /* Sudden emergency brake event */
} sim_fault_t;

void sim_init(void);
void sim_set_active(bool active);
bool sim_is_active(void);
void sim_inject_fault(sim_fault_t fault);
void sim_step_10ms(uint64_t timestamp_us, telemetry_packet_t *pkt);

#ifdef __cplusplus
}
#endif

#endif /* FIRMWARE_SIM_H */

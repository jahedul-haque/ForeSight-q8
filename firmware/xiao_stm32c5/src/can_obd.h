#ifndef FIRMWARE_CAN_OBD_H
#define FIRMWARE_CAN_OBD_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OBD_CAN_REQ_ID          0x7DF
#define OBD_CAN_RESP_ID         0x7E8

/* Standard OBD-II Mode 01 PIDs */
#define OBD_PID_COOLANT_TEMP    0x05
#define OBD_PID_ENGINE_LOAD     0x04
#define OBD_PID_RPM             0x0C
#define OBD_PID_SPEED           0x0D
#define OBD_PID_INTAKE_TEMP     0x0F
#define OBD_PID_THROTTLE        0x11
#define OBD_PID_FUEL_LEVEL      0x2F
#define OBD_PID_MODULE_VOLT     0x42

typedef struct {
    uint16_t rpm;
    uint8_t  speed_kph;
    int8_t   coolant_temp_c;
    bool     coolant_valid;
    uint8_t  throttle_pct;
    uint8_t  engine_load_pct;
    uint16_t battery_mv;
    bool     voltage_valid;
    uint8_t  fuel_level_pct;
    int8_t   intake_temp_c;
    uint8_t  dtc_count;
    char     dtc_primary[6];
    bool     valid;
} can_obd_data_t;

int can_obd_init(void);
void can_obd_poll_step(void);
bool can_obd_get_data(can_obd_data_t *out_data);

#ifdef __cplusplus
}
#endif

#endif /* FIRMWARE_CAN_OBD_H */

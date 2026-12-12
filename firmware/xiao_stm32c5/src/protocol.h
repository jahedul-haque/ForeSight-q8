#ifndef FIRMWARE_PROTOCOL_H
#define FIRMWARE_PROTOCOL_H

#include <stdint.h>
#include <stdbool.h>
#include <telemetry_protocol.h>
#include <zephyr/device.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    CMD_TYPE_NONE = 0,
    CMD_TYPE_SIM_ON,
    CMD_TYPE_SIM_OFF,
    CMD_TYPE_FAULT_MISFIRE,
    CMD_TYPE_FAULT_OVERHEAT,
    CMD_TYPE_FAULT_BRAKE,
    CMD_TYPE_FAULT_CLEAR
} host_cmd_type_t;

typedef void (*host_cmd_callback_t)(host_cmd_type_t cmd);

int protocol_init(const struct device *uart_dev, host_cmd_callback_t cb);
int protocol_send_packet(const telemetry_packet_t *packet);
void protocol_process_rx_byte(uint8_t byte);

#ifdef __cplusplus
}
#endif

#endif /* FIRMWARE_PROTOCOL_H */

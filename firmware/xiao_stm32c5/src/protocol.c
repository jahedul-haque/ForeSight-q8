#include "protocol.h"
#include <crc16.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/sys/ring_buffer.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(protocol, LOG_LEVEL_INF);

#define TX_RING_BUF_SIZE 1024
#define RX_CMD_BUF_SIZE  64

static struct ring_buf tx_ring_buf;
static uint8_t tx_ring_buf_data[TX_RING_BUF_SIZE];
static uint8_t rx_cmd_buf[RX_CMD_BUF_SIZE];
static size_t rx_cmd_len = 0;

static const struct device *s_uart_dev = NULL;
static host_cmd_callback_t s_cmd_callback = NULL;

static void uart_fifo_callback(const struct device *dev, void *user_data) {
    ARG_UNUSED(user_data);

    /* Handle TX ready */
    if (uart_irq_tx_ready(dev)) {
        uint8_t buffer[64];
        uint32_t bytes_to_send = ring_buf_get(&tx_ring_buf, buffer, sizeof(buffer));
        if (bytes_to_send > 0) {
            int sent = uart_fifo_fill(dev, buffer, bytes_to_send);
            if (sent < (int)bytes_to_send) {
                /* Put back unsent bytes */
                ring_buf_put(&tx_ring_buf, buffer + sent, bytes_to_send - sent);
            }
        } else {
            uart_irq_tx_disable(dev);
        }
    }

    /* Handle RX ready */
    if (uart_irq_rx_ready(dev)) {
        uint8_t c;
        while (uart_fifo_read(dev, &c, 1) == 1) {
            protocol_process_rx_byte(c);
        }
    }
}

void protocol_process_rx_byte(uint8_t byte) {
    if (byte == '\n' || byte == '\r') {
        if (rx_cmd_len > 0) {
            rx_cmd_buf[rx_cmd_len] = '\0';
            host_cmd_type_t cmd = CMD_TYPE_NONE;

            if (strcmp((char *)rx_cmd_buf, "SIM:ON") == 0) {
                cmd = CMD_TYPE_SIM_ON;
            } else if (strcmp((char *)rx_cmd_buf, "SIM:OFF") == 0) {
                cmd = CMD_TYPE_SIM_OFF;
            } else if (strcmp((char *)rx_cmd_buf, "FAULT:MISFIRE") == 0) {
                cmd = CMD_TYPE_FAULT_MISFIRE;
            } else if (strcmp((char *)rx_cmd_buf, "FAULT:OVERHEAT") == 0) {
                cmd = CMD_TYPE_FAULT_OVERHEAT;
            } else if (strcmp((char *)rx_cmd_buf, "FAULT:BRAKE") == 0) {
                cmd = CMD_TYPE_FAULT_BRAKE;
            } else if (strcmp((char *)rx_cmd_buf, "FAULT:CLEAR") == 0) {
                cmd = CMD_TYPE_FAULT_CLEAR;
            }

            if (cmd != CMD_TYPE_NONE && s_cmd_callback) {
                s_cmd_callback(cmd);
            }
            rx_cmd_len = 0;
        }
    } else {
        if (rx_cmd_len < (RX_CMD_BUF_SIZE - 1)) {
            rx_cmd_buf[rx_cmd_len++] = byte;
        } else {
            rx_cmd_len = 0; /* Overflow reset */
        }
    }
}

int protocol_init(const struct device *uart_dev, host_cmd_callback_t cb) {
    if (!uart_dev || !device_is_ready(uart_dev)) {
        LOG_ERR("UART device not ready");
        return -ENODEV;
    }

    s_uart_dev = uart_dev;
    s_cmd_callback = cb;
    ring_buf_init(&tx_ring_buf, sizeof(tx_ring_buf_data), tx_ring_buf_data);
    rx_cmd_len = 0;

    uart_irq_callback_user_data_set(s_uart_dev, uart_fifo_callback, NULL);
    uart_irq_rx_enable(s_uart_dev);

    LOG_INF("Protocol initialized with interrupt-driven UART");
    return 0;
}

int protocol_send_packet(const telemetry_packet_t *packet) {
    if (!s_uart_dev || !packet) return -EINVAL;

    telemetry_packet_t pkt_to_send = *packet;
    pkt_to_send.crc16 = crc16_ccitt((const uint8_t *)&pkt_to_send, TELEMETRY_CRC_PAYLOAD_SIZE);

    const uint8_t *buf = (const uint8_t *)&pkt_to_send;
    for (size_t i = 0; i < sizeof(pkt_to_send); i++) {
        uart_poll_out(s_uart_dev, buf[i]);
    }
    return 0;
}

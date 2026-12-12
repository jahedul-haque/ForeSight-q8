#ifndef CLUSTER_SPI_DISPLAY_H
#define CLUSTER_SPI_DISPLAY_H

#include "cluster_ui.h"
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *spi_dev;    /* e.g. "/dev/io-spi/spi0/dev0" */
    int         dc_gpio;    /* BCM GPIO for D/C (default 25, Pin 22) */
    int         rst_gpio;   /* BCM GPIO for RESET (default 24, Pin 18, -1 if unused) */
    int         bl_gpio;    /* BCM GPIO for Backlight (default 18, Pin 12, -1 if tied to 3V3) */
    uint32_t    clock_hz;   /* SPI clock speed in Hz (default 32000000) */
    bool        rotate_180; /* Flip landscape 180 degrees */
} spi_display_cfg_t;

int  spi_display_init(const spi_display_cfg_t *cfg);
void spi_display_submit_frame(const cluster_state_t *state);
void spi_display_render_cockpit(const cluster_state_t *state);
bool spi_display_is_active(void);
void spi_display_close(void);

#ifdef __cplusplus
}
#endif

#endif /* CLUSTER_SPI_DISPLAY_H */

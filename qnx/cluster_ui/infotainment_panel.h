#ifndef INFOTAINMENT_PANEL_H
#define INFOTAINMENT_PANEL_H

#include "cluster_ui.h"

#ifdef __cplusplus
extern "C" {
#endif

void infotainment_panel_init(void);
void infotainment_panel_draw(const cluster_state_t *state, uint32_t *framebuffer, int width, int height);

#ifdef __cplusplus
}
#endif

#endif /* INFOTAINMENT_PANEL_H */

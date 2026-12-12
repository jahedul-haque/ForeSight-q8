#ifndef RENDER_GAUGES_H
#define RENDER_GAUGES_H

#include "cluster_ui.h"

#ifdef __cplusplus
extern "C" {
#endif

void render_gauges_init(void);
void render_gauges_draw(const cluster_state_t *state, uint32_t *framebuffer, int width, int height);

#ifdef __cplusplus
}
#endif

#endif /* RENDER_GAUGES_H */

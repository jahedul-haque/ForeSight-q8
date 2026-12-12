#ifndef AI_PANEL_H
#define AI_PANEL_H

#include "cluster_ui.h"

#ifdef __cplusplus
extern "C" {
#endif

void ai_panel_init(void);
void ai_panel_draw(const cluster_state_t *state, uint32_t *framebuffer, int width, int height);

#ifdef __cplusplus
}
#endif

#endif /* AI_PANEL_H */

#ifndef RENDER_HUD_H
#define RENDER_HUD_H

#include "cluster_ui.h"

#ifdef __cplusplus
extern "C" {
#endif

void render_hud_init(void);
void render_hud_draw(const cluster_state_t *state, uint32_t *framebuffer, int width, int height);
void render_hud_draw_string(uint32_t *fb, int w, int h, int x, int y, const char *str, uint32_t color, int scale);

#ifdef __cplusplus
}
#endif

#endif /* RENDER_HUD_H */

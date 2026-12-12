#ifndef AI_COPILOT_PROMPT_BUILDER_H
#define AI_COPILOT_PROMPT_BUILDER_H

#include <stdint.h>
#include <stddef.h>
#include <telemetry_protocol.h>

#ifdef __cplusplus
extern "C" {
#endif

int prompt_builder_create(const telemetry_packet_t *telem, char *out_prompt, size_t max_len);
const char *prompt_builder_dtc_reference(const char *code_or_prompt);

#ifdef __cplusplus
}
#endif

#endif /* AI_COPILOT_PROMPT_BUILDER_H */

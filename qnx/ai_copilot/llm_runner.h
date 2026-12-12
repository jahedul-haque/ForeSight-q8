#ifndef AI_COPILOT_LLM_RUNNER_H
#define AI_COPILOT_LLM_RUNNER_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <qnx_shm_layout.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*token_stream_cb_t)(const char *token, void *user_data);

int llm_runner_init(int n_threads, const char *model_path);
void llm_runner_cleanup(void);
int llm_runner_generate(const char *prompt, token_stream_cb_t cb, void *user_data);
bool llm_runner_generate_local(const char *prompt, char *reply, size_t reply_capacity,
                               token_stream_cb_t stream, void *user_data);
void llm_runner_set_stress_test(bool enable);
bool llm_runner_is_stress_testing(void);

#ifdef __cplusplus
}
#endif

#endif /* AI_COPILOT_LLM_RUNNER_H */

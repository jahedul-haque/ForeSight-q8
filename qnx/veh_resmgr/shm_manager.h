#ifndef VEH_RESMGR_SHM_MANAGER_H
#define VEH_RESMGR_SHM_MANAGER_H

#include <stdint.h>
#include <stdbool.h>
#include <qnx_shm_layout.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int shm_fd;
    veh_shm_data_t *shm_ptr;
#ifdef _WIN32
    void *win_handle;
#endif
} shm_manager_ctx_t;

int shm_manager_init(shm_manager_ctx_t *ctx, bool create);
void shm_manager_close(shm_manager_ctx_t *ctx);
void shm_manager_write_snapshot(shm_manager_ctx_t *ctx, 
                                const telemetry_packet_t *telem, 
                                const telem_jitter_stats_t *jitter);
veh_shm_data_t *shm_manager_get_ptr(shm_manager_ctx_t *ctx);

#ifdef __cplusplus
}
#endif

#endif /* VEH_RESMGR_SHM_MANAGER_H */

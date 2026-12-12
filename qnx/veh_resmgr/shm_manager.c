#include "shm_manager.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#else
#include <windows.h>
#endif

int shm_manager_init(shm_manager_ctx_t *ctx, bool create) {
    if (!ctx) return -1;
    memset(ctx, 0, sizeof(*ctx));
    ctx->shm_fd = -1;

#ifndef _WIN32
    int flags = create ? (O_RDWR | O_CREAT) : O_RDWR;
    int prot = PROT_READ | PROT_WRITE;
    int fd = shm_open(VEH_SHM_NAME, flags, 0666);
    if (fd < 0 && !create) {
        /* Fall back to read-only access for unprivileged cluster_ui or ai_copilot */
        flags = O_RDONLY;
        prot = PROT_READ;
        fd = shm_open(VEH_SHM_NAME, flags, 0444);
    }
    if (fd < 0) {
        perror("[shm_manager] shm_open failed");
        return -1;
    }

    if (create) {
        fchmod(fd, 0666);
        if (ftruncate(fd, sizeof(veh_shm_data_t)) != 0) {
            perror("[shm_manager] ftruncate failed");
            close(fd);
            return -1;
        }
    }

    void *ptr = mmap(NULL, sizeof(veh_shm_data_t), prot, MAP_SHARED, fd, 0);
    if (ptr == MAP_FAILED) {
        perror("[shm_manager] mmap failed");
        close(fd);
        return -1;
    }

    ctx->shm_fd = fd;
    ctx->shm_ptr = (veh_shm_data_t *)ptr;

    if (create) {
        memset(ctx->shm_ptr, 0, sizeof(veh_shm_data_t));
    }
    printf("[shm_manager] POSIX shared memory '%s' mapped at %p\n", VEH_SHM_NAME, ptr);
    return 0;
#else
    const char *mapping_name = "Global\\veh_shm";
    HANDLE hMap = NULL;

    if (create) {
        hMap = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, sizeof(veh_shm_data_t), mapping_name);
        if (!hMap) {
            hMap = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, sizeof(veh_shm_data_t), "Local\\veh_shm");
        }
    } else {
        hMap = OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, mapping_name);
        if (!hMap) {
            hMap = OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, "Local\\veh_shm");
        }
    }

    if (!hMap) {
        fprintf(stderr, "[shm_manager] Windows File Mapping failed: %lu\n", GetLastError());
        return -1;
    }

    void *ptr = MapViewOfFile(hMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(veh_shm_data_t));
    if (!ptr) {
        fprintf(stderr, "[shm_manager] MapViewOfFile failed: %lu\n", GetLastError());
        CloseHandle(hMap);
        return -1;
    }

    ctx->win_handle = (void *)hMap;
    ctx->shm_ptr = (veh_shm_data_t *)ptr;
    if (create) {
        memset(ctx->shm_ptr, 0, sizeof(veh_shm_data_t));
    }
    printf("[shm_manager] Windows shared memory mapped at %p\n", ptr);
    return 0;
#endif
}

void shm_manager_close(shm_manager_ctx_t *ctx) {
    if (!ctx) return;
#ifndef _WIN32
    if (ctx->shm_ptr) {
        munmap(ctx->shm_ptr, sizeof(veh_shm_data_t));
        ctx->shm_ptr = NULL;
    }
    if (ctx->shm_fd >= 0) {
        close(ctx->shm_fd);
        ctx->shm_fd = -1;
    }
#else
    if (ctx->shm_ptr) {
        UnmapViewOfFile(ctx->shm_ptr);
        ctx->shm_ptr = NULL;
    }
    if (ctx->win_handle) {
        CloseHandle((HANDLE)ctx->win_handle);
        ctx->win_handle = NULL;
    }
#endif
}

void shm_manager_write_snapshot(shm_manager_ctx_t *ctx, 
                                const telemetry_packet_t *telem, 
                                const telem_jitter_stats_t *jitter) {
    if (!ctx || !ctx->shm_ptr) return;

    veh_shm_data_t *shm = ctx->shm_ptr;

    /* Begin atomic seqlock write (odd) */
    shm->seqlock++;
#if defined(__GNUC__) || defined(__clang__)
    __sync_synchronize();
#endif

    if (telem) {
        shm->telemetry = *telem;
    }
    if (jitter) {
        shm->jitter = *jitter;
    }

#if defined(__GNUC__) || defined(__clang__)
    __sync_synchronize();
#endif
    /* End atomic seqlock write (even) */
    shm->seqlock++;
}

veh_shm_data_t *shm_manager_get_ptr(shm_manager_ctx_t *ctx) {
    return ctx ? ctx->shm_ptr : NULL;
}

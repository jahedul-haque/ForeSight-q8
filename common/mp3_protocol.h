#ifndef COMMON_MP3_PROTOCOL_H
#define COMMON_MP3_PROTOCOL_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MP3_RESMGR_PATH         "/dev/infotainment_audio"
#define MP3_SHM_NAME            "/mp3_shm"
#define MP3_IPC_NAME            "foresight_mp3_service"

/* User QNX Message Type (> _IO_MAX 0x1FF) */
#define MP3_MSG_TYPE_CMD        0x1002

typedef enum {
    MP3_CMD_NONE     = 0,
    MP3_CMD_PLAY     = 1,
    MP3_CMD_PAUSE    = 2,
    MP3_CMD_TOGGLE   = 3,
    MP3_CMD_NEXT           = 4,
    MP3_CMD_PREV           = 5,
    MP3_CMD_VOL_UP         = 6,
    MP3_CMD_VOL_DOWN       = 7,
    MP3_CMD_STRESS_RESTART = 8
} mp3_cmd_type_t;

typedef enum {
    MP3_STATE_STOPPED = 0,
    MP3_STATE_PLAYING = 1,
    MP3_STATE_PAUSED  = 2
} mp3_play_state_t;

typedef struct {
    uint16_t msg_type;          /* MP3_MSG_TYPE_CMD */
    uint16_t cmd;               /* mp3_cmd_type_t */
    int32_t  arg;
} mp3_cmd_msg_t;

typedef struct {
    volatile uint32_t seqlock;  /* Odd = write in progress, Even = stable */
    uint32_t state;             /* mp3_play_state_t */
    uint32_t track_index;
    uint32_t track_count;
    uint32_t elapsed_sec;
    uint32_t duration_sec;
    uint32_t sample_rate_hz;
    uint32_t channels;
    uint32_t volume_pct;        /* 0 - 100 */
    uint32_t frames_decoded;
    uint32_t audio_hw_active;   /* 1 = SDL2/audio device open, 0 = silent pacing */
    uint32_t service_pid;
    uint32_t priority;          /* e.g. SCHED_RR 8 */
    char     track_name[96];
    uint8_t  spectrum_bars[16]; /* 0 - 100 normalized amplitude */
    uint32_t stress_active;     /* 0 = Normal, 1 = CPU Stress, 2 = Thread Restarting */
    uint32_t restart_count;     /* Incremented when worker thread / service restarts */
    uint32_t worker_tid_seq;    /* Increments on worker thread spawn/restart */
} mp3_shm_data_t;

static inline bool mp3_shm_read(const mp3_shm_data_t *shm, mp3_shm_data_t *dest) {
    if (!shm || !dest) return false;
    for (int retry = 0; retry < 10; retry++) {
        uint32_t s1 = shm->seqlock;
        if (s1 & 1U) continue;
        *dest = *shm;
        uint32_t s2 = shm->seqlock;
        if (s1 == s2) return true;
    }
    return false;
}

#ifdef __cplusplus
}
#endif

#endif /* COMMON_MP3_PROTOCOL_H */

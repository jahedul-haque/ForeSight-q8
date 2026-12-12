#define DR_MP3_IMPLEMENTATION
#include "dr_mp3.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdbool.h>
#include <stdint.h>
#include <signal.h>
#include <math.h>
#include <time.h>
#include <dirent.h>
#include <sys/stat.h>
#include <fcntl.h>

#include <mp3_protocol.h>

#if defined(USE_SDL2_AUDIO)
#include <SDL2/SDL.h>
#endif

#if defined(__QNXNTO__)
#include <errno.h>
#include <unistd.h>
#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <sys/resmgr.h>
#include <sys/iomsg.h>
#elif defined(_WIN32)
#include <winsock2.h>
#include <windows.h>
#else
#include <unistd.h>
#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#endif

#define MAX_TRACKS 32
#define MAX_PATH_LEN 256
#define PCM_CHUNK_FRAMES 1152

static volatile bool g_running = true;
static volatile mp3_play_state_t g_play_state = MP3_STATE_PLAYING;
static volatile int g_track_idx = 0;
static volatile bool g_track_changed = false;
static volatile int g_volume_pct = 75;
static volatile bool g_mp3_stress_requested = false;
static volatile bool g_mp3_stress_running = false;
static volatile uint32_t g_mp3_stress_state = 0; /* 0=Normal, 1=Stress, 2=Restarting */
static volatile uint32_t g_mp3_restart_count = 0;
static volatile uint32_t g_mp3_worker_tid_seq = 1;

static char g_tracks[MAX_TRACKS][MAX_PATH_LEN];
static int g_track_count = 0;
static bool g_has_real_mp3 = false;

static mp3_shm_data_t *g_mp3_shm = NULL;
#if defined(_WIN32)
static HANDLE g_win_map = NULL;
static SOCKET s_udp_srv = INVALID_SOCKET;
#else
static int g_shm_fd = -1;
#endif

#if defined(__QNXNTO__)
static name_attach_t *s_ipc_attach = NULL;
static dispatch_t *s_dpp = NULL;
static int s_resmgr_id = -1;
static resmgr_connect_funcs_t s_connect_funcs;
static resmgr_io_funcs_t s_io_funcs;
static iofunc_attr_t s_attr;
#elif !defined(_WIN32)
static int s_udp_srv = -1;
#endif

static const char *s_demo_titles[3] = {
    "SynthDrive 808 (Builtin Demo)",
    "Night Highway Cruise (Builtin Demo)",
    "QNX Determinism Ambient (Builtin Demo)"
};

static uint64_t get_mp3_time_ms(void) {
#if defined(__QNXNTO__)
    uint64_t nsec = 0;
    ClockTime(CLOCK_MONOTONIC, NULL, &nsec);
    return nsec / 1000000ULL;
#elif defined(_WIN32)
    return (uint64_t)GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL);
#endif
}

static uint32_t get_mp3_pid(void) {
#ifdef _WIN32
    return (uint32_t)GetCurrentProcessId();
#else
    return (uint32_t)getpid();
#endif
}

#ifdef _WIN32
static HANDLE s_mp3_stress_threads[4];
static DWORD WINAPI mp3_stress_worker(LPVOID arg) {
    (void)arg;
    volatile double d = 1.0;
    while (g_mp3_stress_running) {
        for (int i = 0; i < 40000; i++) d = sin(d) * cos(d) + 0.31415;
        Sleep(0);
    }
    return 0;
}
#else
static pthread_t s_mp3_stress_threads[4];
static void *mp3_stress_worker(void *arg) {
    (void)arg;
#if defined(__QNXNTO__) || defined(__linux__)
    struct sched_param param;
    param.sched_priority = 8;
    pthread_setschedparam(pthread_self(), SCHED_RR, &param);
#endif
    volatile double d = 1.0;
    while (g_mp3_stress_running) {
        for (int i = 0; i < 40000; i++) d = sin(d) * cos(d) + 0.31415;
        sched_yield();
    }
    return NULL;
}
#endif

static void mp3_set_stress_workers(bool enable) {
    if (enable && !g_mp3_stress_running) {
        g_mp3_stress_running = true;
        for (int i = 0; i < 4; i++) {
#ifdef _WIN32
            s_mp3_stress_threads[i] = CreateThread(NULL, 0, mp3_stress_worker, NULL, 0, NULL);
#else
            pthread_create(&s_mp3_stress_threads[i], NULL, mp3_stress_worker, NULL);
#endif
        }
        printf("[mp3_service] Low-prio Audio CPU stress workers STARTED (SCHED_RR 8)\n");
    } else if (!enable && g_mp3_stress_running) {
        g_mp3_stress_running = false;
        for (int i = 0; i < 4; i++) {
#ifdef _WIN32
            if (s_mp3_stress_threads[i]) {
                WaitForSingleObject(s_mp3_stress_threads[i], 1000);
                CloseHandle(s_mp3_stress_threads[i]);
                s_mp3_stress_threads[i] = NULL;
            }
#else
            pthread_join(s_mp3_stress_threads[i], NULL);
#endif
        }
        printf("[mp3_service] Audio CPU stress workers stopped -> thread restarted!\n");
    }
}

static void sig_handler(int sig) {
    (void)sig;
    g_running = false;
}

static void set_low_priority(int priority) {
#if defined(__QNXNTO__) || defined(__linux__)
    struct sched_param param;
    param.sched_priority = priority;
    if (pthread_setschedparam(pthread_self(), SCHED_RR, &param) != 0) {
        perror("[mp3_service] Warning: pthread_setschedparam(SCHED_RR) failed");
    } else {
        printf("[mp3_service] Configured at LOW PRIORITY SCHED_RR %d (Non-Safety Infotainment)\n", priority);
    }
#else
    (void)priority;
#endif
}

static int init_mp3_shm(void) {
#ifndef _WIN32
    int fd = shm_open(MP3_SHM_NAME, O_RDWR | O_CREAT, 0666);
    if (fd < 0) {
        perror("[mp3_service] shm_open /mp3_shm failed");
        return -1;
    }
    fchmod(fd, 0666);
    if (ftruncate(fd, sizeof(mp3_shm_data_t)) != 0) {
        perror("[mp3_service] ftruncate /mp3_shm failed");
        close(fd);
        return -1;
    }
    void *ptr = mmap(NULL, sizeof(mp3_shm_data_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (ptr == MAP_FAILED) {
        perror("[mp3_service] mmap /mp3_shm failed");
        close(fd);
        return -1;
    }
    g_shm_fd = fd;
    g_mp3_shm = (mp3_shm_data_t *)ptr;
    uint32_t prev_pid = g_mp3_shm->service_pid;
    uint32_t prev_rst = g_mp3_shm->restart_count;
    uint32_t my_pid = get_mp3_pid();
    memset(g_mp3_shm, 0, sizeof(mp3_shm_data_t));
    if (prev_pid != 0 && prev_pid != my_pid) {
        g_mp3_restart_count = prev_rst + 1U;
    } else {
        g_mp3_restart_count = prev_rst;
    }
    printf("[mp3_service] Isolated SHM '%s' mapped at %p (restarts=%u)\n", MP3_SHM_NAME, ptr, g_mp3_restart_count);
    return 0;
#else
    g_win_map = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, sizeof(mp3_shm_data_t), "Local\\mp3_shm");
    if (!g_win_map) return -1;
    g_mp3_shm = (mp3_shm_data_t *)MapViewOfFile(g_win_map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(mp3_shm_data_t));
    if (!g_mp3_shm) return -1;
    memset(g_mp3_shm, 0, sizeof(mp3_shm_data_t));
    return 0;
#endif
}

static void close_mp3_shm(void) {
#ifndef _WIN32
    if (g_mp3_shm) {
        munmap(g_mp3_shm, sizeof(mp3_shm_data_t));
        g_mp3_shm = NULL;
    }
    if (g_shm_fd >= 0) {
        close(g_shm_fd);
        g_shm_fd = -1;
    }
#else
    if (g_mp3_shm) UnmapViewOfFile(g_mp3_shm);
    if (g_win_map) CloseHandle(g_win_map);
#endif
}

static void scan_mp3_directory(const char *dir_path) {
    DIR *d = opendir(dir_path);
    if (!d) return;

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && g_track_count < MAX_TRACKS) {
        size_t len = strlen(ent->d_name);
        if (len > 4 && strcasecmp(ent->d_name + len - 4, ".mp3") == 0) {
            const char *base = ent->d_name;
            bool dup = false;
            for (int i = 0; i < g_track_count; i++) {
                const char *existing = strrchr(g_tracks[i], '/');
                existing = existing ? (existing + 1) : g_tracks[i];
                if (strcmp(existing, base) == 0) {
                    dup = true;
                    break;
                }
            }
            if (!dup) {
                snprintf(g_tracks[g_track_count], MAX_PATH_LEN, "%s/%s", dir_path, ent->d_name);
                printf("[mp3_service] Found MP3 track [%d]: %s\n", g_track_count, g_tracks[g_track_count]);
                g_track_count++;
                g_has_real_mp3 = true;
            }
        }
    }
    closedir(d);
}

static void apply_command(mp3_cmd_type_t cmd, int32_t arg) {
    switch (cmd) {
        case MP3_CMD_PLAY:
            g_play_state = MP3_STATE_PLAYING;
            break;
        case MP3_CMD_PAUSE:
            g_play_state = MP3_STATE_PAUSED;
            break;
        case MP3_CMD_TOGGLE:
            g_play_state = (g_play_state == MP3_STATE_PLAYING) ? MP3_STATE_PAUSED : MP3_STATE_PLAYING;
            break;
        case MP3_CMD_NEXT:
            if (g_track_count > 0) {
                g_track_idx = (g_track_idx + 1) % g_track_count;
                g_track_changed = true;
                g_play_state = MP3_STATE_PLAYING;
            }
            break;
        case MP3_CMD_PREV:
            if (g_track_count > 0) {
                g_track_idx = (g_track_idx + g_track_count - 1) % g_track_count;
                g_track_changed = true;
                g_play_state = MP3_STATE_PLAYING;
            }
            break;
        case MP3_CMD_VOL_UP:
            g_volume_pct = (g_volume_pct + 10 > 100) ? 100 : (g_volume_pct + 10);
            break;
        case MP3_CMD_VOL_DOWN:
            g_volume_pct = (g_volume_pct - 10 < 0) ? 0 : (g_volume_pct - 10);
            break;
        case MP3_CMD_STRESS_RESTART:
            g_mp3_stress_requested = true;
            break;
        default:
            (void)arg;
            break;
    }
    printf("[mp3_service] Command=%d -> State=%s Track=%d Vol=%d%%\n",
           (int)cmd,
           g_play_state == MP3_STATE_PLAYING ? "PLAYING" : "PAUSED",
           g_track_idx, g_volume_pct);
}

#if defined(__QNXNTO__)
static void handle_text_command(const char *buf) {
    if (!buf) return;
    if (strncmp(buf, "PLAY", 4) == 0) apply_command(MP3_CMD_PLAY, 0);
    else if (strncmp(buf, "PAUSE", 5) == 0) apply_command(MP3_CMD_PAUSE, 0);
    else if (strncmp(buf, "TOGGLE", 6) == 0) apply_command(MP3_CMD_TOGGLE, 0);
    else if (strncmp(buf, "NEXT", 4) == 0) apply_command(MP3_CMD_NEXT, 0);
    else if (strncmp(buf, "PREV", 4) == 0) apply_command(MP3_CMD_PREV, 0);
    else if (strncmp(buf, "VOL:", 4) == 0) {
        int v = atoi(buf + 4);
        if (v < 0) v = 0;
        if (v > 100) v = 100;
        g_volume_pct = v;
    } else if (strncmp(buf, "STRESS", 6) == 0) {
        apply_command(MP3_CMD_STRESS_RESTART, 0);
    }
}

static int mp3_io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb) {
    int status;
    if ((status = iofunc_read_verify(ctp, msg, ocb, NULL)) != EOK) return status;
    if (msg->i.xtype & _IO_XTYPE_MASK) return ENOSYS;
    if (ocb->offset > 0) {
        MsgReply(ctp->rcvid, 0, NULL, 0);
        return _RESMGR_NOREPLY;
    }

    mp3_shm_data_t snap;
    memset(&snap, 0, sizeof(snap));
    if (g_mp3_shm) mp3_shm_read(g_mp3_shm, &snap);

    char out[256];
    int len = snprintf(out, sizeof(out),
        "MP3 Infotainment Service | State: %s | Track: %s (%u/%u) | %u:%02u / %u:%02u | Vol: %u%%\n",
        snap.state == MP3_STATE_PLAYING ? "PLAYING" : "PAUSED",
        snap.track_name, snap.track_index + 1, snap.track_count,
        snap.elapsed_sec / 60, snap.elapsed_sec % 60,
        snap.duration_sec / 60, snap.duration_sec % 60,
        snap.volume_pct);
    if (len < 0) len = 0;

    size_t nbytes = (size_t)len;
    if (msg->i.nbytes < nbytes) nbytes = msg->i.nbytes;
    ocb->offset += (off_t)nbytes;
    MsgReply(ctp->rcvid, (int)nbytes, out, nbytes);
    return _RESMGR_NOREPLY;
}

static int mp3_io_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb) {
    int status;
    if ((status = iofunc_write_verify(ctp, msg, ocb, NULL)) != EOK) return status;

    char buf[128];
    size_t nbytes = msg->i.nbytes;
    if (nbytes >= sizeof(buf)) nbytes = sizeof(buf) - 1;
    resmgr_msgget(ctp, buf, nbytes, sizeof(msg->i));
    buf[nbytes] = '\0';
    handle_text_command(buf);
    _IO_SET_WRITE_NBYTES(ctp, msg->i.nbytes);
    return EOK;
}

static void *resmgr_thread(void *arg) {
    (void)arg;
    resmgr_context_t *ctp = resmgr_context_alloc(s_dpp);
    while (g_running && ctp) {
        ctp = resmgr_block(ctp);
        if (!ctp) break;
        resmgr_handler(ctp);
    }
    if (ctp) resmgr_context_free(ctp);
    return NULL;
}

static void *ipc_server_thread(void *arg) {
    (void)arg;
    union {
        struct _pulse pulse;
        mp3_cmd_msg_t cmd;
        uint16_t type;
    } msg;

    while (g_running && s_ipc_attach) {
        int rcvid = MsgReceive(s_ipc_attach->chid, &msg, sizeof(msg), NULL);
        if (rcvid == -1) continue;
        if (rcvid == 0) {
            if (msg.pulse.code == _PULSE_CODE_DISCONNECT) {
                ConnectDetach(msg.pulse.scoid);
            }
            continue;
        }
        if (msg.type == _IO_CONNECT) {
            MsgReply(rcvid, EOK, NULL, 0);
            continue;
        }
        if (msg.type == MP3_MSG_TYPE_CMD) {
            apply_command((mp3_cmd_type_t)msg.cmd.cmd, msg.cmd.arg);
            MsgReply(rcvid, EOK, NULL, 0);
            continue;
        }
        MsgError(rcvid, ENOSYS);
    }
    return NULL;
}
#endif

static const char *extract_basename(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash ? (slash + 1) : path;
}

static void update_shm_snapshot(const char *track_name, uint32_t elapsed_sec,
                                uint32_t duration_sec, uint32_t sample_rate,
                                uint32_t channels, uint32_t frames_decoded,
                                bool audio_hw_active, const int16_t *pcm, size_t frames) {
    if (!g_mp3_shm) return;

    g_mp3_shm->seqlock++;
#if defined(__GNUC__) || defined(__clang__)
    __sync_synchronize();
#endif

    g_mp3_shm->state = (uint32_t)g_play_state;
    g_mp3_shm->track_index = (uint32_t)g_track_idx;
    g_mp3_shm->track_count = (uint32_t)(g_track_count > 0 ? g_track_count : 1);
    g_mp3_shm->elapsed_sec = elapsed_sec;
    g_mp3_shm->duration_sec = duration_sec;
    g_mp3_shm->sample_rate_hz = sample_rate;
    g_mp3_shm->channels = channels;
    g_mp3_shm->volume_pct = (uint32_t)g_volume_pct;
    g_mp3_shm->frames_decoded = frames_decoded;
    g_mp3_shm->audio_hw_active = audio_hw_active ? 1U : 0U;
    g_mp3_shm->priority = 8U;
#ifndef _WIN32
    g_mp3_shm->service_pid = (uint32_t)getpid();
#else
    g_mp3_shm->service_pid = (uint32_t)GetCurrentProcessId();
#endif
    strncpy(g_mp3_shm->track_name, track_name, sizeof(g_mp3_shm->track_name) - 1);
    g_mp3_shm->track_name[sizeof(g_mp3_shm->track_name) - 1] = '\0';
    g_mp3_shm->stress_active = g_mp3_stress_state;
    g_mp3_shm->restart_count = g_mp3_restart_count;
    g_mp3_shm->worker_tid_seq = g_mp3_worker_tid_seq;

    /* Compute 16 lightweight spectrum energy bars from PCM chunk */
    if (pcm && frames >= 16 && g_play_state == MP3_STATE_PLAYING) {
        size_t stride = frames / 16;
        for (int b = 0; b < 16; b++) {
            uint32_t acc = 0;
            for (size_t s = 0; s < stride; s++) {
                int16_t v = pcm[(b * stride + s) * channels];
                acc += (uint32_t)(v < 0 ? -v : v);
            }
            uint32_t avg = acc / (uint32_t)stride;
            uint32_t pct = (avg * 100U) / 16000U;
            if (pct > 100U) pct = 100U;
            g_mp3_shm->spectrum_bars[b] = (uint8_t)pct;
        }
    } else {
        for (int b = 0; b < 16; b++) {
            g_mp3_shm->spectrum_bars[b] = (g_mp3_shm->spectrum_bars[b] > 8) ? (g_mp3_shm->spectrum_bars[b] - 8) : 0;
        }
    }

#if defined(__GNUC__) || defined(__clang__)
    __sync_synchronize();
#endif
    g_mp3_shm->seqlock++;
}

int main(int argc, char **argv) {
    const char *music_dir = "music";
    const char *single_file = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--dir") == 0 && (i + 1 < argc)) {
            music_dir = argv[++i];
        } else if (strcmp(argv[i], "--file") == 0 && (i + 1 < argc)) {
            single_file = argv[++i];
        } else if (strcmp(argv[i], "--help") == 0) {
            printf("Usage: mp3_service [--dir ./music] [--file track.mp3]\n");
            return 0;
        }
    }

    signal(SIGINT, sig_handler);
    signal(SIGTERM, sig_handler);

    printf("=========================================================\n");
    printf("  QNX SDP 8.0 Low-Priority Infotainment MP3 Service      \n");
    printf("  Priority: SCHED_RR 8 | Partition: infotainment (10%%)   \n");
    printf("  Decoder: dr_mp3 | Isolation: Own Virtual Address Space \n");
    printf("=========================================================\n");

    set_low_priority(8);

    if (init_mp3_shm() != 0) {
        return 1;
    }

    if (single_file) {
        snprintf(g_tracks[0], MAX_PATH_LEN, "%s", single_file);
        g_track_count = 1;
        g_has_real_mp3 = true;
    } else {
        const char *search_dirs[] = {
            music_dir,
            ".",
            "..",
            "../..",
            "music",
            "../music",
            "../../music",
            "/home/qnxuser",
            "/home/qnxuser/music",
            "/home/qnxuser/Music",
            "/data/home/qnxuser",
            "/data/home/qnxuser/music",
            "/data/home/qnxuser/Music",
            "/root",
            "/root/music"
        };
        for (size_t i = 0; i < sizeof(search_dirs) / sizeof(search_dirs[0]); i++) {
            if (search_dirs[i] && search_dirs[i][0] != '\0') {
                scan_mp3_directory(search_dirs[i]);
            }
        }
        /* Also scan parent directory of music_dir (e.g. ~/qnx-mixed-crit-cluster/sample.mp3) */
        if (music_dir && music_dir[0] != '\0') {
            char parent_dir[MAX_PATH_LEN];
            snprintf(parent_dir, sizeof(parent_dir), "%s", music_dir);
            size_t plen = strlen(parent_dir);
            while (plen > 1 && parent_dir[plen - 1] == '/') {
                parent_dir[--plen] = '\0';
            }
            char *last_slash = strrchr(parent_dir, '/');
            if (last_slash && last_slash != parent_dir) {
                *last_slash = '\0';
                scan_mp3_directory(parent_dir);
            }
        }
    }

    if (g_track_count == 0) {
        printf("[mp3_service] No .mp3 files found in '%s'. Using synthesized infotainment demo tracks.\n", music_dir);
        g_track_count = 3;
        g_has_real_mp3 = false;
    }

#if defined(__QNXNTO__)
    s_ipc_attach = name_attach(NULL, MP3_IPC_NAME, 0);
    if (s_ipc_attach) {
        pthread_t ipc_tid;
        pthread_create(&ipc_tid, NULL, ipc_server_thread, NULL);
        printf("[mp3_service] QNX IPC channel attached ('%s')\n", MP3_IPC_NAME);
    }

    s_dpp = dispatch_create();
    if (s_dpp) {
        iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &s_connect_funcs,
                         _RESMGR_IO_NFUNCS, &s_io_funcs);
        s_io_funcs.read = mp3_io_read;
        s_io_funcs.write = mp3_io_write;
        iofunc_attr_init(&s_attr, S_IFCHR | 0666, NULL, NULL);

        s_resmgr_id = resmgr_attach(s_dpp, NULL, MP3_RESMGR_PATH, _FTYPE_ANY, 0,
                                    &s_connect_funcs, &s_io_funcs, &s_attr);
        if (s_resmgr_id != -1) {
            pthread_t res_tid;
            pthread_create(&res_tid, NULL, resmgr_thread, NULL);
            printf("[mp3_service] Resource manager attached at %s\n", MP3_RESMGR_PATH);
        }
    }
#elif defined(_WIN32)
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    s_udp_srv = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s_udp_srv != INVALID_SOCKET) {
        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons(45121);
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bind(s_udp_srv, (struct sockaddr *)&addr, sizeof(addr));
        u_long nb = 1;
        ioctlsocket(s_udp_srv, FIONBIO, &nb);
    }
#endif

    bool audio_hw_active = false;
#if defined(USE_SDL2_AUDIO)
    SDL_AudioDeviceID audio_dev = 0;
    uint32_t active_rate = 44100;
    uint8_t active_ch = 2;
    if (SDL_Init(SDL_INIT_AUDIO) == 0) {
        SDL_AudioSpec want, have;
        SDL_zero(want);
        want.freq = 44100;
        want.format = AUDIO_S16SYS;
        want.channels = 2;
        want.samples = 1024;
        audio_dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
        const char *driver = SDL_GetCurrentAudioDriver();
        if (audio_dev > 0) {
            SDL_PauseAudioDevice(audio_dev, 0);
            audio_hw_active = true;
            active_rate = (uint32_t)have.freq;
            active_ch = have.channels;
            fprintf(stderr, "[mp3_service] SDL2 Audio opened (%u Hz, %u ch; driver: %s)\n",
                    active_rate, active_ch, driver ? driver : "unknown");
        } else {
            fprintf(stderr, "[mp3_service] SDL audio open failed (driver: %s): %s\n",
                    driver ? driver : "unknown", SDL_GetError());
        }
    } else {
        fprintf(stderr, "[mp3_service] SDL audio initialization failed: %s\n", SDL_GetError());
    }
#else
    fprintf(stderr, "[mp3_service] SDL2 audio was disabled at build time; using timed playback\n");
    uint32_t active_rate = 44100;
    uint8_t active_ch = 2;
#endif

    int16_t pcm_buf[PCM_CHUNK_FRAMES * 2];
    drmp3 mp3;
    bool mp3_open = false;
    uint64_t played_frames = 0;
    uint32_t frames_decoded = 0;
    uint32_t track_sample_rate = active_rate;
    uint32_t track_channels = active_ch;
    uint32_t track_duration_sec = 180;
    float synth_phase = 0.0f;
    bool stress_cycle_active = false;
    uint64_t stress_start_ms = 0;

    while (g_running) {
#if defined(_WIN32)
        if (s_udp_srv != INVALID_SOCKET) {
            mp3_cmd_msg_t cmsg;
            while (recvfrom(s_udp_srv, (char *)&cmsg, sizeof(cmsg), 0, NULL, NULL) == sizeof(cmsg)) {
                if (cmsg.msg_type == MP3_MSG_TYPE_CMD) {
                    apply_command((mp3_cmd_type_t)cmsg.cmd, cmsg.arg);
                }
            }
        }
#endif

        const char *cur_title = g_has_real_mp3 ? extract_basename(g_tracks[g_track_idx]) : s_demo_titles[g_track_idx % 3];

        if (g_mp3_stress_requested && !stress_cycle_active) {
            g_mp3_stress_requested = false;
            stress_cycle_active = true;
            stress_start_ms = get_mp3_time_ms();
            g_mp3_stress_state = 1;
            mp3_set_stress_workers(true);
        }

        if (stress_cycle_active && (get_mp3_time_ms() - stress_start_ms) >= 1800ULL) {
            uint32_t cur_elapsed = (track_sample_rate > 0) ? (uint32_t)(played_frames / track_sample_rate) : 0;
            g_mp3_stress_state = 2; /* Restarting audio worker thread */
            update_shm_snapshot(cur_title, cur_elapsed, track_duration_sec, track_sample_rate,
                                track_channels, frames_decoded, audio_hw_active, NULL, 0);
            mp3_set_stress_workers(false);
#ifdef _WIN32
            Sleep(220);
#else
            usleep(220000);
#endif
            g_mp3_restart_count++;
            g_mp3_worker_tid_seq++;
            g_mp3_stress_state = 0;
            stress_cycle_active = false;
            printf("[mp3_service] WATCHDOG: Audio thread restarted (#%u, gen=%u)\n",
                   g_mp3_restart_count, g_mp3_worker_tid_seq);
        }

        if (g_track_changed) {
            if (mp3_open) {
                drmp3_uninit(&mp3);
                mp3_open = false;
            }
#if defined(USE_SDL2_AUDIO)
            if (audio_hw_active) SDL_ClearQueuedAudio(audio_dev);
#endif
            played_frames = 0;
            g_track_changed = false;
        }

        cur_title = g_has_real_mp3 ? extract_basename(g_tracks[g_track_idx]) : s_demo_titles[g_track_idx % 3];

        if (g_has_real_mp3 && !mp3_open) {
            if (drmp3_init_file(&mp3, g_tracks[g_track_idx], NULL)) {
                mp3_open = true;
                track_sample_rate = mp3.sampleRate;
                track_channels = mp3.channels;
                drmp3_uint64 total = drmp3_get_pcm_frame_count(&mp3);
                track_duration_sec = (track_sample_rate > 0) ? (uint32_t)(total / track_sample_rate) : 180;
                printf("[mp3_service] Playing MP3: %s (%u Hz, %u ch, %us)\n",
                       cur_title, track_sample_rate, track_channels, track_duration_sec);
            } else {
                fprintf(stderr, "[mp3_service] Failed to open '%s', falling back to demo synth\n", g_tracks[g_track_idx]);
                g_has_real_mp3 = false;
            }
        }

        if (g_play_state == MP3_STATE_PLAYING) {
            size_t got_frames = 0;
            if (mp3_open) {
                drmp3_uint64 rd = drmp3_read_pcm_frames_s16(&mp3, PCM_CHUNK_FRAMES, pcm_buf);
                if (rd == 0) {
                    /* Track ended -> advance to next track */
                    g_track_idx = (g_track_idx + 1) % g_track_count;
                    g_track_changed = true;
                    continue;
                }
                got_frames = (size_t)rd;
            } else {
                /* Gentle automotive infotainment ambient chord synth */
                const float chords[3][3] = {
                    {220.0f, 277.18f, 329.63f},
                    {196.0f, 246.94f, 293.66f},
                    {174.61f, 220.0f, 261.63f}
                };
                const float *c = chords[g_track_idx % 3];
                for (int i = 0; i < PCM_CHUNK_FRAMES; i++) {
                    float t = synth_phase / (float)active_rate;
                    float env = 0.35f + 0.25f * sinf(t * 2.5f);
                    float sample = 0.08f * env * (sinf(6.28318f * c[0] * t) +
                                                  0.7f * sinf(6.28318f * c[1] * t) +
                                                  0.5f * sinf(6.28318f * c[2] * t));
                    int16_t s16 = (int16_t)(sample * 32767.0f);
                    pcm_buf[i * 2] = s16;
                    pcm_buf[i * 2 + 1] = s16;
                    synth_phase += 1.0f;
                }
                got_frames = PCM_CHUNK_FRAMES;
                track_sample_rate = active_rate;
                track_channels = 2;
                track_duration_sec = 180;
                if (played_frames >= (uint64_t)track_duration_sec * track_sample_rate) {
                    g_track_idx = (g_track_idx + 1) % g_track_count;
                    played_frames = 0;
                }
            }

            /* Apply software volume scaling */
            float vol_scale = (float)g_volume_pct / 100.0f;
            size_t total_samples = got_frames * (track_channels > 2 ? 2 : track_channels);
            for (size_t i = 0; i < total_samples; i++) {
                pcm_buf[i] = (int16_t)((float)pcm_buf[i] * vol_scale);
            }

#if defined(USE_SDL2_AUDIO)
            if (audio_hw_active) {
                static int s_queue_stalls = 0;
                uint32_t max_q = active_rate * 2U * 2U / 4U;
                int waited_ms = 0;
                while (g_running && SDL_GetQueuedAudioSize(audio_dev) > max_q && waited_ms < 150) {
#ifdef _WIN32
                    Sleep(10);
#else
                    usleep(10000);
#endif
                    waited_ms += 10;
                }
                if (SDL_GetQueuedAudioSize(audio_dev) > max_q) {
                    s_queue_stalls++;
                    if (s_queue_stalls >= 8) {
                        fprintf(stderr, "[mp3_service] Audio sink stalled (no HW drain); switching to timed stream fallback\n");
                        SDL_ClearQueuedAudio(audio_dev);
                        SDL_CloseAudioDevice(audio_dev);
                        audio_hw_active = false;
                    }
                } else {
                    s_queue_stalls = 0;
                    Uint32 bytes = (Uint32)(got_frames * track_channels * sizeof(int16_t));
                    if (SDL_QueueAudio(audio_dev, pcm_buf, bytes) < 0) {
                        fprintf(stderr, "[mp3_service] SDL audio queue failed: %s; using timed playback\n",
                                SDL_GetError());
                        SDL_CloseAudioDevice(audio_dev);
                        audio_hw_active = false;
                    }
                }
            } else
#endif
            {
                uint32_t chunk_us = (track_sample_rate > 0) ? (uint32_t)((got_frames * 1000000ULL) / track_sample_rate) : 26000U;
#ifdef _WIN32
                Sleep(chunk_us / 1000U);
#else
                usleep(chunk_us);
#endif
            }

            played_frames += got_frames;
            frames_decoded++;
            uint32_t elapsed = (track_sample_rate > 0) ? (uint32_t)(played_frames / track_sample_rate) : 0;
            update_shm_snapshot(cur_title, elapsed, track_duration_sec, track_sample_rate,
                                track_channels, frames_decoded, audio_hw_active, pcm_buf, got_frames);
        } else {
            uint32_t elapsed = (track_sample_rate > 0) ? (uint32_t)(played_frames / track_sample_rate) : 0;
            update_shm_snapshot(cur_title, elapsed, track_duration_sec, track_sample_rate,
                                track_channels, frames_decoded, audio_hw_active, NULL, 0);
#ifdef _WIN32
            Sleep(50);
#else
            usleep(50000);
#endif
        }
    }

    printf("[mp3_service] Shutting down...\n");
    mp3_set_stress_workers(false);
    if (mp3_open) drmp3_uninit(&mp3);
#if defined(USE_SDL2_AUDIO)
    if (audio_hw_active) SDL_CloseAudioDevice(audio_dev);
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
#endif
#if defined(__QNXNTO__)
    if (s_ipc_attach) name_detach(s_ipc_attach, 0);
    if (s_dpp) {
        if (s_resmgr_id >= 0) resmgr_detach(s_dpp, s_resmgr_id, _RESMGR_DETACH_ALL);
        dispatch_destroy(s_dpp);
    }
#elif defined(_WIN32)
    if (s_udp_srv != INVALID_SOCKET) closesocket(s_udp_srv);
    WSACleanup();
#endif
    close_mp3_shm();
    return 0;
}

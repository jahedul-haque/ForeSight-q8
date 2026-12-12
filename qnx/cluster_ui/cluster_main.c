#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <signal.h>
#include <time.h>
#include <fcntl.h>

#include "cluster_ui.h"
#include "render_gauges.h"
#include "render_hud.h"
#include "ai_panel.h"
#include "infotainment_panel.h"
#include "spi_display.h"
#include "../veh_resmgr/shm_manager.h"

#if defined(USE_SDL2)
#include <SDL2/SDL.h>
#elif defined(USE_QNX_SCREEN)
#include <screen/screen.h>
#endif

#if defined(__QNXNTO__)
#include <errno.h>
#include <unistd.h>
#include <pthread.h>
#include <sched.h>
#include <devctl.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/dispatch.h>
#include <sys/iomsg.h>
#include <sys/procfs.h>
#include <sys/syspage.h>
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

int write_cockpit_snapshot(const char *path);

static volatile bool g_running = true;

/* Shared LiDAR IPC alert state updated by high-priority receiver thread */
static lidar_alert_msg_t g_lidar_latest;
static volatile uint64_t g_lidar_last_rx_ns = 0;
static volatile uint32_t g_lidar_rx_count = 0;

#if defined(__QNXNTO__)
static pthread_mutex_t g_lidar_lock = PTHREAD_MUTEX_INITIALIZER;
static name_attach_t *s_ui_attach = NULL;
static int s_mp3_coid = -1;
static int s_ai_coid = -1;
#elif defined(_WIN32)
static CRITICAL_SECTION g_lidar_cs;
static SOCKET s_lidar_udp = INVALID_SOCKET;
static SOCKET s_mp3_udp = INVALID_SOCKET;
static SOCKET s_ai_udp = INVALID_SOCKET;
#else
static pthread_mutex_t g_lidar_lock = PTHREAD_MUTEX_INITIALIZER;
static int s_lidar_udp = -1;
static int s_mp3_udp = -1;
static int s_ai_udp = -1;
#endif

static void lock_lidar(void) {
#if defined(_WIN32)
    EnterCriticalSection(&g_lidar_cs);
#else
    pthread_mutex_lock(&g_lidar_lock);
#endif
}

static void unlock_lidar(void) {
#if defined(_WIN32)
    LeaveCriticalSection(&g_lidar_cs);
#else
    pthread_mutex_unlock(&g_lidar_lock);
#endif
}

/* Background 2 Hz process CPU% and RSS memory monitor (never blocks 60 FPS FIFO 40 UI) */
static uint64_t get_time_ns(void);
static uint32_t s_mon_pids[SVC_IDX_COUNT];
static service_proc_metrics_t s_mon_metrics[SVC_IDX_COUNT];
static float s_mon_total_cpu = 0.0f;
static float s_mon_total_mem = 0.0f;
#if defined(_WIN32)
static CRITICAL_SECTION s_mon_cs;
#else
static pthread_mutex_t s_mon_lock = PTHREAD_MUTEX_INITIALIZER;
#endif

static bool try_lock_mon(void) {
#if defined(_WIN32)
    return TryEnterCriticalSection(&s_mon_cs) != 0;
#else
    return pthread_mutex_trylock(&s_mon_lock) == 0;
#endif
}

static void lock_mon(void) {
#if defined(_WIN32)
    EnterCriticalSection(&s_mon_cs);
#else
    pthread_mutex_lock(&s_mon_lock);
#endif
}

static void unlock_mon(void) {
#if defined(_WIN32)
    LeaveCriticalSection(&s_mon_cs);
#else
    pthread_mutex_unlock(&s_mon_lock);
#endif
}

static bool sample_process_usage(uint32_t pid, uint64_t *out_cpu_ns, uint64_t *out_mem_bytes) {
    if (pid == 0 || !out_cpu_ns || !out_mem_bytes) return false;
#if defined(__QNXNTO__)
    char path[64];
    snprintf(path, sizeof(path), "/proc/%u/as", pid);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return false;

    procfs_info pinfo;
    memset(&pinfo, 0, sizeof(pinfo));
    bool ok = (devctl(fd, DCMD_PROC_INFO, &pinfo, sizeof(pinfo), NULL) == EOK);
    if (ok) {
        *out_cpu_ns = (uint64_t)pinfo.utime + (uint64_t)pinfo.stime;
        *out_mem_bytes = (uint64_t)pinfo.private_mem;

        procfs_asinfo asinfo;
        memset(&asinfo, 0, sizeof(asinfo));
        if (devctl(fd, DCMD_PROC_ASINFO, &asinfo, sizeof(asinfo), NULL) == EOK) {
            if (asinfo.rss > 0) {
                *out_mem_bytes = (uint64_t)asinfo.rss;
            } else if ((asinfo.map_private + asinfo.map_shared) > 0) {
                *out_mem_bytes = (uint64_t)(asinfo.map_private + asinfo.map_shared);
            }
        }
    }
    close(fd);
    return ok;
#elif defined(_WIN32)
    typedef struct {
        DWORD cb;
        DWORD PageFaultCount;
        SIZE_T PeakWorkingSetSize;
        SIZE_T WorkingSetSize;
        SIZE_T QuotaPeakPagedPoolUsage;
        SIZE_T QuotaPagedPoolUsage;
        SIZE_T QuotaPeakNonPagedPoolUsage;
        SIZE_T QuotaNonPagedPoolUsage;
        SIZE_T PagefileUsage;
        SIZE_T PeakPagefileUsage;
    } WIN_PMC;
    typedef BOOL (WINAPI *PFN_GPMI)(HANDLE, WIN_PMC *, DWORD);
    static PFN_GPMI pGpmi = NULL;
    static bool gpmi_init = false;
    if (!gpmi_init) {
        pGpmi = (PFN_GPMI)(void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "K32GetProcessMemoryInfo");
        gpmi_init = true;
    }

    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
    if (!hProc) return false;
    FILETIME ft_c, ft_e, ft_k, ft_u;
    bool ok = false;
    if (GetProcessTimes(hProc, &ft_c, &ft_e, &ft_k, &ft_u)) {
        ULARGE_INTEGER k, u;
        k.LowPart = ft_k.dwLowDateTime; k.HighPart = ft_k.dwHighDateTime;
        u.LowPart = ft_u.dwLowDateTime; u.HighPart = ft_u.dwHighDateTime;
        *out_cpu_ns = (k.QuadPart + u.QuadPart) * 100ULL;
        ok = true;
    }
    *out_mem_bytes = 0;
    if (pGpmi) {
        WIN_PMC pmc;
        memset(&pmc, 0, sizeof(pmc));
        pmc.cb = sizeof(pmc);
        if (pGpmi(hProc, &pmc, sizeof(pmc))) {
            *out_mem_bytes = (uint64_t)pmc.WorkingSetSize;
        }
    }
    CloseHandle(hProc);
    return ok;
#else
    (void)pid;
    return false;
#endif
}

static uint32_t get_soc_cpu_count(void) {
#if defined(__QNXNTO__)
    return (_syspage_ptr && _syspage_ptr->num_cpu > 0) ? (uint32_t)_syspage_ptr->num_cpu : 4U;
#elif defined(_WIN32)
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    return (si.dwNumberOfProcessors > 0) ? (uint32_t)si.dwNumberOfProcessors : 1U;
#else
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return (n > 0) ? (uint32_t)n : 1U;
#endif
}

static void run_proc_monitor_iteration(uint32_t prev_pids[SVC_IDX_COUNT],
                                       uint64_t prev_cpu_ns[SVC_IDX_COUNT],
                                       uint64_t prev_wall_ns[SVC_IDX_COUNT]) {
    uint32_t target_pids[SVC_IDX_COUNT];
    lock_mon();
    memcpy(target_pids, s_mon_pids, sizeof(target_pids));
    unlock_mon();

    service_proc_metrics_t local[SVC_IDX_COUNT];
    memset(local, 0, sizeof(local));
    float tot_cpu = 0.0f;
    float tot_mem = 0.0f;
    uint32_t ncpu = get_soc_cpu_count();

    for (int i = 0; i < SVC_IDX_COUNT; i++) {
        uint32_t pid = target_pids[i];
        local[i].pid = pid;
        if (pid == 0) {
            prev_pids[i] = 0;
            continue;
        }
        uint64_t cpu_ns = 0, mem_bytes = 0;
        uint64_t wall_ns = get_time_ns();
        if (sample_process_usage(pid, &cpu_ns, &mem_bytes)) {
            local[i].valid = true;
            local[i].mem_mb = (float)mem_bytes / (1024.0f * 1024.0f);
            if (prev_pids[i] == pid && prev_wall_ns[i] > 0 && wall_ns > prev_wall_ns[i] && cpu_ns >= prev_cpu_ns[i]) {
                float pct = (100.0f * (float)(cpu_ns - prev_cpu_ns[i])) /
                            ((float)(wall_ns - prev_wall_ns[i]) * (float)ncpu);
                if (pct < 0.0f) pct = 0.0f;
                if (pct > 100.0f) pct = 100.0f;
                local[i].cpu_pct = pct;
            }
            prev_pids[i] = pid;
            prev_cpu_ns[i] = cpu_ns;
            prev_wall_ns[i] = wall_ns;
            tot_cpu += local[i].cpu_pct;
            tot_mem += local[i].mem_mb;
        } else {
            prev_pids[i] = 0;
        }
    }

    if (tot_cpu > 100.0f) tot_cpu = 100.0f;
    lock_mon();
    memcpy(s_mon_metrics, local, sizeof(local));
    s_mon_total_cpu = tot_cpu;
    s_mon_total_mem = tot_mem;
    unlock_mon();
}

#if defined(_WIN32)
static DWORD WINAPI proc_monitor_thread(LPVOID arg) {
    (void)arg;
    uint32_t pp[SVC_IDX_COUNT] = {0};
    uint64_t pc[SVC_IDX_COUNT] = {0}, pw[SVC_IDX_COUNT] = {0};
    while (g_running) {
        run_proc_monitor_iteration(pp, pc, pw);
        Sleep(500);
    }
    return 0;
}
#else
static void *proc_monitor_thread(void *arg) {
    (void)arg;
#if defined(__QNXNTO__) || defined(__linux__)
    struct sched_param param;
    param.sched_priority = 12; /* Low-overhead background sampler (< 60 FPS UI FIFO 40) */
    pthread_setschedparam(pthread_self(), SCHED_RR, &param);
#endif
    uint32_t pp[SVC_IDX_COUNT] = {0};
    uint64_t pc[SVC_IDX_COUNT] = {0}, pw[SVC_IDX_COUNT] = {0};
    while (g_running) {
        run_proc_monitor_iteration(pp, pc, pw);
        usleep(500000);
    }
    return NULL;
}
#endif

static void sig_handler(int sig) {
    (void)sig;
    g_running = false;
}

static uint64_t get_time_ns(void) {
#if defined(__QNXNTO__)
    uint64_t nsec;
    ClockTime(CLOCK_MONOTONIC, NULL, &nsec);
    return nsec;
#elif defined(_WIN32)
    static LARGE_INTEGER freq;
    static BOOL init = FALSE;
    if (!init) {
        QueryPerformanceFrequency(&freq);
        init = TRUE;
    }
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (uint64_t)((c.QuadPart * 1000000000ULL) / freq.QuadPart);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
#endif
}

static void set_realtime_priority(int priority) {
#if defined(__QNXNTO__) || defined(__linux__)
    struct sched_param param;
    param.sched_priority = priority;
    if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &param) != 0) {
        perror("[cluster_ui] Warning: pthread_setschedparam(SCHED_FIFO) failed");
    } else {
        printf("[cluster_ui] Thread elevated to SCHED_FIFO Priority %d\n", priority);
    }
#else
    (void)priority;
#endif
}

/* Open isolated SHM strictly read-only so UI cannot corrupt audio or distance services */
static const void *try_map_shm_readonly(const char *posix_name, const char *win_name, size_t sz) {
#ifndef _WIN32
    (void)win_name;
    int fd = shm_open(posix_name, O_RDONLY, 0444);
    if (fd < 0) return NULL;
    void *ptr = mmap(NULL, sz, PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (ptr == MAP_FAILED) return NULL;
    printf("[cluster_ui] Connected read-only to isolated SHM '%s'\n", posix_name);
    return ptr;
#else
    (void)posix_name;
    HANDLE hMap = OpenFileMappingA(FILE_MAP_READ, FALSE, win_name);
    if (!hMap) return NULL;
    void *ptr = MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, sz);
    if (!ptr) {
        CloseHandle(hMap);
        return NULL;
    }
    return ptr;
#endif
}

/* Send non-blocking / bounded media command to isolated low-priority mp3_service */
__attribute__((unused)) static void send_mp3_command(mp3_cmd_type_t cmd) {
    mp3_cmd_msg_t msg;
    msg.msg_type = MP3_MSG_TYPE_CMD;
    msg.cmd = (uint16_t)cmd;
    msg.arg = 0;

#if defined(__QNXNTO__)
    if (s_mp3_coid < 0) {
        s_mp3_coid = name_open(MP3_IPC_NAME, 0);
        if (s_mp3_coid < 0) return;
    }
    /* Bound IPC send/reply wait to 5 ms so low-priority mp3_service can NEVER block UI */
    uint64_t timeout_ns = 5000000ULL;
    TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &timeout_ns, NULL);
    if (MsgSend(s_mp3_coid, &msg, sizeof(msg), NULL, 0) == -1) {
        name_close(s_mp3_coid);
        s_mp3_coid = -1;
    }
#elif defined(_WIN32)
    if (s_mp3_udp == INVALID_SOCKET) {
        s_mp3_udp = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    }
    if (s_mp3_udp != INVALID_SOCKET) {
        struct sockaddr_in dst;
        memset(&dst, 0, sizeof(dst));
        dst.sin_family = AF_INET;
        dst.sin_port = htons(45121);
        dst.sin_addr.s_addr = inet_addr("127.0.0.1");
        sendto(s_mp3_udp, (const char *)&msg, sizeof(msg), 0, (struct sockaddr *)&dst, sizeof(dst));
    }
#else
    if (s_mp3_udp < 0) {
        s_mp3_udp = socket(AF_INET, SOCK_DGRAM, 0);
    }
    if (s_mp3_udp >= 0) {
        struct sockaddr_in dst;
        memset(&dst, 0, sizeof(dst));
        dst.sin_family = AF_INET;
        dst.sin_port = htons(45121);
        dst.sin_addr.s_addr = inet_addr("127.0.0.1");
        sendto(s_mp3_udp, &msg, sizeof(msg), 0, (struct sockaddr *)&dst, sizeof(dst));
    }
#endif
}

/* Bench helper: toggle simulated close obstacle via /dev/lidar_proximity */
__attribute__((unused)) static void send_lidar_bench_trigger(bool close_active) {
#if defined(__QNXNTO__)
    int fd = open(LIDAR_RESMGR_PATH, O_WRONLY | O_NONBLOCK);
    if (fd >= 0) {
        const char *cmd = close_active ? "DIST:210\n" : "DIST:AUTO\n";
        (void)write(fd, cmd, strlen(cmd));
        close(fd);
    }
#else
    (void)close_active;
#endif
}

/* Shared IPC/UDP helper for on-demand AI ([A]) and CPU stress restart ([S]) */
__attribute__((unused)) static void send_ai_msg(cluster_state_t *state, uint16_t msg_type, uint32_t seq) {
    ai_analyze_msg_t msg;
    msg.msg_type = msg_type;
    msg.fault_override = state ? (uint16_t)state->selected_fault : 0;
    msg.request_seq = seq;

#if defined(__QNXNTO__)
    if (s_ai_coid < 0) {
        s_ai_coid = name_open(AI_IPC_NAME, 0);
    }
    if (s_ai_coid >= 0) {
        uint64_t timeout_ns = 5000000ULL;
        TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &timeout_ns, NULL);
        if (MsgSend(s_ai_coid, &msg, sizeof(msg), NULL, 0) == -1) {
            name_close(s_ai_coid);
            s_ai_coid = -1;
        }
    }
#elif defined(_WIN32)
    if (s_ai_udp == INVALID_SOCKET) {
        s_ai_udp = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    }
    if (s_ai_udp != INVALID_SOCKET) {
        struct sockaddr_in dst;
        memset(&dst, 0, sizeof(dst));
        dst.sin_family = AF_INET;
        dst.sin_port = htons(45122);
        dst.sin_addr.s_addr = inet_addr("127.0.0.1");
        sendto(s_ai_udp, (const char *)&msg, sizeof(msg), 0, (struct sockaddr *)&dst, sizeof(dst));
    }
#else
    if (s_ai_udp < 0) {
        s_ai_udp = socket(AF_INET, SOCK_DGRAM, 0);
    }
    if (s_ai_udp >= 0) {
        struct sockaddr_in dst;
        memset(&dst, 0, sizeof(dst));
        dst.sin_family = AF_INET;
        dst.sin_port = htons(45122);
        dst.sin_addr.s_addr = inet_addr("127.0.0.1");
        sendto(s_ai_udp, &msg, sizeof(msg), 0, (struct sockaddr *)&dst, sizeof(dst));
    }
#endif
}

/* On-demand AI Co-Pilot invocation triggered ONLY by keyboard [A] button */
__attribute__((unused)) static void send_ai_analyze_request(cluster_state_t *state) {
    if (!state) return;
    state->ai_call_count++;
    send_ai_msg(state, AI_MSG_TYPE_ANALYZE, state->ai_call_count);
    printf("[cluster_ui] Key [A]: Requested AI Assistant Diagnosis (Call #%u, Fault=%d)\n",
           state->ai_call_count, state->selected_fault);
}

/* Stress low-priority AI CPU -> watchdog thread restart triggered by keyboard [S] button */
__attribute__((unused)) static void send_ai_stress_restart(cluster_state_t *state) {
    if (!state) return;
    send_ai_msg(state, AI_MSG_TYPE_STRESS_RESTART, 0);
}

/* Unified cockpit keyboard handler for SDL2 and QNX Screen */
__attribute__((unused)) static void handle_key_action(cluster_state_t *state, int key) {
    if (!state) return;
    if (key >= 'A' && key <= 'Z') key += 32;
    switch (key) {
        case 's':
            printf("[cluster_ui] Key [S]: Stress AI CPU -> triggering thread watchdog restart\n");
            send_ai_stress_restart(state);
            break;
        case 'k':
            printf("[cluster_ui] Key [K]: Stress Audio CPU -> triggering thread watchdog restart\n");
            send_mp3_command(MP3_CMD_STRESS_RESTART);
            break;
        case 'm': {
            if (!(state->current_telem.flags & TELEM_FLAG_SIM_ACTIVE)) {
                puts("[cluster_ui] Fault injection requires simulated ECU telemetry.");
                break;
            }
            state->selected_fault = (state->selected_fault + 1) % 4;
            const char *f_names[] = {"NORMAL (Clear)", "ECU FAULT: P0300 Misfire",
                                     "ECU FAULT: P0117 Coolant Sensor Circuit Low", "ECU: Harsh Braking (-0.78g)"};
            printf("[cluster_ui] Key [M]: %s\n", f_names[state->selected_fault]);
            break;
        }
        case 'a':
            send_ai_analyze_request(state);
            break;
        case 'z':
            state->ai_call_count++;
            send_ai_msg(state, AI_MSG_TYPE_MAINTENANCE, state->ai_call_count);
            puts("[cluster_ui] Key [Z]: Requested Foresight maintenance check");
            break;
        case 'p':
            send_mp3_command(MP3_CMD_TOGGLE);
            break;
        case 'n':
            send_mp3_command(MP3_CMD_NEXT);
            break;
        case '=':
        case '+':
        case ']':
            send_mp3_command(MP3_CMD_VOL_UP);
            break;
        case '-':
        case '[':
            send_mp3_command(MP3_CMD_VOL_DOWN);
            break;
        case 'd':
        case 'l':
            state->lidar_sim_close_active = !state->lidar_sim_close_active;
            printf("[cluster_ui] Key [%c]: Distance Sensor Test Trigger %s\n",
                   (char)(key - 32), state->lidar_sim_close_active ? "ON (210mm)" : "AUTO");
            send_lidar_bench_trigger(state->lidar_sim_close_active);
            break;
        case 'q':
        case 27:
            g_running = false;
            break;
        default:
            break;
    }
}

#if defined(__QNXNTO__)
static void *lidar_ipc_rx_thread(void *arg) {
    (void)arg;
    set_realtime_priority(45);

    s_ui_attach = name_attach(NULL, CLUSTER_UI_IPC_NAME, 0);
    if (!s_ui_attach) {
        perror("[cluster_ui] name_attach failed for LiDAR IPC");
        return NULL;
    }
    printf("[cluster_ui] High-priority LiDAR IPC listener attached ('%s', FIFO 45)\n", CLUSTER_UI_IPC_NAME);

    union {
        struct _pulse pulse;
        lidar_alert_msg_t alert;
        uint16_t type;
    } msg;

    while (g_running) {
        int rcvid = MsgReceive(s_ui_attach->chid, &msg, sizeof(msg), NULL);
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

        if (msg.type == LIDAR_MSG_TYPE_TOO_CLOSE) {
            uint64_t now_ns = get_time_ns();
            lock_lidar();
            g_lidar_latest = msg.alert;
            g_lidar_last_rx_ns = now_ns;
            g_lidar_rx_count++;
            unlock_lidar();
            MsgReply(rcvid, EOK, NULL, 0);
            continue;
        }

        MsgError(rcvid, ENOSYS);
    }

    name_detach(s_ui_attach, 0);
    s_ui_attach = NULL;
    return NULL;
}
#elif defined(_WIN32)
static DWORD WINAPI lidar_ipc_rx_thread(LPVOID arg) {
    (void)arg;
    s_lidar_udp = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s_lidar_udp == INVALID_SOCKET) return 0;

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(45120);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(s_lidar_udp, (struct sockaddr *)&addr, sizeof(addr));

    lidar_alert_msg_t alert;
    while (g_running) {
        int n = recvfrom(s_lidar_udp, (char *)&alert, sizeof(alert), 0, NULL, NULL);
        if (n == (int)sizeof(alert) && alert.msg_type == LIDAR_MSG_TYPE_TOO_CLOSE) {
            uint64_t now_ns = get_time_ns();
            lock_lidar();
            g_lidar_latest = alert;
            g_lidar_last_rx_ns = now_ns;
            g_lidar_rx_count++;
            unlock_lidar();
        }
    }
    return 0;
}
#endif

int main(int argc, char **argv) {
    if (argc == 3 && strcmp(argv[1], "--snapshot") == 0) {
        return write_cockpit_snapshot(argv[2]);
    }

    bool benchmark_mode = false;
    uint32_t target_frames = 0;
    uint32_t target_fps = 30;
    bool use_spi = false;
    bool no_spi = false;
    bool spi_only = false;
    spi_display_cfg_t spi_cfg = {
        .spi_dev = "/dev/io-spi/spi0/dev0",
        .dc_gpio = 25,
        .rst_gpio = 24,
        .bl_gpio = 18,
        .clock_hz = 32000000U,
        .rotate_180 = false
    };

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--benchmark") == 0 && (i + 1 < argc)) {
            benchmark_mode = true;
            target_frames = (uint32_t)atoi(argv[++i]);
        } else if (strcmp(argv[i], "--fps") == 0 && (i + 1 < argc)) {
            int f = atoi(argv[++i]);
            if (f >= 10 && f <= 60) target_fps = (uint32_t)f;
        } else if (strcmp(argv[i], "--spi") == 0) {
            use_spi = true;
            if ((i + 1 < argc) && argv[i + 1][0] != '-') {
                spi_cfg.spi_dev = argv[++i];
            }
        } else if (strcmp(argv[i], "--no-spi") == 0) {
            no_spi = true;
        } else if (strcmp(argv[i], "--spi-only") == 0) {
            use_spi = true;
            spi_only = true;
        } else if (strcmp(argv[i], "--spi-dc") == 0 && (i + 1 < argc)) {
            spi_cfg.dc_gpio = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--spi-rst") == 0 && (i + 1 < argc)) {
            spi_cfg.rst_gpio = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--spi-bl") == 0 && (i + 1 < argc)) {
            spi_cfg.bl_gpio = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--spi-hz") == 0 && (i + 1 < argc)) {
            spi_cfg.clock_hz = (uint32_t)strtoul(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--spi-rot") == 0) {
            spi_cfg.rotate_180 = true;
        }
    }

#if defined(__QNXNTO__)
    /* Optional dual-display auto-detect: if SPI device exists and --no-spi not set, enable SPI alongside HDMI */
    if (!no_spi && !use_spi && access(spi_cfg.spi_dev, R_OK | W_OK) == 0) {
        use_spi = true;
    }
#else
    (void)no_spi;
#endif

    setvbuf(stdout, NULL, _IOLBF, 0);
    signal(SIGINT, sig_handler);
    signal(SIGTERM, sig_handler);

#if defined(_WIN32)
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    InitializeCriticalSection(&g_lidar_cs);
    InitializeCriticalSection(&s_mon_cs);
#endif

    printf("============================================================\n");
    printf("  Foresight Q8 | QNX 8.0 instrumentation + infotainment   \n");
    printf("  Resolution: %dx%d | Priority: SCHED_FIFO 40 (CRITICAL)    \n", WINDOW_WIDTH, WINDOW_HEIGHT);
    printf("============================================================\n");

    set_realtime_priority(40);

    shm_manager_ctx_t shm_ctx;
    if (shm_manager_init(&shm_ctx, false) != 0) {
        fprintf(stderr, "[cluster_ui] Could not connect to %s (is veh_resmgr running?). Creating standalone instance.\n", VEH_SHM_NAME);
        shm_manager_init(&shm_ctx, true);
    }

    cluster_state_t state;
    memset(&state, 0, sizeof(state));
    state.shm = shm_manager_get_ptr(&shm_ctx);
    state.mp3_shm = (const mp3_shm_data_t *)try_map_shm_readonly(MP3_SHM_NAME, "Local\\mp3_shm", sizeof(mp3_shm_data_t));
    state.mp3_connected = (state.mp3_shm != NULL);
    state.lidar_shm = (const lidar_shm_data_t *)try_map_shm_readonly(LIDAR_SHM_NAME, "Local\\lidar_shm", sizeof(lidar_shm_data_t));
    state.lidar_connected = (state.lidar_shm != NULL);
    state.perf.last_fps_update_ns = get_time_ns();

    render_gauges_init();
    render_hud_init();
    infotainment_panel_init();
    ai_panel_init();

    if (use_spi) {
        spi_display_init(&spi_cfg);
    }

#if defined(__QNXNTO__)
    pthread_t lidar_tid, mon_tid;
    pthread_create(&lidar_tid, NULL, lidar_ipc_rx_thread, NULL);
    pthread_create(&mon_tid, NULL, proc_monitor_thread, NULL);
#elif defined(_WIN32)
    HANDLE lidar_th = CreateThread(NULL, 0, lidar_ipc_rx_thread, NULL, 0, NULL);
    HANDLE mon_th = CreateThread(NULL, 0, proc_monitor_thread, NULL, 0, NULL);
#else
    pthread_t mon_tid;
    pthread_create(&mon_tid, NULL, proc_monitor_thread, NULL);
#endif

    uint32_t *fb = (uint32_t *)malloc(WINDOW_WIDTH * WINDOW_HEIGHT * sizeof(uint32_t));
    if (!fb) {
        fprintf(stderr, "[cluster_ui] Framebuffer allocation failed\n");
        return 1;
    }
    for (int x = 0; x < WINDOW_WIDTH; x++) {
        fb[x] = COLOR_BG;
    }
    for (int y = 1; y < WINDOW_HEIGHT; y++) {
        memcpy(fb + (size_t)y * WINDOW_WIDTH, fb, (size_t)WINDOW_WIDTH * sizeof(uint32_t));
    }

#if defined(USE_SDL2)
    uint32_t *argb_scratch = (uint32_t *)malloc(WINDOW_WIDTH * WINDOW_HEIGHT * sizeof(uint32_t));
    if (!argb_scratch) {
        free(fb);
        return 1;
    }
    SDL_Window *win = NULL;
    SDL_Renderer *renderer = NULL;
    SDL_Texture *tex = NULL;
    if (!spi_only) {
        if (SDL_Init(SDL_INIT_VIDEO) != 0) {
            fprintf(stderr, "[cluster_ui] SDL_Init Error: %s\n", SDL_GetError());
        } else {
            win = SDL_CreateWindow("QNX 8.0 Cockpit — Mixed-Criticality Cluster",
                                   SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                   WINDOW_WIDTH, WINDOW_HEIGHT,
                                   SDL_WINDOW_SHOWN);
            if (win) {
                renderer = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
                if (!renderer) {
                    renderer = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
                }
            }
            tex = renderer ? SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, WINDOW_WIDTH, WINDOW_HEIGHT) : NULL;
            if (renderer && tex) {
                printf("[cluster_ui] SDL2 Display initialized (%u FPS target, native ARGB8888)!\n", target_fps);
            }
        }
    }
#elif defined(USE_QNX_SCREEN)
    screen_context_t screen_ctx = NULL;
    screen_window_t screen_win = NULL;
    screen_event_t screen_ev = NULL;
    bool screen_ok = false;
    if (!spi_only) {
        if (screen_create_context(&screen_ctx, SCREEN_APPLICATION_CONTEXT) == 0 &&
            screen_create_window(&screen_win, screen_ctx) == 0) {
            const int format = SCREEN_FORMAT_RGBA8888;
            const int usage = SCREEN_USAGE_WRITE;
            const int size[2] = {WINDOW_WIDTH, WINDOW_HEIGHT};
            if (screen_set_window_property_iv(screen_win, SCREEN_PROPERTY_FORMAT, &format) != 0 ||
                screen_set_window_property_iv(screen_win, SCREEN_PROPERTY_USAGE, &usage) != 0 ||
                screen_set_window_property_iv(screen_win, SCREEN_PROPERTY_BUFFER_SIZE, size) != 0 ||
                screen_set_window_property_iv(screen_win, SCREEN_PROPERTY_SIZE, size) != 0 ||
                screen_flush_context(screen_ctx, 0) != 0) {
                perror("[cluster_ui] QNX Screen window configuration failed");
            } else if (screen_create_window_buffers(screen_win, 2) != 0) {
                perror("[cluster_ui] QNX Screen buffer creation failed");
            } else {
                screen_ok = true;
                if (screen_create_event(&screen_ev) != 0) {
                    perror("[cluster_ui] QNX Screen keyboard event setup failed");
                }
            }
            if (screen_ok) {
                puts("[cluster_ui] QNX Screen window initialized (1920x1080)");
            } else if (!spi_display_is_active()) {
                return 1;
            }
        } else if (!spi_display_is_active()) {
            perror("[cluster_ui] QNX Screen init failed");
            return 1;
        }
    }
#else
    printf("[cluster_ui] Running the renderer without a display backend\n");
#endif

    const uint64_t target_frame_time_ns = 1000000000ULL / target_fps;
    uint64_t next_frame_time_ns = get_time_ns();

    bool full_redraw_needed = true;
    mp3_shm_data_t prev_mp3_snap;
    bool prev_mp3_conn = false;
    uint32_t prev_ai_seq = 0xFFFFFFFFU, prev_ai_st = 0xFFFFFFFFU, prev_ai_rst = 0xFFFFFFFFU;
    int prev_fault = -1, prev_stress = -1;
    uint32_t prev_dtc_flags = 0xFFFFFFFFU, prev_tot_rst = 0xFFFFFFFFU;
    bool prev_lidar_alert = false;
    uint32_t prev_lidar_msgs = 0xFFFFFFFFU;
    uint32_t sampled_lidar_count = 0;
    double last_alert_latch_ms = -1.0;
    uint32_t prev_lidar_hw = 0xFFFFFFFFU;
    uint32_t prev_ecu_mode = 0xFFFFFFFFU;
    bool prev_ecu_has_pkts = false;
    telemetry_packet_t prev_gauge_telem;
    uint16_t prev_disp_spd = 0xFFFFU, prev_disp_rpm = 0xFFFFU;
    memset(&prev_gauge_telem, 0xFF, sizeof(prev_gauge_telem));

    printf("[cluster_ui] Starting %u FPS Instrumentation + Infotainment loop...\n", target_fps);

    while (g_running) {

        /* 1. Lock-free atomic single-writer read of vehicle telemetry from /veh_shm */
        if (state.shm) {
            telemetry_packet_t tmp_pkt;
            if (veh_shm_read_telemetry(state.shm, &tmp_pkt)) {
                state.current_telem = tmp_pkt;
            }
            state.current_jitter = state.shm->jitter;
            if (!(state.current_telem.flags & TELEM_FLAG_SIM_ACTIVE)) {
                state.selected_fault = 0;
            }

            if (state.selected_fault == 1) {
                state.current_telem.flags |= TELEM_FLAG_DTC_ACTIVE;
                state.current_telem.dtc_count = 1;
                strncpy(state.current_telem.dtc_primary, "P0300", sizeof(state.current_telem.dtc_primary));
            } else if (state.selected_fault == 2) {
                state.current_telem.flags |= TELEM_FLAG_DTC_ACTIVE;
                state.current_telem.dtc_count = 1;
                strncpy(state.current_telem.dtc_primary, "P0117", sizeof(state.current_telem.dtc_primary));
                state.current_telem.coolant_temp_c = 108;
            } else if (state.selected_fault == 3) {
                state.current_telem.flags |= TELEM_FLAG_BRAKE_ACTIVE | TELEM_FLAG_IMU_VALID;
                state.current_telem.accel_y_mg = -780;
            }
        }

        /* Smooth 60 FPS gauge needle motion + 10 Hz stabilized numeric readouts */
        state.smooth_speed_kph += 0.20f * ((float)state.current_telem.speed_kph - state.smooth_speed_kph);
        state.smooth_rpm       += 0.20f * ((float)state.current_telem.rpm       - state.smooth_rpm);
        if ((state.perf.frame_count % 6) == 0) {
            state.display_speed_kph = (uint16_t)(state.smooth_speed_kph + 0.5f);
            state.display_rpm       = (uint16_t)(((int)(state.smooth_rpm + 12.5f) / 25) * 25);
        }

        /* 2. Lazy-connect & lock-free read of isolated Audio (/mp3_shm) & Distance (/lidar_shm) */
        if (!state.mp3_shm && (state.perf.frame_count % 60 == 0)) {
            state.mp3_shm = (const mp3_shm_data_t *)try_map_shm_readonly(MP3_SHM_NAME, "Local\\mp3_shm", sizeof(mp3_shm_data_t));
        }
        if (state.mp3_shm) {
            state.mp3_connected = mp3_shm_read(state.mp3_shm, &state.current_mp3);
        } else {
            state.mp3_connected = false;
        }

        if (!state.lidar_shm && (state.perf.frame_count % 60 == 0)) {
            state.lidar_shm = (const lidar_shm_data_t *)try_map_shm_readonly(LIDAR_SHM_NAME, "Local\\lidar_shm", sizeof(lidar_shm_data_t));
        }
        state.lidar_connected = false;
        if (state.lidar_shm && lidar_shm_read(state.lidar_shm, &state.current_lidar_shm)) {
            uint64_t last_poll_ns = state.current_lidar_shm.last_poll_ns;
            state.lidar_connected = last_poll_ns > 0 && get_time_ns() - last_poll_ns <= 1000000000ULL;
        }

        state.stress_active = (state.shm && state.shm->ai_status == AI_STATUS_STRESS_TESTING) ? 1 : 0;

        /* 2b. Non-blocking sync of background per-service CPU% & RSS memory metrics */
        if (try_lock_mon()) {
            s_mon_pids[SVC_IDX_DISTANCE] = state.lidar_connected ? state.current_lidar_shm.service_pid : 0U;
            s_mon_pids[SVC_IDX_ECU]      = state.shm ? state.shm->ecu_service_pid : 0U;
#ifdef _WIN32
            s_mon_pids[SVC_IDX_CLUSTER]  = (uint32_t)GetCurrentProcessId();
#else
            s_mon_pids[SVC_IDX_CLUSTER]  = (uint32_t)getpid();
#endif
            s_mon_pids[SVC_IDX_AI]       = state.shm ? state.shm->ai_service_pid : 0U;
            s_mon_pids[SVC_IDX_MP3]      = state.mp3_connected ? state.current_mp3.service_pid : 0U;

            memcpy(state.svc_metrics, s_mon_metrics, sizeof(s_mon_metrics));
            state.total_svc_cpu_pct = s_mon_total_cpu;
            state.total_svc_mem_mb  = s_mon_total_mem;
            unlock_mon();
        }

        /* 3. Check Event-Driven LiDAR Proximity Alert Watchdog */
        lock_lidar();
        uint64_t rx_ns = g_lidar_last_rx_ns;
        uint64_t state_now_ns = get_time_ns();
        state.lidar_msgs_received = g_lidar_rx_count;
        if (rx_ns > 0 && (state_now_ns - rx_ns) <= ((uint64_t)LIDAR_ALERT_EXPIRY_MS * 1000000ULL)) {
            state.lidar_alert_active = true;
            state.last_lidar_alert = g_lidar_latest;
            if (sampled_lidar_count != state.lidar_msgs_received && g_lidar_latest.timestamp_ns <= state_now_ns) {
                sampled_lidar_count = state.lidar_msgs_received;
                last_alert_latch_ms = (double)(state_now_ns - g_lidar_latest.timestamp_ns) / 1000000.0;
            }
        } else {
            state.lidar_alert_active = false;
        }
        unlock_lidar();

        /* 4. Clear & Render Subsystems */
        if (spi_display_is_active()) {
            spi_display_submit_frame(&state);
        }

        bool dirty_gauges = false;
        bool dirty_hud = false;
        bool dirty_media = false;
        bool dirty_ai = false;

        if (!spi_only) {
            uint32_t cur_ai_seq = state.shm ? state.shm->ai_token_seq : 0;
            uint32_t cur_ai_st  = state.shm ? state.shm->ai_status : AI_STATUS_IDLE;
            uint32_t cur_ai_rst = state.shm ? state.shm->ai_crash_count : 0;
            uint32_t cur_dtc    = state.current_telem.flags & TELEM_FLAG_DTC_ACTIVE;
            uint32_t cur_tot_rst = cur_ai_rst + (state.shm ? state.shm->ecu_restart_count : 0)
                                 + (state.mp3_connected ? state.current_mp3.restart_count : 0)
                                 + (state.lidar_connected ? state.current_lidar_shm.restart_count : 0);
            uint32_t cur_ecu_mode = state.shm ? state.shm->ecu_mock_mode : 2U;
            bool cur_ecu_has_pkts = (state.current_jitter.packets_received > 0);
            uint32_t cur_lidar_hw = !state.lidar_connected ? 0U :
                (state.current_lidar_shm.hw_present ? 1U : (state.current_lidar_shm.frames_polled ? 2U : 0U));
            float spd_delta = (float)state.current_telem.speed_kph - state.smooth_speed_kph;
            float rpm_delta = (float)state.current_telem.rpm - state.smooth_rpm;
            if (spd_delta < 0.0f) spd_delta = -spd_delta;
            if (rpm_delta < 0.0f) rpm_delta = -rpm_delta;

            if (full_redraw_needed ||
                state.display_speed_kph != prev_disp_spd ||
                state.display_rpm != prev_disp_rpm ||
                spd_delta > 0.15f || rpm_delta > 2.0f ||
                cur_ecu_mode != prev_ecu_mode || cur_ecu_has_pkts != prev_ecu_has_pkts ||
                cur_lidar_hw != prev_lidar_hw ||
                state.current_telem.gear != prev_gauge_telem.gear ||
                state.current_telem.fuel_level_pct != prev_gauge_telem.fuel_level_pct ||
                state.current_telem.battery_mv != prev_gauge_telem.battery_mv ||
                state.current_telem.coolant_temp_c != prev_gauge_telem.coolant_temp_c ||
                state.current_telem.accel_x_mg != prev_gauge_telem.accel_x_mg ||
                state.current_telem.accel_y_mg != prev_gauge_telem.accel_y_mg ||
                state.current_telem.flags != prev_gauge_telem.flags ||
                memcmp(state.current_telem.dtc_primary, prev_gauge_telem.dtc_primary,
                       sizeof(state.current_telem.dtc_primary)) != 0 ||
                state.lidar_alert_active != prev_lidar_alert ||
                state.lidar_msgs_received != prev_lidar_msgs) {
                dirty_gauges = true;
                prev_gauge_telem = state.current_telem;
                prev_disp_spd = state.display_speed_kph;
                prev_disp_rpm = state.display_rpm;
                prev_lidar_msgs = state.lidar_msgs_received;
            }

            if (full_redraw_needed || (state.perf.frame_count % 8 == 0) ||
                state.lidar_alert_active != prev_lidar_alert ||
                cur_lidar_hw != prev_lidar_hw ||
                cur_ecu_mode != prev_ecu_mode || cur_ecu_has_pkts != prev_ecu_has_pkts ||
                cur_ai_st != prev_ai_st || cur_tot_rst != prev_tot_rst) {
                dirty_hud = true;
                prev_ecu_mode = cur_ecu_mode;
                prev_ecu_has_pkts = cur_ecu_has_pkts;
                prev_lidar_hw = cur_lidar_hw;
            }
            if (full_redraw_needed || state.mp3_connected != prev_mp3_conn ||
                (state.mp3_connected && memcmp(&prev_mp3_snap, &state.current_mp3, sizeof(mp3_shm_data_t)) != 0)) {
                dirty_media = true;
                prev_mp3_conn = state.mp3_connected;
                prev_mp3_snap = state.current_mp3;
            }
            if (full_redraw_needed || cur_ai_seq != prev_ai_seq || cur_ai_st != prev_ai_st ||
                cur_ai_rst != prev_ai_rst || state.selected_fault != prev_fault ||
                state.stress_active != prev_stress || cur_dtc != prev_dtc_flags) {
                dirty_ai = true;
                prev_ai_seq = cur_ai_seq;
                prev_ai_st = cur_ai_st;
                prev_ai_rst = cur_ai_rst;
                prev_fault = state.selected_fault;
                prev_stress = state.stress_active;
                prev_dtc_flags = cur_dtc;
            }
            prev_lidar_alert = state.lidar_alert_active;
            prev_tot_rst = cur_tot_rst;

            if (dirty_gauges) render_gauges_draw(&state, fb, WINDOW_WIDTH, WINDOW_HEIGHT);
            if (dirty_hud)    render_hud_draw(&state, fb, WINDOW_WIDTH, WINDOW_HEIGHT);
            if (dirty_media)  infotainment_panel_draw(&state, fb, WINDOW_WIDTH, WINDOW_HEIGHT);
            if (dirty_ai)     ai_panel_draw(&state, fb, WINDOW_WIDTH, WINDOW_HEIGHT);
        }

#if defined(USE_SDL2)
        if (renderer && tex) {
            SDL_Event e;
            while (SDL_PollEvent(&e)) {
                if (e.type == SDL_QUIT) {
                    g_running = false;
                } else if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_EXPOSED) {
                    full_redraw_needed = true;
                } else if (e.type == SDL_KEYDOWN) {
                    SDL_Keycode sym = e.key.keysym.sym;
                    if (sym == SDLK_ESCAPE) {
                        g_running = false;
                    } else if (sym >= 0 && sym < 128) {
                        handle_key_action(&state, (int)sym);
                    }
                }
            }
            if (full_redraw_needed) {
                const size_t total_px = (size_t)WINDOW_WIDTH * WINDOW_HEIGHT;
                for (size_t i = 0; i < total_px; i++) {
                    uint32_t p = fb[i];
                    argb_scratch[i] = (p >> 8) | (p << 24);
                }
                SDL_UpdateTexture(tex, NULL, argb_scratch, WINDOW_WIDTH * (int)sizeof(uint32_t));
                full_redraw_needed = false;
            } else {
                const SDL_Rect rects[4] = {
                    {0, 68, 1142, 666},          /* Gauges & Distance banner */
                    {0, 0, WINDOW_WIDTH, 66},    /* Top HUD bar */
                    {20, 736, 1110, WINDOW_HEIGHT - 752}, /* Services card */
                    {1150, 78, 750, WINDOW_HEIGHT - 94}   /* Right Media + AI column */
                };
                bool upload[4] = {dirty_gauges, dirty_hud, dirty_hud, (dirty_media || dirty_ai)};
                for (int r = 0; r < 4; r++) {
                    if (!upload[r]) continue;
                    const SDL_Rect *rc = &rects[r];
                    for (int ry = 0; ry < rc->h; ry++) {
                        const uint32_t *src_row = fb + (size_t)(rc->y + ry) * WINDOW_WIDTH + rc->x;
                        uint32_t *dst_row = argb_scratch + (size_t)ry * rc->w;
                        for (int rx = 0; rx < rc->w; rx++) {
                            uint32_t p = src_row[rx];
                            dst_row[rx] = (p >> 8) | (p << 24);
                        }
                    }
                    SDL_UpdateTexture(tex, rc, argb_scratch, rc->w * (int)sizeof(uint32_t));
                }
            }
            SDL_RenderCopy(renderer, tex, NULL, NULL);
            SDL_RenderPresent(renderer);
        }
#elif defined(USE_QNX_SCREEN)
        if (screen_ok) {
            if (screen_ev) {
                while (screen_get_event(screen_ctx, screen_ev, 0) == 0) {
                    int ev_type = SCREEN_EVENT_NONE;
                    screen_get_event_property_iv(screen_ev, SCREEN_PROPERTY_TYPE, &ev_type);
                    if (ev_type == SCREEN_EVENT_NONE) break;
                    if (ev_type == SCREEN_EVENT_KEYBOARD) {
                        int kflags = 0, ksym = 0;
                        screen_get_event_property_iv(screen_ev, SCREEN_PROPERTY_FLAGS, &kflags);
                        if (kflags & SCREEN_FLAG_KEY_DOWN) {
                            screen_get_event_property_iv(screen_ev, SCREEN_PROPERTY_SYM, &ksym);
                            if ((ksym & 0xFFFF) == 0xF01B) {
                                g_running = false;
                            } else if ((ksym & 0x7F) > 0) {
                                handle_key_action(&state, ksym & 0x7F);
                            }
                        }
                    } else if (ev_type == SCREEN_EVENT_CLOSE) {
                        g_running = false;
                    }
                }
            }
            screen_buffer_t screen_buf[2];
            void *win_pixels = NULL;
            int stride = 0;
            const size_t row_bytes = WINDOW_WIDTH * sizeof(*fb);
            if (screen_get_window_property_pv(screen_win, SCREEN_PROPERTY_RENDER_BUFFERS, (void **)screen_buf) == 0 &&
                screen_get_buffer_property_pv(screen_buf[0], SCREEN_PROPERTY_POINTER, &win_pixels) == 0 &&
                screen_get_buffer_property_iv(screen_buf[0], SCREEN_PROPERTY_STRIDE, &stride) == 0 &&
                win_pixels && stride >= (int)row_bytes) {
                /* The rasterizer packs 0xRRGGBBAA numerically. Screen expects RGBA bytes. */
                for (int row = 0; row < WINDOW_HEIGHT; ++row) {
                    unsigned char *dst = (unsigned char *)win_pixels + (size_t)row * stride;
                    const uint32_t *src = fb + (size_t)row * WINDOW_WIDTH;
                    for (int x = 0; x < WINDOW_WIDTH; ++x, dst += 4) {
                        const uint32_t rgba = src[x];
                        dst[0] = (unsigned char)(rgba >> 24);
                        dst[1] = (unsigned char)(rgba >> 16);
                        dst[2] = (unsigned char)(rgba >> 8);
                        dst[3] = (unsigned char)rgba;
                    }
                }
                int rect[4] = {0, 0, WINDOW_WIDTH, WINDOW_HEIGHT};
                screen_post_window(screen_win, screen_buf[0], 1, rect, 0);
            }
        }
#endif

        state.perf.frame_count++;
        state.perf.frames_in_second++;

        uint64_t now_ns = get_time_ns();
        if (now_ns - state.perf.last_fps_update_ns >= 1000000000ULL) {
            float elapsed_sec = (float)(now_ns - state.perf.last_fps_update_ns) / 1000000000.0f;
            state.perf.fps = (float)state.perf.frames_in_second / elapsed_sec;
            state.perf.frames_in_second = 0;
            state.perf.last_fps_update_ns = now_ns;

            printf("[cluster_ui] UI LOOP HZ: %.1f | MISSED DEADLINES: %u | Alert latch ms: %.2f | Speed: %3u km/h | LiDAR Alert: %s (Rx=%u) | MP3: %s\n",
                   state.perf.fps, state.perf.dropped_frames, last_alert_latch_ms,
                   state.current_telem.speed_kph,
                   state.lidar_alert_active ? "YES" : "NO",
                   state.lidar_msgs_received,
                   state.mp3_connected ? (state.current_mp3.state == MP3_STATE_PLAYING ? "PLAY" : "PAUSE") : "N/A");
        }

        if (benchmark_mode && state.perf.frame_count >= target_frames) {
            printf("[cluster_ui] Benchmark completed (%u frames).\n", target_frames);
            break;
        }

        next_frame_time_ns += target_frame_time_ns;
        now_ns = get_time_ns();
        if (state.perf.frame_count <= 5) {
            /* Skip initial display buffer warmup frames from deadline miss counter */
            next_frame_time_ns = now_ns;
        } else if (next_frame_time_ns > now_ns) {
            uint64_t sleep_ns = next_frame_time_ns - now_ns;
#if defined(_WIN32)
            Sleep((DWORD)(sleep_ns / 1000000ULL));
#else
            struct timespec req = {0, (long)sleep_ns};
            nanosleep(&req, NULL);
#endif
        } else {
            if ((now_ns - next_frame_time_ns) > 2000000ULL) {
                state.perf.dropped_frames++;
            }
            next_frame_time_ns = now_ns;
        }
    }

    printf("[cluster_ui] Exiting cluster pipeline...\n");
    spi_display_close();
    free(fb);
#if defined(USE_SDL2)
    free(argb_scratch);
#endif
    shm_manager_close(&shm_ctx);

#if defined(__QNXNTO__)
    if (s_mp3_coid >= 0) name_close(s_mp3_coid);
    if (s_ai_coid >= 0) name_close(s_ai_coid);
#elif defined(_WIN32)
    if (s_lidar_udp != INVALID_SOCKET) closesocket(s_lidar_udp);
    if (s_mp3_udp != INVALID_SOCKET) closesocket(s_mp3_udp);
    if (s_ai_udp != INVALID_SOCKET) closesocket(s_ai_udp);
    if (lidar_th) {
        WaitForSingleObject(lidar_th, 500);
        CloseHandle(lidar_th);
    }
    if (mon_th) {
        WaitForSingleObject(mon_th, 600);
        CloseHandle(mon_th);
    }
    WSACleanup();
    DeleteCriticalSection(&g_lidar_cs);
    DeleteCriticalSection(&s_mon_cs);
#endif

#if defined(USE_SDL2)
    if (tex) SDL_DestroyTexture(tex);
    if (renderer) SDL_DestroyRenderer(renderer);
    if (win) SDL_DestroyWindow(win);
    SDL_Quit();
#elif defined(USE_QNX_SCREEN)
    if (screen_ev) screen_destroy_event(screen_ev);
    if (screen_ok) {
        screen_destroy_window(screen_win);
        screen_destroy_context(screen_ctx);
    }
#endif

    return 0;
}

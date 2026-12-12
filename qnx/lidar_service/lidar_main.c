#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <signal.h>
#include <time.h>
#include <fcntl.h>

#include <lidar_protocol.h>
#include "vl53l5cx_driver.h"

#if defined(__QNXNTO__)
#include <errno.h>
#include <unistd.h>
#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/neutrino.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <sys/resmgr.h>
#elif defined(_WIN32)
#include <winsock2.h>
#include <windows.h>
#else
#include <unistd.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#endif

static volatile bool g_running = true;
static uint16_t g_threshold_mm = LIDAR_DEFAULT_THRESHOLD_MM;
static lidar_diag_status_t g_status;
static lidar_shm_data_t *g_lidar_shm = NULL;
static uint32_t g_lidar_restart_count = 0;
#ifdef _WIN32
static HANDLE g_lidar_win_map = NULL;
#else
static int g_lidar_shm_fd = -1;
#endif

#if defined(__QNXNTO__)
static pthread_mutex_t g_status_lock = PTHREAD_MUTEX_INITIALIZER;
static int s_ui_coid = -1;
static dispatch_t *s_dpp = NULL;
static int s_resmgr_id = -1;
static resmgr_connect_funcs_t s_connect_funcs;
static resmgr_io_funcs_t s_io_funcs;
static iofunc_attr_t s_attr;
static pthread_t s_resmgr_thread;
#elif defined(_WIN32)
static CRITICAL_SECTION g_status_cs;
static SOCKET s_udp_sock = INVALID_SOCKET;
#else
static pthread_mutex_t g_status_lock = PTHREAD_MUTEX_INITIALIZER;
static int s_udp_sock = -1;
#endif

static void lock_status(void) {
#if defined(_WIN32)
    EnterCriticalSection(&g_status_cs);
#else
    pthread_mutex_lock(&g_status_lock);
#endif
}

static void unlock_status(void) {
#if defined(_WIN32)
    LeaveCriticalSection(&g_status_cs);
#else
    pthread_mutex_unlock(&g_status_lock);
#endif
}

static uint32_t get_lidar_pid(void) {
#ifdef _WIN32
    return (uint32_t)GetCurrentProcessId();
#else
    return (uint32_t)getpid();
#endif
}

static void init_lidar_shm(void) {
    uint32_t my_pid = get_lidar_pid();
#ifndef _WIN32
    int fd = shm_open(LIDAR_SHM_NAME, O_RDWR | O_CREAT, 0666);
    if (fd < 0) return;
    fchmod(fd, 0666);
    if (ftruncate(fd, sizeof(lidar_shm_data_t)) != 0) {
        close(fd);
        return;
    }
    void *ptr = mmap(NULL, sizeof(lidar_shm_data_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (ptr == MAP_FAILED) {
        close(fd);
        return;
    }
    g_lidar_shm_fd = fd;
    g_lidar_shm = (lidar_shm_data_t *)ptr;
#else
    g_lidar_win_map = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, sizeof(lidar_shm_data_t), "Local\\lidar_shm");
    if (!g_lidar_win_map) return;
    g_lidar_shm = (lidar_shm_data_t *)MapViewOfFile(g_lidar_win_map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(lidar_shm_data_t));
    if (!g_lidar_shm) return;
#endif
    uint32_t prev_pid = g_lidar_shm->service_pid;
    uint32_t prev_rst = g_lidar_shm->restart_count;
    memset(g_lidar_shm, 0, sizeof(lidar_shm_data_t));
    g_lidar_restart_count = (prev_pid != 0 && prev_pid != my_pid) ? (prev_rst + 1U) : prev_rst;
    g_lidar_shm->service_pid = my_pid;
    g_lidar_shm->restart_count = g_lidar_restart_count;
}

static void update_lidar_shm(void) {
    if (!g_lidar_shm) return;
    g_lidar_shm->seqlock++;
#if defined(__GNUC__) || defined(__clang__)
    __sync_synchronize();
#endif
    g_lidar_shm->service_pid = get_lidar_pid();
    g_lidar_shm->hw_present = g_status.hw_present;
    g_lidar_shm->min_distance_mm = g_status.min_distance_mm;
    g_lidar_shm->frames_polled = g_status.frames_polled;
    g_lidar_shm->ui_alerts_sent = g_status.ui_alerts_sent;
    g_lidar_shm->last_poll_ns = g_status.last_poll_ns;
    g_lidar_shm->restart_count = g_lidar_restart_count;
#if defined(__GNUC__) || defined(__clang__)
    __sync_synchronize();
#endif
    g_lidar_shm->seqlock++;
}

static void close_lidar_shm(void) {
#ifndef _WIN32
    if (g_lidar_shm) {
        munmap(g_lidar_shm, sizeof(lidar_shm_data_t));
        g_lidar_shm = NULL;
    }
    if (g_lidar_shm_fd >= 0) {
        close(g_lidar_shm_fd);
        g_lidar_shm_fd = -1;
    }
#else
    if (g_lidar_shm) UnmapViewOfFile(g_lidar_shm);
    if (g_lidar_win_map) CloseHandle(g_lidar_win_map);
#endif
}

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
        perror("[lidar_service] Warning: pthread_setschedparam(SCHED_FIFO) failed");
    } else {
        printf("[lidar_service] Elevated to HIGH PRIORITY SCHED_FIFO %d\n", priority);
    }
#else
    (void)priority;
#endif
}

#if defined(__QNXNTO__)
static void handle_control_command(const char *cmd) {
    if (!cmd) return;
    if (strncmp(cmd, "DIST:AUTO", 9) == 0) {
        vl53l5cx_drv_set_sim_distance(-1, LIDAR_SECTOR_CENTER);
        printf("[lidar_service] Control: Sim distance reset to AUTO\n");
    } else if (strncmp(cmd, "DIST:", 5) == 0) {
        int val = atoi(cmd + 5);
        vl53l5cx_drv_set_sim_distance(val, LIDAR_SECTOR_CENTER);
        printf("[lidar_service] Control: Sim distance set to %d mm\n", val);
    } else if (strncmp(cmd, "THRESH:", 7) == 0) {
        int val = atoi(cmd + 7);
        if (val >= 50 && val <= 3500) {
            g_threshold_mm = (uint16_t)val;
            printf("[lidar_service] Control: Proximity threshold set to %u mm\n", g_threshold_mm);
        }
    } else if (strncmp(cmd, "SWEEP:ON", 8) == 0) {
        vl53l5cx_drv_set_sim_distance(-1, LIDAR_SECTOR_CENTER);
        vl53l5cx_drv_set_sweep(true);
        printf("[lidar_service] Control: Proximity sweep ON\n");
    } else if (strncmp(cmd, "SWEEP:OFF", 9) == 0) {
        vl53l5cx_drv_set_sweep(false);
        printf("[lidar_service] Control: Proximity sweep OFF\n");
    }
}

static int lidar_io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb) {
    int status;
    if ((status = iofunc_read_verify(ctp, msg, ocb, NULL)) != EOK) {
        return status;
    }
    if (msg->i.xtype & _IO_XTYPE_MASK) {
        return ENOSYS;
    }

    if (ocb->offset > 0) {
        MsgReply(ctp->rcvid, 0, NULL, 0);
        return _RESMGR_NOREPLY;
    }

    lidar_diag_status_t snap;
    lock_status();
    snap = g_status;
    unlock_status();

    char text[512];
    int len = snprintf(text, sizeof(text),
        "VL53L5CX LiDAR Service | Mode: %s | MinDist: %u mm | Threshold: %u mm | Polled: %u | UI_Alerts_Sent: %u\n",
        snap.hw_present ? "HW_I2C" : "BENCH_SIM",
        snap.min_distance_mm, snap.threshold_mm,
        snap.frames_polled, snap.ui_alerts_sent);

    if (len < 0) len = 0;
    size_t nbytes = (size_t)len;
    if (msg->i.nbytes < nbytes) nbytes = msg->i.nbytes;

    ocb->offset += (off_t)nbytes;
    MsgReply(ctp->rcvid, (int)nbytes, text, nbytes);
    return _RESMGR_NOREPLY;
}

static int lidar_io_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb) {
    int status;
    if ((status = iofunc_write_verify(ctp, msg, ocb, NULL)) != EOK) {
        return status;
    }

    char buf[128];
    size_t nbytes = msg->i.nbytes;
    if (nbytes >= sizeof(buf)) nbytes = sizeof(buf) - 1;

    resmgr_msgget(ctp, buf, nbytes, sizeof(msg->i));
    buf[nbytes] = '\0';
    handle_control_command(buf);

    _IO_SET_WRITE_NBYTES(ctp, msg->i.nbytes);
    return EOK;
}

static void *resmgr_dispatch_thread(void *arg) {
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
#endif

/**
 * @brief Send QNX Neutrino IPC message to cluster_ui ONLY when obstacle is too close.
 */
static bool send_too_close_message_to_ui(const lidar_alert_msg_t *alert_msg) {
#if defined(__QNXNTO__)
    if (s_ui_coid < 0) {
        s_ui_coid = name_open(CLUSTER_UI_IPC_NAME, 0);
        if (s_ui_coid < 0) {
            return false;
        }
    }

    const uint64_t timeout_ns = 20000000ULL;
    if (TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY,
                     NULL, &timeout_ns, NULL) == -1 ||
        MsgSend(s_ui_coid, alert_msg, sizeof(*alert_msg), NULL, 0) == -1) {
        name_close(s_ui_coid);
        s_ui_coid = -1;
        return false;
    }
    return true;
#elif defined(_WIN32)
    if (s_udp_sock == INVALID_SOCKET) {
        s_udp_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    }
    if (s_udp_sock != INVALID_SOCKET) {
        struct sockaddr_in dst;
        memset(&dst, 0, sizeof(dst));
        dst.sin_family = AF_INET;
        dst.sin_port = htons(45120);
        dst.sin_addr.s_addr = inet_addr("127.0.0.1");
        sendto(s_udp_sock, (const char *)alert_msg, sizeof(*alert_msg), 0,
               (struct sockaddr *)&dst, sizeof(dst));
        return true;
    }
    return false;
#else
    if (s_udp_sock < 0) {
        s_udp_sock = socket(AF_INET, SOCK_DGRAM, 0);
    }
    if (s_udp_sock >= 0) {
        struct sockaddr_in dst;
        memset(&dst, 0, sizeof(dst));
        dst.sin_family = AF_INET;
        dst.sin_port = htons(45120);
        dst.sin_addr.s_addr = inet_addr("127.0.0.1");
        sendto(s_udp_sock, alert_msg, sizeof(*alert_msg), 0,
               (struct sockaddr *)&dst, sizeof(dst));
        return true;
    }
    return false;
#endif
}

int main(int argc, char **argv) {
    const char *i2c_dev = VL53L5CX_I2C_DEFAULT_BUS;
    bool mock_mode = false;
    bool sweep_mode = false;
    int32_t initial_sim_dist = -1;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--mock") == 0) {
            mock_mode = true;
        } else if (strcmp(argv[i], "--sweep") == 0) {
            sweep_mode = true;
        } else if (strcmp(argv[i], "--i2c") == 0 && (i + 1 < argc)) {
            i2c_dev = argv[++i];
        } else if (strcmp(argv[i], "--threshold") == 0 && (i + 1 < argc)) {
            g_threshold_mm = (uint16_t)atoi(argv[++i]);
        } else if (strcmp(argv[i], "--sim-dist") == 0 && (i + 1 < argc)) {
            initial_sim_dist = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--help") == 0) {
            printf("Usage: lidar_service [--i2c /dev/i2c1] [--mock] [--sweep] [--threshold 500] [--sim-dist 300]\n");
            return 0;
        }
    }

    signal(SIGINT, sig_handler);
    signal(SIGTERM, sig_handler);

#if defined(_WIN32)
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    InitializeCriticalSection(&g_status_cs);
#endif

    printf("=========================================================\n");
    printf("  QNX SDP 8.0 High-Priority Distance Sensor Service      \n");
    printf("  Priority: SCHED_FIFO 55 | Alert Threshold: <= %u mm    \n", g_threshold_mm);
    printf("  Rule: Zero IPC UI spam unless distance <= threshold    \n");
    printf("=========================================================\n");

    set_realtime_priority(55);
    init_lidar_shm();

    vl53l5cx_drv_init(i2c_dev, mock_mode, sweep_mode);
    if (initial_sim_dist >= 0) {
        vl53l5cx_drv_set_sim_distance(initial_sim_dist, LIDAR_SECTOR_CENTER);
    }

#if defined(__QNXNTO__)
    s_dpp = dispatch_create();
    if (s_dpp) {
        iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &s_connect_funcs,
                         _RESMGR_IO_NFUNCS, &s_io_funcs);
        s_io_funcs.read = lidar_io_read;
        s_io_funcs.write = lidar_io_write;
        iofunc_attr_init(&s_attr, S_IFCHR | 0666, NULL, NULL);

        s_resmgr_id = resmgr_attach(s_dpp, NULL, LIDAR_RESMGR_PATH, _FTYPE_ANY, 0,
                                    &s_connect_funcs, &s_io_funcs, &s_attr);
        if (s_resmgr_id == -1) {
            fprintf(stderr, "[lidar_service] Note: resmgr_attach %s failed (%s). Run with sudo for /dev node.\n",
                    LIDAR_RESMGR_PATH, strerror(errno));
        } else {
            printf("[lidar_service] Resource manager attached at %s (chmod 0666)\n", LIDAR_RESMGR_PATH);
            pthread_create(&s_resmgr_thread, NULL, resmgr_dispatch_thread, NULL);
        }
    }
#endif

    uint32_t alert_seq = 0;
    uint32_t report_counter = 0;
    uint64_t last_hw_probe_ns = get_time_ns();

    printf("[lidar_service] VL53L5CX ranging active (15 Hz; hardware probe every 10s if not connected)...\n");

    while (g_running) {
        uint16_t zones[16];
        uint16_t min_dist_mm = 4000;
        uint8_t closest_zone = 5;
        uint8_t sector = LIDAR_SECTOR_CENTER;
        bool hw_active = false;

        if (vl53l5cx_drv_read_frame(zones, &min_dist_mm, &closest_zone, &sector, &hw_active)) {
            uint64_t now_ns = get_time_ns();

            if (!mock_mode && !hw_active && (now_ns - last_hw_probe_ns) >= 10000000000ULL) {
                last_hw_probe_ns = now_ns;
                vl53l5cx_drv_close();
                vl53l5cx_drv_init(i2c_dev, false, sweep_mode);
                if (initial_sim_dist >= 0) {
                    vl53l5cx_drv_set_sim_distance(initial_sim_dist, LIDAR_SECTOR_CENTER);
                }
            }
            bool too_close = (min_dist_mm <= g_threshold_mm);
            bool sent_ok = false;

            /*
             * CORE DESIGN RULE:
             * ONLY send an IPC message to cluster_ui if distance is TOO CLOSE!
             */
            if (too_close) {
                lidar_alert_msg_t msg;
                memset(&msg, 0, sizeof(msg));
                msg.msg_type = LIDAR_MSG_TYPE_TOO_CLOSE;
                msg.min_distance_mm = min_dist_mm;
                msg.threshold_mm = g_threshold_mm;
                msg.closest_zone = closest_zone;
                msg.sector = sector;
                msg.severity = (min_dist_mm <= LIDAR_CRITICAL_THRESHOLD_MM)
                               ? LIDAR_SEVERITY_CRITICAL : LIDAR_SEVERITY_WARNING;
                msg.hw_active = hw_active ? 1 : 0;
                msg.alert_seq = ++alert_seq;
                msg.timestamp_ns = now_ns;
                memcpy(msg.zone_distances_mm, zones, sizeof(msg.zone_distances_mm));

                sent_ok = send_too_close_message_to_ui(&msg);
            }

            lock_status();
            g_status.hw_present = hw_active ? 1 : 0;
            g_status.sim_active = hw_active ? 0 : 1;
            g_status.threshold_mm = g_threshold_mm;
            g_status.min_distance_mm = min_dist_mm;
            g_status.frames_polled++;
            if (too_close && sent_ok) {
                g_status.ui_alerts_sent++;
            }
            g_status.last_poll_ns = now_ns;
            memcpy(g_status.zones_4x4_mm, zones, sizeof(g_status.zones_4x4_mm));
            update_lidar_shm();
            unlock_status();

            report_counter++;
            if (too_close || (report_counter % 30 == 0)) {
                const char *sec_str = (sector == LIDAR_SECTOR_LEFT) ? "LEFT" :
                                      (sector == LIDAR_SECTOR_RIGHT) ? "RIGHT" : "CENTER";
                printf("[lidar_service] MinDist: %4u mm (%s) | %s | UI Msgs Sent: %u\n",
                       min_dist_mm, sec_str,
                       too_close ? (sent_ok ? "ALERT DELIVERED" : "ALERT NOT DELIVERED") : "CLEAR (no UI message)",
                       g_status.ui_alerts_sent);
            }
        }

#if defined(_WIN32)
        Sleep(66); /* ~15 Hz */
#else
        usleep(66000);
#endif
    }

    printf("[lidar_service] Shutting down...\n");
    vl53l5cx_drv_close();
    close_lidar_shm();

#if defined(__QNXNTO__)
    if (s_ui_coid >= 0) name_close(s_ui_coid);
    if (s_dpp) {
        if (s_resmgr_id >= 0) resmgr_detach(s_dpp, s_resmgr_id, _RESMGR_DETACH_ALL);
        dispatch_destroy(s_dpp);
    }
#elif defined(_WIN32)
    if (s_udp_sock != INVALID_SOCKET) closesocket(s_udp_sock);
    WSACleanup();
    DeleteCriticalSection(&g_status_cs);
#else
    if (s_udp_sock >= 0) close(s_udp_sock);
#endif

    return 0;
}

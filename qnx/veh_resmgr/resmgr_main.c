#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <signal.h>
#include <time.h>

#include <telemetry_protocol.h>
#include <qnx_shm_layout.h>
#include "serial_reader.h"
#include "shm_manager.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

#if defined(__QNXNTO__)
#include <errno.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <sys/resmgr.h>
#include <pthread.h>
#include <sched.h>

static resmgr_connect_funcs_t s_connect_funcs;
static resmgr_io_funcs_t      s_io_funcs;
static iofunc_attr_t          s_attr;
static dispatch_t             *s_dpp = NULL;
static int                    s_resmgr_id = -1;

/* Registered notification clients */
#define MAX_CLIENT_NOTIFICATIONS 8
static struct {
    int rcvid;
    int scoid;
    int coid;
    struct sigevent event;
    bool active;
} s_clients[MAX_CLIENT_NOTIFICATIONS];

static int veh_io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb) {
    int status;
    if ((status = iofunc_read_verify(ctp, msg, ocb, NULL)) != EOK) {
        return status;
    }

    if (msg->i.xtype & _IO_XTYPE_MASK) {
        return ENOSYS;
    }

    /* Deliver latest telemetry packet */
    extern shm_manager_ctx_t g_shm_ctx;
    telemetry_packet_t pkt;
    veh_shm_data_t *shm = shm_manager_get_ptr(&g_shm_ctx);
    if (!shm) return EIO;

    veh_shm_read_telemetry(shm, &pkt);

    size_t nbytes = sizeof(pkt);
    if (msg->i.nbytes < nbytes) {
        nbytes = msg->i.nbytes;
    }

    MsgReply(ctp->rcvid, nbytes, &pkt, nbytes);
    return _RESMGR_NOREPLY;
}
#endif

shm_manager_ctx_t g_shm_ctx;
static serial_reader_ctx_t g_serial_ctx;
static volatile bool g_running = true;

static void sig_handler(int sig) {
    (void)sig;
    g_running = false;
}

static void set_realtime_priority(int priority) {
#if defined(__QNXNTO__) || defined(__linux__)
    struct sched_param param;
    param.sched_priority = priority;
    if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &param) != 0) {
        perror("[veh_resmgr] Warning: pthread_setschedparam(SCHED_FIFO) failed");
    } else {
        printf("[veh_resmgr] Thread elevated to SCHED_FIFO Priority %d\n", priority);
    }
#else
    (void)priority;
#endif
}

static void sleep_resmgr_ms(uint32_t ms) {
#ifdef _WIN32
    Sleep(ms);
#else
    struct timespec req;
    req.tv_sec = (time_t)(ms / 1000U);
    req.tv_nsec = (long)((ms % 1000U) * 1000000UL);
    nanosleep(&req, NULL);
#endif
}

static bool try_open_ecu_serial(serial_reader_ctx_t *ctx, const char *preferred_path, bool mock_mode) {
    if (serial_reader_open(ctx, preferred_path, mock_mode) == 0) {
        return true;
    }
    if (!mock_mode) {
        static const char *fallbacks[] = {
            "/dev/serusb1", "/dev/serusb2", "/dev/serusb0", "/dev/serusb3"
        };
        for (size_t i = 0; i < sizeof(fallbacks) / sizeof(fallbacks[0]); i++) {
            if (strcmp(preferred_path, fallbacks[i]) != 0 &&
                serial_reader_open(ctx, fallbacks[i], false) == 0) {
                return true;
            }
        }
    }
    return false;
}

int main(int argc, char **argv) {
    const char *device_path = "/dev/serusb1";
    bool mock_mode = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--mock") == 0) {
            mock_mode = true;
        } else if (strcmp(argv[i], "--device") == 0 && (i + 1 < argc)) {
            device_path = argv[++i];
        } else if (strcmp(argv[i], "--help") == 0) {
            printf("Usage: veh_resmgr [--mock] [--device /dev/serusb1]\n");
            return 0;
        }
    }

    signal(SIGINT, sig_handler);
    signal(SIGTERM, sig_handler);

    printf("===================================================\n");
    printf("  QNX SDP 8.0 ECU Telemetry Resource Manager       \n");
    printf("  Target Device: %s (Mock: %s)                     \n", device_path, mock_mode ? "YES" : "NO");
    printf("===================================================\n");

    /* Elevate to hard real-time SCHED_FIFO Priority 50 */
    set_realtime_priority(50);

    /* Initialize POSIX Shared Memory */
    if (shm_manager_init(&g_shm_ctx, true) != 0) {
        fprintf(stderr, "[veh_resmgr] Error initializing shared memory\n");
        return 1;
    }

    {
        veh_shm_data_t *shm = shm_manager_get_ptr(&g_shm_ctx);
        if (shm) {
#ifdef _WIN32
            uint32_t my_pid = (uint32_t)GetCurrentProcessId();
#else
            uint32_t my_pid = (uint32_t)getpid();
#endif
            if (shm->ecu_service_pid != 0 && shm->ecu_service_pid != my_pid) {
                shm->ecu_restart_count++;
            }
            shm->ecu_service_pid = my_pid;
            shm->ecu_mock_mode = mock_mode ? 1U : 0U;
        }
    }

    /* Initialize Serial Reader (non-mock stays static at 0% CPU until real ECU data arrives) */
    bool serial_ready = try_open_ecu_serial(&g_serial_ctx, device_path, mock_mode);
    if (!serial_ready) {
        if (mock_mode) {
            fprintf(stderr, "[veh_resmgr] Failed to initialize mock mode.\n");
            shm_manager_close(&g_shm_ctx);
            return 1;
        }
        printf("[veh_resmgr] Waiting for ECU serial port '%s' (static 0%% CPU until ECU connects)...\n", device_path);
    }

    telemetry_packet_t pkt;
    memset(&pkt, 0, sizeof(pkt));
    {
        veh_shm_data_t *shm = shm_manager_get_ptr(&g_shm_ctx);
        if (shm) {
            shm->ecu_mock_mode = mock_mode ? 1U : 2U; /* 1=SIM, 2=WAIT static, 0=LIVE */
        }
        shm_manager_write_snapshot(&g_shm_ctx, &pkt, &g_serial_ctx.stats);
    }

#if defined(__QNXNTO__)
    /* Initialize QNX Resource Manager dispatch and attachment */
    s_dpp = dispatch_create();
    if (!s_dpp) {
        fprintf(stderr, "[veh_resmgr] dispatch_create failed: %s\n", strerror(errno));
        return 1;
    }

    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &s_connect_funcs,
                     _RESMGR_IO_NFUNCS, &s_io_funcs);
    s_io_funcs.read = veh_io_read;
    iofunc_attr_init(&s_attr, S_IFCHR | 0666, NULL, NULL);

    s_resmgr_id = resmgr_attach(s_dpp, NULL, VEH_RESMGR_PATH, _FTYPE_ANY, 0,
                                &s_connect_funcs, &s_io_funcs, &s_attr);
    if (s_resmgr_id == -1) {
        fprintf(stderr, "[veh_resmgr] Note: resmgr_attach to %s failed (%s). Continuing via /veh_shm (run with sudo to enable /dev character device)\n", VEH_RESMGR_PATH, strerror(errno));
    } else {
        printf("[veh_resmgr] Resource manager attached to %s\n", VEH_RESMGR_PATH);
    }
#endif

    uint32_t report_counter = 0;
    uint32_t wait_probe_ms = 0;
    bool was_waiting = !serial_ready;

    printf("[veh_resmgr] Telemetry acquisition loop active (ECU probe interval: 10s when disconnected)...\n");

    while (g_running) {
        if (!mock_mode && !g_serial_ctx.is_mock && g_serial_ctx.fd < 0) {
            sleep_resmgr_ms(200);
            wait_probe_ms += 200;
            if (wait_probe_ms >= 10000U) {
                wait_probe_ms = 0;
                if (try_open_ecu_serial(&g_serial_ctx, device_path, false)) {
                    was_waiting = false;
                }
            }
            continue;
        }
        wait_probe_ms = 0;

        if (serial_reader_read_packet(&g_serial_ctx, &pkt)) {
            veh_shm_data_t *shm = shm_manager_get_ptr(&g_shm_ctx);
            if (shm) {
                shm->ecu_mock_mode = (mock_mode || g_serial_ctx.is_mock) ? 1U : 0U;
            }
            /* Atomic write to shared memory */
            shm_manager_write_snapshot(&g_shm_ctx, &pkt, &g_serial_ctx.stats);

            report_counter++;
            if (report_counter % 100 == 0) { /* Print 1 Hz health summary */
                printf("[veh_resmgr] Seq: %u | Speed: %3u km/h | RPM: %4u | DTC: %s | Jitter: cur=%u µs, avg=%u µs, max=%u µs\n",
                       pkt.sequence, pkt.speed_kph, pkt.rpm,
                       (pkt.flags & TELEM_FLAG_DTC_ACTIVE) ? pkt.dtc_primary : "None",
                       g_serial_ctx.stats.current_jitter_us,
                       g_serial_ctx.stats.avg_jitter_us,
                       g_serial_ctx.stats.max_jitter_us);
            }

            if (mock_mode || g_serial_ctx.is_mock) {
                sleep_resmgr_ms(10); /* 100 Hz pacing on mock/host */
            }
        } else {
            if (!mock_mode && !g_serial_ctx.is_mock && g_serial_ctx.fd < 0) {
                if (!was_waiting) {
                    printf("[veh_resmgr] ECU serial disconnected -> resetting gauges to static WAIT state.\n");
                    was_waiting = true;
                }
                memset(&pkt, 0, sizeof(pkt));
                memset(&g_serial_ctx.stats, 0, sizeof(g_serial_ctx.stats));
                g_serial_ctx.stats.min_jitter_us = 999999;
                g_serial_ctx.last_arrival_time_ns = 0;
                veh_shm_data_t *shm = shm_manager_get_ptr(&g_shm_ctx);
                if (shm) {
                    shm->ecu_mock_mode = 2U;
                }
                shm_manager_write_snapshot(&g_shm_ctx, &pkt, &g_serial_ctx.stats);
            }
            sleep_resmgr_ms(20);
        }
    }

    printf("[veh_resmgr] Shutting down resource manager...\n");
    serial_reader_close(&g_serial_ctx);
    shm_manager_close(&g_shm_ctx);

#if defined(__QNXNTO__)
    if (s_dpp) {
        resmgr_detach(s_dpp, s_resmgr_id, _RESMGR_DETACH_ALL);
        dispatch_destroy(s_dpp);
    }
#endif

    return 0;
}

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <signal.h>
#include <time.h>

#include "prompt_builder.h"
#include "llm_runner.h"
#include "maintenance.h"
#include "../veh_resmgr/shm_manager.h"

#if defined(__QNXNTO__)
#include <errno.h>
#include <sched.h>
#include <pthread.h>
#include <unistd.h>
#include <sys/neutrino.h>
#include <sys/dispatch.h>
#include <sys/iomsg.h>
#elif defined(_WIN32)
#include <winsock2.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#endif

static volatile bool g_running = true;
static shm_manager_ctx_t g_shm_ctx;

/* On-demand keyboard invocation & CPU stress watchdog state */
static uint16_t g_request_type;
static volatile bool g_stress_restart_requested = false;
static volatile uint16_t g_ipc_fault_override = 0;

#if defined(__QNXNTO__)
static name_attach_t *s_ai_attach = NULL;
static pthread_mutex_t g_req_lock = PTHREAD_MUTEX_INITIALIZER;
#elif defined(_WIN32)
static CRITICAL_SECTION g_req_cs;
static SOCKET s_ai_udp = INVALID_SOCKET;
#else
static pthread_mutex_t g_req_lock = PTHREAD_MUTEX_INITIALIZER;
static int s_ai_udp = -1;
#endif

static void lock_req(void) {
#if defined(_WIN32)
    EnterCriticalSection(&g_req_cs);
#else
    pthread_mutex_lock(&g_req_lock);
#endif
}

static void unlock_req(void) {
#if defined(_WIN32)
    LeaveCriticalSection(&g_req_cs);
#else
    pthread_mutex_unlock(&g_req_lock);
#endif
}

static void queue_diagnostics_request(const ai_analyze_msg_t *request) {
    lock_req();
    g_request_type = request->msg_type;
    g_ipc_fault_override = request->fault_override;
    unlock_req();
}

static void sig_handler(int sig) {
    (void)sig;
    g_running = false;
}

typedef struct {
    veh_shm_data_t *shm;
    bool first_token;
} token_ctx_t;

static void on_token_received(const char *token, void *user_data) {
    token_ctx_t *ctx = (token_ctx_t *)user_data;
    if (!ctx || !ctx->shm || !token) return;

    veh_shm_data_t *shm = ctx->shm;
    if (ctx->first_token) {
        shm->ai_response_text[0] = '\0';
        shm->ai_response_length = 0;
        ctx->first_token = false;
    }

    size_t cur_len = shm->ai_response_length;
    size_t tok_len = strlen(token);

    if (cur_len < AI_RESPONSE_BUFFER_MAX && tok_len < AI_RESPONSE_BUFFER_MAX - cur_len) {
        memcpy(shm->ai_response_text + cur_len, token, tok_len + 1);
        shm->ai_response_length = (uint32_t)(cur_len + tok_len);
        shm->ai_token_seq++;
        shm->ai_status = AI_STATUS_STREAMING;
    }
}

static void set_ai_priority(void) {
#if defined(__QNXNTO__) || defined(__linux__)
    struct sched_param param;
    param.sched_priority = 9; /* Low priority in isolated AI partition (strictly < safety cluster) */
    pthread_setschedparam(pthread_self(), SCHED_RR, &param);
    printf("[ai_copilot] Configured at LOW PRIORITY SCHED_RR 9 (On-Demand Keyboard Mode)\n");
#endif
}

#if defined(__QNXNTO__)
static void *ai_ipc_server_thread(void *arg) {
    (void)arg;
    set_ai_priority();

    s_ai_attach = name_attach(NULL, AI_IPC_NAME, 0);
    if (!s_ai_attach) {
        perror("[ai_copilot] Warning: name_attach failed (falling back to SHM trigger)");
        return NULL;
    }
    printf("[ai_copilot] QNX IPC channel attached ('%s')\n", AI_IPC_NAME);

    union {
        struct _pulse pulse;
        ai_analyze_msg_t req;
        uint16_t type;
    } msg;

    while (g_running) {
        int rcvid = MsgReceive(s_ai_attach->chid, &msg, sizeof(msg), NULL);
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
        if (msg.type == AI_MSG_TYPE_ANALYZE || msg.type == AI_MSG_TYPE_MAINTENANCE) {
            queue_diagnostics_request(&msg.req);
            MsgReply(rcvid, EOK, NULL, 0);
            continue;
        }
        if (msg.type == AI_MSG_TYPE_STRESS_RESTART) {
            lock_req();
            g_stress_restart_requested = true;
            unlock_req();
            MsgReply(rcvid, EOK, NULL, 0);
            continue;
        }
        MsgError(rcvid, ENOSYS);
    }

    name_detach(s_ai_attach, 0);
    s_ai_attach = NULL;
    return NULL;
}
#endif

static uint64_t get_ai_time_ms(void) {
#if defined(__QNXNTO__)
    uint64_t nsec = 0;
    ClockTime(CLOCK_MONOTONIC, NULL, &nsec);
    return nsec / 1000000ULL;
#elif defined(_WIN32)
    static LARGE_INTEGER frequency;
    LARGE_INTEGER counter;
    if (frequency.QuadPart == 0) QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&counter);
    return (uint64_t)(1000.0 * (double)counter.QuadPart / (double)frequency.QuadPart);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL);
#endif
}

static void sleep_ai_ms(uint32_t ms) {
#ifdef _WIN32
    Sleep(ms);
#else
    usleep(ms * 1000U);
#endif
}

static uint32_t get_ai_pid(void) {
#ifdef _WIN32
    return (uint32_t)GetCurrentProcessId();
#else
    return (uint32_t)getpid();
#endif
}

static void apply_fault_override(telemetry_packet_t *telem, uint32_t fault_code) {
    if (!telem || !(telem->flags & TELEM_FLAG_SIM_ACTIVE)) return;
    if (fault_code == 1) {
        telem->flags |= TELEM_FLAG_DTC_ACTIVE;
        telem->dtc_count = 1;
        strncpy(telem->dtc_primary, "P0300", sizeof(telem->dtc_primary));
    } else if (fault_code == 2) {
        telem->flags |= TELEM_FLAG_DTC_ACTIVE;
        telem->dtc_count = 1;
        strncpy(telem->dtc_primary, "P0117", sizeof(telem->dtc_primary));
        telem->coolant_temp_c = 108;
    } else if (fault_code == 3) {
        telem->flags |= TELEM_FLAG_BRAKE_ACTIVE;
        telem->accel_y_mg = -780;
    }
}

static void print_console_piece(const char *piece, void *user_data) {
    bool *started = user_data;
    if (!*started) {
        fputs("LOCAL GGUF MODEL\n\n", stdout);
        *started = true;
    }
    fputs(piece, stdout);
    fflush(stdout);
}

static bool answer_console_question(const char *question) {
    bool started = false;
    char reply[1024];
    bool generated = llm_runner_generate_local(question, reply, sizeof(reply),
                                               print_console_piece, &started);
    if (started) putchar('\n');
    if (!generated) {
        fputs("[ai_copilot] Local generation failed. Try a shorter question.\n", stderr);
    }
    return generated;
}

static int run_console(const char *model_path, const char *question) {
    set_ai_priority();
    if (llm_runner_init(4, model_path) != 0) {
        llm_runner_cleanup();
        return 1;
    }

    int status = 0;
    if (question) {
        status = answer_console_question(question) ? 0 : 1;
    } else {
        puts("Ask a question. Press Ctrl+D to exit.");
        char line[1024];
        for (;;) {
            fputs("qwen> ", stdout);
            fflush(stdout);
            if (!fgets(line, sizeof(line), stdin)) break;
            size_t end = strcspn(line, "\r\n");
            if (end == sizeof(line) - 1) {
                int ch;
                while ((ch = getchar()) != '\n' && ch != EOF) {}
                fputs("[ai_copilot] Question too long. Enter a shorter question.\n", stderr);
                continue;
            }
            line[end] = '\0';
            if (*line) answer_console_question(line);
        }
        putchar('\n');
        if (ferror(stdin)) status = 1;
    }
    llm_runner_cleanup();
    return status;
}

int main(int argc, char **argv) {
    bool stress_test = false;
    bool interactive = false;
    const char *model_path = NULL;
    const char *question = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--stress") == 0) {
            stress_test = true;
        } else if (strcmp(argv[i], "--interactive") == 0) {
            interactive = true;
        } else if (strcmp(argv[i], "--model") == 0) {
            if (++i >= argc) {
                fputs("--model requires a GGUF path\n", stderr);
                return 2;
            }
            model_path = argv[i];
        } else if (strcmp(argv[i], "--ask") == 0) {
            if (++i >= argc || !argv[i][0]) {
                fputs("--ask requires a quoted question\n", stderr);
                return 2;
            }
            question = argv[i];
        }
    }

    if (question || interactive) {
        if (!model_path || !*model_path || (question && interactive)) {
            fputs("Usage: ai_copilot --model PATH [--ask \"QUESTION\" | --interactive]\n", stderr);
            return 2;
        }
        return run_console(model_path, question);
    }

    signal(SIGINT, sig_handler);
    signal(SIGTERM, sig_handler);

#if defined(_WIN32)
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    InitializeCriticalSection(&g_req_cs);
    s_ai_udp = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s_ai_udp != INVALID_SOCKET) {
        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons(45122);
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bind(s_ai_udp, (struct sockaddr *)&addr, sizeof(addr));
        u_long nb = 1;
        ioctlsocket(s_ai_udp, FIONBIO, &nb);
    }
#elif !defined(__QNXNTO__)
    s_ai_udp = socket(AF_INET, SOCK_DGRAM, 0);
    if (s_ai_udp >= 0) {
        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons(45122);
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bind(s_ai_udp, (struct sockaddr *)&addr, sizeof(addr));
        fcntl(s_ai_udp, F_SETFL, O_NONBLOCK);
    }
#endif

    printf("====================================================\n");
    printf("  QNX SDP 8.0 Foresight Q8 Diagnostic Worker\n");
    printf("  [A] Fault explanation   [Z] Maintenance check\n");
    printf("====================================================\n");

    set_ai_priority();

    if (shm_manager_init(&g_shm_ctx, false) != 0) {
        fprintf(stderr, "[ai_copilot] Could not connect to %s (creating local)\n", VEH_SHM_NAME);
        shm_manager_init(&g_shm_ctx, true);
    }

    veh_shm_data_t *shm = shm_manager_get_ptr(&g_shm_ctx);
    if (shm) {
        uint32_t my_pid = get_ai_pid();
        if (shm->ai_service_pid != 0 && shm->ai_service_pid != my_pid) {
            shm->ai_crash_count++;
            printf("[ai_copilot] Process restart detected (prev PID=%u, new PID=%u) -> restarts=%u\n",
                   shm->ai_service_pid, my_pid, shm->ai_crash_count);
        }
        shm->ai_service_pid = my_pid;
        shm->ai_worker_tid_seq++;
        shm->ai_status = AI_STATUS_IDLE;
        snprintf(shm->ai_response_text, AI_RESPONSE_BUFFER_MAX,
                 "Press [A] for a fault explanation, [Z] for maintenance, or [S] for the stress test.");
        shm->ai_response_length = (uint32_t)strlen(shm->ai_response_text);
        shm->ai_token_seq++;
    }

#if defined(__QNXNTO__)
    pthread_t ipc_tid;
    pthread_create(&ipc_tid, NULL, ai_ipc_server_thread, NULL);
#endif

    llm_runner_init(4, model_path);
    if (stress_test) {
        llm_runner_set_stress_test(true);
    }

    char prompt_buf[1024];
    uint32_t last_shm_req_seq = shm ? shm->ai_request_seq : 0;
    uint32_t last_stress_seq = shm ? shm->ai_stress_req_seq : 0;
    bool stress_cycle_active = false;
    uint64_t stress_start_ms = 0;
    maintenance_t maintenance = {0};

    printf("[ai_copilot] Standing by for [A] diagnostics, [Z] maintenance, or [S] stress.\n");

    while (g_running) {
        if (shm) {
#if !defined(__QNXNTO__)
            {
#if defined(_WIN32)
                bool sock_ok = (s_ai_udp != INVALID_SOCKET);
#else
                bool sock_ok = (s_ai_udp >= 0);
#endif
                if (sock_ok) {
                    ai_analyze_msg_t amsg;
                    while (recvfrom(s_ai_udp, (char *)&amsg, sizeof(amsg), 0, NULL, NULL) == sizeof(amsg)) {
                        if (amsg.msg_type == AI_MSG_TYPE_ANALYZE ||
                            amsg.msg_type == AI_MSG_TYPE_MAINTENANCE) {
                            queue_diagnostics_request(&amsg);
                        } else if (amsg.msg_type == AI_MSG_TYPE_STRESS_RESTART) {
                            lock_req();
                            g_stress_restart_requested = true;
                            unlock_req();
                        }
                    }
                }
            }
#endif

            /* Check if CPU stress + thread watchdog restart requested via [S] */
            bool start_stress = false;
            lock_req();
            if (g_stress_restart_requested) {
                start_stress = true;
                g_stress_restart_requested = false;
            }
            unlock_req();

            if (shm->ai_stress_req_seq != last_stress_seq) {
                last_stress_seq = shm->ai_stress_req_seq;
                start_stress = true;
            }

            if (start_stress && !stress_cycle_active) {
                stress_cycle_active = true;
                stress_start_ms = get_ai_time_ms();
                shm->ai_status = AI_STATUS_STRESS_TESTING;
                snprintf(shm->ai_response_text, AI_RESPONSE_BUFFER_MAX,
                         "CPU STRESS ACTIVE (SCHED_RR 9): Running a bounded synthetic diagnostics workload.");
                shm->ai_response_length = (uint32_t)strlen(shm->ai_response_text);
                shm->ai_token_seq++;
                llm_runner_set_stress_test(true);
            }

            if (stress_cycle_active && (get_ai_time_ms() - stress_start_ms) >= 1800ULL) {
                printf("[ai_copilot] WATCHDOG: elapsed stress interval reached; stopping stress workers\n");
                shm->ai_status = AI_STATUS_CRASHED;
                snprintf(shm->ai_response_text, AI_RESPONSE_BUFFER_MAX,
                         "WATCHDOG: Stress interval elapsed. Stopping synthetic workers.");
                shm->ai_response_length = (uint32_t)strlen(shm->ai_response_text);
                shm->ai_token_seq++;
                sleep_ai_ms(220);

                llm_runner_set_stress_test(false);
                shm->ai_status = AI_STATUS_RECOVERING;
                sleep_ai_ms(220);

                shm->ai_crash_count++;
                shm->ai_worker_tid_seq++;
                shm->ai_status = AI_STATUS_IDLE;
                snprintf(shm->ai_response_text, AI_RESPONSE_BUFFER_MAX,
                         "THREAD RESTARTED (#%u): Diagnostics ready after stress cycle #%u.",
                         shm->ai_crash_count, shm->ai_worker_tid_seq);
                shm->ai_response_length = (uint32_t)strlen(shm->ai_response_text);
                shm->ai_token_seq++;
                stress_cycle_active = false;
                printf("[ai_copilot] Recovery complete: restarts=%u, thread_gen=%u\n",
                       shm->ai_crash_count, shm->ai_worker_tid_seq);
            }

            telemetry_packet_t packet;
            if (shm->ecu_mock_mode == 2) {
                maintenance_observe(&maintenance, NULL, get_ai_time_ms());
            } else if (veh_shm_read_telemetry(shm, &packet)) {
                maintenance_observe(&maintenance, &packet, get_ai_time_ms());
            }

            /* Keep the latest operator request pending until the stress cycle ends. */
            uint16_t request_type = 0;
            uint32_t fault_ov = shm->injected_fault;

            lock_req();
            if (!stress_cycle_active && g_request_type) {
                request_type = g_request_type;
                fault_ov = g_ipc_fault_override ? g_ipc_fault_override : shm->injected_fault;
                g_request_type = 0;
            }
            unlock_req();

            if (!stress_cycle_active && !request_type && shm->ai_request_seq != last_shm_req_seq) {
                last_shm_req_seq = shm->ai_request_seq;
                request_type = AI_MSG_TYPE_ANALYZE;
            }

            if (request_type == AI_MSG_TYPE_MAINTENANCE) {
                maintenance_report(&maintenance, shm->ai_response_text, AI_RESPONSE_BUFFER_MAX);
                shm->ai_response_length = (uint32_t)strlen(shm->ai_response_text);
                shm->ai_token_seq++;
                puts("[ai_copilot] Operator requested Foresight maintenance check");
            } else if (request_type == AI_MSG_TYPE_ANALYZE) {
                telemetry_packet_t telem;
                memset(&telem, 0, sizeof(telem));
                (void)veh_shm_read_telemetry(shm, &telem);
                apply_fault_override(&telem, fault_ov);

                prompt_builder_create(&telem, prompt_buf, sizeof(prompt_buf));
                const char *reference = prompt_builder_dtc_reference(prompt_buf);
                snprintf(shm->ai_response_text, AI_RESPONSE_BUFFER_MAX, "%s",
                         reference ? reference : "Checking the current telemetry for a DTC.");
                shm->ai_response_length = (uint32_t)strlen(shm->ai_response_text);
                shm->ai_status = AI_STATUS_ANALYZING;
                shm->ai_token_seq++;
                puts("[ai_copilot] Operator requested DTC explanation");

                token_ctx_t tctx = { .shm = shm, .first_token = true };
                llm_runner_generate(prompt_buf, on_token_received, &tctx);

                shm->ai_status = stress_test ? AI_STATUS_STRESS_TESTING : AI_STATUS_IDLE;
            }
        }

        sleep_ai_ms(50);
    }

    printf("[ai_copilot] Shutting down...\n");
    llm_runner_cleanup();
    shm_manager_close(&g_shm_ctx);
#if defined(_WIN32)
    if (s_ai_udp != INVALID_SOCKET) closesocket(s_ai_udp);
    WSACleanup();
    DeleteCriticalSection(&g_req_cs);
#elif !defined(__QNXNTO__)
    if (s_ai_udp >= 0) close(s_ai_udp);
#endif
    return 0;
}

#include "llm_runner.h"
#include "prompt_builder.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#include <unistd.h>
#endif

#ifdef FORESIGHT_USE_GGUF
#include <llama.h>

static struct llama_model *s_local_model;
static struct llama_context *s_local_ctx;
static bool s_llama_initialized;

static bool load_local_model(const char *path) {
    llama_backend_init();
    s_llama_initialized = true;
    ggml_backend_load_all_from_path(FORESIGHT_LLAMA_BACKEND_DIR);
    if (!ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_CPU)) {
        fputs("[ai_copilot] llama.cpp CPU backend unavailable\n", stderr);
        return false;
    }

    struct llama_model_params model_params = llama_model_default_params();
    model_params.n_gpu_layers = 0;
    s_local_model = llama_model_load_from_file(path, model_params);
    if (!s_local_model) return false;

    struct llama_context_params ctx_params = llama_context_default_params();
    ctx_params.n_ctx = 1024;
    ctx_params.n_batch = 512;
    ctx_params.n_ubatch = 64;
    ctx_params.n_threads = 2;
    ctx_params.n_threads_batch = 2;
    ctx_params.offload_kqv = false;
    s_local_ctx = llama_init_from_model(s_local_model, ctx_params);
    if (!s_local_ctx) {
        llama_model_free(s_local_model);
        s_local_model = NULL;
    }
    return s_local_ctx != NULL;
}

bool llm_runner_generate_local(const char *prompt, char *reply, size_t reply_capacity,
                               token_stream_cb_t stream, void *user_data) {
    if (!s_local_ctx || !prompt || !*prompt || !reply || reply_capacity < 2) return false;
    enum { MAX_PROMPT_TOKENS = 512, MAX_REPLY_TOKENS = 64 };
    const struct llama_vocab *vocab = llama_model_get_vocab(s_local_model);
    const char *chat_template = llama_model_chat_template(s_local_model, NULL);
    char formatted[2048];
    bool use_template = false;
    if (chat_template) {
        const struct llama_chat_message message = { .role = "user", .content = prompt };
        int32_t formatted_len = llama_chat_apply_template(chat_template, &message, 1, true,
                                                         formatted, sizeof(formatted));
        if (formatted_len > 0 && (size_t)formatted_len < sizeof(formatted)) {
            formatted[formatted_len] = '\0';
            prompt = formatted;
            use_template = true;
        }
    }

    llama_token tokens[MAX_PROMPT_TOKENS];
    int32_t token_count = llama_tokenize(vocab, prompt, (int32_t)strlen(prompt), tokens,
                                         MAX_PROMPT_TOKENS, true, use_template);
    if (token_count <= 0) return false;

    llama_memory_clear(llama_get_memory(s_local_ctx), false);
    struct llama_batch batch = llama_batch_get_one(tokens, token_count);
    struct llama_sampler *sampler = llama_sampler_init_greedy();
    if (!sampler) return false;

    size_t written = 0;
    bool has_text = false;
    bool decoded = true;
    llama_token next;
    for (int i = 0; i < MAX_REPLY_TOKENS && written + 1 < reply_capacity; ++i) {
        if (llama_decode(s_local_ctx, batch) != 0) {
            decoded = false;
            break;
        }
        next = llama_sampler_sample(sampler, s_local_ctx, -1);
        if (llama_vocab_is_eog(vocab, next)) break;

        char piece[256];
        int32_t length = llama_token_to_piece(vocab, next, piece, sizeof(piece), 0, false);
        if (length < 0) {
            decoded = false;
            break;
        }
        size_t piece_start = written;
        for (int32_t j = 0; j < length && written + 1 < reply_capacity; ++j) {
            unsigned char ch = (unsigned char)piece[j];
            if (ch == '\n' || (ch >= ' ' && ch <= '~')) {
                reply[written++] = (char)ch;
                if (ch > ' ') has_text = true;
            }
        }
        if (stream && has_text && written > piece_start) {
            reply[written] = '\0';
            stream(reply + piece_start, user_data);
        }
        batch = llama_batch_get_one(&next, 1);
    }
    reply[written] = '\0';
    llama_sampler_free(sampler);
    return decoded && has_text;
}
#else
bool llm_runner_generate_local(const char *prompt, char *reply, size_t reply_capacity,
                               token_stream_cb_t stream, void *user_data) {
    (void)prompt;
    (void)reply;
    (void)reply_capacity;
    (void)stream;
    (void)user_data;
    return false;
}
#endif

#ifdef FORESIGHT_USE_CURL
#include <curl/curl.h>

typedef struct {
    char text[1024];
    size_t used;
} relay_reply_t;

static const char *s_relay_url;
static bool s_curl_initialized;

static size_t receive_reply(char *data, size_t size, size_t count, void *context) {
    relay_reply_t *reply = context;
    size_t length = size * count;
    if (length >= sizeof(reply->text) - reply->used || memchr(data, 0, length)) return 0;
    memcpy(reply->text + reply->used, data, length);
    reply->used += length;
    reply->text[reply->used] = 0;
    return length;
}

static bool request_relay(const char *prompt, relay_reply_t *reply) {
    CURL *curl = curl_easy_init();
    if (!curl) return false;

    curl_easy_setopt(curl, CURLOPT_URL, s_relay_url);
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
#else
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS, (long)(CURLPROTO_HTTP | CURLPROTO_HTTPS));
#endif
    curl_easy_setopt(curl, CURLOPT_PROXY, "");
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 1000L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 60000L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, prompt);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, receive_reply);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, reply);
    CURLcode result = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(curl);
    return result == CURLE_OK && status == 200 && reply->used > 0;
}
#endif

static int s_threads = 4;
static volatile bool s_stress_active = false;

#ifdef _WIN32
static HANDLE s_stress_threads[8];
static DWORD WINAPI stress_worker_win(LPVOID lpParam) {
    (void)lpParam;
    volatile double dummy = 1.0;
    while (s_stress_active) {
        for (int i = 0; i < 50000; i++) {
            dummy = sin(dummy) * cos(dummy) + 0.12345;
        }
        Sleep(0);
    }
    return 0;
}
#else
static pthread_t s_stress_threads[8];
static void *stress_worker_posix(void *arg) {
    (void)arg;
#if defined(__QNXNTO__) || defined(__linux__)
    struct sched_param param;
    param.sched_priority = 9; /* Enforce low priority on every AI worker thread */
    pthread_setschedparam(pthread_self(), SCHED_RR, &param);
#endif
    volatile double dummy = 1.0;
    while (s_stress_active) {
        for (int i = 0; i < 50000; i++) {
            dummy = sin(dummy) * cos(dummy) + 0.12345;
        }
        sched_yield();
    }
    return NULL;
}
#endif

int llm_runner_init(int n_threads, const char *model_path) {
    s_threads = (n_threads > 8) ? 8 : n_threads;
    bool model_ready = false;
    bool model_requested = model_path && *model_path;
    if (model_requested) {
#ifdef FORESIGHT_USE_GGUF
        model_ready = load_local_model(model_path);
        if (model_ready) {
            printf("[ai_copilot] Local GGUF ready: %s\n", model_path);
        } else {
            fprintf(stderr, "[ai_copilot] Could not initialize local GGUF: %s\n", model_path);
        }
#else
        fputs("[ai_copilot] Build with FORESIGHT_ENABLE_GGUF=ON to use a model file\n", stderr);
#endif
    }
#ifdef FORESIGHT_USE_CURL
    const char *url = getenv("FORESIGHT_DIAGNOSTICS_URL");
    if (url && *url && curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK) {
        s_curl_initialized = true;
        s_relay_url = url;
        printf("[ai_copilot] Diagnostics relay enabled; built-in guide available as fallback\n");
        return model_requested && !model_ready ? -1 : 0;
    }
#endif
    if (!model_ready) puts("[ai_copilot] Built-in DTC guide enabled");
    return model_requested && !model_ready ? -1 : 0;
}

void llm_runner_cleanup(void) {
    llm_runner_set_stress_test(false);
#ifdef FORESIGHT_USE_GGUF
    if (s_local_ctx) llama_free(s_local_ctx);
    if (s_local_model) llama_model_free(s_local_model);
    if (s_llama_initialized) llama_backend_free();
#endif
#ifdef FORESIGHT_USE_CURL
    if (s_curl_initialized) curl_global_cleanup();
#endif
}

void llm_runner_set_stress_test(bool enable) {
    if (enable && !s_stress_active) {
        s_stress_active = true;
        for (int i = 0; i < s_threads; i++) {
#ifdef _WIN32
            s_stress_threads[i] = CreateThread(NULL, 0, stress_worker_win, NULL, 0, NULL);
#else
            pthread_create(&s_stress_threads[i], NULL, stress_worker_posix, NULL);
#endif
        }
        printf("[ai_copilot] Synthetic diagnostics CPU stress STARTED (%d cores saturated)\n", s_threads);
    } else if (!enable && s_stress_active) {
        s_stress_active = false;
        for (int i = 0; i < s_threads; i++) {
#ifdef _WIN32
            if (s_stress_threads[i]) {
                WaitForSingleObject(s_stress_threads[i], 1000);
                CloseHandle(s_stress_threads[i]);
                s_stress_threads[i] = NULL;
            }
#else
            pthread_join(s_stress_threads[i], NULL);
#endif
        }
        printf("[ai_copilot] Synthetic diagnostics CPU stress STOPPED\n");
    }
}

bool llm_runner_is_stress_testing(void) {
    return s_stress_active;
}

#ifdef FORESIGHT_USE_GGUF
typedef struct {
    token_stream_cb_t callback;
    void *user_data;
    bool started;
} dashboard_stream_t;

static void publish_model_piece(const char *piece, void *user_data) {
    dashboard_stream_t *stream = user_data;
    if (!stream->started) {
        stream->callback("LOCAL GGUF MODEL\n\n", stream->user_data);
        stream->started = true;
    }
    stream->callback(piece, stream->user_data);
}
#endif

int llm_runner_generate(const char *prompt, token_stream_cb_t cb, void *user_data) {
    if (!prompt || !cb) return -1;

#ifdef FORESIGHT_USE_GGUF
    if (s_local_ctx) {
        char reply[1024];
        dashboard_stream_t stream = { .callback = cb, .user_data = user_data };
        if (llm_runner_generate_local(prompt, reply, sizeof(reply), publish_model_piece, &stream)) {
            puts("[ai_copilot] Source: local GGUF inference");
            return 0;
        }
        if (stream.started) {
            cb("\n\n[MODEL RESPONSE INTERRUPTED]", user_data);
            return -1;
        }
        fputs("[ai_copilot] Local GGUF returned no displayable response\n", stderr);
    }
#endif
#ifdef FORESIGHT_USE_CURL
    if (s_relay_url) {
        relay_reply_t reply = {0};
        if (request_relay(prompt, &reply)) {
            cb("MODEL SUGGESTION\n\n", user_data);
            cb(reply.text, user_data);
            puts("[ai_copilot] Source: local model relay");
            return 0;
        }
        puts("[ai_copilot] Relay unavailable; using built-in DTC guide");
    }
#endif
    cb("BUILT-IN DTC GUIDE\n\n", user_data);
    const char *response = prompt_builder_dtc_reference(prompt);
    if (!response) response = "No built-in explanation for this code. Check the vehicle service information.";
    cb(response, user_data);
    return 0;
}

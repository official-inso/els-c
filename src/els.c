/* ELS C SDK — client lifecycle, capture API, enrichment. */
#include "els_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define ELS_DEFAULT_ENDPOINT "https://api.insoweb.ru/els"

/* ── small helpers ─────────────────────────────────────────────────────── */

static char *dup_or_null(const char *s) {
    return s ? strdup(s) : NULL;
}

const char *els_strerror(els_status_t status) {
    switch (status) {
        case ELS_OK:            return "OK";
        case ELS_ERR_INVALID:   return "invalid argument";
        case ELS_ERR_NOMEM:     return "out of memory";
        case ELS_ERR_TRANSPORT: return "transport failure";
        case ELS_ERR_HTTP:      return "HTTP error response";
        case ELS_ERR_CLOSED:    return "client is closed";
        case ELS_ERR_QUEUE_FULL:return "queue full (oldest dropped)";
        default:                return "unknown";
    }
}

const char *els_level_str(els_level_t level) {
    switch (level) {
        case ELS_LEVEL_DEBUG:    return "debug";
        case ELS_LEVEL_INFO:     return "info";
        case ELS_LEVEL_WARNING:  return "warning";
        case ELS_LEVEL_ERROR:    return "error";
        case ELS_LEVEL_CRITICAL: return "critical";
        default:                 return "error";
    }
}

void els__stat_add(els_client_t *c, long *field, long delta) {
    pthread_mutex_lock(&c->stats_mu);
    *field += delta;
    pthread_mutex_unlock(&c->stats_mu);
}

void els__notify(els_client_t *c, const char *message) {
    if (c->on_error) c->on_error(message, c->on_error_user_data);
}

static unsigned int rng_next(els_client_t *c) {
    pthread_mutex_lock(&c->rng_mu);
    unsigned int x = c->rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    if (x == 0) x = 0x1234567u;
    c->rng_state = x;
    pthread_mutex_unlock(&c->rng_mu);
    return x;
}

static void make_timestamp(char out[32]) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    struct tm tm_utc;
    gmtime_r(&tv.tv_sec, &tm_utc);
    char base[24];
    strftime(base, sizeof(base), "%Y-%m-%dT%H:%M:%S", &tm_utc);
    snprintf(out, 32, "%s.%03ldZ", base, (long)(tv.tv_usec / 1000));
}

/* ── configuration ─────────────────────────────────────────────────────── */

void els_config_init(els_config_t *cfg) {
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    cfg->auth_header = "bearer";
    cfg->batch_size = 50;
    cfg->flush_interval_ms = 5000;
    cfg->queue_capacity = 4096;
    cfg->sender_threads = 2;
    cfg->max_retries = 3;
    cfg->retry_base_delay_ms = 1000;
    cfg->timeout_ms = 10000;
    cfg->sample_rate = 1.0;
    cfg->min_level = ELS_LEVEL_DEBUG;
    cfg->filter_by_level = 0;
    cfg->max_buffer_bytes = 100L * 1024 * 1024;
}

static const char *resolve_endpoint(void) {
    const char *env = getenv("ELS_ENDPOINT"); /* internal override (tests/self-hosted) */
    return (env && *env) ? env : ELS_DEFAULT_ENDPOINT;
}

static char *resolve_buffer_path(const char *dir) {
    const char *base = dir;
    if (!base || !*base) {
        base = getenv("TMPDIR");
        if (!base || !*base) base = "/tmp";
    }
    size_t need = strlen(base) + strlen("/.els-buffer.jsonl") + 1;
    char *path = (char *)malloc(need);
    if (!path) return NULL;
    snprintf(path, need, "%s/.els-buffer.jsonl", base);
    return path;
}

/* ── construction / teardown ───────────────────────────────────────────── */

els_client_t *els_client_new(const els_config_t *cfg, els_status_t *out_status) {
    els_status_t st = ELS_ERR_INVALID;
    if (!cfg || !cfg->api_key || !*cfg->api_key) {
        if (out_status) *out_status = st;
        return NULL;
    }

    els_client_t *c = (els_client_t *)calloc(1, sizeof(*c));
    if (!c) {
        if (out_status) *out_status = ELS_ERR_NOMEM;
        return NULL;
    }

    c->api_key = dup_or_null(cfg->api_key);
    c->app_slug = dup_or_null(cfg->app_slug);
    c->deployment_env = dup_or_null(cfg->deployment_env ? cfg->deployment_env : "DEV");
    c->service_name = dup_or_null(cfg->service_name);
    c->app_version = dup_or_null(cfg->app_version);
    c->batch_size = cfg->batch_size > 0 ? cfg->batch_size : 50;
    c->flush_interval_ms = cfg->flush_interval_ms > 0 ? cfg->flush_interval_ms : 5000;
    c->max_retries = cfg->max_retries >= 0 ? cfg->max_retries : 3;
    c->sample_rate = (cfg->sample_rate > 0.0 && cfg->sample_rate <= 1.0) ? cfg->sample_rate : 1.0;
    c->min_level = cfg->min_level;
    c->filter_by_level = cfg->filter_by_level;
    c->max_buffer_bytes = cfg->max_buffer_bytes > 0 ? cfg->max_buffer_bytes : 100L * 1024 * 1024;
    c->on_error = cfg->on_error;
    c->on_error_user_data = cfg->on_error_user_data;

    c->transport.endpoint = strdup(resolve_endpoint());
    c->transport.api_key = c->api_key; /* alias; freed via c->api_key */
    c->transport.use_x_api_key = (cfg->auth_header && strcmp(cfg->auth_header, "x-api-key") == 0);
    c->transport.timeout_ms = cfg->timeout_ms > 0 ? cfg->timeout_ms : 10000;
    c->transport.max_retries = c->max_retries;
    c->transport.retry_base_delay_ms = cfg->retry_base_delay_ms > 0 ? cfg->retry_base_delay_ms : 1000;

    c->buffer_path = resolve_buffer_path(cfg->disk_buffer_dir);

    if (!c->api_key || !c->transport.endpoint || !c->buffer_path) {
        st = ELS_ERR_NOMEM;
        goto fail;
    }

    pthread_mutex_init(&c->state_mu, NULL);
    pthread_cond_init(&c->idle_cond, NULL);
    pthread_mutex_init(&c->stats_mu, NULL);
    pthread_mutex_init(&c->user_mu, NULL);
    pthread_mutex_init(&c->rng_mu, NULL);
    pthread_mutex_init(&c->disk_mu, NULL);

    c->rng_state = (unsigned int)(time(NULL) ^ (long)getpid());
    if (c->rng_state == 0) c->rng_state = 0x9e3779b9u;

    /* session id: "els-" + 32 hex */
    {
        static const char hex[] = "0123456789abcdef";
        char *p = c->session_id;
        memcpy(p, "els-", 4);
        p += 4;
        for (int i = 0; i < 32; ++i) *p++ = hex[rng_next(c) & 0xF];
        *p = '\0';
    }

    if (els_transport_global_init() != 0) {
        st = ELS_ERR_TRANSPORT;
        goto fail_mutexes;
    }

    c->queue = els_queue_create(cfg->queue_capacity > 0 ? cfg->queue_capacity : 4096);
    if (!c->queue) {
        st = ELS_ERR_NOMEM;
        els_transport_global_cleanup();
        goto fail_mutexes;
    }

    /* Replay any previously buffered entries before workers start (single pass,
     * avoids concurrent double-sends). */
    {
        void *handle = els_transport_handle_new();
        if (handle) {
            els__flush_disk_buffer(c, handle);
            els_transport_handle_free(handle);
        }
    }

    c->worker_count = cfg->sender_threads > 0 ? cfg->sender_threads : 2;
    c->workers = (pthread_t *)calloc((size_t)c->worker_count, sizeof(pthread_t));
    if (!c->workers) {
        st = ELS_ERR_NOMEM;
        els_queue_destroy(c->queue);
        els_transport_global_cleanup();
        goto fail_mutexes;
    }

    int started = 0;
    for (int i = 0; i < c->worker_count; ++i) {
        if (pthread_create(&c->workers[i], NULL, els__worker_main, c) != 0) break;
        started++;
    }
    if (started == 0) {
        st = ELS_ERR_TRANSPORT;
        free(c->workers);
        c->workers = NULL;
        els_queue_destroy(c->queue);
        els_transport_global_cleanup();
        goto fail_mutexes;
    }
    c->worker_count = started;

    if (out_status) *out_status = ELS_OK;
    return c;

fail_mutexes:
    pthread_mutex_destroy(&c->state_mu);
    pthread_cond_destroy(&c->idle_cond);
    pthread_mutex_destroy(&c->stats_mu);
    pthread_mutex_destroy(&c->user_mu);
    pthread_mutex_destroy(&c->rng_mu);
    pthread_mutex_destroy(&c->disk_mu);
fail:
    free(c->api_key);
    free(c->app_slug);
    free(c->deployment_env);
    free(c->service_name);
    free(c->app_version);
    free(c->transport.endpoint);
    free(c->buffer_path);
    free(c);
    if (out_status) *out_status = st;
    return NULL;
}

void els_client_free(els_client_t *c) {
    if (!c) return;

    pthread_mutex_lock(&c->state_mu);
    if (c->closed) {
        pthread_mutex_unlock(&c->state_mu);
        return;
    }
    c->closed = 1;
    c->stop = 1;
    pthread_mutex_unlock(&c->state_mu);

    els_queue_close(c->queue);
    for (int i = 0; i < c->worker_count; ++i) {
        pthread_join(c->workers[i], NULL);
    }

    els_queue_destroy(c->queue);
    free(c->workers);
    free(c->transport.endpoint);
    free(c->api_key);
    free(c->app_slug);
    free(c->deployment_env);
    free(c->service_name);
    free(c->app_version);
    free(c->buffer_path);
    free(c->user_id);
    free(c->user_email);
    free(c->user_name);

    pthread_mutex_destroy(&c->state_mu);
    pthread_cond_destroy(&c->idle_cond);
    pthread_mutex_destroy(&c->stats_mu);
    pthread_mutex_destroy(&c->user_mu);
    pthread_mutex_destroy(&c->rng_mu);
    pthread_mutex_destroy(&c->disk_mu);

    els_transport_global_cleanup();
    free(c);
}

/* ── entry building ────────────────────────────────────────────────────── */

static int passes_min_level(els_client_t *c, els_level_t level) {
    if (!c->filter_by_level) return 1;
    return (int)level >= (int)c->min_level;
}

static int should_sample(els_client_t *c, els_level_t level) {
    if (c->sample_rate >= 1.0) return 1;
    if (level == ELS_LEVEL_CRITICAL) return 1;
    double r = (double)(rng_next(c) & 0xFFFFFF) / (double)0x1000000;
    return r < c->sample_rate;
}

/* Append the meta object (opts meta + user context). Returns 1 if a non-empty
 * meta object was appended. */
static void append_meta(els_client_t *c, els_buf_t *b, int *first,
                        const els_capture_opts_t *opts) {
    els_buf_t m;
    els_buf_init(&m);
    els_buf_append_char(&m, '{');
    int mfirst = 1;

    if (opts) {
        for (size_t i = 0; i < opts->meta_count; ++i) {
            if (opts->meta_keys[i] && opts->meta_values[i]) {
                els_buf_append_kv(&m, &mfirst, opts->meta_keys[i], opts->meta_values[i]);
            }
        }
    }

    pthread_mutex_lock(&c->user_mu);
    char *uid = c->user_id ? strdup(c->user_id) : NULL;
    char *uem = c->user_email ? strdup(c->user_email) : NULL;
    char *unm = c->user_name ? strdup(c->user_name) : NULL;
    pthread_mutex_unlock(&c->user_mu);
    els_buf_append_kv(&m, &mfirst, "user.id", uid);
    els_buf_append_kv(&m, &mfirst, "user.email", uem);
    els_buf_append_kv(&m, &mfirst, "user.name", unm);
    free(uid);
    free(uem);
    free(unm);

    els_buf_append_char(&m, '}');

    if (!mfirst && !m.failed) {
        els_buf_append_kv_raw(b, first, "meta", m.data);
    }
    els_buf_free(&m);
}

/* Build an enriched entry JSON object. Caller frees the returned string. */
static char *build_entry_json(els_client_t *c, const char *message,
                              els_level_t level, const els_capture_opts_t *opts) {
    char ts[32];
    make_timestamp(ts);

    const char *url = (opts && opts->url && *opts->url) ? opts->url : NULL;
    const char *source = (opts && opts->source && *opts->source) ? opts->source : "server";
    const char *stack = opts ? opts->stack : NULL;
    const char *svc = (opts && opts->service_name) ? opts->service_name : c->service_name;
    const char *fingerprint = opts ? opts->fingerprint : NULL;

    els_buf_t b;
    els_buf_init(&b);
    els_buf_append_char(&b, '{');
    int first = 1;
    els_buf_append_kv(&b, &first, "message", message);
    els_buf_append_kv(&b, &first, "url", url);
    els_buf_append_kv(&b, &first, "timestamp", ts);
    els_buf_append_kv(&b, &first, "level", els_level_str(level));
    els_buf_append_kv(&b, &first, "source", source);
    els_buf_append_kv(&b, &first, "stack", stack);
    els_buf_append_kv(&b, &first, "serviceName", svc);
    els_buf_append_kv(&b, &first, "appSlug", c->app_slug);
    els_buf_append_kv(&b, &first, "deploymentEnv", c->deployment_env);
    els_buf_append_kv(&b, &first, "appVersion", c->app_version);
    els_buf_append_kv(&b, &first, "sessionId", c->session_id);
    els_buf_append_kv(&b, &first, "fingerprint", fingerprint);
    append_meta(c, &b, &first, opts);
    els_buf_append_char(&b, '}');

    if (b.failed) {
        els_buf_free(&b);
        return NULL;
    }
    return b.data; /* caller owns */
}

/* ── capture API ───────────────────────────────────────────────────────── */

static els_status_t enqueue_entry(els_client_t *c, const char *message,
                                  els_level_t level, const els_capture_opts_t *opts) {
    if (!c || !message) return ELS_ERR_INVALID;
    pthread_mutex_lock(&c->state_mu);
    int closed = c->closed;
    pthread_mutex_unlock(&c->state_mu);
    if (closed) return ELS_ERR_CLOSED;

    if (!passes_min_level(c, level)) return ELS_OK;
    if (!should_sample(c, level)) {
        els__stat_add(c, &c->stats.sampled, 1);
        return ELS_OK;
    }

    char *json = build_entry_json(c, message, level, opts);
    if (!json) return ELS_ERR_NOMEM;

    int dropped = 0;
    els_status_t rc = els_queue_push(c->queue, json, &dropped);
    if (rc == ELS_ERR_CLOSED) {
        free(json);
        return ELS_ERR_CLOSED;
    }
    if (dropped) {
        els__stat_add(c, &c->stats.dropped, 1);
        els__notify(c, "els: queue full, dropped oldest entry");
    }
    els__stat_add(c, &c->stats.enqueued, 1);
    return dropped ? ELS_ERR_QUEUE_FULL : ELS_OK;
}

els_status_t els_capture_message(els_client_t *c, const char *message,
                                 els_level_t level, const els_capture_opts_t *opts) {
    return enqueue_entry(c, message, level, opts);
}

els_status_t els_capture_error(els_client_t *c, const char *message,
                               const els_capture_opts_t *opts) {
    els_level_t level = (opts && opts->has_level) ? opts->level : ELS_LEVEL_ERROR;
    return enqueue_entry(c, message, level, opts);
}

els_status_t els_debug(els_client_t *c, const char *m)    { return enqueue_entry(c, m, ELS_LEVEL_DEBUG, NULL); }
els_status_t els_info(els_client_t *c, const char *m)     { return enqueue_entry(c, m, ELS_LEVEL_INFO, NULL); }
els_status_t els_warning(els_client_t *c, const char *m)  { return enqueue_entry(c, m, ELS_LEVEL_WARNING, NULL); }
els_status_t els_error(els_client_t *c, const char *m)    { return enqueue_entry(c, m, ELS_LEVEL_ERROR, NULL); }
els_status_t els_critical(els_client_t *c, const char *m) { return enqueue_entry(c, m, ELS_LEVEL_CRITICAL, NULL); }

els_status_t els_send_sync(els_client_t *c, const char *message,
                           const els_capture_opts_t *opts) {
    if (!c || !message) return ELS_ERR_INVALID;
    els_level_t level = (opts && opts->has_level) ? opts->level : ELS_LEVEL_ERROR;
    if (!passes_min_level(c, level)) return ELS_OK;

    char *json = build_entry_json(c, message, level, opts);
    if (!json) return ELS_ERR_NOMEM;

    void *handle = els_transport_handle_new();
    if (!handle) {
        free(json);
        return ELS_ERR_TRANSPORT;
    }
    els_status_t rc = els_transport_post(&c->transport, handle, "/errors",
                                         json, strlen(json));
    els_transport_handle_free(handle);
    free(json);

    if (rc == ELS_OK) els__stat_add(c, &c->stats.sent, 1);
    else els__stat_add(c, &c->stats.failed, 1);
    return rc;
}

els_status_t els_health(els_client_t *c) {
    if (!c) return ELS_ERR_INVALID;
    void *handle = els_transport_handle_new();
    if (!handle) return ELS_ERR_TRANSPORT;
    els_status_t rc = els_transport_health(&c->transport, handle);
    els_transport_handle_free(handle);
    return rc;
}

/* ── user context / stats / flush ──────────────────────────────────────── */

void els_set_user(els_client_t *c, const char *id, const char *email, const char *name) {
    if (!c) return;
    pthread_mutex_lock(&c->user_mu);
    free(c->user_id);
    free(c->user_email);
    free(c->user_name);
    c->user_id = dup_or_null(id);
    c->user_email = dup_or_null(email);
    c->user_name = dup_or_null(name);
    pthread_mutex_unlock(&c->user_mu);
}

void els_clear_user(els_client_t *c) {
    if (!c) return;
    pthread_mutex_lock(&c->user_mu);
    free(c->user_id);
    free(c->user_email);
    free(c->user_name);
    c->user_id = c->user_email = c->user_name = NULL;
    pthread_mutex_unlock(&c->user_mu);
}

void els_get_stats(els_client_t *c, els_stats_t *out) {
    if (!c || !out) return;
    pthread_mutex_lock(&c->stats_mu);
    *out = c->stats;
    pthread_mutex_unlock(&c->stats_mu);
}

els_status_t els_flush(els_client_t *c, int timeout_ms) {
    if (!c) return ELS_ERR_INVALID;

    struct timeval start;
    gettimeofday(&start, NULL);

    pthread_mutex_lock(&c->state_mu);
    for (;;) {
        int qcount = els_queue_count(c->queue);
        if (qcount == 0 && c->in_flight == 0) {
            pthread_mutex_unlock(&c->state_mu);
            return ELS_OK;
        }
        if (timeout_ms > 0) {
            struct timeval now;
            gettimeofday(&now, NULL);
            long elapsed = (now.tv_sec - start.tv_sec) * 1000L +
                           (now.tv_usec - start.tv_usec) / 1000L;
            if (elapsed >= timeout_ms) {
                pthread_mutex_unlock(&c->state_mu);
                return ELS_ERR_TRANSPORT;
            }
        }
        struct timespec ts;
        struct timeval now;
        gettimeofday(&now, NULL);
        long add_ns = 50L * 1000000L + now.tv_usec * 1000L; /* re-check every 50ms */
        ts.tv_sec = now.tv_sec + add_ns / 1000000000L;
        ts.tv_nsec = add_ns % 1000000000L;
        pthread_cond_timedwait(&c->idle_cond, &c->state_mu, &ts);
    }
}

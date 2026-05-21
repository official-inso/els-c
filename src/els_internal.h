/* Internal declarations shared across the ELS C SDK translation units. */
#ifndef ELS_INTERNAL_H
#define ELS_INTERNAL_H

#include <pthread.h>
#include <stddef.h>

#include "els.h"

/* ── Growable byte buffer (json.c) ─────────────────────────────────────── */

typedef struct {
    char *data;
    size_t len;
    size_t cap;
    int failed; /* set on OOM; subsequent appends are no-ops */
} els_buf_t;

void els_buf_init(els_buf_t *b);
void els_buf_free(els_buf_t *b);
/* Append raw bytes / a C string / a single char. */
int els_buf_append(els_buf_t *b, const char *s, size_t n);
int els_buf_append_cstr(els_buf_t *b, const char *s);
int els_buf_append_char(els_buf_t *b, char c);
/* Append a JSON string literal (adds surrounding quotes + escaping). */
int els_buf_append_json_string(els_buf_t *b, const char *s);
/* Append `,"key":"value"` (or without leading comma when *first is non-zero,
 * which is then cleared). Skips entirely when value is NULL. */
int els_buf_append_kv(els_buf_t *b, int *first, const char *key, const char *value);
/* Append `,"key":<raw>` where raw is emitted verbatim (numbers, objects). */
int els_buf_append_kv_raw(els_buf_t *b, int *first, const char *key, const char *raw);

/* ── Bounded MPMC queue of owned char* JSON strings (queue.c) ──────────── */

typedef struct {
    char **items;
    int capacity;
    int head;
    int tail;
    int count;
    int closed;
    pthread_mutex_t mu;
    pthread_cond_t not_empty;
} els_queue_t;

els_queue_t *els_queue_create(int capacity);
void els_queue_destroy(els_queue_t *q); /* frees any leftover items */
/* Push an owned string. On overflow frees the oldest item and reports it via
 * *dropped (set to 1). Returns ELS_OK or ELS_ERR_CLOSED. */
els_status_t els_queue_push(els_queue_t *q, char *item, int *dropped);
/* Pop up to max items into out, blocking up to timeout_ms for the first one.
 * Returns the number popped (0 on timeout/closed-and-empty). */
int els_queue_pop_batch(els_queue_t *q, char **out, int max, int timeout_ms);
int els_queue_count(els_queue_t *q);
void els_queue_close(els_queue_t *q); /* wake all waiters */

/* ── Transport (transport.c, libcurl) ──────────────────────────────────── */

/* Process-wide curl init/cleanup, reference counted. */
int els_transport_global_init(void);
void els_transport_global_cleanup(void);

typedef struct {
    char *endpoint;   /* e.g. https://api.insoweb.ru/els */
    char *api_key;
    int use_x_api_key;
    int timeout_ms;
    int max_retries;
    int retry_base_delay_ms;
} els_transport_t;

/* A per-thread reusable curl handle (opaque void* to keep curl out of headers). */
void *els_transport_handle_new(void);
void els_transport_handle_free(void *handle);

/* POST a JSON body to <endpoint><path>. Returns ELS_OK on 2xx. */
els_status_t els_transport_post(const els_transport_t *t, void *handle,
                                const char *path, const char *body, size_t len);
/* GET <endpoint>/health. */
els_status_t els_transport_health(const els_transport_t *t, void *handle);

/* ── Client (els.c) ────────────────────────────────────────────────────── */

struct els_client {
    /* config (owned copies of strings) */
    char *api_key;
    char *app_slug;
    char *deployment_env;
    char *service_name;
    char *app_version;
    int batch_size;
    int flush_interval_ms;
    int max_retries;
    double sample_rate;
    els_level_t min_level;
    int filter_by_level;
    long max_buffer_bytes;
    void (*on_error)(const char *, void *);
    void *on_error_user_data;

    els_transport_t transport;
    els_queue_t *queue;

    pthread_t *workers;
    int worker_count;

    /* lifecycle / flush coordination */
    pthread_mutex_t state_mu;
    pthread_cond_t idle_cond;
    long in_flight;
    int stop;
    int closed;

    /* stats */
    pthread_mutex_t stats_mu;
    els_stats_t stats;

    /* user context */
    pthread_mutex_t user_mu;
    char *user_id;
    char *user_email;
    char *user_name;

    /* sampling rng */
    pthread_mutex_t rng_mu;
    unsigned int rng_state;

    /* disk buffer */
    char *buffer_path;
    pthread_mutex_t disk_mu;

    char session_id[40];
};

/* Internal helpers shared between els.c and worker.c. */
void els__stat_add(els_client_t *c, long *field, long delta);
void els__notify(els_client_t *c, const char *message);
void els__write_disk(els_client_t *c, char **items, int n);
void els__flush_disk_buffer(els_client_t *c, void *handle);
void *els__worker_main(void *arg); /* pthread entry; arg = els_client_t* */

#endif /* ELS_INTERNAL_H */

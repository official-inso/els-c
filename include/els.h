/*
 * ELS C SDK — high-throughput, leak-free client for the Error Logs Service.
 *
 * A single els_client_t owns a bounded queue and a pool of sender threads.
 * Capture calls are non-blocking: they enqueue an entry and return. Sender
 * threads batch entries and ship them over HTTPS (libcurl); when the server is
 * unreachable a batch is persisted to a JSONL disk buffer and replayed on the
 * next start. The client is safe to call from many threads at once.
 */
#ifndef ELS_H
#define ELS_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ELS_VERSION "0.5.2"

/* Return codes. */
typedef enum {
    ELS_OK = 0,
    ELS_ERR_INVALID = -1,    /* bad argument */
    ELS_ERR_NOMEM = -2,      /* allocation failed */
    ELS_ERR_TRANSPORT = -3,  /* network/curl failure */
    ELS_ERR_HTTP = -4,       /* non-2xx HTTP response */
    ELS_ERR_CLOSED = -5,     /* client already closed */
    ELS_ERR_QUEUE_FULL = -6  /* queue overflow: oldest entry dropped */
} els_status_t;

/* Severity levels (debug < info < warning < error < critical). */
typedef enum {
    ELS_LEVEL_DEBUG = 0,
    ELS_LEVEL_INFO = 1,
    ELS_LEVEL_WARNING = 2,
    ELS_LEVEL_ERROR = 3,
    ELS_LEVEL_CRITICAL = 4
} els_level_t;

/* Opaque client handle. */
typedef struct els_client els_client_t;

/* Configuration. Initialise with els_config_init(), then set api_key/app_slug.
 * String fields are copied by els_client_new(); the caller may free them after.
 * The HTTPS endpoint is fixed and not configurable. */
typedef struct {
    const char *api_key;         /* required */
    const char *app_slug;        /* recommended */
    const char *deployment_env;  /* "DEV" | "STAGING" | "PRODUCTION" */
    const char *service_name;    /* optional */
    const char *app_version;     /* optional, any string up to 128 chars */
    const char *auth_header;     /* "bearer" (default) or "x-api-key" */
    const char *disk_buffer_dir; /* default: $TMPDIR or /tmp */

    int batch_size;              /* max entries per request (default 50) */
    int flush_interval_ms;       /* partial-batch flush (default 5000) */
    int queue_capacity;          /* in-memory queue size (default 4096) */
    int sender_threads;          /* parallel senders (default 2) */
    int max_retries;             /* retry attempts (default 3) */
    int retry_base_delay_ms;     /* doubles each attempt (default 1000) */
    int timeout_ms;              /* per-request timeout (default 10000) */

    double sample_rate;          /* 0.0-1.0; critical always sent (default 1.0) */
    els_level_t min_level;       /* minimum captured level */
    int filter_by_level;         /* 0 = capture all levels (default) */

    long max_buffer_bytes;       /* disk buffer cap (default 100 MB) */

    /* Optional callback for internal errors (send failures, drops). May be
     * NULL. Called from sender threads; keep it fast and thread-safe. */
    void (*on_error)(const char *message, void *user_data);
    void *on_error_user_data;
} els_config_t;

/* Per-entry options. Zero-initialise (e.g. {0}); all fields are optional. */
typedef struct {
    const char *url;            /* required for source="client" entries */
    const char *source;         /* "client" | "server" (default "server") */
    const char *stack;          /* stack trace text */
    const char *service_name;   /* overrides config */
    const char *fingerprint;    /* server-side de-dup key */
    els_level_t level;          /* used when has_level != 0 */
    int has_level;              /* 0 → default level (error) */

    /* Arbitrary metadata as parallel arrays of length meta_count. */
    const char *const *meta_keys;
    const char *const *meta_values;
    size_t meta_count;
} els_capture_opts_t;

/* Runtime metrics snapshot. */
typedef struct {
    long enqueued;
    long dropped;
    long sent;
    long failed;
    long sampled;
} els_stats_t;

/* Fill cfg with defaults. Always call before setting fields. */
void els_config_init(els_config_t *cfg);

/* Create and start a client. Returns NULL on error; if out_status is non-NULL
 * it receives the reason. The background workers start immediately. */
els_client_t *els_client_new(const els_config_t *cfg, els_status_t *out_status);

/* Graceful shutdown: stop accepting captures, drain the queue, send the
 * remainder (buffering unsent entries to disk), join workers, free everything.
 * Safe to call with NULL. */
void els_client_free(els_client_t *client);

/* Async capture of an error message with an optional stack trace (opts may be
 * NULL). Non-blocking. Returns ELS_OK, ELS_ERR_QUEUE_FULL (oldest dropped to
 * make room), or ELS_ERR_* on bad input / closed client. */
els_status_t els_capture_error(els_client_t *client, const char *message,
                               const els_capture_opts_t *opts);

/* Async capture of a message at an explicit level (opts may be NULL). */
els_status_t els_capture_message(els_client_t *client, const char *message,
                                 els_level_t level,
                                 const els_capture_opts_t *opts);

/* Level shortcuts (message only). */
els_status_t els_debug(els_client_t *client, const char *message);
els_status_t els_info(els_client_t *client, const char *message);
els_status_t els_warning(els_client_t *client, const char *message);
els_status_t els_error(els_client_t *client, const char *message);
els_status_t els_critical(els_client_t *client, const char *message);

/* Synchronous send: blocks until the server confirms. Returns ELS_OK on 2xx.
 * Use for critical events where delivery must be guaranteed. */
els_status_t els_send_sync(els_client_t *client, const char *message,
                           const els_capture_opts_t *opts);

/* Connectivity check (GET /health). Returns ELS_OK if reachable. */
els_status_t els_health(els_client_t *client);

/* Attach/clear user context (added to every subsequent entry as user.* meta).
 * Any of id/email/name may be NULL. */
void els_set_user(els_client_t *client, const char *id, const char *email,
                  const char *name);
void els_clear_user(els_client_t *client);

/* Copy a snapshot of runtime metrics into out. */
void els_get_stats(els_client_t *client, els_stats_t *out);

/* Block until the queue is drained and no batch is in flight, or timeout_ms
 * elapses (<= 0 waits indefinitely). Returns ELS_OK if fully flushed. */
els_status_t els_flush(els_client_t *client, int timeout_ms);

/* Human-readable description of a status code. */
const char *els_strerror(els_status_t status);

/* Wire string for a level ("debug".."critical"). */
const char *els_level_str(els_level_t level);

#ifdef __cplusplus
}
#endif

#endif /* ELS_H */

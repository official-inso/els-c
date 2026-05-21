/* HTTP transport over libcurl: batched POST with retry/backoff and a health GET. */
#include "els_internal.h"

#include <curl/curl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ── process-wide curl init (reference counted) ────────────────────────── */

static pthread_mutex_t g_init_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_init_refcount = 0;

int els_transport_global_init(void) {
    pthread_mutex_lock(&g_init_mu);
    int rc = 0;
    if (g_init_refcount == 0) {
        rc = (curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK) ? 0 : -1;
    }
    if (rc == 0) g_init_refcount++;
    pthread_mutex_unlock(&g_init_mu);
    return rc;
}

void els_transport_global_cleanup(void) {
    pthread_mutex_lock(&g_init_mu);
    if (g_init_refcount > 0) {
        g_init_refcount--;
        if (g_init_refcount == 0) curl_global_cleanup();
    }
    pthread_mutex_unlock(&g_init_mu);
}

void *els_transport_handle_new(void) {
    return curl_easy_init();
}

void els_transport_handle_free(void *handle) {
    if (handle) curl_easy_cleanup((CURL *)handle);
}

/* ── callbacks ─────────────────────────────────────────────────────────── */

/* Discard the response body (we don't need it; draining keeps the connection
 * reusable). */
static size_t discard_body(char *ptr, size_t size, size_t nmemb, void *ud) {
    (void)ptr;
    (void)ud;
    return size * nmemb;
}

/* Parse a numeric Retry-After header into *seconds. */
static size_t header_cb(char *buffer, size_t size, size_t nitems, void *ud) {
    size_t total = size * nitems;
    long *retry_after = (long *)ud;
    const char *key = "retry-after:";
    size_t klen = strlen(key);
    if (total > klen) {
        /* case-insensitive prefix match */
        int match = 1;
        for (size_t i = 0; i < klen; ++i) {
            char c = buffer[i];
            if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
            if (c != key[i]) { match = 0; break; }
        }
        if (match) {
            long v = strtol(buffer + klen, NULL, 10);
            if (v > 0) *retry_after = v;
        }
    }
    return total;
}

/* ── request helpers ───────────────────────────────────────────────────── */

static void sleep_ms(long ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

static struct curl_slist *build_headers(const els_transport_t *t) {
    struct curl_slist *h = NULL;
    h = curl_slist_append(h, "Content-Type: application/json");
    h = curl_slist_append(h, "Expect:"); /* avoid 100-continue stalls */
    char auth[512];
    if (t->use_x_api_key) {
        snprintf(auth, sizeof(auth), "X-API-Key: %s", t->api_key);
    } else {
        snprintf(auth, sizeof(auth), "Authorization: Bearer %s", t->api_key);
    }
    h = curl_slist_append(h, auth);
    return h;
}

els_status_t els_transport_post(const els_transport_t *t, void *handle,
                                const char *path, const char *body, size_t len) {
    CURL *curl = (CURL *)handle;
    if (!curl) return ELS_ERR_TRANSPORT;

    char url[1024];
    snprintf(url, sizeof(url), "%s%s", t->endpoint, path);

    els_status_t result = ELS_ERR_TRANSPORT;

    for (int attempt = 0; attempt <= t->max_retries; ++attempt) {
        if (attempt > 0) {
            long delay = (long)t->retry_base_delay_ms * (1L << (attempt - 1));
            sleep_ms(delay);
        }

        long retry_after = 0;
        struct curl_slist *headers = build_headers(t);

        curl_easy_reset(curl);
        curl_easy_setopt(curl, CURLOPT_URL, url);
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)len);
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, discard_body);
        curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, header_cb);
        curl_easy_setopt(curl, CURLOPT_HEADERDATA, &retry_after);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, (long)t->timeout_ms);
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl, CURLOPT_USERAGENT, "els-c/" ELS_VERSION);

        CURLcode rc = curl_easy_perform(curl);
        long status = 0;
        if (rc == CURLE_OK) {
            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
        }
        curl_slist_free_all(headers);

        if (rc != CURLE_OK) {
            result = ELS_ERR_TRANSPORT;
            continue; /* network error — retry */
        }
        if (status >= 200 && status < 300) {
            return ELS_OK;
        }
        if (status == 429 && attempt < t->max_retries) {
            if (retry_after > 0) sleep_ms(retry_after * 1000);
            result = ELS_ERR_HTTP;
            continue;
        }
        if (status >= 500) {
            result = ELS_ERR_HTTP;
            continue; /* server error — retry */
        }
        /* 4xx (other than 429): permanent. */
        return ELS_ERR_HTTP;
    }

    return result;
}

els_status_t els_transport_health(const els_transport_t *t, void *handle) {
    CURL *curl = (CURL *)handle;
    if (!curl) return ELS_ERR_TRANSPORT;

    char url[1024];
    snprintf(url, sizeof(url), "%s/health", t->endpoint);
    struct curl_slist *headers = build_headers(t);

    curl_easy_reset(curl);
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_HTTPGET, 1L);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, discard_body);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, (long)t->timeout_ms);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "els-c/" ELS_VERSION);

    CURLcode rc = curl_easy_perform(curl);
    long status = 0;
    if (rc == CURLE_OK) curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_slist_free_all(headers);

    if (rc != CURLE_OK) return ELS_ERR_TRANSPORT;
    return (status >= 200 && status < 300) ? ELS_OK : ELS_ERR_HTTP;
}

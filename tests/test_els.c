/* Test suite for the ELS C SDK.
 *
 * Unit tests for the JSON buffer, the bounded queue and the small enums, plus
 * integration tests that drive a real client against an in-process mock HTTP
 * server (happy path) and a dead endpoint (disk-buffer path). Run under
 * AddressSanitizer (`make test`) or macOS `leaks` (`make leakcheck`) to verify
 * the SDK is leak-free.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "../src/els_internal.h"
#include "els.h"

static int g_failures = 0;

#define CHECK(cond, msg)                                            \
    do {                                                            \
        if (!(cond)) {                                              \
            fprintf(stderr, "FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); \
            g_failures++;                                           \
        }                                                           \
    } while (0)

/* ── unit: json buffer ─────────────────────────────────────────────────── */

static void test_json_escaping(void) {
    els_buf_t b;
    els_buf_init(&b);
    els_buf_append_json_string(&b, "a\"b\\c\nd\te");
    CHECK(b.data != NULL && strcmp(b.data, "\"a\\\"b\\\\c\\nd\\te\"") == 0,
          "json string escaping");
    els_buf_free(&b);

    els_buf_init(&b);
    int first = 1;
    els_buf_append_char(&b, '{');
    els_buf_append_kv(&b, &first, "message", "hi");
    els_buf_append_kv(&b, &first, "skip", NULL); /* NULL → omitted */
    els_buf_append_kv(&b, &first, "level", "error");
    els_buf_append_char(&b, '}');
    CHECK(strcmp(b.data, "{\"message\":\"hi\",\"level\":\"error\"}") == 0,
          "kv object building");
    els_buf_free(&b);
}

/* ── unit: queue ───────────────────────────────────────────────────────── */

static void test_queue_drop_oldest(void) {
    els_queue_t *q = els_queue_create(2);
    CHECK(q != NULL, "queue create");

    int dropped = 0;
    els_queue_push(q, strdup("a"), &dropped);
    CHECK(dropped == 0, "no drop on first push");
    els_queue_push(q, strdup("b"), &dropped);
    CHECK(dropped == 0, "no drop on second push");
    els_queue_push(q, strdup("c"), &dropped); /* full → drops "a" */
    CHECK(dropped == 1, "drop oldest on overflow");
    CHECK(els_queue_count(q) == 2, "count capped at capacity");

    char *out[4];
    int n = els_queue_pop_batch(q, out, 4, 10);
    CHECK(n == 2, "pop returns remaining");
    CHECK(strcmp(out[0], "b") == 0 && strcmp(out[1], "c") == 0, "FIFO order");
    free(out[0]);
    free(out[1]);

    els_queue_destroy(q);
}

/* ── unit: enums ───────────────────────────────────────────────────────── */

static void test_enums(void) {
    CHECK(strcmp(els_level_str(ELS_LEVEL_DEBUG), "debug") == 0, "level debug");
    CHECK(strcmp(els_level_str(ELS_LEVEL_CRITICAL), "critical") == 0, "level critical");
    CHECK(strcmp(els_strerror(ELS_OK), "OK") == 0, "strerror OK");
    CHECK(strcmp(els_strerror(ELS_ERR_HTTP), "HTTP error response") == 0, "strerror http");
}

/* ── mock HTTP server ──────────────────────────────────────────────────── */

typedef struct {
    int fd;
    int port;
    int requests;
    volatile int stop;
    pthread_t th;
} mock_server_t;

static void *mock_run(void *arg) {
    mock_server_t *m = (mock_server_t *)arg;
    for (;;) {
        int c = accept(m->fd, NULL, NULL);
        if (c < 0) {
            if (m->stop) break;
            continue;
        }
        char buf[65536];
        int total = 0, content_length = 0;
        while (total < (int)sizeof(buf) - 1) {
            int n = (int)recv(c, buf + total, sizeof(buf) - 1 - total, 0);
            if (n <= 0) break;
            total += n;
            buf[total] = '\0';
            char *he = strstr(buf, "\r\n\r\n");
            if (he) {
                char *clp = strcasestr(buf, "content-length:");
                if (clp) content_length = atoi(clp + 15);
                int body_have = total - (int)(he - buf) - 4;
                while (body_have < content_length && total < (int)sizeof(buf) - 1) {
                    int n2 = (int)recv(c, buf + total, sizeof(buf) - 1 - total, 0);
                    if (n2 <= 0) break;
                    total += n2;
                    body_have += n2;
                }
                break;
            }
        }
        __sync_fetch_and_add(&m->requests, 1);
        const char *resp =
            "HTTP/1.1 201 Created\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}";
        send(c, resp, strlen(resp), 0);
        close(c);
    }
    return NULL;
}

static mock_server_t *mock_start(void) {
    mock_server_t *m = (mock_server_t *)calloc(1, sizeof(*m));
    m->fd = socket(AF_INET, SOCK_STREAM, 0);
    int yes = 1;
    setsockopt(m->fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    bind(m->fd, (struct sockaddr *)&addr, sizeof(addr));
    listen(m->fd, 16);
    socklen_t alen = sizeof(addr);
    getsockname(m->fd, (struct sockaddr *)&addr, &alen);
    m->port = ntohs(addr.sin_port);
    pthread_create(&m->th, NULL, mock_run, m);
    return m;
}

static void mock_stop(mock_server_t *m) {
    m->stop = 1;
    shutdown(m->fd, SHUT_RDWR);
    close(m->fd);
    pthread_join(m->th, NULL);
    free(m);
}

/* ── integration: happy path ───────────────────────────────────────────── */

static void test_client_sends_to_mock(void) {
    mock_server_t *m = mock_start();
    char endpoint[64];
    snprintf(endpoint, sizeof(endpoint), "http://127.0.0.1:%d", m->port);
    setenv("ELS_ENDPOINT", endpoint, 1);

    els_config_t cfg;
    els_config_init(&cfg);
    cfg.api_key = "test-key";
    cfg.app_slug = "test-app";
    cfg.flush_interval_ms = 100;
    cfg.max_retries = 0;
    cfg.sender_threads = 2;

    els_status_t st;
    els_client_t *c = els_client_new(&cfg, &st);
    CHECK(c != NULL, "client created");

    for (int i = 0; i < 20; ++i) els_info(c, "hello");
    els_capture_opts_t opts = {0};
    opts.url = "/api";
    els_capture_error(c, "boom", &opts);

    els_status_t fr = els_flush(c, 5000);
    CHECK(fr == ELS_OK, "flush completes");

    els_stats_t s;
    els_get_stats(c, &s);
    CHECK(s.sent >= 21, "all entries sent");
    CHECK(s.failed == 0, "no failures");

    CHECK(els_health(c) == ELS_OK, "health ok against mock");

    els_client_free(c);
    CHECK(m->requests >= 1, "mock received at least one batch");
    mock_stop(m);
    unsetenv("ELS_ENDPOINT");
}

/* ── integration: disk buffering on a dead endpoint ────────────────────── */

static void test_client_buffers_when_unreachable(void) {
    char tmpl[] = "/tmp/els-c-test-XXXXXX";
    char *dir = mkdtemp(tmpl);
    CHECK(dir != NULL, "tempdir created");

    setenv("ELS_ENDPOINT", "http://127.0.0.1:1", 1); /* refused */

    els_config_t cfg;
    els_config_init(&cfg);
    cfg.api_key = "test-key";
    cfg.app_slug = "test-app";
    cfg.flush_interval_ms = 100;
    cfg.max_retries = 0;
    cfg.disk_buffer_dir = dir;

    els_client_t *c = els_client_new(&cfg, NULL);
    CHECK(c != NULL, "client created");
    els_error(c, "will be buffered");
    els_flush(c, 3000);
    els_client_free(c);

    char path[512];
    snprintf(path, sizeof(path), "%s/.els-buffer.jsonl", dir);
    FILE *f = fopen(path, "r");
    CHECK(f != NULL, "buffer file written");
    if (f) {
        char line[1024];
        int found = 0;
        while (fgets(line, sizeof(line), f)) {
            if (strstr(line, "will be buffered")) found = 1;
        }
        fclose(f);
        CHECK(found, "buffered entry present on disk");
        remove(path);
    }
    rmdir(dir);
    unsetenv("ELS_ENDPOINT");
}

int main(void) {
    test_json_escaping();
    test_queue_drop_oldest();
    test_enums();
    test_client_sends_to_mock();
    test_client_buffers_when_unreachable();

    if (g_failures == 0) {
        printf("All tests passed.\n");
        return 0;
    }
    fprintf(stderr, "%d test(s) failed.\n", g_failures);
    return 1;
}

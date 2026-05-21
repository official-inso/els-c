/* Sender-thread main loop + disk-buffer persistence/replay. */
#include "els_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* Assemble {"errors":[obj,obj,...]} from n owned JSON-object strings. */
static char *build_batch_body(char **items, int n, size_t *out_len) {
    els_buf_t buf;
    els_buf_init(&buf);
    els_buf_append_cstr(&buf, "{\"errors\":[");
    for (int i = 0; i < n; ++i) {
        if (i > 0) els_buf_append_char(&buf, ',');
        els_buf_append_cstr(&buf, items[i]);
    }
    els_buf_append_cstr(&buf, "]}");
    if (buf.failed) {
        els_buf_free(&buf);
        return NULL;
    }
    *out_len = buf.len;
    return buf.data; /* caller frees */
}

void els__write_disk(els_client_t *c, char **items, int n) {
    pthread_mutex_lock(&c->disk_mu);
    struct stat st;
    if (stat(c->buffer_path, &st) == 0 && st.st_size >= c->max_buffer_bytes) {
        pthread_mutex_unlock(&c->disk_mu);
        els__notify(c, "els: disk buffer full, dropping batch");
        return;
    }
    FILE *f = fopen(c->buffer_path, "a");
    if (!f) {
        pthread_mutex_unlock(&c->disk_mu);
        els__notify(c, "els: cannot open disk buffer");
        return;
    }
    for (int i = 0; i < n; ++i) {
        fputs(items[i], f);
        fputc('\n', f);
    }
    fclose(f);
    pthread_mutex_unlock(&c->disk_mu);
}

void els__flush_disk_buffer(els_client_t *c, void *handle) {
    pthread_mutex_lock(&c->disk_mu);
    FILE *f = fopen(c->buffer_path, "r");
    if (!f) {
        pthread_mutex_unlock(&c->disk_mu);
        return; /* nothing buffered */
    }
    /* Read all entry lines into an owned array. */
    char **lines = NULL;
    int count = 0, cap = 0;
    char *line = NULL;
    size_t linecap = 0;
    ssize_t got;
    while ((got = getline(&line, &linecap, f)) != -1) {
        while (got > 0 && (line[got - 1] == '\n' || line[got - 1] == '\r')) {
            line[--got] = '\0';
        }
        if (got == 0) continue;
        if (count == cap) {
            int ncap = cap ? cap * 2 : 32;
            char **nl = (char **)realloc(lines, (size_t)ncap * sizeof(char *));
            if (!nl) break;
            lines = nl;
            cap = ncap;
        }
        lines[count] = strdup(line);
        if (lines[count]) count++;
    }
    free(line);
    fclose(f);
    remove(c->buffer_path);
    pthread_mutex_unlock(&c->disk_mu);

    /* Send in batches without holding the lock. */
    int i = 0;
    while (i < count) {
        int n = count - i;
        if (n > c->batch_size) n = c->batch_size;
        size_t len = 0;
        char *body = build_batch_body(lines + i, n, &len);
        els_status_t rc = body
            ? els_transport_post(&c->transport, handle, "/errors/batch", body, len)
            : ELS_ERR_NOMEM;
        free(body);
        if (rc != ELS_OK) {
            /* Re-buffer the unsent remainder for next time. */
            els__write_disk(c, lines + i, count - i);
            els__notify(c, "els: disk buffer replay failed, re-buffered");
            break;
        }
        els__stat_add(c, &c->stats.sent, n);
        i += n;
    }
    for (int k = 0; k < count; ++k) free(lines[k]);
    free(lines);
}

void *els__worker_main(void *arg) {
    els_client_t *c = (els_client_t *)arg;
    void *handle = els_transport_handle_new();
    char **batch = (char **)malloc((size_t)c->batch_size * sizeof(char *));
    if (!batch) {
        els_transport_handle_free(handle);
        return NULL;
    }

    for (;;) {
        int n = els_queue_pop_batch(c->queue, batch, c->batch_size,
                                    c->flush_interval_ms);
        if (n == 0) {
            pthread_mutex_lock(&c->state_mu);
            int stop = c->stop;
            pthread_mutex_unlock(&c->state_mu);
            if (stop && els_queue_count(c->queue) == 0) break;
            continue;
        }

        pthread_mutex_lock(&c->state_mu);
        c->in_flight++;
        pthread_mutex_unlock(&c->state_mu);

        size_t len = 0;
        char *body = build_batch_body(batch, n, &len);
        els_status_t rc = body
            ? els_transport_post(&c->transport, handle, "/errors/batch", body, len)
            : ELS_ERR_NOMEM;
        free(body);

        if (rc == ELS_OK) {
            els__stat_add(c, &c->stats.sent, n);
        } else {
            els__stat_add(c, &c->stats.failed, n);
            els__notify(c, "els: batch send failed, buffering to disk");
            els__write_disk(c, batch, n);
        }

        for (int i = 0; i < n; ++i) free(batch[i]);

        pthread_mutex_lock(&c->state_mu);
        c->in_flight--;
        pthread_cond_broadcast(&c->idle_cond);
        pthread_mutex_unlock(&c->state_mu);
    }

    free(batch);
    els_transport_handle_free(handle);
    return NULL;
}

/* Bounded multi-producer/multi-consumer queue of owned char* JSON strings. */
#include "els_internal.h"

#include <errno.h>
#include <stdlib.h>
#include <sys/time.h>
#include <time.h>

els_queue_t *els_queue_create(int capacity) {
    if (capacity < 1) capacity = 1;
    els_queue_t *q = (els_queue_t *)calloc(1, sizeof(*q));
    if (!q) return NULL;
    q->items = (char **)calloc((size_t)capacity, sizeof(char *));
    if (!q->items) {
        free(q);
        return NULL;
    }
    q->capacity = capacity;
    pthread_mutex_init(&q->mu, NULL);
    pthread_cond_init(&q->not_empty, NULL);
    return q;
}

void els_queue_destroy(els_queue_t *q) {
    if (!q) return;
    for (int i = 0; i < q->count; ++i) {
        free(q->items[(q->head + i) % q->capacity]);
    }
    free(q->items);
    pthread_mutex_destroy(&q->mu);
    pthread_cond_destroy(&q->not_empty);
    free(q);
}

els_status_t els_queue_push(els_queue_t *q, char *item, int *dropped) {
    if (dropped) *dropped = 0;
    pthread_mutex_lock(&q->mu);
    if (q->closed) {
        pthread_mutex_unlock(&q->mu);
        return ELS_ERR_CLOSED;
    }
    if (q->count == q->capacity) {
        /* Drop the oldest entry to bound memory under overload. */
        free(q->items[q->head]);
        q->head = (q->head + 1) % q->capacity;
        q->count--;
        if (dropped) *dropped = 1;
    }
    q->items[q->tail] = item;
    q->tail = (q->tail + 1) % q->capacity;
    q->count++;
    pthread_cond_signal(&q->not_empty);
    pthread_mutex_unlock(&q->mu);
    return ELS_OK;
}

int els_queue_pop_batch(els_queue_t *q, char **out, int max, int timeout_ms) {
    pthread_mutex_lock(&q->mu);
    if (q->count == 0 && !q->closed) {
        struct timespec ts;
        struct timeval now;
        gettimeofday(&now, NULL);
        long add_ns = (long)(timeout_ms % 1000) * 1000000L + now.tv_usec * 1000L;
        ts.tv_sec = now.tv_sec + timeout_ms / 1000 + add_ns / 1000000000L;
        ts.tv_nsec = add_ns % 1000000000L;
        pthread_cond_timedwait(&q->not_empty, &q->mu, &ts);
    }
    int n = 0;
    while (n < max && q->count > 0) {
        out[n++] = q->items[q->head];
        q->head = (q->head + 1) % q->capacity;
        q->count--;
    }
    pthread_mutex_unlock(&q->mu);
    return n;
}

int els_queue_count(els_queue_t *q) {
    pthread_mutex_lock(&q->mu);
    int c = q->count;
    pthread_mutex_unlock(&q->mu);
    return c;
}

void els_queue_close(els_queue_t *q) {
    pthread_mutex_lock(&q->mu);
    q->closed = 1;
    pthread_cond_broadcast(&q->not_empty);
    pthread_mutex_unlock(&q->mu);
}

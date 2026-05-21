/* Many producer threads capturing concurrently into one client.
 *
 * Demonstrates that capture is non-blocking and thread-safe: the bounded queue
 * caps memory and a pool of sender threads ships batches in parallel. */
#include <pthread.h>
#include <stdio.h>

#include "els.h"

#define PRODUCERS 8
#define PER_PRODUCER 5000

static els_client_t *g_client;

static void *producer(void *arg) {
    long id = (long)arg;
    char msg[64];
    for (int i = 0; i < PER_PRODUCER; ++i) {
        snprintf(msg, sizeof(msg), "event from producer %ld #%d", id, i);
        els_info(g_client, msg);
    }
    return NULL;
}

int main(void) {
    els_config_t cfg;
    els_config_init(&cfg);
    cfg.api_key = "els_live_demo";
    cfg.app_slug = "load-test";
    cfg.sender_threads = 4;      /* parallel senders */
    cfg.queue_capacity = 8192;   /* drop-oldest beyond this — bounded memory */
    cfg.batch_size = 100;

    g_client = els_client_new(&cfg, NULL);
    if (!g_client) return 1;

    pthread_t threads[PRODUCERS];
    for (long t = 0; t < PRODUCERS; ++t) {
        pthread_create(&threads[t], NULL, producer, (void *)t);
    }
    for (int t = 0; t < PRODUCERS; ++t) {
        pthread_join(threads[t], NULL);
    }

    els_flush(g_client, 10000);

    els_stats_t s;
    els_get_stats(g_client, &s);
    printf("enqueued=%ld sent=%ld dropped=%ld failed=%ld\n",
           s.enqueued, s.sent, s.dropped, s.failed);

    els_client_free(g_client);
    return 0;
}

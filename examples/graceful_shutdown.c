/* Graceful shutdown: queued entries are drained and sent (or buffered to disk)
 * before els_client_free returns. */
#include <stdio.h>

#include "els.h"

int main(void) {
    els_config_t cfg;
    els_config_init(&cfg);
    cfg.api_key = "els_live_demo";
    cfg.app_slug = "batch-job";

    els_client_t *c = els_client_new(&cfg, NULL);
    if (!c) return 1;

    for (int i = 0; i < 250; ++i) {
        char msg[48];
        snprintf(msg, sizeof(msg), "processed item %d", i);
        els_info(c, msg);
    }

    /* No explicit flush needed: free() stops captures, drains the queue, sends
     * the remainder, and persists anything still unsent to disk. */
    els_client_free(c);
    printf("shutdown complete\n");
    return 0;
}

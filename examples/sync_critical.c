/* Guaranteed delivery for a critical event with els_send_sync. */
#include <stdio.h>

#include "els.h"

int main(void) {
    els_config_t cfg;
    els_config_init(&cfg);
    cfg.api_key = "els_live_demo";
    cfg.app_slug = "payments";

    els_client_t *c = els_client_new(&cfg, NULL);
    if (!c) return 1;

    els_capture_opts_t opts = {0};
    opts.url = "/api/pay";
    opts.level = ELS_LEVEL_CRITICAL;
    opts.has_level = 1;

    /* Blocks until the server confirms (or the request fails after retries). */
    els_status_t rc = els_send_sync(c, "payment capture failed", &opts);
    if (rc != ELS_OK) {
        fprintf(stderr, "delivery NOT confirmed: %s\n", els_strerror(rc));
    } else {
        printf("delivered\n");
    }

    els_client_free(c);
    return rc == ELS_OK ? 0 : 1;
}

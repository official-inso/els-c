/* Minimal usage: create a client, capture an error, flush, free. */
#include <stdio.h>
#include <stdlib.h>

#include "els.h"

int main(void) {
    els_config_t cfg;
    els_config_init(&cfg);
    cfg.api_key = getenv("ELS_API_KEY") ? getenv("ELS_API_KEY") : "els_live_demo";
    cfg.app_slug = "my-service";
    cfg.deployment_env = "PRODUCTION";

    els_status_t st;
    els_client_t *client = els_client_new(&cfg, &st);
    if (!client) {
        fprintf(stderr, "els init failed: %s\n", els_strerror(st));
        return 1;
    }

    els_capture_opts_t opts = {0};
    opts.url = "/api/orders";
    opts.level = ELS_LEVEL_ERROR;
    opts.has_level = 1;
    els_capture_error(client, "order processing failed", &opts);

    els_info(client, "service started");

    els_flush(client, 5000);
    els_client_free(client); /* graceful: drains queue, sends remainder */
    return 0;
}

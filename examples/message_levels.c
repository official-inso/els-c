/* All severity levels via the shortcuts and the explicit capture API. */
#include <stdio.h>

#include "els.h"

int main(void) {
    els_config_t cfg;
    els_config_init(&cfg);
    cfg.api_key = "els_live_demo";
    cfg.app_slug = "my-service";

    els_client_t *c = els_client_new(&cfg, NULL);
    if (!c) return 1;

    els_debug(c, "cache warm");
    els_info(c, "user logged in");
    els_warning(c, "retry budget low");
    els_error(c, "validation failed");
    els_critical(c, "disk full");

    /* Explicit form with metadata. */
    const char *keys[]   = {"order_id", "amount"};
    const char *values[] = {"A-1029", "4999"};
    els_capture_opts_t opts = {0};
    opts.url = "/api/checkout";
    opts.meta_keys = keys;
    opts.meta_values = values;
    opts.meta_count = 2;
    els_capture_message(c, "checkout event", ELS_LEVEL_INFO, &opts);

    els_flush(c, 5000);
    els_client_free(c);
    return 0;
}

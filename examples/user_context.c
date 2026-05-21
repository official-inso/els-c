/* Attach user identity to every subsequent entry (added as user.* meta). */
#include <stdio.h>

#include "els.h"

int main(void) {
    els_config_t cfg;
    els_config_init(&cfg);
    cfg.api_key = "els_live_demo";
    cfg.app_slug = "my-service";

    els_client_t *c = els_client_new(&cfg, NULL);
    if (!c) return 1;

    els_set_user(c, "usr_123", "john@example.com", "John Doe");

    els_capture_opts_t opts = {0};
    opts.url = "/api/checkout";
    opts.level = ELS_LEVEL_ERROR;
    opts.has_level = 1;
    els_capture_error(c, "checkout failed", &opts);
    /* meta now carries user.id, user.email, user.name */

    els_clear_user(c); /* e.g. at the end of a request */

    els_flush(c, 5000);
    els_client_free(c);
    return 0;
}

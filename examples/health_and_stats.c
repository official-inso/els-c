/* Connectivity check + runtime metrics. */
#include <stdio.h>

#include "els.h"

int main(void) {
    els_config_t cfg;
    els_config_init(&cfg);
    cfg.api_key = "els_live_demo";
    cfg.app_slug = "my-service";

    els_client_t *c = els_client_new(&cfg, NULL);
    if (!c) return 1;

    if (els_health(c) == ELS_OK) {
        printf("ELS reachable\n");
    } else {
        printf("ELS unreachable — entries will buffer to disk\n");
    }

    for (int i = 0; i < 10; ++i) els_info(c, "event");
    els_flush(c, 5000);

    els_stats_t s;
    els_get_stats(c, &s);
    printf("enqueued=%ld sent=%ld dropped=%ld failed=%ld sampled=%ld\n",
           s.enqueued, s.sent, s.dropped, s.failed, s.sampled);

    els_client_free(c);
    return 0;
}

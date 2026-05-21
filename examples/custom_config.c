/* Tuning batching, retries, sampling, level filtering and the disk buffer. */
#include <stdio.h>

#include "els.h"

static void on_error(const char *message, void *user_data) {
    (void)user_data;
    fprintf(stderr, "[els] %s\n", message);
}

int main(void) {
    els_config_t cfg;
    els_config_init(&cfg);
    cfg.api_key = "els_live_demo";
    cfg.app_slug = "tuned-service";
    cfg.deployment_env = "PRODUCTION";
    cfg.app_version = "2026.05.21";

    cfg.batch_size = 100;
    cfg.flush_interval_ms = 2000;
    cfg.queue_capacity = 16384;
    cfg.sender_threads = 4;
    cfg.max_retries = 5;
    cfg.retry_base_delay_ms = 500;
    cfg.timeout_ms = 8000;

    cfg.sample_rate = 0.25;          /* send ~25% of non-critical entries */
    cfg.filter_by_level = 1;
    cfg.min_level = ELS_LEVEL_INFO;  /* drop debug */

    cfg.disk_buffer_dir = "/var/tmp";
    cfg.max_buffer_bytes = 50L * 1024 * 1024;

    cfg.on_error = on_error;         /* observe internal failures/drops */

    els_status_t st;
    els_client_t *c = els_client_new(&cfg, &st);
    if (!c) {
        fprintf(stderr, "init failed: %s\n", els_strerror(st));
        return 1;
    }

    els_debug(c, "filtered out by min_level");
    els_warning(c, "kept");
    els_critical(c, "always sent regardless of sample_rate");

    els_flush(c, 5000);
    els_client_free(c);
    return 0;
}

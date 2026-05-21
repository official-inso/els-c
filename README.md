# ELS C SDK

High-throughput C SDK for the **Error Logs Service (ELS)** — a managed SaaS for centralised event logging (debug → fatal) with AI-assisted error triage. Non-blocking capture, a bounded queue, a pool of sender threads, HTTPS over libcurl, retry and disk buffering. Built for busy backends; leak-free under AddressSanitizer and `leaks`.

## What you get

ELS ships with a built-in admin dashboard. Every event captured by this SDK lands there with full-text search, faceted filtering, AI-assisted diagnosis, and version-aware regression detection.

| | |
|---|---|
| ![Logs list](https://raw.githubusercontent.com/official-inso/els-go/main/docs/screenshots/01-error-logs-list.png) | ![Event detail](https://raw.githubusercontent.com/official-inso/els-go/main/docs/screenshots/02-event-detail-info.png) |
| Virtual table with facet sidebar (app, env, **version**, source, level, browser, IP, category). Live mode auto-refreshes every 5s. | Full event metadata: timestamps, geo, env, **app version**, fingerprint, session, repetition cards, in-session correlation. |
| ![AI diagnosis](https://raw.githubusercontent.com/official-inso/els-go/main/docs/screenshots/03-error-detail-ai.png) | ![Analytics](https://raw.githubusercontent.com/official-inso/els-go/main/docs/screenshots/04-analytics-dashboard.png) |
| Parsed stack trace + AI-assisted diagnosis: what broke, where, how to fix. | Timeline, donuts, top URLs/IPs, hourly heatmap, **version-regression widget**. |

Don't have an API key yet? **[Sign up at lk.insoweb.ru](https://lk.insoweb.ru)** — takes under a minute.

## Requirements

- A C11 compiler (gcc/clang)
- [libcurl](https://curl.se/libcurl/) (development headers)
- POSIX threads (pthreads)

## Build

```bash
make            # build static + shared lib and examples into build/
make test       # run the test suite under AddressSanitizer + UBSan
make leakcheck  # run the suite under macOS `leaks`
```

Or with CMake:

```bash
cmake -B build && cmake --build build
```

Link your program against `libels.a` (or `libels.so`) plus libcurl and pthread:

```bash
cc myapp.c build/libels.a -lcurl -lpthread -o myapp
```

## Quick Start

```c
#include "els.h"

int main(void) {
    els_config_t cfg;
    els_config_init(&cfg);              // fill defaults first
    cfg.api_key = getenv("ELS_API_KEY");
    cfg.app_slug = "my-service";
    cfg.deployment_env = "PRODUCTION";

    els_status_t st;
    els_client_t *client = els_client_new(&cfg, &st);
    if (!client) { /* els_strerror(st) */ return 1; }

    els_capture_opts_t opts = {0};
    opts.url = "/api/orders";
    opts.level = ELS_LEVEL_ERROR;
    opts.has_level = 1;
    els_capture_error(client, "order processing failed", &opts); // non-blocking

    els_info(client, "service started");

    els_client_free(client);            // graceful: drains queue, sends remainder
    return 0;
}
```

## Core Concepts

### Async vs Sync

Capture calls are **non-blocking** — they enqueue an entry and return immediately:

```c
els_capture_error(client, "boom", &opts);
els_info(client, "started");
```

For critical events where you need **delivery confirmation**, use the blocking
`els_send_sync`:

```c
els_status_t rc = els_send_sync(client, "payment failed", &opts);
if (rc != ELS_OK) { /* not delivered */ }
```

### Level Shortcuts

```c
els_debug(client, "cache warm");
els_info(client, "user logged in");
els_warning(client, "retry budget low");
els_error(client, "validation failed");
els_critical(client, "disk full");
```

### Per-entry options

```c
const char *keys[]   = {"order_id"};
const char *values[] = {"A-1029"};
els_capture_opts_t opts = {0};
opts.url = "/api/checkout";
opts.level = ELS_LEVEL_CRITICAL;
opts.has_level = 1;
opts.stack = "frame 0\nframe 1";
opts.meta_keys = keys;
opts.meta_values = values;
opts.meta_count = 1;
els_capture_message(client, "checkout event", ELS_LEVEL_INFO, &opts);
```

## Features

### User Context

```c
els_set_user(client, "usr_123", "john@example.com", "John Doe");
// subsequent entries carry user.id / user.email / user.name in meta
els_clear_user(client);
```

### Sampling & Level Filtering

```c
cfg.sample_rate = 0.1;          // send ~10% of non-critical entries
cfg.filter_by_level = 1;
cfg.min_level = ELS_LEVEL_WARNING;  // drop debug + info
```

Critical-level entries always pass regardless of the sample rate.

### Health Check

```c
if (els_health(client) != ELS_OK) { /* server unreachable */ }
```

### Disk Buffering

When the server is unreachable after retries, the batch is appended to
`<disk_buffer_dir>/.els-buffer.jsonl`. On the next start the client replays it
before the workers begin. Capped at `max_buffer_bytes` (default 100 MB).

### Metrics

```c
els_stats_t s;
els_get_stats(client, &s);
printf("enqueued=%ld sent=%ld dropped=%ld failed=%ld sampled=%ld\n",
       s.enqueued, s.sent, s.dropped, s.failed, s.sampled);
```

### Graceful Shutdown

```c
els_client_free(client);   // stop → drain queue → send → buffer remainder → join
```

## Configuration

```c
els_config_t cfg;
els_config_init(&cfg);          // always call first to set defaults

cfg.api_key            // required
cfg.app_slug           // recommended
cfg.deployment_env     // "DEV" | "STAGING" | "PRODUCTION" (default "DEV")
cfg.service_name       // optional
cfg.app_version        // any string up to 128 chars (see Versioning)
cfg.auth_header        // "bearer" (default) | "x-api-key"

cfg.batch_size         // max entries per request (default 50)
cfg.flush_interval_ms  // partial-batch flush (default 5000)
cfg.queue_capacity     // in-memory queue, drop-oldest beyond it (default 4096)
cfg.sender_threads     // parallel senders (default 2)
cfg.max_retries        // retry attempts (default 3)
cfg.retry_base_delay_ms// doubles each attempt (default 1000)
cfg.timeout_ms         // per-request timeout (default 10000)

cfg.sample_rate        // 0.0-1.0, critical always sent (default 1.0)
cfg.filter_by_level    // 0 = capture all (default)
cfg.min_level          // minimum captured level

cfg.disk_buffer_dir    // default: $TMPDIR or /tmp
cfg.max_buffer_bytes   // default 100 MB

cfg.on_error           // void(*)(const char *msg, void *ud) for internal errors
cfg.on_error_user_data
```

## Memory & Thread Safety

- **Thread-safe.** A single `els_client_t` may be shared by any number of
  threads. Capture calls take a short lock on the bounded queue and return.
- **Bounded memory.** The queue caps in-flight entries at `queue_capacity`;
  beyond it the oldest entry is dropped (counted in `stats.dropped`).
- **Leak-free.** Every entry is heap-allocated once and freed exactly once
  (after send, after disk write, on overflow, or on shutdown). Verified with
  AddressSanitizer (`make test`) and macOS `leaks` (`make leakcheck`) — zero
  leaks.
- **No global state** beyond a reference-counted `curl_global_init`.

## Versioning

`app_version` powers ELS analytics for **regression detection** and
version-aware timelines. ELS accepts any string up to 128 characters
(semver, CalVer, date-compact, git SHA, prefixed, opaque) and auto-detects the
format. Recommended: inject the build version via your CI.

## Examples

- [`examples/basic.c`](examples/basic.c) — init, capture, flush, free
- [`examples/message_levels.c`](examples/message_levels.c) — all levels + metadata
- [`examples/high_throughput.c`](examples/high_throughput.c) — many producer threads
- [`examples/graceful_shutdown.c`](examples/graceful_shutdown.c) — drain on free
- [`examples/sync_critical.c`](examples/sync_critical.c) — guaranteed delivery
- [`examples/health_and_stats.c`](examples/health_and_stats.c) — health + metrics
- [`examples/user_context.c`](examples/user_context.c) — user identity
- [`examples/custom_config.c`](examples/custom_config.c) — tuning every knob

## Why ELS

- **High throughput.** Bounded queue + parallel sender threads keep capture
  non-blocking even when the server is slow.
- **Small surface.** One header, links against libcurl + pthread.
- **AI-assisted diagnosis** on every stack trace, out of the box.

## Other ELS SDKs

Same wire format, same dashboard — pick by stack.

**C** (this repo)
- [`els-c`](https://github.com/official-inso/els-c) — this SDK

**Other stacks**
- [`els-go`](https://github.com/official-inso/els-go) — Go SDK with `slog` handler + HTTP middleware
- [`inso-els`](https://github.com/official-inso/els-python) — Python (zero-dependency)
- [`@inso_web/els-client`](https://github.com/official-inso/els-client) — TypeScript / Node / browser
- [`@inso_web/els-express`](https://github.com/official-inso/els-express) — Express middleware
- [`@inso_web/els-next`](https://github.com/official-inso/els-next) — Next.js helpers
- [`@inso_web/els-nest`](https://github.com/official-inso/els-nest) — NestJS module
- [`@inso_web/els-react`](https://github.com/official-inso/els-react) — React Provider, hooks, ErrorBoundary
- [`@inso_web/els-vue`](https://github.com/official-inso/els-vue) — Vue 3 plugin
- [`Inso.Els`](https://github.com/official-inso/els-csharp) — .NET (Core + ASP.NET Core + ILogger)
- [`io.github.official-inso:els-core`](https://github.com/official-inso/els-java) — Java + Spring Boot starter + SLF4J

## Pricing

Free tier — **24-hour log retention**. See **[lk.insoweb.ru](https://lk.insoweb.ru)** for the full tariff matrix.

## License

MIT

# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [0.5.2] - 2026-05-21

### Changed

- **Breaking:** complete rewrite into a production-grade, multi-threaded client.
  The previous single-shot, plaintext-HTTP, raw-socket API is replaced by an
  opaque `els_client_t` with a bounded queue and a pool of sender threads.
- Real **HTTPS via libcurl** (the fixed endpoint is no longer configurable; the
  old manual host/port/path fields are gone).
- Non-blocking capture API: `els_capture_error`, `els_capture_message`,
  `els_send_sync`, `els_health`, and `els_debug/info/warning/error/critical`
  shortcuts. A typed `els_level_t` replaces level strings.
- Background batching (size + interval), exponential-backoff retry with
  `Retry-After` handling, and a JSONL disk buffer that replays on next start.
- `sample_rate` sampling (critical always sent), `min_level` filtering,
  `els_set_user` context, `els_get_stats`, `els_flush`, and a graceful
  `els_client_free` that drains the queue and joins workers.
- Thread-safe and **leak-free**: every entry is allocated once and freed once;
  verified with AddressSanitizer (`make test`) and macOS `leaks`
  (`make leakcheck`) — zero leaks.
- Source split into `json.c`, `queue.c`, `transport.c`, `worker.c`, `els.c`.
- Removed the committed `libels.a` artifact; build outputs are now gitignored.
- Aligned to version 0.5.2 across all ELS SDKs; repository moved to
  `github.com/official-inso/els-c`.

## [0.1.x]

### Added

- Initial C99 client over raw POSIX sockets (plaintext HTTP, single error per
  call, embedded-friendly payload builder).

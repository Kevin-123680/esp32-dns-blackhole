# Documentation Navigation

> **AI translation notice:** This English page was translated from the Chinese [README.md](README.md) by AI. The wording may be inaccurate or unnatural. Please refer to the Chinese version as the authoritative source. The linked documents below are currently in Chinese only.

[中文](README.md) | **English (AI translated)**

ESP32-WROOM-32 LAN DNS ad blackhole. Listens on UDP:53 and accepts only sources in the same subnet. Rules use Flash mmap 40-bit hashes plus an exact allowlist; matches return `0.0.0.0` / `::` / empty `NOERROR`, and everything else is forwarded upstream. A records are cached locally. Upstream timeouts return `SERVFAIL`. Wi-Fi is provisioned over serial into NVS.

## One-page data flow

```
Client --udp:53--> [g_sock] dns_task (core1, prio 6, select 100ms)
                       |
                       +-- rules_match  match --> 0.0.0.0 / :: / empty NOERROR
                       +-- A record & cache hit  --> local reply, TTL = remaining
                       +-- miss --> fwd(): rewrite ID to slot -> [g_up] --> 223.5.5.5 / 119.29.29.29
                                                         |
              on_up(): validate source, restore ID, reply to client <-- upstream response
                       also take_a() to cache the first A record
                       timeout 800ms -> SERVFAIL; 3 consecutive timeouts -> switch upstream
```

## Document list

| Document | Contents | When to read |
|---|---|---|
| [architecture.md](architecture.md) | Layering, task model, boot flow, query state machine, memory budget, parameter trade-offs | Before changing behavior or adding features |
| [modules.md](modules.md) | File responsibilities, public interfaces, internal functions, rule binary format, DNS message details | When calling functions or changing formats |
| [testing.md](testing.md) | Host regression tests, benchmarks, on-device acceptance, serial debugging | When verifying code changes |
| [test-report.md](test-report.md) | On-device test record (2026-12-18): chip, flashing, logs, fallback, hash mmap / allowlist / NVS | To see measured results |
| [deployment.md](deployment.md) | Hardware, flashing, router setup, rule updates, log dictionary, troubleshooting | Deployment and troubleshooting |
| [style.md](style.md) | C89 subset, K&R, tabs, naming, header rules | When writing new code |
| [CHANGELOG.md](CHANGELOG.md) | Iteration history | To review what changed |

## Reading paths

- First time taking over: root `README.md` → `architecture.md` → `deployment.md`
- About to change code: `modules.md` → `style.md` → `testing.md`
- Something is wrong on site: troubleshooting table in `deployment.md` → send `s` / `c` / `d` over serial
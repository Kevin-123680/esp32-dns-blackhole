# ESP32 DNS Blackhole

> **AI translation notice:** This English README was translated from the Chinese [README.md](README.md) by AI. The wording may be inaccurate or unnatural. Please refer to the Chinese version as the authoritative source.

[中文](README.md) | **English (AI translated)**

[![License: GPL-3.0](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)

A LAN DNS filter for ESP32-WROOM-32. It listens on UDP:53; when a request matches an ad/tracking rule, it immediately returns a blackhole address. Other requests are forwarded to upstream DNS servers and A records are cached. Rules are stored as hashes in a Flash raw partition and queried through memory mapping, so they do not consume DRAM.

## Features

- Domain-suffix blocking: matches on dot boundaries, so `ad.example.com` does not affect `notad.example.com`
- Blocked responses: A returns `0.0.0.0`, AAAA returns `::`, and other types return an empty `NOERROR` response
- Exact allowlist: allows only the specified domain itself, without affecting its subdomains
- Flash rule table: `DNS2` binary format with CRC32 and ascending-order validation; falls back to 20 built-in rules on error
- Upstream forwarding and failover: returns `SERVFAIL` on timeout and automatically switches to a backup upstream after consecutive timeouts
- A-record cache: up to 128 entries, TTL capped at 300 seconds
- Same-subnet source filtering: serves only clients in the same subnet as the device
- USB serial provisioning: stores Wi-Fi and static IP settings in NVS without recompiling
- Runtime statistics: view configuration, rule summary, and query counters over the serial port

## Hardware and resources

- ESP32-WROOM-32, 4 MB Flash, no PSRAM required
- USB power supply: 5 V / 1 A or higher recommended; only supports 2.4 GHz Wi-Fi
- USB serial (CH9102/CH340 driver)
- Partitions: firmware 1.375 MB, rules partition 2.25 MB, LittleFS 192 KB, coredump 64 KB (no OTA slot; firmware is updated over USB)
- Rule capacity: up to 484,960 hashes (block + allow)
- Typical usage: about 66 KB static RAM (20%), about 770 KB Flash (53%), and about 173 KB heap free at runtime

## Project structure

```text
include/config.h         Factory-default Wi-Fi / static IP / upstream DNS and runtime parameters
include/rules.h          DNS2 rule-block constants and interfaces
include/dns.h            DNS service interface
include/stats.h          Counter interface
src/main.cpp             Serial provisioning, NVS, rules mmap, Wi-Fi state machine
src/dns.c                UDP:53 receive, blocking, cache, forwarding, upstream failover
src/rules.c              Hash validation, binary search, allowlist, fallback
src/stats.c              Runtime statistics
partitions.csv           Flash partition table
platformio.ini           PlatformIO configuration
data/rules.txt           Rule text (generate data/rules.bin after cloning)
tools/mkrule.py          Rule text / dnsmasq -> DNS2 hash block
tools/allow.txt          Exact allowlist (empty by default)
tools/base.txt           Self-maintained base rules
tools/update_rules.ps1   Update rules (Windows)
tools/update_rules.sh    Update rules (Linux / MSYS2)
tools/upload_rules.py    PlatformIO uploadrules custom target
verify/                  Host tests and stub headers
docs/                    Architecture, modules, deployment, testing, style, and other docs
```

## Build and flash

Requires PlatformIO (the `espressif32` platform). Run from the project root:

```bash
pio run
pio run -t upload --upload-port <serial-port>
pio run -t uploadrules --upload-port <serial-port>
pio device monitor -b 115200
```

- `upload` flashes the partition table and firmware
- `uploadrules` writes `data/rules.bin` to the raw `rules` partition
- If you only change rules or the allowlist, run `uploadrules` again

## Configuration

### Option 1: Write NVS over serial (recommended)

Open the serial port at 115200 and send line commands; settings are saved and the device reboots automatically:

```text
wifi <ssid> <password>
net <ip> <gateway> <mask>
resetcfg
```

- `ssid` cannot contain spaces and must be 1–32 characters long; the password must be at most 64 characters
- `ip` must be in the same subnet as `gateway` and must not be identical to it
- `resetcfg` clears NVS and restores the defaults from `include/config.h`

Single-key debug commands:

- `c`: print the current configuration (password hidden)
- `s`: print statistics
- `d`: print the rule summary (in fallback mode, prints the rule list)

### Option 2: Edit `include/config.h`

Change the following defaults, then rebuild and flash:

```c
#define WIFI_SSID "YOUR_WIFI_SSID"
#define WIFI_PASS "YOUR_WIFI_PASSWORD"
#define MY_IP     "192.168.1.53"
#define MY_GW     "192.168.1.1"
#define MY_MASK   "255.255.255.0"
```

If NVS already contains configuration, NVS takes precedence. After changing `config.h`, run `resetcfg` once to return to the new defaults.

## Rules and allowlist

The repository does not commit binary rule artifacts. Generate them after cloning:

```bash
python tools/mkrule.py --allow tools/allow.txt data/rules.txt data/rules.bin
```

Update upstream rules (requires internet access):

```powershell
# Windows
powershell -ExecutionPolicy Bypass -File tools\update_rules.ps1
pio run -t uploadrules --upload-port <serial-port>
```

```bash
# Linux / MSYS2
sh tools/update_rules.sh
pio run -t uploadrules --upload-port <serial-port>
```

- Rule text has one suffix per line; `#` starts a comment. Entries are automatically lowercased, deduplicated, and folded by parent domain; each entry is limited to 47 characters
- Add allowlist entries to `tools/allow.txt`, one domain per line; only the exact domain is allowed
- Rule block format: `DNS2` + version + count + length + CRC32 + ascending 40-bit FNV-1a hashes (separate block and allow sections)
- When rules are loaded, magic, version, length, CRC, and ascending order are validated. On failure, the device falls back to 20 built-in rules

## Router configuration

1. Reserve a static IP for the board in the router (or use a DHCP reservation)
2. Set DHCP DNS1 to the board's IP; keep DNS2 as a public DNS for fallback
3. Disable IPv6 DNS advertisement so clients do not bypass the board
4. Disable secure DNS / DoH in browsers and Private DNS on phones
5. Disable the router's DNS hijacking/protection, AP isolation, and anti-device-blocking features

Verify:

```powershell
nslookup ad.mi.com <board-ip>       # should return 0.0.0.0
nslookup www.baidu.com <board-ip>   # should return a normal IP
```

## Host tests

The tests do not depend on the ESP32; they use gcc and stub headers in `verify/stub/`:

```powershell
gcc -std=c89 -O2 -Wall -Wextra -I include -I verify\stub verify\test_rules.c src\rules.c -o verify\test_rules.exe
.\verify\test_rules.exe data\rules.bin

gcc -std=gnu99 -O1 -Wall -Wextra -I verify\stub -I include -I src verify\test_dns.c src\rules.c -o verify\test_dns.exe
.\verify\test_dns.exe
```

Coverage includes: loading rule blocks and hash vectors, rejecting bad CRC / bad magic / out-of-order blocks, exact allowlist behavior, and fallback; DNS response construction, compression pointers, cache TTL, `SERVFAIL`, and same-subnet filtering.

## Behavior

| Condition | Behavior |
|---|---|
| Block rule matched | A returns `0.0.0.0`, AAAA returns `::`, other types return an empty `NOERROR`, TTL 60 |
| Exact allowlist matched | Skip blocking; continue caching/forwarding |
| A-record cache hit | Answer locally with the remaining TTL in seconds |
| Upstream does not respond within 800 ms | Return `SERVFAIL` |
| 3 consecutive upstream timeouts | Switch to the backup upstream; in-flight queries return `SERVFAIL` |
| Source outside the local subnet | Drop; do not serve |
| Rule partition corrupted or missing | Fall back to 20 built-in rules |
| Wi-Fi disconnected | Reconnect every 10 seconds without rebooting |

## Known limitations

- Handles UDP:53 only; TCP:53 is not supported
- Does not block DoH/DoT, IP-direct ads, or ads on the same domain
- Rules are not hot-reloaded at runtime; after changing rules, reflash and reboot
- No firmware OTA; firmware is flashed over USB
- Keep a public DNS in the router's DHCP DNS2 so all DNS resolution does not fail when the board is offline
- 40-bit hashes can theoretically collide; the chance is negligible at the current rule volume

## Documentation

All documents except this English README and `docs/README_EN.md` are currently in Chinese only.

- [docs/README.md](docs/README.md): documentation navigation
- [docs/README_EN.md](docs/README_EN.md): English documentation navigation (AI translated)
- [docs/architecture.md](docs/architecture.md): architecture and memory budget
- [docs/modules.md](docs/modules.md): module interfaces and rule format
- [docs/deployment.md](docs/deployment.md): deployment and troubleshooting
- [docs/testing.md](docs/testing.md): testing and acceptance
- [docs/style.md](docs/style.md): code style
- [docs/CHANGELOG.md](docs/CHANGELOG.md): change log
- [docs/test-report.md](docs/test-report.md): test report

## License

This project is released under the GNU General Public License version 3 ([GPL-3.0](LICENSE)).
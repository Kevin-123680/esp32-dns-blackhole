# 真机测试报告（2026-12-18）

> 第 1–7 节为上一版（明文规则 / LittleFS）真机记录，保留作历史；最新版（Flash mmap 40-bit 哈希 + 精确白名单 + NVS 配网 + 同网段过滤）的回归结果见第 8 节。

## 环境

- 主机：Windows，PowerShell 7.6.4
- 工具链：PlatformIO 6.2.0（`D:\platformio\penv\Scripts\pio.exe`），espressif32 6.13.0 / Arduino core 2.0.17，esptool 4.11.0
- 串口：COM5，USB-Enhanced-SERIAL CH9102（VID:PID `1A86:55D4`）
- 固件基线：`pio run` → `[SUCCESS]`，零 warning，RAM 35.6%（116,744 / 327,680 B），Flash 39.6%（779,053 / 1,966,080 B）
- 网络环境（本轮补测）：手机热点 `YOUR_WIFI_SSID`，2.4GHz ch1，RSSI -54；板子静态 `10.72.8.53/24`，网关 `10.72.8.163`；测试客户端 PC WLAN Intel AX200 `10.72.8.244`
- 编译/烧录命令：

```powershell
Set-Location 'E:\esp32-dns-blackhole'
$env:PLATFORMIO_CORE_DIR='D:\platformio'
& 'D:\platformio\penv\Scripts\pio.exe' run
& 'D:\platformio\penv\Scripts\pio.exe' run -t upload --upload-port COM5
& 'D:\platformio\penv\Scripts\pio.exe' run -t uploadfs --upload-port COM5
```

## 1. 芯片识别（esptool 4.11.0）

| 项 | 结果 |
|---|---|
| Chip | ESP32-D0WD-V3 (revision v3.1) |
| Features | WiFi, BT, Dual Core, 240MHz |
| Crystal | 40MHz |
| MAC | b8:bb:xx:xx:xx:xx |
| Flash | 4MB（Manufacturer 68, Device 4016） |

与 ESP32-WROOM-32 规格一致（4MB Flash、无 PSRAM）。

## 2. 烧录

| 步骤 | 结果 |
|---|---|
| `pio run -t upload --upload-port COM5` | 写 785,632 B，Hash verified，`[SUCCESS]` 20.64 s |
| `pio run -t uploadfs --upload-port COM5` | 写 LittleFS 131,072 B，Hash verified，`[SUCCESS]` 4.5 s |

## 3. 启动日志（最终固件）

```
=== esp32 dns blackhole ===
[main] reset=POWERON
[   254][I][rules.c:151] rules_load(): [rules] load ok: 908 rules, ver=1
[rules] 908 rules, ver=1
[wifi] join YOUR_WIFI_SSID
[   358][I][dns.c:289] up_set(): [dns] upstream -> 223.5.5.5
[   365][I][dns.c:550] dns_start(): [dns] listen :53, rules=908
[   534][W][WiFiGeneric.cpp:1062] _eventCallback(): Reason: 202 - AUTH_FAIL
[wifi] up, ip=10.72.8.53 rssi=-54
```

- 上电到 DNS 就绪约 365 ms
- 串口键 `s` → 正常输出 `[stat]` 行
- 串口键 `d` → 正常逐条打印规则（LittleFS 中 908 条规则保持完好）
- `Reason: 202 - AUTH_FAIL` 仅出现在启动瞬间一次，随后自动连上热点并保持在线

## 4. 兜底路径（`pio run -t erase` 后只烧固件、不烧 LittleFS）

`LittleFS.begin(false)` 不再自动格式化；挂载失败直接兜底 20 条，规则分区保持原样：

```
=== esp32 dns blackhole ===
[main] reset=POWERON
E (218) esp_littlefs: ... Corrupted dir pair at {0x0, 0x1}
E (220) esp_littlefs: mount failed, (-84)
E (223) esp_littlefs: Failed to initialize LittleFS
[   233][E][LittleFS.cpp:98] begin(): Mounting LittleFS failed! Error: -1
[main] littlefs mount fail, fallback
[   251][W][rules.c:170] rules_fallback(): [rules] fallback: 20 rules
[rules] 20 rules, ver=0
[wifi] join YOUR_WIFI_SSID
[   357][I][dns.c:289] up_set(): [dns] upstream -> 223.5.5.5
[   364][I][dns.c:550] dns_start(): [dns] listen :53, rules=20
```

- 规则缺失/分区损坏 → 自动退 20 条内置规则，version=0，不格式化 LittleFS
- 重新 `uploadfs` 后复位 → `[rules] load ok: 908 rules, ver=1` 恢复

## 5. 网络端到端测试（本轮补测，全部通过）

板子静态 IP `10.72.8.53` 加入手机热点 `YOUR_WIFI_SSID`（热网段 `10.72.8.0/24`，网关 `10.72.8.163`）。

| 用例 | 命令 / 报文 | 结果 |
|---|---|---|
| 热点连接 | 串口日志 | `[wifi] up, ip=10.72.8.53 rssi=-54` |
| 命中规则 A | `Resolve-DnsName ad.mi.com -Server 10.72.8.53 -Type A` | `0.0.0.0`，TTL 60 |
| 子域后缀匹配 | 裸 UDP 查询 `x.ad.mi.com A` | `0.0.0.0`，ANCOUNT=1 |
| 命中规则 AAAA | `AD.MI.COM AAAA`（大写） | `::`，长度 55 |
| 命中规则 HTTPS(65) | 裸 UDP 查询 `ad.mi.com` type=65 | NOERROR，ANCOUNT=0，长度 27 |
| 未命中转发 | `www.baidu.com A` 第一次 | CNAME + 2 条真实 A（36.144.42.114 / 36.144.42.93） |
| 缓存命中 | `www.baidu.com A` 第二次 | 返回缓存单条 A `36.144.42.114`，TTL 剩余 108 |
| 计数器 | 串口 `s` | `q=3 blk=1(33%) cache=1 fwd=1 err=0 heap=121428` |
| 更多裸查询 | `ad.mi.com` A、`x.ad.mi.com` A、`AD.MI.COM` AAAA、`ad.mi.com` HTTPS、`www.baidu.com` A×2 | 分别命中/转发/缓存，计数器 `q=8 blk=4 cache=2 fwd=2 err=0` |

- 放大写查询命中正常（`lower()` 生效）
- 缓存命中时只回一条 A，TTL 随剩余秒数递减；上游 TTL 超过 300 秒会被截到 300

## 6. 本轮发现并修复的问题

### 6.1 日志被编译裁剪（首轮）

**现象**：首版固件烧录后串口只出现 `main.cpp` 的 `Serial.printf` 输出，`rules.c` / `dns.c` / `stats.c` 里的 `ESP_LOGI/W` 一条不出。

**根因**：Arduino SDK 的 sdkconfig 里 `CONFIG_LOG_MAXIMUM_LEVEL=1`，这三个 `.c` 直接 `#include "esp_log.h"`，`ESP_LOGI/W` 在编译期被裁掉。

**修复**：

- `src/dns.c`、`src/rules.c`、`src/stats.c`：`#include "esp_log.h"` → `#include "esp32-hal-log.h"`
- 新增 `verify/stub/esp32-hal-log.h`（宿主机测试桩）
- 重新编译后 Flash 777,645 → 779,029 B

### 6.2 缓存 TTL 单位混用（本轮真机暴露）

**现象**：真机端到端查询发现 `cache` 计数始终为 0，同一域名连续查询每次都重新转发上游。

**根因**：`now_ms()` 是毫秒，上游 TTL 是秒；`take_a()` 里写缓存用的是 `now + ttl`，导致 47 秒的缓存实际只存活 47 毫秒；`cache_get()` 返回的 `exp - now` 也把毫秒当秒用了。

**修复**：

- `src/dns.c`：`cache_put(name, ip, now + ttl * 1000u)`
- `src/dns.c`：`cache_get()` 返回 `(rem + 999u) / 1000u`（毫秒差向上取整成秒）
- `verify/test_dns.c`：新增缓存命中/过期用例（上游 TTL 60s → 1s 后返回 59s，60s 后过期不命中）
- 宿主机 `test_rules` / `test_dns` 输出 `ALL OK`
- 真机复测：`www.baidu.com` 第一次转发、第二次 `cache=1`，缓存生效

## 7. 未完成项

以下项目本轮未测，保留待补测：

1. 路由器 NAT 场景（校园网 Portal 单终端限制下由路由器作为唯一登录端）
2. Wi-Fi 断开 30 秒再恢复：`[wifi] lost, reconnecting` → `[wifi] up`
3. 上游连续 3 次超时切备用 `119.29.29.29`，以及回 `SERVFAIL` 路径（需人为断上游或改配置模拟）
4. 手机热点每次重启后网关/网段可能变化，`config.h` 需重新匹配静态 IP（测试环境另记）

## 结论

芯片识别、固件烧录、LittleFS 规则烧录、908 条规则载入、20 条兜底路径、串口 `s` / `d` 调试键、日志输出均通过；网络端到端（热点连接、规则黑洞 A/AAAA/HTTPS、子域匹配、上游转发、A 缓存命中）全部通过。本轮发现并修复了缓存 TTL 毫秒/秒混用的 bug，并将 `LittleFS.begin(true)` 改为 `false`（挂载失败不自动格式化，直接回退 20 条兜底），宿主机与真机回归均通过。

---

## 8. 二次真机回归：Flash mmap 哈希 + 白名单 + NVS + 同网段过滤（2026-12-18）

### 8.1 构建与资源

```powershell
Set-Location 'E:\esp32-dns-blackhole'
$env:PLATFORMIO_CORE_DIR='D:\platformio'
& 'D:\platformio\penv\Scripts\pio.exe' run
& 'D:\platformio\penv\Scripts\pio.exe' run -t upload --upload-port COM5
& 'D:\platformio\penv\Scripts\pio.exe' run -t uploadrules
```

| 项 | 旧版 | 新版 |
|---|---|---|
| RAM（静态） | 35.6%（116,744 B） | **20.4%（66,928 B）** |
| Flash（当前分区） | 779,053 / 1,966,080 B | **770,913 / 1,441,792 B（53.5%）** |
| 运行时 `heap` | 121,428 B | **173,252 B**（后续查询后 173,008–173,056 B） |
| 规则存储 | LittleFS `/rules.bin` 18,660 B，DRAM 静态表 | raw `rules` 分区 4,572 B（908×5+32），mmap 0 RAM |
| 编译警告 | 0 | **0** |
| 规则分区烧录 | `uploadfs` | `uploadrules`（写 0x170000，默认 COM5，支持 `--upload-port`） |

新分区表：`app0` 0x10000/0x160000，`rules` 0x170000/0x250000，`spiffs` 0x3C0000/0x30000，`coredump` 0x3F0000/0x10000；启动无 core dump 分区缺失报错。

### 8.2 宿主机回归

- `verify/test_rules.exe data/rules.bin` → **ALL OK**
  - 哈希向量：`rules_hash40("ad.mi.com") == 0x20e26c1a57`（与 `mkrule.py` 一致）
  - 真实块：`load ok: 908 block, 0 allow, ver=2`；后缀/边界/大小写口径全部通过
  - 坏 CRC / 坏 magic / 未升序：均返回 -1，旧状态 `count=908` 且 `ad.mi.com` 仍命中
  - 合成 allow 块（block 2 / allow 1）：`ok.ad.test.com` 放行，`x.ok.ad.test.com` 仍命中父 block，其它正常
  - 兜底：20 条，`allow=0 ver=0`
- `verify/test_dns.exe` → **ALL OK**（原 8 组 DNS 报文/缓存用例 + 同网段过滤）
  - `10.72.8.53/255.255.255.0`：放行 `10.72.8.244`，拒绝 `10.72.9.1`、`192.168.1.5`
  - 非法 mask/ip：`source subnet filter off`，任意来源放行

### 8.3 启动日志（最终固件）

```
=== esp32 dns blackhole ===
[main] reset=POWERON
[cfg] ssid=YOUR_WIFI_SSID pass=*** ip=10.72.8.53 gw=10.72.8.163 mask=255.255.255.0
[   225][I][rules.c:192] rules_load(): [rules] load ok: 908 block, 0 allow, ver=2
[rules] 908 rules, allow=0, ver=2
[wifi] join YOUR_WIFI_SSID
[   336][I][dns.c:89] dns_set_net(): [dns] source subnet filter on: 10.72.8.53 / 255.255.255.0
[   511][I][dns.c:314] up_set(): [dns] upstream -> 223.5.5.5
[   517][I][dns.c:578] dns_start(): [dns] listen :53, rules=908
[wifi] up, ip=10.72.8.53 rssi=-55
```

- 串口 `s`：`[stat] q=0 blk=0(0%) cache=0 fwd=0 err=0 heap=173252`
- 串口 `c`：`[cfg] ssid=YOUR_WIFI_SSID pass=*** ip=10.72.8.53 gw=10.72.8.163 mask=255.255.255.0`
- 串口 `d`：`[rules] hash mode: block=908 allow=0 ver=2`

### 8.4 网络端到端

PC 仍在手机热点 `YOUR_WIFI_SSID`，WLAN `10.72.8.244/24`，板子固定 `10.72.8.53/24`。

| 用例 | 结果 |
|---|---|
| `ad.mi.com` A | `0.0.0.0` TTL 60 |
| `x.ad.mi.com` A | `0.0.0.0` TTL 60（子域后缀命中） |
| `ad.mi.com` AAAA | `::` TTL 60 |
| `www.baidu.com` 首次 | CNAME + 2 条真实 A（`36.144.42.93` / `36.144.42.114`） |
| `www.baidu.com` 再次 | 缓存命中单条 A `36.144.42.93` TTL 39；统计 `q=5 blk=3(60%) cache=1 fwd=1 err=0 heap=173020` |
| 精确白名单（临时） | `tools/allow.txt` 写 `pagead2.googlesyndication.com` → 908 block/1 allow；`pagead2.googlesyndication.com` 放行返回真实 A `120.253.253.230` TTL 250；`x.pagead2.googlesyndication.com` 仍 `0.0.0.0` TTL 60；恢复空白名单后 `pagead2...` 回到 `0.0.0.0` TTL 60 |
| 规则分区损坏兜底 | `esptool erase_region 0x170000 0x1000` 后重启：`[main] rules partition bad, fallback` → `[rules] fallback: 20 rules` → `[rules] 20 rules, allow=0, ver=0`；`uploadrules` 后恢复 908 |
| 串口 `wifi YOUR_WIFI_SSID YOUR_WIFI_PASSWORD` | 打印 `[cfg] saved, restarting` → `rst:0xc (SW_CPU_RESET)` → 重启后 `[cfg]` 正常、Wi-Fi 自动连上 |
| 串口 `net 10.72.8.52 10.72.8.163 255.255.255.0` | 重启后 `[cfg] ip=10.72.8.52`、`[wifi] up, ip=10.72.8.52`，在 `.52` 上查询 `ad.mi.com` 返回 `0.0.0.0`；随后改回 `.53` 并验证 |
| 串口非法 `net 10.72.9.53 ...` | 拒绝并打印 `[cfg] usage: net <ip> <gw> <mask> (same subnet, ip!=gw)`，不重启不写入 |
| 串口 `resetcfg` | `[cfg] cleared, restarting` → SW 重启 → `[cfg]` 恢复 `config.h` 默认值，规则仍为 908 |
| 最终状态 | `[rules] 908 rules, allow=0, ver=2`；`ad.mi.com`→`0.0.0.0`，`pagead2...`→`0.0.0.0`；`[stat] q=2 blk=2(100%) cache=0 fwd=0 err=0 heap=173008` |

### 8.5 本轮未真机覆盖

1. 其它网段真实来源包被丢弃：宿主机单测已覆盖 `net_allowed()`，真机同网段环境无法伪造他网源地址，需在双网段环境补测
2. 路由器 NAT 场景（校园网 Portal 单终端限制）
3. Wi-Fi 断开 30 秒恢复、上游连续超时切备用 119.29.29.29
4. `uploadrules` 写入超大规则表（接近 484,960 条）的烧录耗时/启动 CRC 耗时
5. 后续居家中控 MQTT/Home Assistant 接入（本轮明确暂缓）
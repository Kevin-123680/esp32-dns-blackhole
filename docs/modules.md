# 模块与接口

## 文件地图

| 文件 | 职责 |
|---|---|
| `platformio.ini` | esp32dev + `espressif32@^6.9.0` + `partitions.csv` + `extra_scripts` + `CORE_DEBUG_LEVEL=3` |
| `partitions.csv` | 4MB Flash 分区：app0 1.375MB / rules 2.25MB raw / spiffs 192KB / coredump 64KB |
| `include/config.h` | 出厂默认配置（SSID/密码/静态 IP/上游）与运行参数 |
| `include/rules.h` | DNS2 哈希块常量、规则哈希/匹配接口 |
| `include/dns.h` | `dns_start`、`dns_set_net`、`dns_evicted` |
| `include/stats.h` | 计数器枚举与统计接口 |
| `src/main.cpp` | 入口：NVS 配置、串口命令、mmap 载规则、WiFi、起 DNS |
| `src/dns.c` | 同网段过滤、DNS 报文处理、缓存、转发、pending、超时、切上游 |
| `src/rules.c` | CRC32、40-bit FNV-1a、DNS2 校验、二分查找、精确白名单、兜底 |
| `src/stats.c` | 计数器累加、60 秒日志、格式化输出 |
| `data/rules.bin` | `mkrule.py` 产物，烧进 raw `rules` 分区（偏移 0x170000） |
| `data/rules.txt` | 规范化后的规则文本（可读版，908 条） |
| `tools/mkrule.py` | 文本/dnsmasq/allow → DNS2 哈希块 |
| `tools/allow.txt` | 精确白名单源（默认空） |
| `tools/base.txt` | 20 条自维护主域（六大联盟兜底） |
| `tools/update_rules.ps1` / `.sh` | 拉秋风规则 + 合并 base + 调 `mkrule.py` |
| `tools/upload_rules.py` | PlatformIO extra script：`pio run -t uploadrules` |
| `verify/` | 宿主机测试、bench、gcc 桩头文件 |

## 依赖关系

```
main.cpp
 ├─ Preferences (NVS: dnsbh)
 ├─ esp_partition_mmap -> rules_load / rules_fallback / rules_count / rules_allow_count / rules_ver / rules_dump
 ├─ dns_set_net / dns_start
 └─ stats_tick / stats_dump

dns.c
 ├─ rules.c   rules_match
 ├─ stats.c   stats_inc
 └─ config.h

stats.c
 └─ dns.c     dns_evicted()   (读后清零 PEND_FULL 标志)
```

`main.cpp` 是 C++，`dns.c` / `rules.c` / `stats.c` 是 C。所有对外头文件都包了 `extern "C"`；漏了会链接期 `undefined reference`。

## 对外接口

### `include/config.h`

| 宏 | 当前默认 | 说明 |
|---|---|---|
| `WIFI_SSID` / `WIFI_PASS` | `YOUR_WIFI_SSID` / `YOUR_WIFI_PASSWORD` | 出厂默认；NVS 有值时被覆盖 |
| `MY_IP` / `MY_GW` / `MY_MASK` | `192.168.1.53` / `192.168.1.1` / `255.255.255.0` | 出厂默认；NVS 有值时被覆盖 |
| `UP1_IP` / `UP2_IP` | `223.5.5.5` / `119.29.29.29` | 上游 DNS，超时后互切 |
| `DNS_PORT` | 53 | 监听端口 |
| `UP_TIMEOUT_MS` | 800 | 上游超时（毫秒） |
| `CACHE_TTL_MAX` | 300 | 缓存 TTL 上限（秒） |
| `CACHE_N` | 128 | A 缓存槽数 |
| `PEND_N` | 64 | 在途查询槽数 |
| `TASK_STACK` | 8192 | dns 任务栈（字节） |

### `include/rules.h`

```c
#define QNAME_LEN       64
#define RULE_HASH_BYTES 5
#define RULE_HDR        32
#define RULE_MAGIC...   "DNS2"
#define RULE_VER        2
#define RULE_PART_SIZE  0x250000
#define RULE_MAX_HASH   ((RULE_PART_SIZE - RULE_HDR) / RULE_HASH_BYTES)  /* 484960 */

int      rules_load(const uint8_t *buf, int len);
void     rules_fallback(void);
int      rules_match(const char *qname);
int      rules_count(void);
int      rules_allow_count(void);
uint32_t rules_ver(void);
uint64_t rules_hash40(const char *domain);
uint32_t crc32(const uint8_t *p, int n);
void     rules_dump(void);
```

| 函数 | 输入 | 返回 | 副作用 |
|---|---|---|---|
| `rules_load` | DNS2 块指针 + 可用长度 | block 条数；`-1` 失败 | 只登记指针不复制；全部校验通过才切换，失败时旧状态完好 |
| `rules_fallback` | — | — | 切到内置 20 条，`g_ver = 0` |
| `rules_match` | 小写 QNAME | 1 命中 / 0 未命中 | 先查 allow 精确放行，再查 block 后缀；兜底模式线性比较 |
| `rules_count` | — | block 条数（兜底为 20） | 无 |
| `rules_allow_count` | — | allow 条数 | 无 |
| `rules_ver` | — | 规则块版本（2 / 兜底 0） | 无 |
| `rules_hash40` | 小写域名字符串 | 40-bit FNV-1a | 无 |
| `crc32` | 指针 + 长度 | IEEE CRC-32 | 首次调用初始化 256 项表 |
| `rules_dump` | — | — | 哈希模式打摘要；兜底模式逐条打印 |

### `include/dns.h`

```c
void dns_start(void);
void dns_set_net(const char *ip, const char *mask);  /* 只收同网段; 非法参数关闭过滤 */
int  dns_evicted(void);     /* 读后清零: 1 = 上一分钟有 pending 表满丢包 */
```

### `include/stats.h`

```c
enum { ST_TOTAL = 0, ST_BLOCK, ST_CACHE, ST_FWD, ST_ERR, ST_MAX };

void stats_inc(int k);
void stats_tick(void);
void stats_dump(void);
```

## 内部实现要点

### `src/main.cpp`

| 函数 | 作用 |
|---|---|
| `reset_name` | ESP 复位原因 → POWERON/SW/PANIC/BROWNOUT/WDT/DEEPSLEEP/OTHER |
| `cfg_load` | 读 NVS 命名空间 `dnsbh` 的 `ssid/pass/ip/gw/mask`；缺失/非法回退 `config.h`；网络参数需 `net_valid()` |
| `cfg_save_wifi` / `cfg_save_net` | 写 NVS 并 commit |
| `cmd_wifi` / `cmd_net` / `cmd_reset` | 串口行命令处理；保存/清空后 `ESP.restart()` |
| `cmd_run` | 识别 `wifi `、`net `、`resetcfg` |
| `loop()` 串口解析 | 单键 `d` 规则摘要、`s` 统计、`c` 配置；`w/r/n` 开头进入行缓冲，`\n` 执行 |
| `load_rules` | 查 raw 分区 `rules` → `esp_partition_mmap` → `rules_load`；失败打日志并 `rules_fallback()` |
| `wifi_begin` | `persistent(false)`、STA、关 sleep、静态 IP 配置、`WiFi.begin(g_ssid, g_pass)` |
| `wifi_tick` | 状态变化打日志；断开每 10 秒 `WiFi.reconnect()` |

NVS 命名空间 `dnsbh`：`ssid`（1..32 字符）、`pass`（≤64）、`ip/gw/mask`（IPv4 字符串，同网段且 ip != gw）。串口行缓冲 160 字节，超长部分丢弃。

### `src/dns.c`

内部常量：`MAXP 1500`（收包缓冲）、`QSEC 12`（DNS 头长）、`QSAVE 96`（超时回包保存前缀）。

`struct pend`（64 个）：客户端地址、QNAME、原包前缀 96 B、发起时刻 `tick`、原始 ID `cid`、`qtype`、`qlen`、`qend`、`used`。

`struct cent`（128 个）：QNAME、IPv4、过期时刻 `exp`、`used`。

| 函数 | 作用 |
|---|---|
| `now_ms()` | `xTaskGetTickCount() * portTICK_PERIOD_MS` |
| `dns_set_net(ip, mask)` | `inet_addr` 取网络序地址，保存 `g_net = ip & mask`、`g_mask`；非法 (0/全 1 mask 或 `inet_addr` 失败) 关闭过滤并告警 |
| `net_allowed(addr)` | `g_mask == 0` 直接放行；否则 `(addr & g_mask) == g_net` |
| `parse_name(p, len, off, out, osz, &end)` | 解析 QNAME，支持压缩指针，最多 8 跳；`out == NULL` 时只求结束位置 |
| `cache_get` / `cache_put` | 查缓存（毫秒差向上取整秒）/ 写缓存（同名覆盖，空槽优先，淘汰最早过期） |
| `take_a` | 从上游应答解析报头与 Answer，取第一条 A 写缓存，TTL 截到 300s 并转毫秒 |
| `build_neg` | 黑洞应答：0x8180，A→0.0.0.0 TTL60，AAAA→:: TTL60，其它→空 NOERROR |
| `build_a` | 用缓存 IP 写 A 应答，TTL 可指定 |
| `build_fail` | SERVFAIL（0x8182），ANCOUNT=0 |
| `up_set` / `up_switch` / `flush_pend` | 设置当前上游 / 切上游（先 flush 在途）/ 在途全部回 SERVFAIL |
| `fwd` | 分配 pending 槽、保存现场、改 ID 转发 |
| `on_client` | 收客户端包；先 `net_allowed` 过滤，再解析、规则/缓存/转发分流；单轮最多 64 包 |
| `on_up` | 收上游回包，校验来源、还原 ID、缓存 A、回客户端 |
| `expire` | 超时回 SERVFAIL；`dead` 累计到 `g_uperr`，≥3 切上游并清零 |
| `dns_task` | select 事件循环（100 ms 超时），依次 `on_client` / `on_up` / `expire` |
| `dns_start` | 建 socket、bind 53、非阻塞、起任务（core 1，prio 6） |

### `src/rules.c`

- `crc_init` / `crc32`：标准 IEEE 0xEDB88320 查表
- `rules_hash40`：40-bit FNV-1a；`mkrule.py` 同步实现
- `get40` / `find_hash`：5 字节小端读取 + 升序二分查找
- `chk_sorted`：校验 block/allow 各自严格升序
- `rules_load`：头校验（magic/ver/hdr_size/计数/长度）→ CRC → 升序 → 登记 `g_block/g_allow/g_n/g_allow_n/g_ver`
- `rules_fallback`：20 条内置域名（Flash 常量，不占表）
- `rules_match`：allow 整域名 hash 命中即放行；否则逐后缀查 block；`suf_match` 仅兜底模式使用

## 规则二进制格式（`data/rules.bin` / raw `rules` 分区）

小端序，头 32 字节：

| 偏移 | 长度 | 字段 | 说明 |
|---|---|---|---|
| 0 | 4 | magic | `"DNS2"` |
| 4 | 2 | ver | u16 = 2 |
| 6 | 2 | hdr_size | u16 = 32 |
| 8 | 4 | block_cnt | u32，block 哈希条数（≥1） |
| 12 | 4 | allow_cnt | u32，精确白名单条数（可为 0） |
| 16 | 4 | data_size | u32 = (block_cnt + allow_cnt) × 5 |
| 20 | 4 | crc32 | u32，对偏移 32 起 `data_size` 字节载荷做 IEEE CRC-32 |
| 24 | 8 | reserved | 全 0 |
| 32 | block_cnt×5 | block 哈希 | 40-bit 小端，严格升序 |
| … | allow_cnt×5 | allow 哈希 | 40-bit 小端，严格升序 |

- 当前 908 block / 0 allow = 32 + 4,540 = **4,572 B**
- 分区容量 `0x250000`，最大 484,960 条（block+allow）
- `tools/mkrule.py` 做小写、去重、字符集过滤、父域折叠（只折叠 block，allow 不折叠）、超 47 字符丢弃并 warn、哈希、排序、CRC
- 匹配按点边界后缀：`ad.mi.com` 命中 `x.ad.mi.com` 和 `ad.mi.com`，不命中 `notad.mi.com`
- allow 只精确匹配：allow `pagead2.googlesyndication.com` 时该域名放行，`x.pagead2.googlesyndication.com` 仍被 block 命中

## 串口命令

| 输入 | 行为 |
|---|---|
| `c` | 打印当前 NVS/默认配置（密码 `***` 或 `(empty)`） |
| `s` | 立刻打印统计行 |
| `d` | 哈希模式打印 `hash mode: block=N allow=A ver=2`；兜底模式逐条打印 20 条 |
| `wifi <ssid> <pass>\n` | 校验长度 → 写 NVS → `[cfg] saved, restarting` → SW 重启 |
| `net <ip> <gw> <mask>\n` | 校验 IPv4、同网段、ip!=gw → 写 NVS → 重启 |
| `resetcfg\n` | `p.clear()` 清空 `dnsbh` 命名空间 → 提示 → 重启（恢复 `config.h` 默认） |

## DNS 报文字段口径

- 正常黑洞应答：flags `0x8180`（QR=1、RD=1、RA=1、RCODE=0），QDCOUNT 保留 1，ANCOUNT=1（A/AAAA）或 0（其它类型），NS/AR 清零
- A 应答：RR 名用 `0xC00C` 指向问题区 QNAME；TYPE=1、CLASS=1、TTL=60、RDLEN=4、RDATA `0.0.0.0`
- AAAA 应答：TYPE=28、RDLEN=16、RDATA 全 0
- SERVFAIL：flags `0x8182`，ANCOUNT=0
- 缓存应答 TTL 写剩余秒数（`exp - now` 毫秒差向上取整）
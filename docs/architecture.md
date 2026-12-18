# 架构设计

## 定位

一台 ESP32-WROOM-32 常驻局域网，当 DNS 过滤器用：查广告/统计域名回 `0.0.0.0`，其余照常转发上游，A 记录做一层本地缓存。目标是把"规则黑洞"从路由器/软路由搬到一块 24 元的板子上。

不做的事：不做 DoH/DoT、不做 TCP:53、不做网页配置、不做运行期规则热更新、不做固件 OTA。以后接居家中控时，本版已多留出约 50KB DRAM（实测剩余堆约 173KB）。

## 分层

| 层 | 位置 | 职责 |
|---|---|---|
| 入口胶水 | `src/main.cpp` | 串口命令、NVS 配网、mmap 载规则、Wi-Fi 状态机 |
| DNS 引擎 | `src/dns.c` | 同网段过滤、UDP:53 收包、缓存、转发、超时/切上游 |
| 规则表 | `src/rules.c` | DNS2 哈希块校验与二分查找、精确白名单、20 条兜底 |
| 统计 | `src/stats.c` | 5 个计数器，60 秒打一行 |
| 配置默认值 | `include/config.h` | 出厂默认 SSID/IP/上游 + 运行参数 |
| 分区表 | `partitions.csv` | app0 1.375MB、raw rules 2.25MB、spiffs 192KB、coredump 64KB |
| 规则工具 | `tools/` | 拉规则、合并、生成 DNS2 哈希块、写 raw 分区 |

依赖方向单向：`main.cpp` → `dns/rules/stats` 头文件；`dns.c` → `rules/stats/config`；`rules.c` 只依赖 `rules.h`；`stats.c` 只依赖 `stats.h` + `dns.h` 的 `dns_evicted()`。

## 分区布局（4MB Flash）

| 分区 | 类型 | 偏移 | 大小 | 用途 |
|---|---|---|---|---|
| nvs | data/nvs | 0x9000 | 20KB | 串口 `wifi`/`net`/`resetcfg` 配置（命名空间 `dnsbh`） |
| otadata | data/ota | 0xE000 | 8KB | 保留 |
| app0 | app/ota_0 | 0x10000 | 1.375MB (0x160000) | 固件（当前使用 770,913 B） |
| rules | data/0x40 | 0x170000 | 2.25MB (0x250000) | DNS2 哈希规则块，mmap 只读 |
| spiffs | data/spiffs | 0x3C0000 | 192KB | 暂空置（留给未来状态文件） |
| coredump | data/coredump | 0x3F0000 | 64KB | 保留 Arduino core 的 core dump 支持 |

单 app 无 OTA 槽；固件更新走 USB `pio run -t upload`，规则更新走 `pio run -t uploadrules`。

## 任务模型与并发

系统只有两个常驻执行流：

| 执行流 | 运行位置 | 周期 | 做什么 |
|---|---|---|---|
| Arduino `loop()` | loopTask | 约 100 ms 一轮（`delay(100)`） | `stats_tick()`、`wifi_tick()`、`Serial.read()` 单键与行命令 |
| `dns_task` | FreeRTOS 任务，core 1，优先级 6，栈 8192 | `select` 100 ms 超时 | `on_client()` / `on_up()` / `expire()` |

并发约定：

- 不用锁。DNS 状态（`g_pend`、`g_cache`、`g_upidx`、`g_upaddr`、`g_uperr`、`g_evict`、`g_net`、`g_mask`）只在 `dns_task` 里读写；`dns_set_net()` 在 `dns_start()` 前调用，之后只读。
- `loop()` 只调 `stats_dump()` / `rules_dump()` / `cfg_dump()`，读的是 `volatile` 计数器和只读配置；NVS 写入后会重启。
- `dns_task` 里不 `malloc`、不碰 NVS/FS；规则块通过 Flash mmap 只读访问。
- 两个任务都在 core 1 上，`dns_task` 优先级更高；`loop()` 里的 `delay(100)` 让出 CPU。

## 启动流程（`setup()`）

1. `Serial.begin(115200)`，`delay(200)`
2. 打 banner 和 `[main] reset=xxx`（`esp_reset_reason()` 翻译）
3. `cfg_load()`：从 NVS `dnsbh` 读 `ssid/pass/ip/gw/mask`，缺失/非法用 `config.h` 默认值；`net_valid()` 校验同网段且 `ip != gw`，非法则恢复默认网络参数；串口打印 `[cfg]`（密码隐藏）
4. `load_rules()`：
   - `esp_partition_find_first(DATA, ANY, "rules")` 找 raw 分区；找不到 → `rules_fallback()`
   - `esp_partition_mmap(part, 0, part->size, SPI_FLASH_MMAP_DATA, &ptr, &handle)`；失败 → 兜底
   - `rules_load(ptr, part->size)`：校验 magic/ver/hdr/计数/长度/CRC/升序；失败 → 兜底；成功 → 记下指向映射区的指针，不复制数据
5. 打 `[rules] N rules, allow=A, ver=V`
6. `wifi_begin()`：`persistent(false)`、`mode(WIFI_STA)`、`setSleep(false)`、`config(静态 IP/GW/MASK)`、`begin(SSID, PASS)`；不等待连接
7. `dns_set_net(g_ip, g_mask)`：`inet_addr` 计算网段并开启来源过滤
8. `dns_start()`：建 `g_sock`，bind `0.0.0.0:53`，非阻塞；建 `g_up` 非阻塞；`up_set(0)`；`xTaskCreatePinnedToCore(dns_task, core 1, prio 6, stack 8192)`；任一失败关闭已建 socket 并返回

之后 `loop()` 每 100 ms 跑一次 `stats_tick()`（内部 60 秒节流）、`wifi_tick()` 和串口命令处理。

## 查询处理状态机（`dns_task`）

主循环：`select(g_sock, g_up)` 超时 100 ms → `on_client` → `on_up` → `expire`。

`on_client` 一轮最多收 64 个包（防局域网洪泛把上游回包饿死），每个包：

1. `recvfrom` 得到客户端地址；`net_allowed(cli.sin_addr)` 不在本网段 → 丢弃
2. 长度 `< 17 (QSEC+5)` 或 QR=1（应答包）→ 丢
3. `parse_name()` 解析 QNAME（支持 `0xC0` 压缩指针，最多 8 跳，标签 ≤63）；失败 → 丢
4. QNAME 转小写
5. `qend + 4 > n`（没带 QTYPE/QCLASS）→ 丢
6. `qend + 4 + 28 > 1500`（装不下最大应答）→ 丢（防栈溢出）
7. 读 QTYPE；`ST_TOTAL++`
8. **规则命中**（任意 QTYPE）→ `build_neg()`：A 回 `0.0.0.0`、AAAA 回 `::`、其它类型回空 NOERROR，TTL 60；`ST_BLOCK++`
   - 精确白名单先于 block 判断，命中 allow 则跳过 block（仍按未命中走缓存/转发）
9. **A 且缓存命中** → `build_a()`，TTL 用剩余值；`ST_CACHE++`
10. **其余** → `fwd()`

`fwd()`：

- 找空闲 pending 槽（共 64）；满 → `g_evict = 1`、`ST_ERR++`、丢弃
- 记录客户端地址、原始 ID（`cid`）、QTYPE、发起时间、小写 QNAME
- 原包 `≤ 96 B` 时保存前 96 字节并记 `qlen/qend`（超时回 SERVFAIL 用）；超过 96 B 则 `qlen = 0`，超时静默丢
- 把报文前 2 字节改写为槽位号 `uid`，`sendto(g_up)`；`ST_FWD++`

`on_up()` 循环收上游回包：

1. 校验来源地址和端口等于当前 `g_upaddr`（否则丢，防伪造）
2. `uid = b[0..1]`；范围合法且槽位 `used`
3. 若 QTYPE=A 且 RCODE=0 → `take_a()` 取第一条 A 记录写缓存（TTL 截到 300 s）
4. 还原原始 ID，回给客户端，释放槽位，`g_uperr = 0`

`expire()`（每轮主循环都跑）：

- 槽位 `used` 且 `now - tick ≥ 800 ms`：若有保存的原包 → 回 `SERVFAIL`；释放槽；`dead++`；`ST_ERR++`
- `dead > 0` 时 `g_uperr += dead`；`≥ 3` → 打日志、`flush_pend()`（把所有在途查询回 `SERVFAIL` 并释放）、`up_switch()`、计数清零

切上游要 `flush_pend()` 的原因：切到备用后，发往旧上游的查询回包会被来源校验丢掉，留着它们只会在 800 ms 后再次让 `g_uperr` 满 3，导致上游来回跳。

## 缓存

- 128 槽线性数组，key 是小写 QNAME，value 是 IPv4 + 过期时间 `exp`（ms 计）
- 只缓存 A 记录，TTL 上限 `CACHE_TTL_MAX = 300 s`
- `cache_get`：`used` 且 `(int32_t)(exp - now) > 0` 且 `strcmp` 相等；返回 `(rem + 999u) / 1000u` 向上取整秒
- `cache_put`：先找同名覆盖；否则找空槽；否则淘汰 `exp` 最小的槽
- 过期判断用有符号差值，防 uint32 回绕

## 规则匹配

- Flash raw 分区 `rules` 里是 `DNS2` 块：32B 头 + block 哈希区 + allow 哈希区，每哈希 5 字节小端、各自升序无重复
- `rules_hash40()`：40-bit FNV-1a（offset `14695981039346656037`，prime `1099511628211`，结果取低 40 位）；输入为小写域名；`mkrule.py` 使用同一算法
- `rules_match(qname)`：
  1. `find_hash(allow, rules_hash40(qname))` 命中 → 返回 0（精确放行整域名）
  2. 从 `qname` 开始，逐个按 `.` 切父后缀，对每个后缀做 `rules_hash40()` 并在 block 区二分查找；命中任一 → 返回 1
  3. 全部未命中 → 返回 0
- 复杂度：每次查询约 `(后缀数 + 1) × log2(block_count)` 次 Flash 映射区读取；当前 908 条约 10 次/后缀，不占 DRAM；线性扫描旧表的 51KB 静态数组已删除
- 兜底模式：`g_builtin[20]` 存在 Flash 常量区，线性 `suf_match()`，只在规则分区不可用时使用

## 内存与栈预算

| 项 | 大小 | 备注 |
|---|---|---|
| `g_tab[1024][48]` + `g_len[1024]` | 0 B | 已删除，改为 Flash mmap 指针 + 计数 |
| `g_pend[64]` | ≈ 12.3 KB | `struct pend` ≈ 192 B |
| `g_cache[128]` | ≈ 9.7 KB | `struct cent` ≈ 76 B |
| `g_crc[256]` | 1 KB | CRC32 查表 |
| `dns_task` 栈 | 8,192 B | 栈上有 1.5 KB 收包缓冲（`on_client`/`on_up` 各一个，不嵌套）+ 96 B 超时回包缓冲 |
| 规则加载临时堆 | 0 B | mmap 不需要 malloc/copy |
| NVS 配置字符串 | ≈ 150 B | `g_ssid/g_pass/g_ip/g_gw/g_mask` |

实测（`pio run`）：RAM **20.4%（66,928 / 327,680 B）**，Flash **53.5%（770,913 / 1,441,792 B）**；比旧版静态 RAM 116,744 B 少约 49.8KB；启动后串口 `s` 实测 `heap≈173,252 B`（旧版约 121KB）。映射 2.25MB Flash 分区不占堆。

## 关键参数与取舍

| 参数 | 值 | 位置 | 理由 |
|---|---|---|---|
| `UP_TIMEOUT_MS` | 800 | config.h | 局域网/公网正常 RTT 几十 ms；留出重传与客户端重试时间 |
| 切上游阈值 | 3 | dns.c | 单次丢包不误切；连续 3 个超时说明上游挂了 |
| `CACHE_TTL_MAX` | 300 | config.h | 限制陈旧结果；常见 TTL 60–600 取中间 |
| `CACHE_N` | 128 | config.h | 小网络够用，占内存可控 |
| `PEND_N` | 64 | config.h | 并发在途查询上限；满时日志有 `PEND_FULL` |
| `TASK_STACK` | 8192 | config.h | 两个 1.5 KB 缓冲分属不同调用路径 + 调用深度，留余量 |
| `MAXP` | 1500 | dns.c | 以太网 MTU，UDP 收包缓冲 |
| `QSAVE` | 96 | dns.c | 超时回 SERVFAIL 只需查询头 + QNAME + QTYPE |
| 单轮收包预算 | 64 | dns.c | 防止洪泛时 `on_client` 不返回饿死 `on_up` |
| `RULE_PART_SIZE` | 0x250000 | rules.h | raw rules 分区 2.25MB，容量 484,960 条哈希 |
| `RULE_HDR` | 32 | rules.h | DNS2 头长度 |
| `RULE_HASH_BYTES` | 5 | rules.h | 40-bit FNV-1a |
| 规则热更新 | 无 | rules.c | 只 `setup()` 载一次；更新走 `uploadrules` + 重启 |
| 来源网段过滤 | 开启 | dns.c | 只服务配置 IP/MASK 的网段；非法 mask 自动关闭并告警 |
| 精确白名单 | 开启 | rules.c | allow 区整域名放行，不改变 block 语义 |

## 已知边界

- 只处理 UDP:53；不做 TCP:53（个别系统 UDP 失败才降级，影响小）
- 不拦 DoH/DoT；不拦同域广告、IP 直连
- Wi-Fi 未连上时终端到不了板子（ARP 失败），客户端自动退到 DNS2；Wi-Fi 已连但上游不通时查询全部 `SERVFAIL`
- 单点故障：路由器 DHCP 的 DNS2 必须保留公共 DNS
- 仅 2.4 GHz Wi-Fi
- 无运行期改规则：更新规则要 `pio run -t uploadrules` 并重启（USB 串口）
- 无固件 OTA：app0 单槽，更新固件走 USB
- 超过 96 字节的查询包超时后静默丢弃（不回 SERVFAIL）
- 来源过滤只能防其它网段/伪造外网来源，不能防同网段设备滥用
- 若路由器劫持局域网 UDP/53 或出站 53（部分 360 安全路由的"防护"），板子收不到查询，需在路由器关闭相关功能
- NVS 有配置时优先于 `config.h`；改 `config.h` 后要串口 `resetcfg` 才会回到新默认值
# 变更记录

## 2026-12-18 非中控优化落地（hash mmap + 白名单 + NVS + 网段过滤）

- `partitions.csv`：改为 app0 1.375MB / raw `rules` 2.25MB (0x170000) / spiffs 192KB / coredump 64KB；去掉 app1 OTA 槽，`platformio.ini` 改用自定义分区表并挂 `tools/upload_rules.py`
- 规则格式 `"DNS1"` 明文后缀表 → `"DNS2"` 32B 头 + block/allow 各 40-bit FNV-1a 哈希升序 5B；`src/rules.c` 改为只登记 Flash mmap 指针 + CRC/升序校验 + 二分查找；删除 `g_tab[1024][48]`/`g_len[1024]` 共约 50KB 静态 RAM；容量上限 484,960 条
- 精确白名单：`tools/allow.txt`（默认空）→ `mkrule.py --allow` 写入 allow 区；`rules_match()` 先整域名 allow 命中即放行，子域仍走 block 后缀；不参与父域折叠
- `src/main.cpp`：去掉 LittleFS/load malloc；`esp_partition_mmap` 映射 `rules` 分区；增加 NVS `dnsbh` 读取/保存 SSID/密码/静态 IP/网关/掩码，串口 `wifi`/`net`/`resetcfg` 行命令与 `c` 配置单键；`config.h` 仅作出厂默认
- `src/dns.c` / `include/dns.h`：新增 `dns_set_net()` + `net_allowed()`，`on_client` 只收与配置 IP/MASK 同网段来源；`setup()` 启动 DNS 前传入配置
- `tools/mkrule.py`：重写为哈希块生成器，`--allow` 支持，输出 908 block/0 allow 共 4,572B；`update_rules.ps1/.sh` 改传 `--allow tools/allow.txt` 并提示 `uploadrules`
- 工具链：`pio run -t uploadrules` 自定义目标直接写 `0x170000`
- 测试：`verify/test_rules.c` 覆盖哈希向量、坏 CRC/magic/未排序拒载且旧状态完好、精确白名单、兜底；`verify/test_dns.c` 覆盖同网段过滤与非法配置关闭；宿主机全部 `ALL OK`
- 真机：新分区表/固件/规则烧录成功；`[rules] load ok: 908 block, 0 allow, ver=2`；A/AAAA 拦截、转发、缓存正常；临时 allow 验证精确放行/子域仍拦；擦除 rules 头验证 20 条兜底并恢复；NVS `wifi`/`net` 重启验证（.53→.52→.53）、非法网段拒绝、`resetcfg` 清空验证
- 资源：RAM 35.6% (116,744 B) → **20.4% (66,928 B)**；Flash 779,053/1,966,080 → **770,913/1,441,792 (53.5%)**；启动后 `heap` 121,428 → **173,252 B** 左右

## 2026-12-18 手机热点端到端测试

- `main.cpp`：`LittleFS.begin(true)` → `LittleFS.begin(false)`，挂载失败只退 20 条兜底，不再自动格式化规则库
- `include/config.h`：填手机热点 `YOUR_WIFI_SSID`，静态 IP `10.72.8.53/24`，网关 `10.72.8.163`
- 发现并修复：`dns.c` 缓存 TTL 单位混用（`now` 是 ms、TTL 是 s，原 `now + ttl` 导致缓存几十毫秒即过期）→ `now + ttl * 1000u`，`cache_get()` 返回 ceil(remaining_ms / 1000)
- `verify/test_dns.c`：新增缓存命中/过期用例（TTL 60s → 1s 后剩 59s，60s 后过期）；宿主机 `test_rules` / `test_dns` ALL OK
- 真机端到端通过：Wi-Fi 连接、908 条规则载入、A/AAAA/HTTPS(65) 黑洞、子域后缀匹配、转发上游、A 缓存命中；更新 `docs/test-report.md`

## 2026-12-18 真机测试

- 发现并修复：`dns.c` / `rules.c` / `stats.c` 直接 include `esp_log.h`，被 sdkconfig `CONFIG_LOG_MAXIMUM_LEVEL=1` 把 `ESP_LOGI/W` 全编掉 → 改 include `esp32-hal-log.h`；宿主机新增 `verify/stub/esp32-hal-log.h`
- Flash 777,645 → 779,029 B（日志字符串编入）
- 真机验证：芯片 ESP32-D0WD-V3 / 4MB Flash，固件与 LittleFS 烧录成功，908 条规则载入，擦除后 20 条兜底，串口 `s` / `d` 正常
- 新增 `docs/test-report.md`；网络端到端测试待填 Wi-Fi 参数后补测

## 2026-12-18 二次复查 + 文档

- `dns.c`：切上游时 `flush_pend()` 立即回 SERVFAIL 在途查询，防上游来回跳
- `dns.c`：命中规则不分 QTYPE 一律拦截（MX/TXT 等不再转发）
- `dns.c`：`cache_put` 同名覆盖，避免一个域名占两格
- `dns.c`：`on_client` 单轮最多 64 包，防洪泛饿死上游回包
- `dns.c`：`expire()` 缓冲 1500 → 96 字节；缓存过期判断防 uint32 回绕
- `stats.c`：百分比用 uint64 计算
- `mkrule.py`：超 47 字符条目丢弃并打 `warn`
- 新增 `docs/` 工程文档（导航、架构、模块、测试、部署、风格、变更）

## 2026-12 初轮复查

- `dns.c`：应答缓冲区越界检查（`qend+4+28 > 1500`）
- `main.cpp`：WiFi 阻塞 20 秒改非阻塞 `wifi_begin` / `wifi_tick`，断线 10 秒重连
- `main.cpp`：`f.read()` 校验读满
- `rules.c`：逗号表达式拆成语句块
- `config.h`：`TASK_STACK` 6144 → 8192
- 新增 `tools/update_rules.ps1`（Windows 三源降级 + Python 3.14）

## 真机首编修复

- `include/*.h` 缺 `extern "C"` → 三个头文件补包装，解决全部 `undefined reference`
- 规则双表 96 KB 撑爆 DRAM → 单表 + 两遍载入
- `g_blob[16384]` 小于 18,660 B 的 `rules.bin` → 按文件大小 `malloc` / `free`
- `CORE_DEBUG_LEVEL=0` 编掉所有 `ESP_LOG` → 改 3
- 补 `esp_reset_reason()` 启动日志、串口 `d` / `s` 调试键

## 初始版本

- ESP32-WROOM-32 + `min_spiffs.csv` + LittleFS，`espressif32@^6.9.0`
- 秋风规则 908 条（父域折叠）+ `tools/base.txt` 20 条兜底
- UDP:53 黑洞 + 转发 + A 缓存 + 超时 SERVFAIL + 连超 3 次切上游
- 宿主机测试 `test_rules` / `test_dns` / `bench`
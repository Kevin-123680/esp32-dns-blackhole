# 测试与验证

三层：宿主机单测（不接板子）→ 固件编译 → 真机验收。

## 环境

- gcc：MSYS2 `D:\msys64\ucrt64\bin\gcc.exe`
- Python：`python`
- PlatformIO：`D:\platformio\penv\Scripts\pio.exe`，`PLATFORMIO_CORE_DIR=D:\platformio`
- 宿主机桩头文件：`verify/stub/`（esp_log.h、esp32-hal-log.h、esp_system.h、freertos/*、lwip/sockets.h）

## 宿主机回归

在工程根目录执行：

```powershell
# 规则块（先确保 data/rules.bin 是 mkrule.py 新产物）
python tools\mkrule.py --allow tools\allow.txt data\rules.txt data\rules.bin

gcc -std=c89 -O2 -Wall -Wextra -I include -I verify\stub verify\test_rules.c src\rules.c -o verify\test_rules.exe
.\verify\test_rules.exe data\rules.bin

# DNS 报文构造 + 同网段过滤（test_dns.c 内部 #include "dns.c"，不要再传 src/dns.c）
gcc -std=gnu99 -O1 -Wall -Wextra -I verify\stub -I include -I src verify\test_dns.c src\rules.c -o verify\test_dns.exe
.\verify\test_dns.exe

# 统计模块单独编译
gcc -std=gnu99 -O1 -Wall -Wextra -I verify\stub -I include -c src\stats.c -o verify\stats.o
```

### 用例矩阵

`verify/test_rules.c`（读真实 `data/rules.bin`）：

| 用例 | 期望 |
|---|---|
| 哈希向量 | `rules_hash40("ad.mi.com") == 0x20e26c1a57`（与 mkrule.py 一致） |
| `rules_load` | 908 block / 0 allow / ver=2，返回值等于 `rules_count()` |
| `pangolin-sdk-toutiao.com` | 命中 |
| `img.pangolin-sdk-toutiao.com` | 命中（子域） |
| `a.b.c.pangolin-sdk-toutiao.com` | 命中（多层子域） |
| `notpangolin-sdk-toutiao.com` | 不命中（非点边界） |
| `pangolin-sdk-toutiao.com.evil.cn` | 不命中（后缀伪装） |
| `www.baidu.com` | 不命中 |
| `ad.mi.com` / `x.ad.mi.com` | 命中 |
| `AD.MI.COM` | 不命中（大小写由 `dns.c` 的 `lower()` 处理） |
| 坏 CRC（改载荷） | 返回 -1，`rules_count()` 不变且 `ad.mi.com` 仍命中 |
| 坏 magic | 返回 -1，旧表完好 |
| 哈希未升序 | 返回 -1，旧表完好 |
| 合成 allow 块（block: ad.test.com/blocked.test；allow: ok.ad.test.com） | `ok.ad.test.com` 放行；`x.ok.ad.test.com` 仍命中 ad.test.com；其它 block 正常 |
| `rules_fallback()` | 20 条，allow=0，ver=0，`adm.mi.com` / `x.ad.mi.com` 命中 |

`verify/test_dns.c`（把 `dns.c` 整个 include 进来，socket 用桩替代）：

| 用例 | 期望 |
|---|---|
| `parse_name` 普通包 | `ad.mi.com`，`qend=23` |
| `build_neg` A / AAAA / HTTPS(65) | A `0.0.0.0` 长度 `qend+4+16`；AAAA 长度 `qend+4+28`；HTTPS ANCOUNT=0 长度 `qend+4` |
| `build_a` 缓存应答 | TTL 300 写成 `0x012C`，IP `1.2.3.4` 正确写入 |
| `build_fail` | RCODE=2，ANCOUNT=0 |
| 压缩指针包 | `0xC0 0x0C` 解出 `www.mi.com` |
| 缓存命中/过期 | 上游 TTL 60s，1s 后返回 `ttl=59`；60s 后过期不命中 |
| 同网段过滤 | `10.72.8.53/255.255.255.0` 放行 `10.72.8.244`，拒绝 `10.72.9.1` / `192.168.1.5` |
| 非法 mask/ip | `dns_set_net("bad","bad")` 关闭过滤，任意来源放行 |

`verify/bench.c` 是早期线性表设计阶段的性能模型，已不代表当前 Flash mmap 哈希实现，仅留作历史参考。

## 固件编译

```powershell
Set-Location 'E:\esp32-dns-blackhole'
$env:PLATFORMIO_CORE_DIR='D:\platformio'
& 'D:\platformio\penv\Scripts\pio.exe' run
```

通过标准：`[SUCCESS]`，零 warning；当前基线 **RAM 20.4%（66,928 / 327,680 B）** / **Flash 53.5%（770,913 / 1,441,792 B）**。数字明显上涨要说明原因（例如新增大数组）。真机实测记录见 `test-report.md`。

## 真机验收清单

1. 分区表已更新：启动日志无 `No core dump partition found`，`rules` 加载正常
2. 串口 115200：`[cfg] ssid=... ip=...` 显示当前配置；`[rules] 908 rules, allow=0, ver=2`（不是 20/ver=0）
3. `[wifi] up, ip=<板IP> rssi=...`、`[dns] source subnet filter on: <IP> / <MASK>`、`[dns] listen :53, rules=908`
4. PC：`Resolve-DnsName ad.mi.com -Server <板IP> -Type A` → `0.0.0.0` TTL60；`x.ad.mi.com` 同样；AAAA → `::`
5. PC：`www.baidu.com` 第一次转发，第二次命中缓存 `cache=1`
6. 串口 `s`：`q/blk/cache/fwd/err` 随查询变化，`heap≈173KB`；`c` 打印配置；`d` 打印 `hash mode: block=908 allow=0 ver=2`
7. 白名单：临时在 `tools/allow.txt` 加 `pagead2.googlesyndication.com` → mkrule → uploadrules → 该域名返回真实 IP，`x.pagead2...` 仍 `0.0.0.0`；验证后清空恢复
8. 兜底：擦除 rules 分区头部（`esptool erase_region 0x170000 0x1000`）→ 重启 `[main] rules partition bad, fallback` / 20 条 ver=0；`uploadrules` 后恢复 908
9. NVS：串口 `wifi <ssid> <pass>` 保存重启；`net <新IP> <gw> <mask>` 保存重启后新 IP 可查 DNS；非法网段命令被拒；`resetcfg` 清空回默认
10. 路由器断电 30 秒后恢复：日志出现 `[wifi] lost, reconnecting` → `[wifi] up`，不需要重启板子（待真机补测）

## 调试通道

串口 115200：

- 单键 `c` → 当前配置（密码隐藏）
- 单键 `s` → 立刻打印一行统计
- 单键 `d` → 规则摘要（兜底模式逐条打印）
- 行命令 `wifi <ssid> <pass>` / `net <ip> <gw> <mask>` / `resetcfg` → 写/清 NVS 后重启

日志行含义见 `deployment.md` 的日志字典。

## 加测试的规矩

- 报文构造/过滤类用例放 `test_dns.c`，用 `build_*` / `parse_name` / `net_allowed` 直接断言
- 规则类用例放 `test_rules.c`，坏输入必须验证“返回 -1 且旧状态不变”；改格式时同步验证哈希向量与 `mkrule.py` 一致
- 不引入新依赖；宿主机测试只用 gcc + 标准库 + `verify/stub`
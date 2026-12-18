# ESP32 DNS 黑洞 (WROOM-32)

局域网 DNS 过滤器。命中规则回 `0.0.0.0`，其余转发上游；A 记录带缓存，上游超时回 `SERVFAIL`。

当前版本：规则以 40-bit 哈希存 Flash raw 分区并 mmap 查询（不占 DRAM），支持精确白名单、NVS 串口配网、同网段来源过滤。

## 文档

详细设计在 `docs/`，本 README 只留速查：

- [docs/README.md](docs/README.md) 文档导航
- [docs/architecture.md](docs/architecture.md) 架构、任务模型、内存预算、参数取舍
- [docs/modules.md](docs/modules.md) 模块接口、规则二进制格式、DNS 报文口径
- [docs/testing.md](docs/testing.md) 宿主机回归、真机验收
- [docs/deployment.md](docs/deployment.md) 烧录、路由器、NVS 配网、规则更新、故障排查
- [docs/style.md](docs/style.md) 代码风格（C89）
- [docs/CHANGELOG.md](docs/CHANGELOG.md) 变更记录
- [docs/test-report.md](docs/test-report.md) 真机测试报告

## 硬件

- ESP32-WROOM-32（4MB flash / 520KB SRAM，无 PSRAM）
- 规则 40-bit 哈希 5 B/条，`rules` raw 分区 2.25MB，mmap 只读，DRAM 占用 0；最多约 48.5 万条
- 实测占用：RAM 20.4%（66,928 / 327,680 B），Flash 53.5%（770,913 / 1,441,792 B）；运行期剩余堆约 173KB
- CH9102 串口，驱动装 CH340 的
- 供电 ≥ 5V/1A，别用路由 USB 口

## 工程结构

```
platformio.ini           esp32dev + partitions.csv + littlefs, 日志级别 Info
partitions.csv           app0 1.375MB / rules 2.25MB(raw) / spiffs 192KB / coredump 64KB
include/config.h         出厂默认 SSID / 静态 IP / 上游（NVS 为空时生效）
include/rules.h          DNS2 哈希块常量与 rules.c 接口
src/main.cpp             NVS 配置、串口命令、mmap 载规则、Wi-Fi、起服务
src/dns.c                :53 收包、同网段过滤、黑洞应答、转发、缓存、超时切上游
src/rules.c              哈希匹配、精确白名单、CRC/升序校验、20 条兜底
src/stats.c              计数器，一分钟一行日志
data/rules.txt           规则源文本（父域折叠后 908 条）
data/rules.bin           mkrule.py 产物：DNS2 哈希块（当前 4,572 B）

> 克隆仓库后请先运行 `python tools/mkrule.py --allow tools/allow.txt data/rules.txt data/rules.bin` 生成 `data/rules.bin`（仓库不提交二进制产物；发布 zip 已附带现成文件）。
tools/mkrule.py          文本/dnsmasq -> DNS2 哈希块（含 allow 精确白名单）
tools/allow.txt          精确白名单（一行一个，默认空）
tools/base.txt           20 条自维护主域，兜底
tools/update_rules.ps1   拉上游 + 合并 base + 调 mkrule.py（Windows）
tools/update_rules.sh    同上（Linux/MSYS2）
tools/upload_rules.py    PlatformIO 自定义目标 uploadrules：写 raw rules 分区
verify/                  宿主机测试 (gcc + 桩头文件)，不依赖 ESP32
```

## 编译与烧录

本机 PlatformIO 装在 D 盘：

```
D:\platformio\penv\Scripts\pio.exe     pio 命令
D:\platformio\                         core 目录（包/工具链/缓存，约 2GB）
```

`PLATFORMIO_CORE_DIR` 已设到用户环境变量。命令行直接用 `pio`：

```bash
pio run                      # 编译
pio run -t upload            # 烧分区表 + 固件（app0）
pio run -t uploadrules       # 烧 data/rules.bin 到 raw rules 分区（默认 COM5，可加 --upload-port COMx）
pio device monitor -b 115200
```

VS Code 插件已配 `platformio-ide.useBuiltinPIOCore: false` + `customPATH` 指向 D 盘，不会另建一套 core。改配置后需完全退出 VS Code 再开。

固件和规则是两份：分区表/固件变了要 `upload`；只改规则/白名单时 `uploadrules` 即可。`uploadfs` 不再用于规则（LittleFS 暂空置）。

### 配网（NVS，免重编译）

`include/config.h` 只是出厂默认值。板子上电后可用串口 115200 行命令写入 NVS，保存后自动重启：

```
wifi <ssid> <pass>                  # 2.4G SSID（不含空格）+ 密码
net <ip> <gw> <mask>                # 静态 IP，必须与网关同网段且 ip != gw
resetcfg                            # 清空 NVS，恢复 config.h 默认值并重启
```

单键：`c` 看当前配置，`s` 看统计，`d` 看规则摘要（哈希模式）或兜底列表。

NVS 有值时优先于 `include/config.h`；换路由器/热点时优先串口改，改 `config.h` 后需 `resetcfg` 才回到默认值。

`platformio.ini` 里 `CORE_DEBUG_LEVEL=3`（Info）别改回 0，否则 `ESP_LOGI/W` 全被编掉。`.c` 文件要 `#include "esp32-hal-log.h"`（Arduino 日志宏），直接 include `esp_log.h` 会被 sdkconfig 的 `CONFIG_LOG_MAXIMUM_LEVEL=1` 编掉。

## 宿主机测试（不需要板子）

```powershell
gcc -std=c89 -O2 -Wall -Wextra -I include -I verify\stub verify\test_rules.c src\rules.c -o verify\test_rules.exe
.\verify\test_rules.exe data\rules.bin

gcc -std=gnu99 -O1 -Wall -Wextra -I verify\stub -I include -I src verify\test_dns.c src\rules.c -o verify\test_dns.exe
.\verify\test_dns.exe
```

`test_rules` 测真实 `data/rules.bin` 的哈希向量、载入、后缀匹配、坏 CRC/坏 magic/未排序拒载且旧表完好、精确白名单、兜底；`test_dns` 测 A/AAAA/HTTPS 黑洞应答、缓存 TTL、SERVFAIL、压缩指针、同网段来源过滤。

## 路由器配置

1. 给板子留静态 IP（或 DHCP 绑定 MAC），与板子配置（NVS 或 `MY_IP`）一致
2. 路由器 DHCP 下发的 DNS1 改成板子 IP，DNS2 保留原来的
3. **关掉 IPv6 的 DNS 下发**，否则终端走 IPv6 直接绕过
4. 浏览器关掉"安全 DNS / DoH"，否则绕过
5. 360 等安全路由器关闭 DNS 防护/AP 隔离/防蹭网拦截

验证：

```powershell
nslookup ad.mi.com <板IP>       # 应回 0.0.0.0
nslookup www.baidu.com <板IP>   # 应回正常 IP
```

## 规则制作与白名单

默认规则集来自 **AWAvenue Ads Rule 1.7.9（2026-12-02）**，经父域折叠后 908 条，另加 `tools/base.txt` 里 20 条自维护主域兜住六大联盟新子域。

Windows：

```powershell
powershell -ExecutionPolicy Bypass -File tools\update_rules.ps1
pio run -t uploadrules
```

Linux / MSYS2：

```bash
sh tools/update_rules.sh
pio run -t uploadrules
```

- 规则文本：一行一条后缀，`#` 注释，自动转小写、去重、父域折叠，单条域名上限 47 字符；超过会 `warn` 丢弃。
- 白名单 `tools/allow.txt`：一行一个域名，**只精确放行这个域名本身**，其它子域仍按 block 规则后缀匹配；不参与父域折叠。
- 二进制块：`"DNS2" | ver:u16(2) | hdr_size:u16(32) | block_cnt:u32 | allow_cnt:u32 | data_size:u32 | crc32:u32 | reserved[8]`；载荷为 block 与 allow 的 40-bit FNV-1a 哈希各按升序 5 字节小端排列。
- 容量上限 `RULE_MAX_HASH = (0x250000 - 32) / 5 = 484,960`（block + allow 合计）。
- 载入：`mmap` 整个 rules 分区，校验 magic/version/长度/CRC/升序后才切换指针；任何校验失败保留旧表（启动时则退 20 条兜底）。

## 行为口径

| 事件 | 动作 |
|---|---|
| 非本网段来源查询 | 直接丢弃（按当前配置 IP/MASK 计算网段），防开放解析器滥用 |
| 任意类型查询命中规则 | A/AAAA 回 `0.0.0.0` / `::`，其它类型（HTTPS/MX/TXT…）回空 NOERROR，TTL 60，不转发 |
| 命中精确白名单 | 跳过 block 判断，照常走缓存/转发；其它子域不受白名单影响 |
| A 命中缓存 | 本地应答，TTL 取剩余值（上限 300s）；同名只占一格 |
| 未命中 | 转发上游，ID 改写为 pending 槽位号 |
| 上游包来源不是当前上游 | 丢弃，防伪造投毒 |
| 上游超时 800ms | 回 `SERVFAIL`，不黑洞 |
| 连续 3 次超时 | 切备用上游，计数清零，在途查询立即回 `SERVFAIL`；收到一次正常回包也清零 |
| rules 分区缺失/头错/CRC 错/未排序 | 用固件内置 20 条兜底，串口打原因 |
| 查询包大到装不下应答（`qend+4+28 > 1500`） | 丢弃，防栈溢出 |
| 单轮收包超过 64 个 | 先回主循环处理上游回包，再继续收，防局域网洪泛饿死转发 |
| Wi-Fi 断开 | 每 10 秒 `WiFi.reconnect()`，连上自动恢复，不重启 |

## 已知边界

- 规则只在 `setup()` 载入 mmap，没有运行期热更新；改规则要重新 `uploadrules` 并重启
- 无固件 OTA：app0 单槽 1.375MB，固件更新走 USB `pio run -t upload`
- Wi-Fi 没连上时终端到不了板子，客户端会自动退到 DNS2；不是 fail-open
- 只处理 UDP:53，不做 TCP:53（个别系统 UDP 失败才降级，影响小）
- 不拦同域广告、IP 直连、DoH
- 单点故障：DNS2 必须保留，否则板子重启时全家断解析
- 规则是后缀匹配，**按点边界**，`ad.mi.com` 不会误伤 `notad.mi.com`
- 40-bit 哈希理论存在碰撞：908 条时概率可忽略；到几十万条满容量时碰撞概率上升（生日界约 10%），表现为极少数规则漏拦或误拦，对广告拦截可接受

## 踩过的坑（真机工具链才暴露）

- `include/*.h` 缺 `extern "C"`：`main.cpp` 是 C++，头文件不包就会按 C++ 修饰名找符号，链接期所有 `.c` 函数全 `undefined reference`
- 规则表早期做双表 `[2][1024][48]` = 96KB 撑爆 DRAM；后来单表 51KB，现在改为 Flash mmap 哈希直接省掉 ~50KB DRAM
- `LittleFS.begin(true)` 在分区异常时会自动格式化并扬掉规则库；现在规则不在 LittleFS，且已移除该依赖
- 串口打开瞬间 pyserial 可能触发一次上电复位，属 DTR/RTS 时序正常现象

## 调试

- 上电第一行 `[main] reset=xxx`，`BROWNOUT` 就是供电掉压，`PANIC`/`WDT` 是固件问题
- `[cfg] ssid=... ip=... gw=... mask=...` 看当前生效配置；`[cfg] saved/cleared, restarting` 看 NVS 写入
- `[rules] 908 rules, allow=0, ver=2` 规则载入正常；20 条且 `ver=0` 说明走了兜底，看上面 `[main] rules partition ...` 原因
- `[dns] source subnet filter on: IP / MASK` 同网段过滤生效
- 串口 `s` 看 `[stat] q=总查询 blk=命中 cache=缓存 fwd=转发 err=错误 heap=剩余堆`；`PEND_FULL` 表示转发槽满过
- 串口 `d` 哈希模式打印摘要，兜底模式打印 20 条域名
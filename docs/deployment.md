# 部署与运维

## 硬件

- ESP32-WROOM-32 开发板（4MB Flash / 520KB SRAM，无 PSRAM），CH9102 串口（驱动用 CH340 通用驱动）
- USB 供电 ≥ 5V/1A；路由器 USB 口 0.5A 在 Wi-Fi 发射瞬间易掉压，串口出现 `reset=BROWNOUT` 就换电源
- 只支持 2.4 GHz Wi-Fi

## 首次配置

`include/config.h` 现在只是出厂默认值（当前占位符 `YOUR_WIFI_SSID` / `192.168.1.53`）。正式换路由器后二选一：

1. **串口配网（推荐，免重编译）**：115200 打开串口，发
   ```
   wifi <2.4G-SSID> <密码>
   net <板IP> <网关> <掩码>
   ```
   每条命令保存 NVS 后自动重启；`resetcfg` 清空 NVS 回到 `config.h` 默认值。
2. 改 `include/config.h` 五个值后 `pio run -t upload`；若 NVS 已有配置，需再串口发 `resetcfg` 才会用新默认值。

网络参数要求：`ip` 与 `gw` 同网段、`ip != gw`、`mask` 合法；建议板 IP 选在路由器 DHCP 池外或做 MAC 绑定。SSID 不能含空格，密码可含空格（命令按第一个空格切分）。

## 编译与烧录

```powershell
Set-Location 'E:\esp32-dns-blackhole'
$env:PLATFORMIO_CORE_DIR='D:\platformio'

& 'D:\platformio\penv\Scripts\pio.exe' run                         # 编译
& 'D:\platformio\penv\Scripts\pio.exe' run -t upload --upload-port COM5        # 烧分区表 + 固件
& 'D:\platformio\penv\Scripts\pio.exe' run -t uploadrules --upload-port COM5   # 烧规则到 raw rules 分区
& 'D:\platformio\penv\Scripts\pio.exe' device monitor -b 115200
```

- `uploadrules` 默认用 COM5，可用 `--upload-port COMx` 指定；它只写 `0x170000` 起的 rules 分区，不动固件/NVS
- `uploadfs` 不再用于规则（LittleFS 暂空置）
- VS Code 插件已配好：`platformio-ide.useBuiltinPIOCore: false`、`platformio-ide.customPATH: D:\platformio\penv\Scripts`。改完设置要完全退出 VS Code 重开
- 分区表布局见 `partitions.csv`：app0 1.375MB / rules 2.25MB raw / spiffs 192KB / coredump 64KB；无 app1 OTA 槽
- `CORE_DEBUG_LEVEL=3`（Info）别改 0，否则 `ESP_LOGI/W` 全被编掉；`.c` 文件必须 `#include "esp32-hal-log.h"` 走 Arduino 日志宏，直接 include `esp_log.h` 会被 sdkconfig 的 `CONFIG_LOG_MAXIMUM_LEVEL=1` 编掉

## 路由器配置

1. 板子固定 IP，与路由器同网段
2. 路由器 DHCP 设置：DNS1 → 板子 IP，DNS2 保留公共 DNS（`223.5.5.5` / `119.29.29.29` / 运营商 DNS）
3. 关闭 IPv6 DNS 下发（否则终端优先走 IPv6 绕过）
4. 浏览器关闭“安全 DNS / DoH”
5. 360 等安全路由器：关闭“DNS 防护/防钓鱼/智能 DNS/上网防护”，关闭 AP 隔离和防蹭网拦截
6. 终端重新获取 DHCP（断开 Wi-Fi 重连）

验证（PC，板 IP 以 `10.72.8.53` 为例）：

```powershell
nslookup ad.mi.com 10.72.8.53       # 应回 0.0.0.0
nslookup www.baidu.com 10.72.8.53   # 应回正常 IP
```

- 板子只接受与自身 IP/MASK 同网段的客户端查询；其它网段来源静默丢弃
- 校园网单终端 Portal 场景：先让路由器完成唯一 Portal 登录并 NAT 共享，ESP32 挂路由器 LAN 当 DNS，不要让板子直连校园宽带

## 规则与白名单更新

规则源：AWAvenue Ads Rule（秋风）dnsmasq 列表 + `tools/base.txt` 20 条主域，父域折叠后 908 条；白名单源 `tools/allow.txt`（默认空）。

Windows：

```powershell
powershell -ExecutionPolicy Bypass -File tools\update_rules.ps1
& 'D:\platformio\penv\Scripts\pio.exe' run -t uploadrules --upload-port COM5
```

Linux / MSYS2：`sh tools/update_rules.sh` 然后 `pio run -t uploadrules`。

`update_rules.ps1` 做三件事：`curl` 拉上游（原地址失败依次走 gh-proxy.com、ghfast.top）→ 用 Python 3.14 跑 `tools/mkrule.py --allow tools\allow.txt --dnsmasq <tmp> --merge tools/base.txt data/rules.txt data/rules.bin` → 提示 `uploadrules`。

`mkrule.py` 处理顺序：解析 → 小写 → 去重 → 字符集过滤 → 父域折叠（仅 block）→ 超 47 字符丢弃并 warn → 40-bit FNV-1a 哈希 → 升序去重 → 写 `"DNS2"` 头（32B）+ 载荷 + CRC32。容量上限 484,960 条（block+allow）。

白名单用法：往 `tools/allow.txt` 一行写一个域名（如 `pagead2.googlesyndication.com`），重新生成 `rules.bin` 并 `uploadrules`。**只精确放行该域名本身**，其子域仍按 block 后缀规则拦截。

更新后看串口 `[rules] N rules, allow=A, ver=2` 且 `[rules] load ok` 正常即成功。

## 日志字典

| 日志 | 含义 |
|---|---|
| `=== esp32 dns blackhole ===` | 上电 banner |
| `[main] reset=POWERON/SW/PANIC/BROWNOUT/WDT` | 复位原因；BROWNOUT=供电掉压，PANIC/WDT=固件 |
| `[cfg] ssid=... pass=*** ip=... gw=... mask=...` | 当前生效配置（NVS 优先，缺失用 config.h） |
| `[cfg] saved, restarting` / `[cfg] cleared, restarting` | 串口写入/清空 NVS 后重启 |
| `[cfg] bad ssid/pass length` / `nvs save fail` / `usage: ...` | 串口配置命令校验失败 |
| `[main] no rules partition / rules mmap fail / rules partition bad, fallback` | 规则分区缺失、映射失败、头/CRC/升序校验失败，随后退 20 条兜底 |
| `[rules] fallback: 20 rules` | 兜底生效（`ver=0`） |
| `[rules] load ok: N block, A allow, ver=2` | DNS2 哈希块载入成功 |
| `[rules] hash mode: block=N allow=A ver=2` | 串口 `d` 摘要（兜底模式逐条打印） |
| `[wifi] join <SSID>` | 发起连接 |
| `[wifi] up, ip=... rssi=...` | 已连上 |
| `[wifi] lost, reconnecting` | 断线，进入 10 秒重连循环 |
| `[dns] source subnet filter on: IP / MASK` | 同网段来源过滤已开启 |
| `[dns] source subnet filter off` | 配置 mask/ip 非法，来源过滤关闭 |
| `[dns] listen :53, rules=N` | DNS 服务就绪 |
| `[dns] upstream -> <IP>` | 当前上游 |
| `[dns] upstream timeout xN, switch` | 连续超时切上游 |
| `[stat] q= blk=(%) cache= fwd= err= heap=[PEND_FULL]` | 60 秒统计（或按 `s`） |

统计字段：`q` 总查询、`blk` 命中规则、`cache` 缓存命中、`fwd` 转发上游、`err` 失败/超时、`heap` 剩余堆；`PEND_FULL` 表示上一分钟 pending 表满过。

## 故障排查

| 现象 | 排查 |
|---|---|
| `[stat]` 里 `q=0` 一直不涨 | 终端没把 DNS 指向板子；路由器 DHCP DNS1 设错；360/路由器劫持 DNS（局域网 UDP/53 被 DNAT）；客户端缓存；来源不在板子同网段被过滤 |
| 所有域名都 `SERVFAIL` 或超时 | `[wifi] up` 是否出现；上游 53 是否被拦；`[dns] upstream ->` 是否合理 |
| 规则没生效，`[rules]` 只有 20 条 | 没烧 `uploadrules`，或规则分区头/CRC 坏；看前面 `[main]` 原因 |
| 改了 `config.h` 但 IP/SSID 没变 | NVS 里已有旧配置；串口 `c` 查看，`wifi`/`net` 更新或 `resetcfg` 清空 |
| 白名单域名还是被拦 | 确认写入的是 `tools/allow.txt` 并重新生成+烧录；只精确放行该域名，子域仍然拦截 |
| 上电反复重启，`reset=BROWNOUT` | 供电不足，换 5V/1A 电源，别用路由器 USB 口 |
| `[stat]` 末尾 `PEND_FULL` | 上游慢/被拦，pending 槽满；先查上游，别急着加 `PEND_N` |
| `nslookup ad.mi.com <板IP>` 正常但手机仍看广告 | 手机走 DoH/私人 DNS；或 IPv6 DNS；或广告域名不在规则里 |
| 规则源更新后条数明显变少 | 看 `mkrule.py` 的 `warn` 行；上游格式可能变了 |
| 烧录找不到串口 | CH9102 驱动（装 CH340 驱动）；换 USB 线；选对 COM 口 |

## 回滚

- 固件：`pio run -t upload` 重烧上一版 `src/`
- 规则：`data/rules.txt` / `tools/allow.txt` 留档可重跑 `mkrule.py`；或 `uploadrules` 旧 `rules.bin`
- 配置：串口 `resetcfg` 清 NVS 回 `config.h` 默认
- 路由器：DNS1 改回公共 DNS 即恢复
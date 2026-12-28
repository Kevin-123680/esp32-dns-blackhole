# ESP32 DNS 黑洞

[中文](README.md) | [English (AI translated)](README_EN.md)

[![License: GPL-3.0](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)

基于 ESP32-WROOM-32 的局域网 DNS 过滤器。监听 UDP:53，命中广告/跟踪规则时直接返回黑洞地址，其余请求转发上游并缓存 A 记录；规则以哈希形式存放在 Flash raw 分区，通过内存映射查询，不占用 DRAM。

## 功能

- 域名后缀拦截：按点边界匹配，`ad.example.com` 不会误伤 `notad.example.com`
- 拦截应答：A 返回 `0.0.0.0`，AAAA 返回 `::`，其它类型返回空 `NOERROR`
- 精确白名单：支持只放行指定域名本身，不影响其子域
- Flash 规则表：`DNS2` 二进制格式 + CRC32 + 升序校验，异常时回退 20 条内置规则
- 上游转发与故障切换：超时返回 `SERVFAIL`，连续超时自动切换备用上游
- A 记录缓存：最多 128 条，TTL 上限 300 秒
- 同网段来源过滤：只服务与设备同网段的客户端
- USB 串口配网：通过 NVS 保存 Wi-Fi 与静态 IP，无需重新编译
- 运行统计：串口查看配置、规则摘要与查询计数

## 硬件与资源

- ESP32-WROOM-32，4MB Flash，无需 PSRAM
- USB 供电建议 5V/1A 以上；只支持 2.4 GHz Wi-Fi
- USB 串口（CH9102/CH340 驱动）
- 分区：固件 1.375MB、规则分区 2.25MB、LittleFS 192KB、coredump 64KB（无 OTA 槽，固件通过 USB 更新）
- 规则容量：最多 484,960 条哈希（block + allow）
- 参考占用：静态 RAM 约 66KB（20%），Flash 约 770KB（53%），运行期剩余堆约 173KB

## 工程结构

```text
include/config.h         出厂默认 Wi-Fi / 静态 IP / 上游 DNS 与运行参数
include/rules.h          DNS2 规则块常量与接口
include/dns.h            DNS 服务接口
include/stats.h          计数器接口
src/main.cpp             串口配网、NVS、规则 mmap、Wi-Fi 状态机
src/dns.c                UDP:53 收包、拦截、缓存、转发、上游切换
src/rules.c              哈希校验、二分查找、白名单、兜底
src/stats.c              运行统计
partitions.csv           Flash 分区表
platformio.ini           PlatformIO 配置
data/rules.txt           规则文本（克隆后生成 data/rules.bin）
tools/mkrule.py          规则文本 / dnsmasq -> DNS2 哈希块
tools/allow.txt          精确白名单列表（默认空）
tools/base.txt           自维护基础规则
tools/update_rules.ps1   更新规则（Windows）
tools/update_rules.sh    更新规则（Linux / MSYS2）
tools/upload_rules.py    PlatformIO uploadrules 自定义目标
verify/                  宿主机测试与桩头文件
docs/                    架构、模块、部署、测试、风格等文档
```

## 编译与烧录

需要 PlatformIO（`espressif32` 平台）。在工程根目录执行：

```bash
pio run
pio run -t upload --upload-port <串口号>
pio run -t uploadrules --upload-port <串口号>
pio device monitor -b 115200
```

- `upload` 烧录分区表与固件
- `uploadrules` 把 `data/rules.bin` 写入 raw `rules` 分区
- 仅修改规则或白名单时只需重新 `uploadrules`

## 配置

### 方式一：串口写入 NVS（推荐）

串口 115200，发送行命令，保存后自动重启：

```text
wifi <ssid> <password>
net <ip> <gateway> <mask>
resetcfg
```

- `ssid` 不能包含空格，长度 1–32；密码长度不超过 64
- `ip` 需与 `gateway` 同网段且不能相同
- `resetcfg` 清空 NVS，恢复 `include/config.h` 中的默认值

单键调试命令：

- `c`：打印当前配置（密码隐藏）
- `s`：打印统计
- `d`：打印规则摘要（兜底模式打印规则列表）

### 方式二：修改 `include/config.h`

修改以下默认值后重新编译烧录：

```c
#define WIFI_SSID "YOUR_WIFI_SSID"
#define WIFI_PASS "YOUR_WIFI_PASSWORD"
#define MY_IP     "192.168.1.53"
#define MY_GW     "192.168.1.1"
#define MY_MASK   "255.255.255.0"
```

NVS 中已有配置时优先使用 NVS；修改 `config.h` 后需执行一次 `resetcfg` 才会回到新默认值。

## 规则与白名单

仓库不提交二进制规则产物，克隆后先生成：

```bash
python tools/mkrule.py --allow tools/allow.txt data/rules.txt data/rules.bin
```

更新上游规则（需联网）：

```powershell
# Windows
powershell -ExecutionPolicy Bypass -File tools\update_rules.ps1
pio run -t uploadrules --upload-port <串口号>
```

```bash
# Linux / MSYS2
sh tools/update_rules.sh
pio run -t uploadrules --upload-port <串口号>
```

- 规则文本一行一条后缀，`#` 为注释，自动转小写、去重、父域折叠，单条长度上限 47 字符
- 白名单写入 `tools/allow.txt`，一行一个域名，只精确放行该域名本身
- 规则块格式：`DNS2` + 版本 + 计数 + 长度 + CRC32 + 升序 40-bit FNV-1a 哈希（block/allow 分区）
- 规则加载时校验 magic、版本、长度、CRC 与升序；校验失败则使用内置 20 条规则兜底

## 路由器配置

1. 在路由器中为板子保留静态 IP（或 DHCP 绑定）
2. 路由器 DHCP 下发的 DNS1 改为板子 IP，DNS2 保留公共 DNS 作为备用
3. 关闭 IPv6 DNS 下发，避免终端绕过板子
4. 浏览器关闭安全 DNS / DoH，手机关闭私人 DNS
5. 关闭路由器的 DNS 劫持/防护、AP 隔离与防蹭网拦截

验证：

```powershell
nslookup ad.mi.com <板子IP>       # 应返回 0.0.0.0
nslookup www.baidu.com <板子IP>   # 应返回正常 IP
```

## 宿主机测试

测试不依赖 ESP32，使用 gcc 和 `verify/stub/` 桩头文件：

```powershell
gcc -std=c89 -O2 -Wall -Wextra -I include -I verify\stub verify\test_rules.c src\rules.c -o verify\test_rules.exe
.\verify\test_rules.exe data\rules.bin

gcc -std=gnu99 -O1 -Wall -Wextra -I verify\stub -I include -I src verify\test_dns.c src\rules.c -o verify\test_dns.exe
.\verify\test_dns.exe
```

覆盖内容：规则块载入与哈希向量、坏 CRC/坏魔数/乱序拒载、精确白名单、兜底；DNS 应答构造、压缩指针、缓存 TTL、SERVFAIL、同网段过滤。

## 行为说明

| 情况 | 行为 |
|---|---|
| 命中拦截规则 | A 返回 `0.0.0.0`，AAAA 返回 `::`，其它类型返回空 `NOERROR`，TTL 60 |
| 命中精确白名单 | 跳过拦截，继续缓存/转发 |
| A 记录缓存命中 | 本地应答，TTL 取剩余秒数 |
| 上游 800ms 未响应 | 返回 `SERVFAIL` |
| 连续 3 次上游超时 | 切换备用上游，在途查询返回 `SERVFAIL` |
| 非本网段来源 | 丢弃，不提供服务 |
| 规则分区损坏或缺失 | 回退 20 条内置规则 |
| Wi-Fi 断开 | 每 10 秒重连，不重启 |

## 已知限制

- 只处理 UDP:53，不支持 TCP:53
- 不拦截 DoH/DoT、IP 直连广告与同域广告
- 规则无运行期热更新，修改规则后需重新烧录并重启
- 无固件 OTA，固件通过 USB 烧录
- 路由器 DHCP 的 DNS2 建议保留公共 DNS，避免板子离线时全部解析失败
- 40-bit 哈希存在理论碰撞可能，当前规则量级下可忽略

## 文档

- [docs/README.md](docs/README.md)：文档导航
- [docs/architecture.md](docs/architecture.md)：架构与内存预算
- [docs/modules.md](docs/modules.md)：模块接口与规则格式
- [docs/deployment.md](docs/deployment.md)：部署与故障排查
- [docs/testing.md](docs/testing.md)：测试与验收
- [docs/style.md](docs/style.md)：代码风格
- [docs/CHANGELOG.md](docs/CHANGELOG.md)：变更记录
- [docs/test-report.md](docs/test-report.md)：测试报告

## 许可证

本项目以 GNU 通用公共许可证第 3 版（[GPL-3.0](LICENSE)）发布。
